/* version.dll proxy for CoD Online 3.19.26.22 (installed as <game>\version.dll and <game>\IIPS\version.dll).
 *
 * Why this works without process injection:
 *  - The packed retail client (codoMP_client_shipRetail.exe) has a static import directory at RVA 0x0E5DC635
 *    (Size=0 fools objdump, but Windows only checks VirtualAddress != 0): it statically imports
 *    codoMP_client_shipRetailBase.dll, which statically imports libcef.dll, which statically imports
 *    VERSION.dll. Because VERSION.dll is not a KnownDLL, the Windows PE loader loads <game>\version.dll
 *    during process initialisation — BEFORE the .tp3 packer's entry point runs.
 *  - IIPSHostApp.exe also imports VERSION.dll statically, so <game>\IIPS\version.dll loads r1-iips.dll
 *    into it before its entry point runs.
 *  - TerSafe.dll on disk stays 100% stock retail (signed by Tencent), so TenProtect's file integrity check
 *    never trips. r1xo.dll's in-process tersafe_bypass.c handles the runtime unpack bypass from DllMain.
 *
 * Only processes launched with R1MOD_HOME set whose executable matches R1MOD_TARGET_EXE (or the known 3.19
 * client / IIPSHostApp.exe names) load mod DLLs; every other executable in the folder (cef_process.exe,
 * bugreport.exe, etc.) simply gets transparent forwarding to the real system version.dll.
 * Log: r1xo-version.log in R1MOD_HOME (only for the target client or IIPSHostApp.exe). */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "brand.h"

static HMODULE g_self;
static HMODULE g_real;
static INIT_ONCE g_real_once = INIT_ONCE_STATIC_INIT;
static char g_log[MAX_PATH];

static void proxy_log(const char *level, const char *fmt, ...)
{
    char line[1024], msg[896];
    va_list ap;
    SYSTEMTIME st;
    FILE *f;
    int n;

    if (!g_log[0])
        return;
    GetLocalTime(&st);
    va_start(ap, fmt);
    _vsnprintf(msg, sizeof msg - 1, fmt, ap);
    va_end(ap);
    msg[sizeof msg - 1] = 0;
    n = _snprintf(line, sizeof line - 2, "[%02u:%02u:%02u.%03u] [%-5.5s] [version] [pid %lu] %s\r\n",
                  st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, level, (unsigned long)GetCurrentProcessId(), msg);
    if (n < 0 || n >= (int)sizeof line)
        n = (int)strlen(line);
    f = fopen(g_log, "ab");
    if (f) {
        fwrite(line, 1, (size_t)n, f);
        fclose(f);
    }
}

static BOOL CALLBACK init_real_version(PINIT_ONCE once, PVOID param, PVOID *ctx)
{
    char dir[MAX_PATH], path[MAX_PATH];
    UINT n;
    HMODULE h;
    (void)once;
    (void)param;
    (void)ctx;

    n = GetSystemDirectoryA(dir, MAX_PATH);
    if (!n || n + 16 >= MAX_PATH)
        return TRUE;
    _snprintf(path, sizeof path, "%s\\version.dll", dir);
    path[sizeof path - 1] = 0;
    h = LoadLibraryA(path);
    if (h && h != g_self)
        g_real = h;
    return TRUE;
}

static void *real_proc(const char *name)
{
    InitOnceExecuteOnce(&g_real_once, init_real_version, NULL, NULL);
    return g_real ? (void *)GetProcAddress(g_real, name) : NULL;
}

static const char *base_name(const char *path)
{
    const char *s = strrchr(path, '\\');
    const char *f = strrchr(path, '/');
    if (f && (!s || f > s))
        s = f;
    return s ? s + 1 : path;
}

