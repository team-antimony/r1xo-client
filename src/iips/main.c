/* r1-iips.dll - lets the 3.19 client run without administrator rights.
 *
 * Why 3.19 wants admin: Tencent's IIPS file system (IIPS\iips.dll in the game, IIPS\IIPSHostApp.exe beside it)
 *  - asks for SeCreateGlobalPrivilege ("ResourceManagerII::Initialize() SetPrivilege failed",
 *    IIPSERR_PRIVILEGE_SE_CREATE_GLOBAL_NAME), which a UAC-filtered token never has;
 *  - creates shared memory and mutexes named Global\IIPSShareState_MMF_..., Global\SharedSpaceName_...,
 *    Global\ReadBitMapInfos_..., Global\DownloadingFileInfos_..., Global\FDTFileMutxtName_..., and the host
 *    Global\FileMapping_...; a Global\ section needs that privilege outside session 0;
 *  - starts IIPSHostApp.exe with ShellExecuteExW, and its manifest says requireAdministrator.
 * The game client itself (cod319_1649370_unpacked.exe) is asInvoker.
 *
 * What this DLL does, only when the process is NOT elevated (an elevated run is left exactly as it was):
 *  - in every module loaded from <game>\IIPS\ (iips.dll, IFS2.dll, IIPSHost.dll, IIPSHostApp.exe, ...) the
 *    imports of the named-object functions are redirected so "Global\" becomes "Local\". Every party (the
 *    game and IIPSHostApp) runs in the user's own logon session, so the session-local namespace is shared by
 *    both and needs no privilege;
 *  - AdjustTokenPrivileges reports success when the only thing it could not grant is SeCreateGlobalPrivilege;
 *  - ShellExecuteExW of IIPSHostApp.exe becomes CreateProcessW with __COMPAT_LAYER=RunAsInvoker (no UAC
 *    prompt, not elevated); IIPSHostApp's own VERSION.dll import is a proxy (IIPS\version.dll) that loads this
 *    DLL, so the same redirects apply there;
 *  - LoadLibrary* / GetProcAddress are watched so IIPS modules loaded later get the same treatment.
 * The game's version.dll proxy (r1-version.dll) loads it from the launcher's folder before r1xo.dll.
 * Log: r1xo-iips.log next to this DLL (both processes append, lines carry the pid). */
#define WIN32_LEAN_AND_MEAN
#define PSAPI_VERSION 2
#include <windows.h>
#include <shellapi.h>
#include <psapi.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <wchar.h>
#include "brand.h"

static HMODULE g_self;
static char g_self_path[MAX_PATH];  /* ANSI, for LoadLibraryA in IIPSHostApp */
static WCHAR g_iips_dir[MAX_PATH];  /* lower case, "...\iips\" */
static WCHAR g_log_path[MAX_PATH];
static CRITICAL_SECTION g_lock;       /* guards __COMPAT_LAYER in start_host */
static CRITICAL_SECTION g_patch_lock; /* guards g_done + patch_imports (safe under the loader lock) */
static PVOID g_dll_notify_cookie;
static LUID g_global_luid;
static volatile LONG g_renamed, g_priv_faked;
static int g_verbose;

/* ---------------------------------------------------------------- log */

