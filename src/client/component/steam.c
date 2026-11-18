/* ---- Steam presence (experimental, off by default) ----
 * Friends see "Playing r1-mod" while the game runs, the way IW4x once showed "Playing IW4x". Nothing is shipped
 * from the Steamworks SDK and the game never needed Steam: the running Steam client's own steamclient.dll is loaded
 * and driven through its private client interfaces.
 *
 * IW4x had Steam spawn a small copy of itself (IClientUser::SpawnProcess with a "mod" game ID, -parentProc) that
 * waited for the game; Steam showed that process as the game being played. SpawnProcess is gone from the Steam
 * client's IPC (steamclient 11.22.14.96, 2026-11-09: IClientUser has 259 proxies, none of them SpawnProcess), and
 * tagging our own pipe does not work either: the steam.exe side of SetAppIDForCurrentPipe(app, true)
 * (sub_3887F660) registers a running game only for an owned Steam app (it masks the ID to 24 bits), so a non-Steam
 * app is refused. What remains is what Steam does for any non-Steam game: launch a shortcut and track that process.
 * So r1-mod makes a temporary shortcut (not written to shortcuts.vdf, dropped when our pipe closes) named "r1-mod"
 * for r1-mod-steam.exe --steam-watch <game pid> <appid>, and asks Steam to launch it. The watcher has no window and
 * exits with the game, or when cx_steam 0 signals its event. Steam makes an empty steamapps\shadercache\<appid>
 * for every launch (the app ID is new each time); the watcher removes it again on its way out if it is still empty.
 *   engine = CreateInterface("CLIENTENGINE_INTERFACE_VERSION005")
 *   pipe   = engine[0]  CreateSteamPipe()          engine[1] BReleaseSteamPipe(pipe)
 *   user   = engine[3]  ConnectToGlobalUser(pipe)  engine[6] ReleaseUser(pipe, user)
 *   cuser  = engine[8]  GetIClientUser(user, pipe)  (only for cx_steam's report)
 *   sc     = engine[58] GetIClientShortcuts(user, pipe)
 *   appid  = sc.AddTemporaryShortcut(name, exe, icon)   (paths unquoted: Steam adds the quotes)
 *   sc.SetShortcutAppName / SetShortcutCommandLine / SetShortcutStartDir(appid, ...); sc.LaunchShortcut(appid, 0)
 * The engine slots were read from CSteamClient's vtable in that build (the getters return holder offsets filled by
 * sub_388F9310). Proxy methods are not called by slot: every IPC proxy passes its own interface and method name to
 * the send helper ("IClientShortcuts", "AddTemporaryShortcut"), so each is found by name in the object's vtable,
 * as IW4x's Steam::Interface did. A Steam update that moves them is followed; one that renames them leaves presence
 * off with a log line, never a crash.
 *
 * r1-mod.ini [r1-mod] steam=1 turns it on, steam_name=<text> sets the shown name (default r1-mod). cx_steam [0|1]
 * toggles it in game, cx_steam alone shows what Steam reports. The calls run on a thread of their own (IPC blocks)
 * and retry every 30 s while Steam is not running. */
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"
#include <tlhelp32.h>

#define ENGINE_IFACE        "CLIENTENGINE_INTERFACE_VERSION005"
#define WATCHER_EXE         "r1-mod-steam.exe"
#define SLOT_CREATE_PIPE    0
#define SLOT_RELEASE_PIPE   1
#define SLOT_CONNECT_USER   3
#define SLOT_RELEASE_USER   6
#define SLOT_GET_USER       8
#define SLOT_GET_SHORTCUTS  58
#define MAX_VTABLE          400

/* thiscall through fastcall: ecx = this, edx unused */
typedef void *(__cdecl *create_interface_fn)(const char *name, int *ret);
typedef int(__fastcall *i_void_fn)(void *self, void *edx);
typedef int(__fastcall *i_int_fn)(void *self, void *edx, int a);
typedef int(__fastcall *i_int2_fn)(void *self, void *edx, int a, int b);
typedef int(__fastcall *i_str_fn)(void *self, void *edx, const char *a);
typedef int(__fastcall *i_int_str_fn)(void *self, void *edx, int a, const char *b);
typedef int(__fastcall *i_str3_fn)(void *self, void *edx, const char *a, const char *b, const char *c);
typedef unsigned long long(__fastcall *i_launch_fn)(void *self, void *edx, int appid, int source);
typedef void *(__fastcall *i_gameid_fn)(void *self, void *edx, unsigned long long *out, int index);