static void load_from_home(const char *home, const char *dll_name, int required)
{
    char path[MAX_PATH];
    HMODULE h;

    _snprintf(path, sizeof path, "%s%s", home, dll_name);
    path[sizeof path - 1] = 0;
    if (!required && GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES)
        return;
    h = LoadLibraryExA(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    proxy_log(h ? "OK" : "ERROR", "%s: %s (error %lu)", path, h ? "loaded" : "FAILED",
              h ? 0 : GetLastError());
}

static void maybe_load_mods(void)
{
    char home[MAX_PATH], log_dir[MAX_PATH], old_log[MAX_PATH], exe_path[MAX_PATH], target[MAX_PATH];
    const char *exe;
    DWORD n;
    int is_host = 0, is_client = 0;

    /* Only activate when launched by r1xo.exe (R1MOD_HOME is inherited by the client and IIPSHostApp). */
    n = GetEnvironmentVariableA("R1MOD_HOME", home, sizeof home);
    if (!n || n >= sizeof home)
        return;
    home[sizeof home - 1] = 0;
    n = (DWORD)strlen(home);
    if (n && home[n - 1] != '\\' && n + 2 < sizeof home) {
        home[n] = '\\';
        home[n + 1] = 0;
    }

    if (!GetModuleFileNameA(NULL, exe_path, sizeof exe_path))
        return;
    exe_path[sizeof exe_path - 1] = 0;
    exe = base_name(exe_path);

    if (_stricmp(exe, "IIPSHostApp.exe") == 0) {
        is_host = 1;
    } else {
        n = GetEnvironmentVariableA("R1MOD_TARGET_EXE", target, sizeof target);
        if (n && n < sizeof target && _stricmp(exe, base_name(target)) == 0)
            is_client = 1;
        else if (_stricmp(exe, "codoMP_client_shipRetail.exe") == 0 ||
                 _stricmp(exe, "cod319_1649370_unpacked.exe") == 0)
            is_client = 1;
    }

    if (!is_host && !is_client)
        return;

    n = GetEnvironmentVariableA("R1MOD_LOG_DIR", log_dir, sizeof log_dir);
    if (n > 0 && n < sizeof log_dir - 2) {
        log_dir[sizeof log_dir - 1] = 0;
        if (log_dir[n - 1] != '\\' && log_dir[n - 1] != '/')
            strcat(log_dir, "\\");
        CreateDirectoryA(log_dir, NULL);
    } else {
        _snprintf(log_dir, sizeof log_dir - 1, "%s", home);
        log_dir[sizeof log_dir - 1] = 0;
    }

    _snprintf(g_log, sizeof g_log - 1, "%s" BRAND_VERSION_LOG_FILE, log_dir);
    g_log[sizeof g_log - 1] = 0;
    if (is_client && GetFileAttributesA(g_log) != INVALID_FILE_ATTRIBUTES) {
        _snprintf(old_log, sizeof old_log - 1, "%s" BRAND_VERSION_LOG_FILE ".old", log_dir);
        old_log[sizeof old_log - 1] = 0;
        MoveFileExA(g_log, old_log, MOVEFILE_REPLACE_EXISTING);
    }
    proxy_log("INFO", "attached to %s", exe);

    if (is_host) {
        load_from_home(home, "r1-iips.dll", 0);
        return;
    }

    /* Client process: load r1-iips.dll first so IIPS hooks are in place, then r1xo.dll. */
    load_from_home(home, "r1-iips.dll", 0);
    load_from_home(home, "r1xo.dll", 1);
}

/* ---- forwarded VERSION.dll exports (all 16 documented winver.h functions) ---- */

DWORD WINAPI proxy_GetFileVersionInfoSizeA(LPCSTR file, LPDWORD handle)
{
    typedef DWORD(WINAPI * fn_t)(LPCSTR, LPDWORD);
    static fn_t fn;
    if (!fn)
        fn = (fn_t)real_proc("GetFileVersionInfoSizeA");
    return fn ? fn(file, handle) : 0;
}

DWORD WINAPI proxy_GetFileVersionInfoSizeW(LPCWSTR file, LPDWORD handle)
{
    typedef DWORD(WINAPI * fn_t)(LPCWSTR, LPDWORD);
    static fn_t fn;
    if (!fn)
        fn = (fn_t)real_proc("GetFileVersionInfoSizeW");
    return fn ? fn(file, handle) : 0;
}

DWORD WINAPI proxy_GetFileVersionInfoSizeExA(DWORD flags, LPCSTR file, LPDWORD handle)
{
    typedef DWORD(WINAPI * fn_t)(DWORD, LPCSTR, LPDWORD);
    static fn_t fn;
    if (!fn)
        fn = (fn_t)real_proc("GetFileVersionInfoSizeExA");
    return fn ? fn(flags, file, handle) : 0;
}

DWORD WINAPI proxy_GetFileVersionInfoSizeExW(DWORD flags, LPCWSTR file, LPDWORD handle)
{
    typedef DWORD(WINAPI * fn_t)(DWORD, LPCWSTR, LPDWORD);
    static fn_t fn;
    if (!fn)
        fn = (fn_t)real_proc("GetFileVersionInfoSizeExW");
    return fn ? fn(flags, file, handle) : 0;
}

BOOL WINAPI proxy_GetFileVersionInfoA(LPCSTR file, DWORD handle, DWORD len, LPVOID data)
{
    typedef BOOL(WINAPI * fn_t)(LPCSTR, DWORD, DWORD, LPVOID);
    static fn_t fn;
    if (!fn)
        fn = (fn_t)real_proc("GetFileVersionInfoA");
    return fn ? fn(file, handle, len, data) : FALSE;
}

BOOL WINAPI proxy_GetFileVersionInfoW(LPCWSTR file, DWORD handle, DWORD len, LPVOID data)
{
    typedef BOOL(WINAPI * fn_t)(LPCWSTR, DWORD, DWORD, LPVOID);
    static fn_t fn;
    if (!fn)
        fn = (fn_t)real_proc("GetFileVersionInfoW");
    return fn ? fn(file, handle, len, data) : FALSE;
}

BOOL WINAPI proxy_GetFileVersionInfoExA(DWORD flags, LPCSTR file, DWORD handle, DWORD len, LPVOID data)
{
    typedef BOOL(WINAPI * fn_t)(DWORD, LPCSTR, DWORD, DWORD, LPVOID);
    static fn_t fn;
    if (!fn)
        fn = (fn_t)real_proc("GetFileVersionInfoExA");
    return fn ? fn(flags, file, handle, len, data) : FALSE;
}

BOOL WINAPI proxy_GetFileVersionInfoExW(DWORD flags, LPCWSTR file, DWORD handle, DWORD len, LPVOID data)
{
    typedef BOOL(WINAPI * fn_t)(DWORD, LPCWSTR, DWORD, DWORD, LPVOID);
    static fn_t fn;
    if (!fn)
        fn = (fn_t)real_proc("GetFileVersionInfoExW");
    return fn ? fn(flags, file, handle, len, data) : FALSE;
}

DWORD WINAPI proxy_VerFindFileA(DWORD flags, LPCSTR file, LPCSTR win_dir, LPCSTR app_dir, LPSTR cur_dir,
                                PUINT cur_len, LPSTR dest_dir, PUINT dest_len)
{
    typedef DWORD(WINAPI * fn_t)(DWORD, LPCSTR, LPCSTR, LPCSTR, LPSTR, PUINT, LPSTR, PUINT);
    static fn_t fn;
    if (!fn)
        fn = (fn_t)real_proc("VerFindFileA");
    return fn ? fn(flags, file, win_dir, app_dir, cur_dir, cur_len, dest_dir, dest_len) : 0;
}

DWORD WINAPI proxy_VerFindFileW(DWORD flags, LPCWSTR file, LPCWSTR win_dir, LPCWSTR app_dir, LPWSTR cur_dir,
                                PUINT cur_len, LPWSTR dest_dir, PUINT dest_len)
{
    typedef DWORD(WINAPI * fn_t)(DWORD, LPCWSTR, LPCWSTR, LPCWSTR, LPWSTR, PUINT, LPWSTR, PUINT);
    static fn_t fn;
    if (!fn)
        fn = (fn_t)real_proc("VerFindFileW");
    return fn ? fn(flags, file, win_dir, app_dir, cur_dir, cur_len, dest_dir, dest_len) : 0;
}

DWORD WINAPI proxy_VerInstallFileA(DWORD flags, LPCSTR src, LPCSTR dst, LPCSTR src_dir, LPCSTR dst_dir,
                                   LPCSTR cur_dir, LPSTR tmp, PUINT tmp_len)
{
    typedef DWORD(WINAPI * fn_t)(DWORD, LPCSTR, LPCSTR, LPCSTR, LPCSTR, LPCSTR, LPSTR, PUINT);
    static fn_t fn;
    if (!fn)
        fn = (fn_t)real_proc("VerInstallFileA");
    return fn ? fn(flags, src, dst, src_dir, dst_dir, cur_dir, tmp, tmp_len) : 0;
}

DWORD WINAPI proxy_VerInstallFileW(DWORD flags, LPCWSTR src, LPCWSTR dst, LPCWSTR src_dir, LPCWSTR dst_dir,
                                   LPCWSTR cur_dir, LPWSTR tmp, PUINT tmp_len)
{
    typedef DWORD(WINAPI * fn_t)(DWORD, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, LPWSTR, PUINT);
    static fn_t fn;
    if (!fn)
        fn = (fn_t)real_proc("VerInstallFileW");
    return fn ? fn(flags, src, dst, src_dir, dst_dir, cur_dir, tmp, tmp_len) : 0;
}

DWORD WINAPI proxy_VerLanguageNameA(DWORD lang, LPSTR buf, DWORD size)
{
    typedef DWORD(WINAPI * fn_t)(DWORD, LPSTR, DWORD);
    static fn_t fn;
    if (!fn)
        fn = (fn_t)real_proc("VerLanguageNameA");
    return fn ? fn(lang, buf, size) : 0;
}

DWORD WINAPI proxy_VerLanguageNameW(DWORD lang, LPWSTR buf, DWORD size)
{
    typedef DWORD(WINAPI * fn_t)(DWORD, LPWSTR, DWORD);
    static fn_t fn;
    if (!fn)
        fn = (fn_t)real_proc("VerLanguageNameW");
    return fn ? fn(lang, buf, size) : 0;
}

BOOL WINAPI proxy_VerQueryValueA(LPCVOID block, LPCSTR sub, LPVOID *buf, PUINT len)
{
    typedef BOOL(WINAPI * fn_t)(LPCVOID, LPCSTR, LPVOID *, PUINT);
    static fn_t fn;
    if (!fn)
        fn = (fn_t)real_proc("VerQueryValueA");
    return fn ? fn(block, sub, buf, len) : FALSE;
}

BOOL WINAPI proxy_VerQueryValueW(LPCVOID block, LPCWSTR sub, LPVOID *buf, PUINT len)
{
    typedef BOOL(WINAPI * fn_t)(LPCVOID, LPCWSTR, LPVOID *, PUINT);
    static fn_t fn;
    if (!fn)
        fn = (fn_t)real_proc("VerQueryValueW");
    return fn ? fn(block, sub, buf, len) : FALSE;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = (HMODULE)inst;
        DisableThreadLibraryCalls(inst);
        maybe_load_mods();
    }
    return TRUE;
}