static void iips_log_lvl(const char *level, const char *fmt, ...)
{
    char line[1024], msg[896];
    int n;
    va_list ap;
    HANDLE f;
    DWORD done;
    SYSTEMTIME t;

    GetLocalTime(&t);
    va_start(ap, fmt);
    _vsnprintf(msg, sizeof msg - 1, fmt, ap);
    va_end(ap);
    msg[sizeof msg - 1] = 0;
    n = _snprintf(line, sizeof line - 2, "[%02u:%02u:%02u.%03u] [%-5.5s] [iips] [pid %lu] %s\r\n",
                  t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, level, (unsigned long)GetCurrentProcessId(), msg);
    if (n < 0 || n >= (int)sizeof line)
        n = (int)strlen(line);
    f = CreateFileW(g_log_path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (f != INVALID_HANDLE_VALUE) {
        WriteFile(f, line, (DWORD)n, &done, NULL);
        CloseHandle(f);
    }
}

#define iips_log(...) iips_log_lvl("INFO", __VA_ARGS__)
#define iips_log_v(...) do { if (g_verbose) iips_log_lvl("DEBUG", __VA_ARGS__); } while (0)

/* ---------------------------------------------------------------- Global\ -> Local\ */

static const char *fix_a(const char *name, char *buf, size_t cap)
{
    if (name && _strnicmp(name, "Global\\", 7) == 0 && strlen(name) + 1 < cap) {
        _snprintf(buf, cap, "Local\\%s", name + 7);
        buf[cap - 1] = 0;
        if (InterlockedIncrement(&g_renamed) <= 40)
            iips_log_v("rename %s -> %s", name, buf);
        return buf;
    }
    return name;
}

static const WCHAR *fix_w(const WCHAR *name, WCHAR *buf, size_t cap)
{
    if (name && _wcsnicmp(name, L"Global\\", 7) == 0 && wcslen(name) + 1 < cap) {
        _snwprintf(buf, cap, L"Local\\%ls", name + 7);
        buf[cap - 1] = 0;
        if (InterlockedIncrement(&g_renamed) <= 40)
            iips_log_v("rename %ls -> %ls", name, buf);
        return buf;
    }
    return name;
}

/* hook table: slot i holds the real function the first time an IAT entry for it is seen */
enum {
    H_CreateFileMappingA, H_CreateFileMappingW, H_OpenFileMappingA, H_OpenFileMappingW,
    H_CreateMutexA, H_CreateMutexW, H_OpenMutexA, H_OpenMutexW, H_CreateMutexExA, H_CreateMutexExW,
    H_CreateEventA, H_CreateEventW, H_OpenEventA, H_OpenEventW, H_CreateEventExA, H_CreateEventExW,
    H_CreateSemaphoreA, H_CreateSemaphoreW, H_OpenSemaphoreA, H_OpenSemaphoreW,
    H_AdjustTokenPrivileges, H_ShellExecuteExW,
    H_LoadLibraryA, H_LoadLibraryW, H_LoadLibraryExA, H_LoadLibraryExW, H_GetProcAddress,
    H_COUNT
};
#define FIRST_LOADER_HOOK H_LoadLibraryA

static void *g_orig[H_COUNT];
#define ORIG(t, i) ((t)g_orig[i])

#define BUF 512

static HANDLE WINAPI h_CreateFileMappingA(HANDLE f, LPSECURITY_ATTRIBUTES sa, DWORD p, DWORD hi, DWORD lo, LPCSTR n)
{
    char b[BUF];
    typedef HANDLE(WINAPI * t)(HANDLE, LPSECURITY_ATTRIBUTES, DWORD, DWORD, DWORD, LPCSTR);
    return ORIG(t, H_CreateFileMappingA)(f, sa, p, hi, lo, fix_a(n, b, BUF));
}
static HANDLE WINAPI h_CreateFileMappingW(HANDLE f, LPSECURITY_ATTRIBUTES sa, DWORD p, DWORD hi, DWORD lo, LPCWSTR n)
{
    WCHAR b[BUF];
    typedef HANDLE(WINAPI * t)(HANDLE, LPSECURITY_ATTRIBUTES, DWORD, DWORD, DWORD, LPCWSTR);
    return ORIG(t, H_CreateFileMappingW)(f, sa, p, hi, lo, fix_w(n, b, BUF));
}

/* the Open* functions all share (access, inherit, name) */
#define OPEN_HOOK(fn)                                                                       \
    static HANDLE WINAPI h_##fn##A(DWORD a, BOOL i, LPCSTR n)                               \
    {                                                                                       \
        char b[BUF];                                                                        \
        typedef HANDLE(WINAPI * t)(DWORD, BOOL, LPCSTR);                                    \
        return ORIG(t, H_##fn##A)(a, i, fix_a(n, b, BUF));                                  \
    }                                                                                       \
    static HANDLE WINAPI h_##fn##W(DWORD a, BOOL i, LPCWSTR n)                              \
    {                                                                                       \
        WCHAR b[BUF];                                                                       \
        typedef HANDLE(WINAPI * t)(DWORD, BOOL, LPCWSTR);                                   \
        return ORIG(t, H_##fn##W)(a, i, fix_w(n, b, BUF));                                  \
    }
OPEN_HOOK(OpenFileMapping)
OPEN_HOOK(OpenMutex)
OPEN_HOOK(OpenEvent)
OPEN_HOOK(OpenSemaphore)

static HANDLE WINAPI h_CreateMutexA(LPSECURITY_ATTRIBUTES sa, BOOL o, LPCSTR n)
{
    char b[BUF];
    typedef HANDLE(WINAPI * t)(LPSECURITY_ATTRIBUTES, BOOL, LPCSTR);
    return ORIG(t, H_CreateMutexA)(sa, o, fix_a(n, b, BUF));
}
static HANDLE WINAPI h_CreateMutexW(LPSECURITY_ATTRIBUTES sa, BOOL o, LPCWSTR n)
{
    WCHAR b[BUF];
    typedef HANDLE(WINAPI * t)(LPSECURITY_ATTRIBUTES, BOOL, LPCWSTR);
    return ORIG(t, H_CreateMutexW)(sa, o, fix_w(n, b, BUF));
}
static HANDLE WINAPI h_CreateEventA(LPSECURITY_ATTRIBUTES sa, BOOL m, BOOL s, LPCSTR n)
{
    char b[BUF];
    typedef HANDLE(WINAPI * t)(LPSECURITY_ATTRIBUTES, BOOL, BOOL, LPCSTR);
    return ORIG(t, H_CreateEventA)(sa, m, s, fix_a(n, b, BUF));
}
static HANDLE WINAPI h_CreateEventW(LPSECURITY_ATTRIBUTES sa, BOOL m, BOOL s, LPCWSTR n)
{
    WCHAR b[BUF];
    typedef HANDLE(WINAPI * t)(LPSECURITY_ATTRIBUTES, BOOL, BOOL, LPCWSTR);
    return ORIG(t, H_CreateEventW)(sa, m, s, fix_w(n, b, BUF));
}
/* Create{Mutex,Event}Ex share (sa, name, flags, access) */
#define CREATE_EX_HOOK(fn)                                                                  \
    static HANDLE WINAPI h_##fn##A(LPSECURITY_ATTRIBUTES sa, LPCSTR n, DWORD f, DWORD a)    \
    {                                                                                       \
        char b[BUF];                                                                        \
        typedef HANDLE(WINAPI * t)(LPSECURITY_ATTRIBUTES, LPCSTR, DWORD, DWORD);            \
        return ORIG(t, H_##fn##A)(sa, fix_a(n, b, BUF), f, a);                              \
    }                                                                                       \
    static HANDLE WINAPI h_##fn##W(LPSECURITY_ATTRIBUTES sa, LPCWSTR n, DWORD f, DWORD a)   \
    {                                                                                       \
        WCHAR b[BUF];                                                                       \
        typedef HANDLE(WINAPI * t)(LPSECURITY_ATTRIBUTES, LPCWSTR, DWORD, DWORD);           \
        return ORIG(t, H_##fn##W)(sa, fix_w(n, b, BUF), f, a);                              \
    }
CREATE_EX_HOOK(CreateMutexEx)
CREATE_EX_HOOK(CreateEventEx)

static HANDLE WINAPI h_CreateSemaphoreA(LPSECURITY_ATTRIBUTES sa, LONG i, LONG m, LPCSTR n)
{
    char b[BUF];
    typedef HANDLE(WINAPI * t)(LPSECURITY_ATTRIBUTES, LONG, LONG, LPCSTR);
    return ORIG(t, H_CreateSemaphoreA)(sa, i, m, fix_a(n, b, BUF));
}
static HANDLE WINAPI h_CreateSemaphoreW(LPSECURITY_ATTRIBUTES sa, LONG i, LONG m, LPCWSTR n)
{
    WCHAR b[BUF];
    typedef HANDLE(WINAPI * t)(LPSECURITY_ATTRIBUTES, LONG, LONG, LPCWSTR);
    return ORIG(t, H_CreateSemaphoreW)(sa, i, m, fix_w(n, b, BUF));
}

/* ---------------------------------------------------------------- privilege */

static BOOL WINAPI h_AdjustTokenPrivileges(HANDLE tok, BOOL off, PTOKEN_PRIVILEGES ns, DWORD len,
                                           PTOKEN_PRIVILEGES prev, PDWORD rlen)
{
    typedef BOOL(WINAPI * t)(HANDLE, BOOL, PTOKEN_PRIVILEGES, DWORD, PTOKEN_PRIVILEGES, PDWORD);
    BOOL r = ORIG(t, H_AdjustTokenPrivileges)(tok, off, ns, len, prev, rlen);
    DWORD i, err = GetLastError();
    if (r && err == ERROR_NOT_ALL_ASSIGNED && !off && ns && ns->PrivilegeCount) {
        for (i = 0; i < ns->PrivilegeCount; i++)
            if (ns->Privileges[i].Luid.LowPart != g_global_luid.LowPart ||
                ns->Privileges[i].Luid.HighPart != g_global_luid.HighPart)
                return r; /* something else was asked for too (SeManageVolume...): leave the real answer */
        if (InterlockedIncrement(&g_priv_faked) <= 5)
            iips_log("SeCreateGlobalPrivilege not held: reported as granted (Global\\ names become Local\\)");
        SetLastError(ERROR_SUCCESS);
    }
    return r;
}

/* ---------------------------------------------------------------- IIPSHostApp.exe */

static int is_host_app(const WCHAR *file)
{
    const WCHAR *b1, *b2, *base = file;
    if (!file)
        return 0;
    b1 = wcsrchr(file, L'\\');
    b2 = wcsrchr(file, L'/');
    if (b1 && (!b2 || b1 > b2))
        base = b1 + 1;
    else if (b2)
        base = b2 + 1;
    return _wcsicmp(base, L"IIPSHostApp.exe") == 0;
}

/* CreateProcessW, unelevated (__COMPAT_LAYER=RunAsInvoker overrides its requireAdministrator manifest).
 * IIPSHostApp's statically imported VERSION.dll is the proxy the launcher installed in IIPS\, which loads this
 * DLL into the new process. Returns 0 if anything failed. */
static int start_host(SHELLEXECUTEINFOW *info)
{
    WCHAR exe[MAX_PATH], dir[MAX_PATH], tmp[MAX_PATH], old_layer[256], old_local[16], *cmd, *slash;
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    DWORD had_layer, had_local, err;
    size_t cap;
    int made;

    if (wcschr(info->lpFile, L':') || info->lpFile[0] == L'\\') {
        wcsncpy(exe, info->lpFile, MAX_PATH);
        exe[MAX_PATH - 1] = 0;
    } else {
        if (info->lpDirectory && info->lpDirectory[0])
            _snwprintf(tmp, MAX_PATH, L"%ls\\%ls", info->lpDirectory, info->lpFile);
        else
            wcsncpy(tmp, info->lpFile, MAX_PATH);
        tmp[MAX_PATH - 1] = 0;
        if (!GetFullPathNameW(tmp, MAX_PATH, exe, NULL))
            return 0;
    }
    if (info->lpDirectory && info->lpDirectory[0]) {
        wcsncpy(dir, info->lpDirectory, MAX_PATH);
        dir[MAX_PATH - 1] = 0;
    } else {
        wcscpy(dir, exe);
        if ((slash = wcsrchr(dir, L'\\')) != NULL)
            *slash = 0;
    }
    cap = wcslen(exe) + (info->lpParameters ? wcslen(info->lpParameters) : 0) + 8;
    cmd = (WCHAR *)HeapAlloc(GetProcessHeap(), 0, cap * sizeof(WCHAR));
    if (!cmd)
        return 0;
    _snwprintf(cmd, cap, L"\"%ls\" %ls", exe, info->lpParameters ? info->lpParameters : L"");
    cmd[cap - 1] = 0;

    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = (WORD)info->nShow;

    EnterCriticalSection(&g_lock);
    had_layer = GetEnvironmentVariableW(L"__COMPAT_LAYER", old_layer, 256);
    had_local = GetEnvironmentVariableW(L"R1MOD_IIPS_LOCAL", old_local, 16);
    SetEnvironmentVariableW(L"__COMPAT_LAYER", L"RunAsInvoker");
    /* Wine ignores __COMPAT_LAYER=RunAsInvoker and still elevates IIPSHostApp.exe from its
     * requireAdministrator manifest; pass R1MOD_IIPS_LOCAL=1 so the child always matches the
     * parent's Local\ namespace instead of splitting Global\ vs Local\ (WIN_IIPS_INIT_FAILED). */
    SetEnvironmentVariableW(L"R1MOD_IIPS_LOCAL", L"1");
    made = CreateProcessW(exe, cmd, NULL, NULL, FALSE, 0, NULL, dir, &si, &pi);
    err = GetLastError();
    SetEnvironmentVariableW(L"__COMPAT_LAYER", had_layer && had_layer < 256 ? old_layer : NULL);
    SetEnvironmentVariableW(L"R1MOD_IIPS_LOCAL", had_local && had_local < 16 ? old_local : NULL);
    LeaveCriticalSection(&g_lock);
    HeapFree(GetProcessHeap(), 0, cmd);
    if (!made) {
        iips_log("IIPSHostApp: CreateProcessW %ls failed (error %lu)", exe, err);
        return 0;
    }
    iips_log("IIPSHostApp: pid %lu started without elevation (%ls)", pi.dwProcessId, exe);
    CloseHandle(pi.hThread);
    if (info->fMask & SEE_MASK_NOCLOSEPROCESS)
        info->hProcess = pi.hProcess;
    else
        CloseHandle(pi.hProcess);
    info->hInstApp = (HINSTANCE)(INT_PTR)42; /* > 32 = success, as ShellExecuteEx reports it */
    return 1;
}

static BOOL WINAPI h_ShellExecuteExW(SHELLEXECUTEINFOW *info)
{
    typedef BOOL(WINAPI * t)(SHELLEXECUTEINFOW *);
    if (info && info->cbSize >= sizeof *info && is_host_app(info->lpFile)) {
        /* no fallback to ShellExecuteExW: an elevated host would use Global\ names this process no longer
         * uses, so it could not help; IIPS reports its own init error instead */
        if (start_host(info)) {
            SetLastError(ERROR_SUCCESS);
            return TRUE;
        }
        info->hInstApp = (HINSTANCE)(INT_PTR)SE_ERR_ACCESSDENIED;
        SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    return ORIG(t, H_ShellExecuteExW)(info);
}

/* ---------------------------------------------------------------- import patching */

struct hook {
    const char *name;
    void *fn;
};
static const struct hook g_hooks[H_COUNT] = {
    {"CreateFileMappingA", h_CreateFileMappingA}, {"CreateFileMappingW", h_CreateFileMappingW},
    {"OpenFileMappingA", h_OpenFileMappingA},     {"OpenFileMappingW", h_OpenFileMappingW},
    {"CreateMutexA", h_CreateMutexA},             {"CreateMutexW", h_CreateMutexW},
    {"OpenMutexA", h_OpenMutexA},                 {"OpenMutexW", h_OpenMutexW},
    {"CreateMutexExA", h_CreateMutexExA},         {"CreateMutexExW", h_CreateMutexExW},
    {"CreateEventA", h_CreateEventA},             {"CreateEventW", h_CreateEventW},
    {"OpenEventA", h_OpenEventA},                 {"OpenEventW", h_OpenEventW},
    {"CreateEventExA", h_CreateEventExA},         {"CreateEventExW", h_CreateEventExW},
    {"CreateSemaphoreA", h_CreateSemaphoreA},     {"CreateSemaphoreW", h_CreateSemaphoreW},
    {"OpenSemaphoreA", h_OpenSemaphoreA},         {"OpenSemaphoreW", h_OpenSemaphoreW},
    {"AdjustTokenPrivileges", h_AdjustTokenPrivileges},
    {"ShellExecuteExW", h_ShellExecuteExW},
    {"LoadLibraryA", NULL}, {"LoadLibraryW", NULL}, {"LoadLibraryExA", NULL}, {"LoadLibraryExW", NULL},
    {"GetProcAddress", NULL}, /* filled below (forward references) */
};
static void *g_hook_fn[H_COUNT];

static int find_hook(const char *name, int first, int last)
{
    int i;
    for (i = first; i < last; i++)
        if (strcmp(name, g_hooks[i].name) == 0)
            return i;
    return -1;
}

/* Point the module's by-name imports in [first, last) at our hooks. Returns the number of slots changed. */
static int patch_imports(HMODULE mod, int first, int last)
{
    unsigned char *base = (unsigned char *)mod;
    IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)base;
    IMAGE_NT_HEADERS *nt;
    IMAGE_DATA_DIRECTORY dir;
    IMAGE_IMPORT_DESCRIPTOR *imp;
    int changed = 0;

    __try {
        if (dos->e_magic != IMAGE_DOS_SIGNATURE)
            return 0;
        nt = (IMAGE_NT_HEADERS *)(base + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE)
            return 0;
        dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
        if (!dir.VirtualAddress)
            return 0;
        for (imp = (IMAGE_IMPORT_DESCRIPTOR *)(base + dir.VirtualAddress); imp->Name; imp++) {
            IMAGE_THUNK_DATA *names, *slots;
            if (!imp->OriginalFirstThunk || !imp->FirstThunk)
                continue;
            names = (IMAGE_THUNK_DATA *)(base + imp->OriginalFirstThunk);
            slots = (IMAGE_THUNK_DATA *)(base + imp->FirstThunk);
            for (; names->u1.AddressOfData; names++, slots++) {
                IMAGE_IMPORT_BY_NAME *ibn;
                DWORD old;
                int h;
                if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal))
                    continue;
                ibn = (IMAGE_IMPORT_BY_NAME *)(base + names->u1.AddressOfData);
                h = find_hook((const char *)ibn->Name, first, last);
                if (h < 0 || (void *)slots->u1.Function == g_hook_fn[h])
                    continue;
                InterlockedCompareExchangePointer(&g_orig[h], (void *)slots->u1.Function, NULL);
                if (VirtualProtect(&slots->u1.Function, sizeof(void *), PAGE_READWRITE, &old)) {
                    slots->u1.Function = (ULONG_PTR)g_hook_fn[h];
                    VirtualProtect(&slots->u1.Function, sizeof(void *), old, &old);
                    changed++;
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return changed;
}

/* out = the folder in environment variable var (with a trailing backslash), else fallback (already ends with one) */
static void env_dir(const WCHAR *var, WCHAR *out, const WCHAR *fallback)
{
    DWORD n = GetEnvironmentVariableW(var, out, MAX_PATH - 16);
    if (!n || n >= MAX_PATH - 16) {
        wcsncpy(out, fallback, MAX_PATH - 1);
        out[MAX_PATH - 1] = 0;
        return;
    }
    if (out[n - 1] != L'\\') {
        out[n] = L'\\';
        out[n + 1] = 0;
    }
}

static int path_in_iips_dir(const WCHAR *path, size_t len)
{
    size_t d = wcslen(g_iips_dir);
    if (!d)
        return 0;
    if (len >= 4 && ((path[0] == L'\\' && path[1] == L'\\' && path[2] == L'?' && path[3] == L'\\') ||
                     (path[0] == L'\\' && path[1] == L'?' && path[2] == L'?' && path[3] == L'\\'))) {
        path += 4;
        len -= 4;
    }
    return len >= d && _wcsnicmp(path, g_iips_dir, d) == 0;
}

static int in_iips_dir(HMODULE mod)
{
    WCHAR path[MAX_PATH];
    DWORD n = GetModuleFileNameW(mod, path, MAX_PATH);
    if (!n || n >= MAX_PATH)
        return 0;
    return path_in_iips_dir(path, n);
}

/* Every module from <game>\IIPS\ gets all hooks; the main exe gets only LoadLibrary* (so the IIPS DLLs it
 * loads are seen; its own named objects and GetProcAddress lookups stay untouched). Modules already done keep
 * their hooks: the slots then hold our functions and are skipped. */
#define MAX_DONE 64
static HMODULE g_done[MAX_DONE];
static int g_ndone;

/* Patch a single IIPS module. Only acquires g_patch_lock (never g_lock or any loader API), so it is safe to
 * call both from sweep() and synchronously from the ntdll LdrRegisterDllNotification callback (loader lock held). */
static void patch_one_module(HMODULE mod, const WCHAR *path)
{
    int j, known, slots;
    if (!mod || mod == g_self)
        return;
    EnterCriticalSection(&g_patch_lock);
    slots = patch_imports(mod, 0, H_COUNT);
    for (known = 0, j = 0; j < g_ndone; j++)
        known |= g_done[j] == mod;
    if (!known) {
        if (g_ndone < MAX_DONE)
            g_done[g_ndone++] = mod;
        iips_log_v("patched %ls (%d imports)", path, slots);
    }
    LeaveCriticalSection(&g_patch_lock);
}

static void sweep(void)
{
    HMODULE mods[512];
    DWORD need = 0, i, n;

    if (K32EnumProcessModules(GetCurrentProcess(), mods, sizeof mods, &need)) {
        n = need / sizeof(HMODULE);
        if (n > 512)
            n = 512;
        for (i = 0; i < n; i++) {
            WCHAR path[MAX_PATH];
            DWORD len;
            if (mods[i] == g_self)
                continue;
            len = GetModuleFileNameW(mods[i], path, MAX_PATH);
            if (!len || len >= MAX_PATH || !path_in_iips_dir(path, len))
                continue;
            patch_one_module(mods[i], path);
        }
    }
}

static HMODULE WINAPI h_LoadLibraryA(LPCSTR f)
{
    typedef HMODULE(WINAPI * t)(LPCSTR);
    HMODULE m = ORIG(t, H_LoadLibraryA)(f);
    if (m)
        sweep();
    return m;
}
static HMODULE WINAPI h_LoadLibraryW(LPCWSTR f)
{
    typedef HMODULE(WINAPI * t)(LPCWSTR);
    HMODULE m = ORIG(t, H_LoadLibraryW)(f);
    if (m)
        sweep();
    return m;
}
static HMODULE WINAPI h_LoadLibraryExA(LPCSTR f, HANDLE h, DWORD fl)
{
    typedef HMODULE(WINAPI * t)(LPCSTR, HANDLE, DWORD);
    HMODULE m = ORIG(t, H_LoadLibraryExA)(f, h, fl);
    if (m && !(fl & (LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE | LOAD_LIBRARY_AS_IMAGE_RESOURCE)))
        sweep();
    return m;
}
static HMODULE WINAPI h_LoadLibraryExW(LPCWSTR f, HANDLE h, DWORD fl)
{
    typedef HMODULE(WINAPI * t)(LPCWSTR, HANDLE, DWORD);
    HMODULE m = ORIG(t, H_LoadLibraryExW)(f, h, fl);
    if (m && !(fl & (LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE | LOAD_LIBRARY_AS_IMAGE_RESOURCE)))
        sweep();
    return m;
}

/* functions an IIPS module looks up at run time get the same hooks */
static FARPROC WINAPI h_GetProcAddress(HMODULE m, LPCSTR name)
{
    typedef FARPROC(WINAPI * t)(HMODULE, LPCSTR);
    FARPROC real = ORIG(t, H_GetProcAddress)(m, name);
    int h;
    if (real && name && ((ULONG_PTR)name >> 16) != 0 && (h = find_hook(name, 0, H_COUNT)) >= 0) {
        InterlockedCompareExchangePointer(&g_orig[h], (void *)real, NULL);
        if (g_orig[h] == (void *)real)
            return (FARPROC)g_hook_fn[h];
    }
    return real;
}

/* ---------------------------------------------------------------- ntdll DLL load notification
 *
 * patch_imports(exe, ...) above reads the MAIN EXE's own import table directly: on a statically unpacked
 * exe that watches LoadLibrary*, so the game's LoadLibraryA("IIPS\iips.dll") triggers sweep(). On the
 * packed retail exe the PE import directory is never populated ("main module: 0 loader imports watched"),
 * and inline-hooking kernel32!LoadLibraryA collides with r1xo.dll's own kernel32 hook (and misses any
 * packer IAT slot that resolves straight to kernelbase/LdrLoadDll).
 *
 * Instead, register a documented ntdll!LdrRegisterDllNotification callback (Vista+): it modifies zero
 * bytes in kernel32.dll, fires synchronously inside the loader for every DLL regardless of how it was
 * loaded, and patches any <game>\IIPS\ module's imports before its exported init runs. */
typedef struct {
    USHORT Length;
    USHORT MaximumLength;
    PWSTR Buffer;
} R1_UNICODE_STRING;

typedef struct {
    ULONG Flags;
    const R1_UNICODE_STRING *FullDllName;
    const R1_UNICODE_STRING *BaseDllName;
    PVOID DllBase;
    ULONG SizeOfImage;
} R1_LDR_DLL_LOADED_DATA;

typedef union {
    R1_LDR_DLL_LOADED_DATA Loaded;
    R1_LDR_DLL_LOADED_DATA Unloaded;
} R1_LDR_DLL_NOTIFICATION_DATA;

typedef VOID(CALLBACK *R1_LDR_DLL_NOTIFICATION_FN)(ULONG reason, const R1_LDR_DLL_NOTIFICATION_DATA *data, PVOID ctx);
typedef LONG(NTAPI *R1_LdrRegisterDllNotification_fn)(ULONG flags, R1_LDR_DLL_NOTIFICATION_FN fn, PVOID ctx,
                                                    PVOID *cookie);
#define R1_LDR_DLL_NOTIFICATION_REASON_LOADED 1

static VOID CALLBACK on_dll_notify(ULONG reason, const R1_LDR_DLL_NOTIFICATION_DATA *data, PVOID ctx)
{
    WCHAR path[MAX_PATH];
    size_t n;
    (void)ctx;
    if (reason != R1_LDR_DLL_NOTIFICATION_REASON_LOADED || !data || !data->Loaded.DllBase ||
        !data->Loaded.FullDllName || !data->Loaded.FullDllName->Buffer)
        return;
    if ((HMODULE)data->Loaded.DllBase == g_self)
        return;
    n = data->Loaded.FullDllName->Length / sizeof(WCHAR);
    if (n == 0)
        return;
    if (n >= MAX_PATH)
        n = MAX_PATH - 1;
    memcpy(path, data->Loaded.FullDllName->Buffer, n * sizeof(WCHAR));
    path[n] = 0;
    if (path_in_iips_dir(path, n))
        patch_one_module((HMODULE)data->Loaded.DllBase, path);
}

static void install_dll_notification(void)
{
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    R1_LdrRegisterDllNotification_fn reg =
        ntdll ? (R1_LdrRegisterDllNotification_fn)GetProcAddress(ntdll, "LdrRegisterDllNotification") : NULL;
    LONG st;
    if (!reg) {
        iips_log("ntdll!LdrRegisterDllNotification not found; relying on IAT hooks only");
        return;
    }
    st = reg(0, on_dll_notify, NULL, &g_dll_notify_cookie);
    if (st == 0)
        iips_log("ntdll DLL notification registered (watches all IIPS\\ loads without modifying kernel32)");
    else
        iips_log("ntdll!LdrRegisterDllNotification failed (status 0x%08lx)", (unsigned long)st);
}

/* ---------------------------------------------------------------- start-up */

static int is_elevated(void)
{
    HANDLE tok;
    TOKEN_ELEVATION e = {0};
    DWORD len = 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok))
        return 0;
    GetTokenInformation(tok, TokenElevation, &e, sizeof e, &len);
    CloseHandle(tok);
    return e.TokenIsElevated != 0;
}

static void install(void)
{
    WCHAR self[MAX_PATH], *slash;
    HMODULE exe = GetModuleHandleW(NULL), k32 = GetModuleHandleW(L"kernel32.dll");
    int i;

    for (i = 0; i < H_COUNT; i++)
        g_hook_fn[i] = g_hooks[i].fn;
    g_hook_fn[H_LoadLibraryA] = h_LoadLibraryA;
    g_hook_fn[H_LoadLibraryW] = h_LoadLibraryW;
    g_hook_fn[H_LoadLibraryExA] = h_LoadLibraryExA;
    g_hook_fn[H_LoadLibraryExW] = h_LoadLibraryExW;
    g_hook_fn[H_GetProcAddress] = h_GetProcAddress;
    /* real functions for hooks that may be reached before any import of them was patched */
    g_orig[H_GetProcAddress] = (void *)GetProcAddress(k32, "GetProcAddress");
    g_orig[H_LoadLibraryA] = (void *)GetProcAddress(k32, "LoadLibraryA");
    g_orig[H_LoadLibraryW] = (void *)GetProcAddress(k32, "LoadLibraryW");
    g_orig[H_LoadLibraryExA] = (void *)GetProcAddress(k32, "LoadLibraryExA");
    g_orig[H_LoadLibraryExW] = (void *)GetProcAddress(k32, "LoadLibraryExW");

    InitializeCriticalSection(&g_lock);
    InitializeCriticalSection(&g_patch_lock);
    GetModuleFileNameA(g_self, g_self_path, MAX_PATH);
    GetModuleFileNameW(g_self, self, MAX_PATH);
    if ((slash = wcsrchr(self, L'\\')) != NULL)
        slash[1] = 0;
    /* a staged copy runs from %LOCALAPPDATA%\r1-mod\run\...: the launcher says where logs go (R1MOD_LOG_DIR,
     * else R1MOD_HOME) and which folder is the game's (R1MOD_GAME_DIR, whose IIPS\ holds the modules that get the hooks) */
    {
        WCHAR home[MAX_PATH], log_dir[MAX_PATH], old_log[MAX_PATH], game[MAX_PATH], venv[8] = L"";
        if (GetEnvironmentVariableW(L"R1MOD_LOG_VERBOSE", venv, 8) > 0 && venv[0] == L'1')
            g_verbose = 1;
        env_dir(L"R1MOD_HOME", home, self);
        env_dir(L"R1MOD_LOG_DIR", log_dir, home);
        CreateDirectoryW(log_dir, NULL);
        env_dir(L"R1MOD_GAME_DIR", game, self);
        _snwprintf(g_log_path, MAX_PATH, L"%ls" BRAND_IIPS_LOG_FILE_W, log_dir);
        _snwprintf(g_iips_dir, MAX_PATH, L"%lsiips\\", game);
        g_log_path[MAX_PATH - 1] = g_iips_dir[MAX_PATH - 1] = 0;
        _wcslwr(g_iips_dir);
        if (!in_iips_dir(exe) && GetFileAttributesW(g_log_path) != INVALID_FILE_ATTRIBUTES) {
            _snwprintf(old_log, MAX_PATH, L"%ls" BRAND_IIPS_LOG_FILE_W L".old", log_dir);
            old_log[MAX_PATH - 1] = 0;
            MoveFileExW(g_log_path, old_log, MOVEFILE_REPLACE_EXISTING);
        }
    }
    LookupPrivilegeValueW(NULL, L"SeCreateGlobalPrivilege", &g_global_luid);

    {
        WCHAR force_env[8] = L"";
        int force_local =
            GetEnvironmentVariableW(L"R1MOD_IIPS_LOCAL", force_env, 8) > 0 && force_env[0] == L'1';
        if (is_elevated()) {
            if (!force_local) {
                iips_log("elevated: nothing to do (IIPS runs as it always did)");
                return;
            }
            iips_log("elevated token with R1MOD_IIPS_LOCAL=1 (parent uses Local\\): matching Local\\ namespace");
        } else {
            iips_log("not elevated: IIPS gets Local\\ names and an unelevated IIPSHostApp");
        }
    }
    if (!in_iips_dir(exe))
        iips_log("main module: %d loader imports watched", patch_imports(exe, FIRST_LOADER_HOOK, H_GetProcAddress));
    install_dll_notification(); /* catches all IIPS\ loads even with 0 loader imports, without touching kernel32 */
    sweep();
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = (HMODULE)inst;
        DisableThreadLibraryCalls(inst);
        install();
    }
    return TRUE;
}