static HMODULE g_client;
static uintptr_t g_lo, g_hi; /* steamclient.dll image */
static void **g_engine_obj;
static int g_pipe, g_user, g_appid;
static void *g_cuser;
static HANDLE g_stop; /* named event the watcher waits on, with the game process */
static volatile LONG g_want = -1; /* -1 = not read yet, 0 off, 1 on */
static volatile LONG g_active;
static char g_name[64] = "r1-mod";
static HANDLE g_wake;
static CRITICAL_SECTION g_lock;
static char g_state[200] = "off";
static const char *g_step = ""; /* the call in progress, for the fault message */

static void set_state(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf(g_state, sizeof g_state - 1, fmt, ap);
    va_end(ap);
    out("steam: %s\n", g_state);
}

static int in_image(uintptr_t p)
{
    return p >= g_lo && p < g_hi;
}

/* the vtable entry of obj whose code pushes the string `method` (an IPC proxy names itself); NULL when none.
 * Proxies sit back to back, often without int3 padding, so a scan from the proxy before also reaches the push:
 * the entry with the push nearest its start is the one (in 11.22.14.96 AddShortcut runs into AddTemporaryShortcut,
 * 0x1E7 bytes in against 0x97). */
static void *find_method(void *obj, const char *method)
{
    void **vt, *best = NULL;
    int i, best_k = 0x400;
    __try {
        vt = *(void ***)obj;
        if (!in_image((uintptr_t)vt))
            return NULL;
        for (i = 0; i < MAX_VTABLE && in_image((uintptr_t)vt[i]); i++) {
            const unsigned char *f = (const unsigned char *)vt[i];
            int k;
            for (k = 0; k < best_k; k++) {
                if (f[k] == 0x68) { /* push imm32 */
                    uintptr_t s = *(const DWORD *)(f + k + 1);
                    if (in_image(s) && strcmp((const char *)s, method) == 0) {
                        best = vt[i];
                        best_k = k;
                        break;
                    }
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return best;
}

static void *engine_slot(int slot)
{
    return (*(void ***)g_engine_obj)[slot];
}

static char g_why[160]; /* why steam_pid found no Steam, for the log */

/* pid of a running steam.exe from the process list, 0 when there is none */
static DWORD find_steam_exe(void)
{
    PROCESSENTRY32 pe;
    DWORD pid = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return 0;
    pe.dwSize = sizeof pe;
    if (Process32First(snap, &pe)) {
        do {
            if (_stricmp(pe.szExeFile, "steam.exe") == 0) {
                pid = pe.th32ProcessID;
                break;
            }
        } while (Process32Next(snap, &pe));
    }
    CloseHandle(snap);
    return pid;
}

/* the running Steam's pid and steamclient.dll path; 0 when Steam is not running (the key keeps a dead pid).
 * HKCU\...\ActiveProcess first. An elevated game can see another account's HKCU, with no Steam keys in it (seen
 * 2026-11-17 on the elevated 3.19 client), so the fallback is steam.exe in the process list and the install path
 * from HKLM. g_why says what failed. */
static DWORD steam_pid(char *dll, DWORD dll_size)
{
    DWORD pid = 0, size = sizeof pid, alive = WAIT_FAILED, err;
    HKEY key;
    HANDLE proc;
    LONG r = RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\Valve\\Steam\\ActiveProcess", 0, KEY_READ, &key);
    if (r == ERROR_SUCCESS) {
        RegQueryValueExA(key, "pid", NULL, NULL, (BYTE *)&pid, &size);
        if (dll)
            RegQueryValueExA(key, "SteamClientDll", NULL, NULL, (BYTE *)dll, &dll_size);
        RegCloseKey(key);
    }
    if (!pid) {
        DWORD found = find_steam_exe();
        _snprintf(g_why, sizeof g_why - 1, "HKCU ActiveProcess %s (error %ld), steam.exe in the process list: %lu",
                  r == ERROR_SUCCESS ? "has pid 0" : "missing", r, found);
        pid = found;
        if (pid && dll && !dll[0]) {
            char install[MAX_PATH] = "";
            DWORD isize = sizeof install;
            if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SOFTWARE\\WOW6432Node\\Valve\\Steam", 0, KEY_READ, &key) ==
                ERROR_SUCCESS) {
                RegQueryValueExA(key, "InstallPath", NULL, NULL, (BYTE *)install, &isize);
                RegCloseKey(key);
            }
            if (install[0])
                _snprintf(dll, dll_size - 1, "%s\\steamclient.dll", install);
        }
    }
    proc = pid ? OpenProcess(SYNCHRONIZE, FALSE, pid) : NULL;
    err = proc ? 0 : GetLastError();
    if (proc) {
        alive = WaitForSingleObject(proc, 0);
        CloseHandle(proc);
    }
    if (pid && alive != WAIT_TIMEOUT)
        _snprintf(g_why, sizeof g_why - 1, "Steam pid %lu: %s (error %lu)", pid,
                  proc ? "has exited" : "OpenProcess failed", err);
    return alive == WAIT_TIMEOUT ? pid : 0;
}

/* steamclient.dll of the running Steam; 0 when Steam is not running */
static int load_client(void)
{
    char path[MAX_PATH] = "";
    DWORD pid;
    IMAGE_NT_HEADERS *nt;
    if (g_client)
        return 1;
    pid = steam_pid(path, sizeof path);
    if (!pid || !path[0])
        return 0;
    /* its tier0_s / vstdlib_s come from the Steam folder */
    g_client = LoadLibraryExA(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!g_client) {
        set_state("could not load %s (error %lu)", path, GetLastError());
        return 0;
    }
    nt = (IMAGE_NT_HEADERS *)((char *)g_client + ((IMAGE_DOS_HEADER *)g_client)->e_lfanew);
    g_lo = (uintptr_t)g_client;
    g_hi = g_lo + nt->OptionalHeader.SizeOfImage;
    out("steam: loaded %s (Steam pid %lu)\n", path, pid);
    return 1;
}

/* ends the watcher (Steam drops "Playing") and closes our pipe (Steam drops the temporary shortcut) */
static void disconnect(void)
{
    if (g_stop)
        SetEvent(g_stop);
    __try {
        if (g_engine_obj && g_user)
            ((i_int2_fn)engine_slot(SLOT_RELEASE_USER))(g_engine_obj, NULL, g_pipe, g_user);
        if (g_engine_obj && g_pipe)
            ((i_int_fn)engine_slot(SLOT_RELEASE_PIPE))(g_engine_obj, NULL, g_pipe);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    g_pipe = g_user = g_appid = 0;
    g_cuser = NULL;
    InterlockedExchange(&g_active, 0);
}

/* 1 = Steam is launching the watcher */
static int connect_presence(void)
{
    char watcher[MAX_PATH + 2], icon[MAX_PATH], dir[MAX_PATH + 2], cmdline[64], event[64];
    void *sc, *add, *set_name, *set_cmd, *set_dir, *launch, *by_exe, *remove;
    int removed = 0;
    unsigned long long call = 0;
    DWORD pid = GetCurrentProcessId();
    _snprintf(icon, sizeof icon, "%s" WATCHER_EXE, g_dir);
    if (GetFileAttributesA(icon) == INVALID_FILE_ATTRIBUTES) {
        set_state(WATCHER_EXE " is missing next to r1-mod.dll, presence off");
        InterlockedExchange(&g_want, 0);
        return 0;
    }
    strcpy(watcher, icon); /* unquoted: Steam quotes it when it builds the command line */
    if (!load_client())
        return 0;
    __try {
        if (!g_engine_obj) {
            create_interface_fn ci;
            g_step = "CreateInterface";
            ci = (create_interface_fn)GetProcAddress(g_client, "CreateInterface");
            g_engine_obj = ci ? (void **)ci(ENGINE_IFACE, NULL) : NULL;
            if (!g_engine_obj || !in_image((uintptr_t)*g_engine_obj)) {
                g_engine_obj = NULL;
                set_state("this steamclient.dll has no " ENGINE_IFACE ", presence off");
                InterlockedExchange(&g_want, 0);
                return 0;
            }
        }
        g_step = "CreateSteamPipe";
        g_pipe = ((i_void_fn)engine_slot(SLOT_CREATE_PIPE))(g_engine_obj, NULL);
        if (!g_pipe) {
            set_state("no pipe to Steam (not logged in?)");
            return 0;
        }
        g_step = "ConnectToGlobalUser";
        g_user = ((i_int_fn)engine_slot(SLOT_CONNECT_USER))(g_engine_obj, NULL, g_pipe);
        if (!g_user) {
            set_state("Steam refused the user connection (not logged in?)");
            disconnect();
            return 0;
        }
        g_step = "GetIClientShortcuts";
        sc = (void *)((i_int2_fn)engine_slot(SLOT_GET_SHORTCUTS))(g_engine_obj, NULL, g_user, g_pipe);
        g_cuser = (void *)((i_int2_fn)engine_slot(SLOT_GET_USER))(g_engine_obj, NULL, g_user, g_pipe);
        g_step = "method lookup";
        add = sc ? find_method(sc, "AddTemporaryShortcut") : NULL;
        set_name = sc ? find_method(sc, "SetShortcutAppName") : NULL;
        set_cmd = sc ? find_method(sc, "SetShortcutCommandLine") : NULL;
        set_dir = sc ? find_method(sc, "SetShortcutStartDir") : NULL;
        launch = sc ? find_method(sc, "LaunchShortcut") : NULL;
        by_exe = sc ? find_method(sc, "GetAppIDByExeName") : NULL;
        remove = sc ? find_method(sc, "RemoveShortcut") : NULL;
        if (!add || !set_cmd || !launch) {
            set_state("this Steam build's interfaces are not recognised (shortcuts %p: add %p cmdline %p launch %p), "
                      "presence off", sc, add, set_cmd, launch);
            disconnect();
            InterlockedExchange(&g_want, 0);
            return 0;
        }
        GetModuleFileNameA(NULL, icon, sizeof icon); /* the game's icon */
        /* Steam writes steam_appid.txt (the shortcut's app ID) into the start folder when it launches. A process
         * started later from that folder reads it, and Steam refuses its connection because that app ID is dead.
         * So the start folder is a folder of its own, never the game folder. The watcher deletes the file on exit. */
        if (!GetEnvironmentVariableA("LOCALAPPDATA", dir, MAX_PATH - 20))
            strcpy(dir, "C:\\ProgramData");
        strcat(dir, "\\r1-mod");
        CreateDirectoryA(dir, NULL);
        strcat(dir, "\\steam");
        CreateDirectoryA(dir, NULL);
        /* the app ID is known only after the shortcut exists: the command line is set after AddTemporaryShortcut */
        _snprintf(event, sizeof event, "Local\\r1-mod-steam-%lu", pid);
        if (!g_stop)
            g_stop = CreateEventA(NULL, TRUE, FALSE, event);
        ResetEvent(g_stop);
        /* The "temporary" shortcuts stay in the library after the game exits (seen 2026-11-17), and each one gets
         * a new app ID. Every entry for our watcher is removed first, so there is only ever one. The lookup takes
         * the exe quoted, as Steam stores it, and returns one match at a time. */
        g_step = "RemoveShortcut";
        if (by_exe && remove) {
            char quoted[MAX_PATH + 4];
            int old, last = 0, guard;
            _snprintf(quoted, sizeof quoted, "\"%s\"", watcher);
            for (guard = 0; guard < 64 && (old = ((i_str_fn)by_exe)(sc, NULL, quoted)) != 0 && old != last; guard++) {
                ((i_int_fn)remove)(sc, NULL, old);
                last = old; /* the same ID again means the removal did not take: stop */
                removed++;
            }
            if (removed)
                out("steam: removed %d earlier r1-mod shortcut%s\n", removed, removed == 1 ? "" : "s");
        }
        g_step = "AddTemporaryShortcut";
        g_appid = ((i_str3_fn)add)(sc, NULL, g_name, watcher, icon);
        if (!g_appid) {
            set_state("Steam did not add the shortcut, presence off");
            disconnect();
            return 0;
        }
        g_step = "SetShortcutAppName";
        if (set_name)
            ((i_int_str_fn)set_name)(sc, NULL, g_appid, g_name);
        g_step = "SetShortcutStartDir";
        if (set_dir)
            ((i_int_str_fn)set_dir)(sc, NULL, g_appid, dir);
        g_step = "SetShortcutCommandLine";
        _snprintf(cmdline, sizeof cmdline, "--steam-watch %lu %u", pid, (unsigned)g_appid);
        ((i_int_str_fn)set_cmd)(sc, NULL, g_appid, cmdline);
        g_step = "LaunchShortcut";
        call = ((i_launch_fn)launch)(sc, NULL, g_appid, 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        set_state("exception 0x%08lx in steamclient.dll at %s, presence off", GetExceptionCode(), g_step);
        g_pipe = g_user = 0;
        InterlockedExchange(&g_want, 0);
        return 0;
    }
    InterlockedExchange(&g_active, 1);
    set_state("\"%s\": Steam is launching " WATCHER_EXE " (shortcut app %u, call %llu)", g_name, (unsigned)g_appid,
              call);
    return 1;
}

static DWORD WINAPI steam_thread(LPVOID unused)
{
    int logged_wait = 0;
    (void)unused;
    for (;;) {
        EnterCriticalSection(&g_lock);
        if (g_active && !steam_pid(NULL, 0)) { /* Steam exited: pipe and watcher are gone, start again later */
            g_pipe = g_user = g_appid = 0;
            g_cuser = NULL;
            InterlockedExchange(&g_active, 0);
            set_state("Steam exited; waiting for it");
        }
        if (g_want == 1 && !g_active) {
            if (!connect_presence() && !logged_wait && !g_client && g_want == 1) {
                out("steam: Steam is not running (%s); trying again every 30 s\n", g_why);
                logged_wait = 1;
            }
        } else if (g_want == 0 && g_active) {
            disconnect();
            set_state("off");
        }
        LeaveCriticalSection(&g_lock);
        WaitForSingleObject(g_wake, 30000);
    }
    return 0;
}

/* what Steam itself reports: the games it counts as running */
void steam_report(void)
{
    void *num, *get_id;
    int n = -1, i;
    EnterCriticalSection(&g_lock);
    if (!g_active || !g_cuser) {
        LeaveCriticalSection(&g_lock);
        out("steam: not connected\n");
        return;
    }
    __try {
        num = find_method(g_cuser, "NumGamesRunning");
        get_id = find_method(g_cuser, "GetRunningGameID");
        if (num)
            n = ((i_void_fn)num)(g_cuser, NULL);
        out("steam: Steam counts %d game%s running\n", n, n == 1 ? "" : "s");
        for (i = 0; get_id && i < n && i < 8; i++) {
            unsigned long long id = 0;
            ((i_gameid_fn)get_id)(g_cuser, NULL, &id, i);
            out("steam:   %d: game id %llu (app %u, type %u)%s\n", i, id, (unsigned)(id >> 32),
                (unsigned)(id >> 24) & 0xFF, (unsigned)(id >> 32) == (unsigned)g_appid ? "  <- r1-mod" : "");
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out("steam: exception 0x%08lx while asking Steam\n", GetExceptionCode());
    }
    LeaveCriticalSection(&g_lock);
}

static void cmd_cx_steam(void)
{
    if (Cmd_Argc() > 1) {
        InterlockedExchange(&g_want, atoi(Cmd_Argv(1)) != 0);
        SetEvent(g_wake);
        out("steam: %s (steam= in r1-mod.ini sets it at start-up)\n", g_want ? "turning on" : "turning off");
        return;
    }
    out("cx_steam %d: %s\n", (int)g_want, g_state);
    if (!g_active && g_why[0])
        out("steam: last lookup: %s\n", g_why);
    steam_report();
}

/* reads r1-mod.ini and starts the thread (the component touches no game code) */
void steam_start(void)
{
    char ini[MAX_PATH];
    _snprintf(ini, sizeof ini, "%sr1-mod.ini", g_dir);
    GetPrivateProfileStringA("r1-mod", "steam_name", "r1-mod", g_name, sizeof g_name, ini);
    if (!g_name[0])
        strcpy(g_name, "r1-mod");
    InterlockedExchange(&g_want, GetPrivateProfileIntA("r1-mod", "steam", 0, ini) != 0);
    InitializeCriticalSection(&g_lock);
    g_wake = CreateEventA(NULL, FALSE, FALSE, NULL);
    CreateThread(NULL, 0, steam_thread, NULL, 0, NULL);
    if (g_want)
        out("steam: presence on (steam=1), name \"%s\"\n", g_name);
}

void steam_register(void)
{
    command_add("cx_steam", cmd_cx_steam);
}
