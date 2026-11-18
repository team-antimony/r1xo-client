/* r1-mod launcher - starts the CoD Online 3.3.3.3 QA client with everything it needs to reach the lobby.
 *
 * 1. Reads r1-mod.ini next to the exe (written with defaults on first run).
 * 2. Makes sure the game folder's dwauth.ini / stun.ini point at the local backend (originals kept as .orig).
 * 3. Starts the local Demonware backend (backend_dir, by default the repository's backend\ folder found above the
 *    exe; local_auth.server) and waits for its auth (443) and lobby (3074) ports. A backend of ours that is already
 *    running is stopped first, so every launch runs the current backend code; if anything else holds the auth
 *    port the launch stops (check_running_backend).
 * 4. Starts the client with the QA launch arguments (-q 0 -src=tgp -game_id 29 -zone_id 83886082, without
 *    which WinMain exits with WIN_NO_TCLS) plus +set dw_username <name>. With skip_intro=1 in r1-mod.ini or
 *    --skip-intro (--intro overrides the ini) the game gets R1MOD_SKIP_INTRO=1 in its environment, and
 *    r1-mod.dll skips the start-up logo videos.
 * 5. Injects r1-mod.dll before the game's own code runs: the entry point is held on a `jmp $` while the loader
 *    finishes, LoadLibraryA runs in a remote thread (DllMain installs the loopback STUN/connect redirects, which
 *    must precede Demonware start-up), then the entry bytes are restored. r1-mod.dll then skips the onboarding
 *    screen whose matchmaking search otherwise ends in "server busy", applies playerdata, stats and the name.
 */
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <iphlpapi.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "version.h"
#define SECTION "r1-mod"
#pragma comment(lib, "iphlpapi.lib")

static char g_dir[MAX_PATH], g_ini[MAX_PATH];

static void cfg(const char *key, const char *def, char *out, DWORD n)
{
    GetPrivateProfileStringA(SECTION, key, def, out, n, g_ini);
}

static void write_default_ini(void)
{
    static const char text[] =
        "; r1-mod launcher settings\r\n"
        "[r1-mod]\r\n"
        "; player name (dw_username and the name dvar; dw_username keeps 15 characters)\r\n"
        "name=player\r\n"
        "; your unpacked QA 3.3.3.3 game folder\r\n"
        "game_dir=\r\n"
        "game_exe=codoMP_client_shipRetail_loosefs_v2.exe\r\n"
        "; 1 = the room starts the match by itself 10 s after matchmaking; 0 = it waits for Ready\r\n"
        "auto_start=0\r\n"
        "; 1 = skip the publisher and CoD Online logo videos at start-up (--skip-intro / --intro override it)\r\n"
        "skip_intro=0\r\n"
        "; extra client arguments, e.g. +set r_fullscreen 0\r\n"
        "extra_args=\r\n"
        "; local Demonware backend (empty: the repository's backend\\ folder); {name} is replaced by the player name\r\n"
        "backend_dir=\r\n"
        "backend_cmd=uv run --with cryptography python -m local_auth.server --player {name} --lobby-port 3074 "
        "--stun-port 8000\r\n"
        "; 0 = never start the backend (start it yourself)\r\n"
        "start_backend=1\r\n"
        "\r\n"
        "; --- CoD Online 3.19.26.22 (build 1649370): console + dvars only ---\r\n"
        "; build=319 launches the 3.19 client instead of QA (--319 / --qa override this)\r\n"
        "build=qa\r\n"
        "; your 3.19 install folder; it becomes the working dir so Base.dll/zones/cacert resolve\r\n"
        "game_dir_319=\r\n"
        "; the statically-unpacked 3.19 client image (sha256 55f067ac..., 11075584 bytes): an\r\n"
        "; absolute path, or a filename looked up inside game_dir_319\r\n"
        "game_exe_319=cod319_1649370_unpacked.exe\r\n"
        "; extra 3.19 client arguments\r\n"
        "extra_args_319=\r\n"
        "; where a room's start sends you (ip:port, e.g. 127.0.0.1:28962); none = only a startgame.trigger file\r\n"
        "game_server_319=none\r\n"
        "; the backend for the 3.19 client (auth 8443, lobby 3075, discovery 3074, STUN 8000); empty = the default\r\n"
        "backend_cmd_319=\r\n";
    FILE *f;
    if (GetFileAttributesA(g_ini) != INVALID_FILE_ATTRIBUTES)
        return;
    f = fopen(g_ini, "wb");
    if (f) {
        fwrite(text, 1, sizeof text - 1, f);
        fclose(f);
        printf("wrote default %s\n", g_ini);
    }
}

/* text without carriage returns and trailing whitespace, for comparing line-ending variants */
static size_t normalize(char *dst, size_t cap, const char *src, size_t n)
{
    size_t i, w = 0;
    for (i = 0; i < n && w + 1 < cap; i++)
        if (src[i] != '\r')
            dst[w++] = src[i];
    while (w && (dst[w - 1] == '\n' || dst[w - 1] == ' '))
        w--;
    dst[w] = 0;
    return w;
}

/* Replace path's content with want unless it already matches (ignoring line endings and trailing
 * whitespace); the first replaced original is kept as <path>.orig */
static int ensure_file(const char *path, const char *want)
{
    char raw[1024], have[1024], norm_want[1024], orig[MAX_PATH];
    size_t n = 0, w;
    FILE *f = fopen(path, "rb");
    if (f) {
        n = fread(raw, 1, sizeof raw - 1, f);
        fclose(f);
    }
    n = normalize(have, sizeof have, raw, n);
    w = normalize(norm_want, sizeof norm_want, want, strlen(want));
    if (n == w && memcmp(have, norm_want, w) == 0)
        return 1;
    _snprintf(orig, sizeof orig, "%s.orig", path);
    if (f && GetFileAttributesA(orig) == INVALID_FILE_ATTRIBUTES)
        CopyFileA(path, orig, TRUE);
    f = fopen(path, "wb");
    if (!f)
        return 0;
    fwrite(want, 1, strlen(want), f);
    fclose(f);
    printf("updated %s\n", path);
    return 1;
}

static int port_open(unsigned short port)
{
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    struct sockaddr_in a;
    int ok;
    if (s == INVALID_SOCKET)
        return 0;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ok = connect(s, (struct sockaddr *)&a, sizeof a) == 0;
    closesocket(s);
    return ok;
}

static void replace_all(char *dst, size_t n, const char *src, const char *key, const char *val)
{
    size_t kl = strlen(key), used = 0;
    while (*src && used + 1 < n) {
        if (!strncmp(src, key, kl)) {
            size_t vl = strlen(val);
            if (used + vl >= n)
                break;
            memcpy(dst + used, val, vl);
            used += vl;
            src += kl;
        } else {
            dst[used++] = *src++;
        }
    }
    dst[used] = 0;
}

/* backend_dir, or the repository's backend\ folder: the first backend\local_auth\server.py in the exe's folder or
 * up to six folders above it (the exe is built into build\bin\Win32\<config>\) */
static int backend_dir(char *out, DWORD n)
{
    char base[MAX_PATH], probe[MAX_PATH], *slash;
    int up;
    cfg("backend_dir", "", out, n);
    if (out[0])
        return 1;
    strncpy(base, g_dir, sizeof base - 1);
    base[sizeof base - 1] = 0;
    for (up = 0; up <= 6; up++) {
        _snprintf(probe, sizeof probe, "%sbackend\\local_auth\\server.py", base);
        if (GetFileAttributesA(probe) != INVALID_FILE_ATTRIBUTES) {
            _snprintf(out, n, "%sbackend", base);
            return 1;
        }
        base[strlen(base) - 1] = 0; /* drop the trailing backslash, then the last folder */
        slash = strrchr(base, '\\');
        if (!slash)
            break;
        slash[1] = 0;
    }
    return 0;
}

/* The 3.19 client's endpoints: auth 8443 and lobby 3075 (its dwauth.ini), address discovery on UDP 3074 (a default
 * built into the client), STUN 8000 (stun.ini); its own certificate (build\pki319, trusted through the 3.19
 * folder's cacert.pem) and profile database. */
#define BACKEND_CMD_QA "uv run --with cryptography python -m local_auth.server --player {name} --lobby-port 3074 " \
    "--stun-port 8000"
#define BACKEND_CMD_319 "uv run --with cryptography python -m local_auth.server --player {name} --port 8443 " \
    "--lobby-port 3075 --discovery-port 3074 --stun-port 8000 --master-port 0 --game-server {game_server} " \
    "--certificate ../build/pki319/pki/server.pem --database ../build/profiles319.sqlite3"

/* pid of the process listening on TCP port (loopback or any address), 0 if none */
static DWORD port_owner(unsigned short port)
{
    DWORD size = 0, pid = 0, i;
    MIB_TCPTABLE_OWNER_PID *table;
    GetExtendedTcpTable(NULL, &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0);
    table = (MIB_TCPTABLE_OWNER_PID *)malloc(size);
    if (!table)
        return 0;
    if (GetExtendedTcpTable(table, &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0) == NO_ERROR) {
        for (i = 0; i < table->dwNumEntries; i++) {
            MIB_TCPROW_OWNER_PID *row = &table->table[i];
            if (ntohs((unsigned short)row->dwLocalPort) == port &&
                (row->dwLocalAddr == htonl(INADDR_LOOPBACK) || row->dwLocalAddr == INADDR_ANY)) {
                pid = row->dwOwningPid;
                break;
            }
        }
    }
    free(table);
    return pid;
}

static int process_name(DWORD pid, char *out, size_t n)
{
    PROCESSENTRY32 pe;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    int found = 0;
    _snprintf(out, n, "unknown");
    if (snap == INVALID_HANDLE_VALUE)
        return 0;
    pe.dwSize = sizeof pe;
    if (Process32First(snap, &pe)) {
        do {
            if (pe.th32ProcessID == pid) {
                _snprintf(out, n, "%s", pe.szExeFile);
                found = 1;
                break;
            }
        } while (Process32Next(snap, &pe));
    }
    CloseHandle(snap);
    return found;
}

/* backend\state\backend_<auth port>.pid, written by local_auth.server: "<pid> <start unix seconds>" */
static int read_pid_record(const char *dir, unsigned short auth_port, DWORD *pid, long long *started)
{
    char path[MAX_PATH];
    unsigned long p = 0;
    long long s = 0;
    FILE *f;
    _snprintf(path, sizeof path, "%s\\state\\backend_%u.pid", dir, auth_port);
    f = fopen(path, "r");
    if (!f)
        return 0;
    if (fscanf(f, "%lu %lld", &p, &s) != 2) {
        fclose(f);
        return 0;
    }
    fclose(f);
    *pid = p;
    *started = s;
    return 1;
}

static int stop_backend(DWORD pid, unsigned short auth_port)
{
    HANDLE h = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid);
    int i;
    if (!h || !TerminateProcess(h, 0)) {
        printf("backend: could not stop pid %lu (error %lu); close it yourself\n", pid, GetLastError());
        if (h)
            CloseHandle(h);
        return 0;
    }
    WaitForSingleObject(h, 10000);
    CloseHandle(h);
    for (i = 0; i < 40 && port_open(auth_port); i++)
        Sleep(250);
    return !port_open(auth_port);
}

/* Every launch gets a fresh r1-mod backend, so the client always runs against the current backend code. Whatever
 * holds the auth port: r1-mod's backend (its pid record names the port's owner) is stopped; a python.exe with no
 * record is an r1-mod backend from before the records and is stopped too; anything else is left alone and the
 * launch stops. Returns 0 = port free (start one), -1 = do not launch. */
static int check_running_backend(const char *dir, unsigned short auth_port)
{
    DWORD owner = port_owner(auth_port), rec_pid = 0;
    long long started = 0;
    char exe[MAX_PATH];
    if (!owner)
        return port_open(auth_port) ? -1 : 0;
    process_name(owner, exe, sizeof exe);
    if (dir && read_pid_record(dir, auth_port, &rec_pid, &started) && rec_pid == owner) {
        printf("backend: stopping the running r1-mod backend (pid %lu) to start a fresh one\n", owner);
    } else if (!_stricmp(exe, "python.exe")) {
        printf("backend: stopping an r1-mod backend without a pid record (pid %lu, an older version)\n", owner);
    } else {
        printf("backend: 127.0.0.1:%u is held by %s (pid %lu), not r1-mod's backend; close it and launch again\n",
               auth_port, exe, owner);
        return -1;
    }
    return stop_backend(owner, auth_port) ? 0 : -1;
}

/* auth_port / lobby_port: what the build's client dials (QA 443 / 3074, 3.19 8443 / 3075); cmd_key names the
 * r1-mod.ini command line, cmd_default is used when it is not set. Returns 1 when r1-mod's backend is up, 0 when it
 * could not be started, -1 when something else holds its port (the launch must stop). */
static int start_backend(const char *name, unsigned short auth_port, unsigned short lobby_port, const char *cmd_key,
                         const char *cmd_default)
{
    char dir[MAX_PATH], tmpl[512], cmd[1024], line[1200], log[MAX_PATH];
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    SECURITY_ATTRIBUTES sa = {sizeof sa, NULL, TRUE};
    HANDLE out;
    int i, have_dir, state;
    cfg("start_backend", "1", tmpl, sizeof tmpl);
    have_dir = backend_dir(dir, sizeof dir);
    state = check_running_backend(have_dir ? dir : NULL, auth_port);
    if (state != 0)
        return state;
    if (atoi(tmpl) == 0) {
        printf("backend: not running and start_backend=0; start it yourself\n");
        return 0;
    }
    if (!have_dir) {
        printf("backend: no backend\\ folder found above %s; set backend_dir in r1-mod.ini\n", g_dir);
        return 0;
    }
    cfg(cmd_key, cmd_default, tmpl, sizeof tmpl);
    if (!tmpl[0]) /* "backend_cmd_319=" with nothing after it */
        _snprintf(tmpl, sizeof tmpl, "%s", cmd_default);
    replace_all(cmd, sizeof cmd, tmpl, "{name}", name);
    {
        /* the server a room is sent to when its host starts the match (r1-mod.ini game_server_319, "ip:port").
         * "none" leaves only startgame.trigger, which was lost whenever it was read before the room existed. */
        char game_server[64], expanded[1024];
        cfg("game_server_319", "none", game_server, sizeof game_server);
        if (!game_server[0]) _snprintf(game_server, sizeof game_server, "none");
        replace_all(expanded, sizeof expanded, cmd, "{game_server}", game_server);
        _snprintf(cmd, sizeof cmd, "%s", expanded);
    }
    _snprintf(line, sizeof line, "cmd.exe /c %s", cmd);
    _snprintf(log, sizeof log, "%sbackend.log", g_dir);
    out = CreateFileA(log, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_ALWAYS,
                      FILE_ATTRIBUTE_NORMAL, NULL);
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = si.hStdError = out;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    printf("backend: starting in %s: %s\n", dir, cmd);
    if (!CreateProcessA(NULL, line, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, dir, &si, &pi)) {
        printf("backend: start failed (error %lu)\n", GetLastError());
        if (out != INVALID_HANDLE_VALUE)
            CloseHandle(out);
        return 0;
    }
    CloseHandle(pi.hThread);
    if (out != INVALID_HANDLE_VALUE)
        CloseHandle(out);
    for (i = 0; i < 60; i++) {
        if (port_open(auth_port) && port_open(lobby_port)) {
            printf("backend: up (pid %lu, log %s)\n", pi.dwProcessId, log);
            CloseHandle(pi.hProcess);
            return 1;
        }
        if (WaitForSingleObject(pi.hProcess, 500) == WAIT_OBJECT_0) {
            printf("backend: exited early, see %s\n", log);
            CloseHandle(pi.hProcess);
            return 0;
        }
    }
    printf("backend: ports %u/%u not open after 30 s, see %s\n", auth_port, lobby_port, log);
    CloseHandle(pi.hProcess);
    return 0;
}

static DWORD running_client(const char *exe)
{
    PROCESSENTRY32 pe;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    DWORD pid = 0;
    if (snap == INVALID_HANDLE_VALUE)
        return 0;
    pe.dwSize = sizeof pe;
    if (Process32First(snap, &pe)) {
        do {
            if (!_stricmp(pe.szExeFile, exe)) {
                pid = pe.th32ProcessID;
                break;
            }
        } while (Process32Next(snap, &pe));
    }
    CloseHandle(snap);
    return pid;
}

/* Hold the entry point on `jmp $`, let the loader finish, load the DLL, restore the entry bytes. */
static int inject(PROCESS_INFORMATION *pi, const char *dll)
{
    CONTEXT ctx;
    unsigned char saved[2], spin[2] = {0xEB, 0xFE};
    SIZE_T done;
    DWORD old, code = 0;
    void *entry, *remote;
    HANDLE th;
    int i, ok = 0;

    ctx.ContextFlags = CONTEXT_FULL;
    if (!GetThreadContext(pi->hThread, &ctx)) /* a new suspended process: eax = image entry point */
        return 0;
    entry = (void *)(uintptr_t)ctx.Eax;
    if (!ReadProcessMemory(pi->hProcess, entry, saved, 2, &done) ||
        !VirtualProtectEx(pi->hProcess, entry, 2, PAGE_EXECUTE_READWRITE, &old) ||
        !WriteProcessMemory(pi->hProcess, entry, spin, 2, &done))
        return 0;
    FlushInstructionCache(pi->hProcess, entry, 2);
    ResumeThread(pi->hThread);
    for (i = 0; i < 200; i++) {
        Sleep(25);
        SuspendThread(pi->hThread);
        ctx.ContextFlags = CONTEXT_CONTROL;
        ok = GetThreadContext(pi->hThread, &ctx) && (void *)(uintptr_t)ctx.Eip == entry;
        if (ok)
            break;
        ResumeThread(pi->hThread);
    }
    if (!ok) {
        printf("inject: entry point never reached\n");
        return 0;
    }
    /* main thread suspended at the entry point; every static import is loaded */
    ok = 0;
    remote = VirtualAllocEx(pi->hProcess, NULL, strlen(dll) + 1, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (remote && WriteProcessMemory(pi->hProcess, remote, dll, strlen(dll) + 1, &done)) {
        th = CreateRemoteThread(pi->hProcess, NULL, 0,
                                (LPTHREAD_START_ROUTINE)GetProcAddress(GetModuleHandleA("kernel32.dll"),
                                                                       "LoadLibraryA"),
                                remote, 0, NULL);
        if (th) {
            WaitForSingleObject(th, 20000);
            GetExitCodeThread(th, &code); /* low 32 bits of the module handle */
            CloseHandle(th);
            ok = code != 0;
        }
    }
    WriteProcessMemory(pi->hProcess, entry, saved, 2, &done);
    VirtualProtectEx(pi->hProcess, entry, 2, old, &old);
    FlushInstructionCache(pi->hProcess, entry, 2);
    ResumeThread(pi->hThread);
    if (remote)
        VirtualFreeEx(pi->hProcess, remote, 0, MEM_RELEASE);
    printf("inject: %s %s (module 0x%08lx)\n", dll, ok ? "loaded" : "FAILED", code);
    return ok;
}

/* The unpacked 3.19 image (sha256 55f067ac..., base 0x400000, no relocations, so it loads at
 * 0x400000 and these VAs are absolute). Two patches let it boot without Tencent's protection
 * module, the same two sites the Ember Forge launcher documents, re-derived here from the
 * disassembly of our own unpacked image:
 *   0x642752  push offset "TerSafe.dll"  ->  jmp 0x642785
 *             skips LoadLibrary("TerSafe.dll")/CreateObj; the protection-object pointer at
 *             0x82E1584 is left null (xor eax,eax; mov [0x82E1584],eax at 0x642785/0x642787).
 *   0x64278E  jz 0x64285A                ->  jmp 0x6427D7 (+nop)
 *             with a null object the fall-through derefs it (mov ecx,[0x82E1584]; mov edx,[ecx];
 *             call edx at 0x6427CD..0x6427D5) and the jz target 0x64285A is the "no protection"
 *             error branch; jumping to 0x6427D7 skips both and continues past the virtual call.
 * Preimages are verified before writing: a mismatch means this is not the known unpacked build,
 * so we refuse rather than corrupt it. */
struct patch319 {
    DWORD va;
    int len;
    unsigned char before[6];
    unsigned char after[6];
};

static int patch_mem_319(HANDLE proc)
{
    static const struct patch319 patches[] = {
        {0x642752, 5, {0x68, 0xF4, 0x6E, 0xDC, 0x00}, {0xE9, 0x2E, 0x00, 0x00, 0x00}},
        {0x64278E, 6, {0x0F, 0x84, 0xC6, 0x00, 0x00, 0x00}, {0xE9, 0x44, 0x00, 0x00, 0x00, 0x90}},
    };
    int i;
    for (i = 0; i < (int)(sizeof patches / sizeof patches[0]); i++) {
        const struct patch319 *p = &patches[i];
        void *addr = (void *)(uintptr_t)p->va;
        unsigned char have[6];
        SIZE_T done;
        DWORD old;
        if (!ReadProcessMemory(proc, addr, have, p->len, &done) || done != (SIZE_T)p->len) {
            printf("319: cannot read patch site 0x%06lx (error %lu)\n", p->va, GetLastError());
            return 0;
        }
        if (memcmp(have, p->before, p->len) != 0) {
            printf("319: patch site 0x%06lx is not the known unpacked 1649370 image; refusing to patch\n", p->va);
            return 0;
        }
        if (!VirtualProtectEx(proc, addr, p->len, PAGE_EXECUTE_READWRITE, &old) ||
            !WriteProcessMemory(proc, addr, p->after, p->len, &done) || done != (SIZE_T)p->len) {
            printf("319: cannot write patch at 0x%06lx (error %lu)\n", p->va, GetLastError());
            return 0;
        }
        VirtualProtectEx(proc, addr, p->len, old, &old);
        FlushInstructionCache(proc, addr, p->len);
    }
    printf("319: protection-object skip applied (TerSafe/ACE not initialised)\n");
    return 1;
}

int main(int argc, char **argv)
{
    char name[64], game_dir[MAX_PATH], game_exe[MAX_PATH], extra[512], path[MAX_PATH], dll[MAX_PATH];
    char cmdline[2048], build[16];
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    WSADATA wsa;
    DWORD pid, code = 0;
    int i, wait = 1, skip_intro = -1; /* -1: r1-mod.ini decides */
    int is319 = -1;                   /* -1: r1-mod.ini decides */
    char *slash, *exe_name;

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--no-wait"))
            wait = 0;
        else if (!strcmp(argv[i], "--skip-intro"))
            skip_intro = 1;
        else if (!strcmp(argv[i], "--intro"))
            skip_intro = 0;
        else if (!strcmp(argv[i], "--319"))
            is319 = 1;
        else if (!strcmp(argv[i], "--qa"))
            is319 = 0;
    }
    printf("r1-mod launcher %s\n", R1_VERSION);
    GetModuleFileNameA(NULL, g_dir, sizeof g_dir);
    slash = strrchr(g_dir, '\\');
    if (slash)
        slash[1] = 0;
    _snprintf(g_ini, sizeof g_ini, "%sr1-mod.ini", g_dir);
    _snprintf(dll, sizeof dll, "%sr1-mod.dll", g_dir);
    write_default_ini();
    if (is319 < 0) {
        cfg("build", "qa", build, sizeof build);
        is319 = (_stricmp(build, "319") == 0 || _stricmp(build, "3.19") == 0);
    }
    if (GetFileAttributesA(dll) == INVALID_FILE_ATTRIBUTES) {
        printf("missing %s\n", dll);
        return 1;
    }

    if (is319) {
        /* 3.19.26.22: launch the unpacked client, skip Tencent's protection module, inject the
         * dll, after starting the local backend on the 3.19 ports (BACKEND_CMD_319). The client's
         * dwauth.ini / stun.ini are left as they are (127.0.0.1 3075 / 8443, 127.0.0.1); the
         * player name goes in through r1-mod.dll (name_thread_319), not the command line. */
        cfg("name", "player", name, sizeof name);
        cfg("game_dir_319", "", game_dir, sizeof game_dir);
        if (!game_dir[0]) {
            printf("set game_dir_319 in %s to your 3.19.26.22 install folder\n", g_ini);
            return 1;
        }
        cfg("game_exe_319", "cod319_1649370_unpacked.exe", game_exe, sizeof game_exe);
        cfg("extra_args_319", "", extra, sizeof extra);
        if (strchr(game_exe, ':') || game_exe[0] == '\\') /* absolute path, else a name under game_dir_319 */
            _snprintf(path, sizeof path, "%s", game_exe);
        else
            _snprintf(path, sizeof path, "%s\\%s", game_dir, game_exe);
        if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) {
            printf("missing 3.19 client image %s (set game_exe_319 in %s)\n", path, g_ini);
            return 1;
        }
        exe_name = (slash = strrchr(path, '\\')) ? slash + 1 : path;
        _snprintf(cmdline, sizeof cmdline, "\"%s\" -q %s", path, extra);
    } else {
        cfg("name", "player", name, sizeof name);
        cfg("game_dir", "", game_dir, sizeof game_dir);
        if (!game_dir[0]) {
            printf("set game_dir in %s to your unpacked QA 3.3.3.3 game folder (see README.md)\n", g_ini);
            return 1;
        }
        cfg("game_exe", "codoMP_client_shipRetail_loosefs_v2.exe", game_exe, sizeof game_exe);
        cfg("extra_args", "", extra, sizeof extra);
        if (strpbrk(name, "\" \t")) {
            printf("name must not contain spaces or quotes: \"%s\"\n", name);
            return 1;
        }
        exe_name = game_exe;
        _snprintf(path, sizeof path, "%s\\%s", game_dir, game_exe);
    }

    if ((pid = running_client(exe_name)) != 0) {
        printf("the client is already running (pid %lu); close it first\n", pid);
        return 1;
    }

    WSAStartup(MAKEWORD(2, 2), &wsa);

    if (!is319) {
        /* loopback Demonware endpoints: lobby 3074, auth 443, game port 0x3EA for the STUN NAT check */
        _snprintf(path, sizeof path, "%s\\dwauth.ini", game_dir);
        ensure_file(path, "127.0.0.1 3074\n127.0.0.1 443\n0x03EA\n");
        _snprintf(path, sizeof path, "%s\\stun.ini", game_dir);
        ensure_file(path, "127.0.0.1\n");
        /* inherited by the game: r1-mod.dll writes cx_match's startgame.trigger there */
        if (backend_dir(path, sizeof path))
            SetEnvironmentVariableA("R1MOD_BACKEND_DIR", path);
        switch (start_backend(name, 443, 3074, "backend_cmd", BACKEND_CMD_QA)) {
        case -1:
            return 1;
        case 0:
            printf("continuing without a confirmed backend; the client will stop with error 100\n");
        }
        _snprintf(path, sizeof path, "%s\\%s", game_dir, game_exe);
        _snprintf(cmdline, sizeof cmdline,
                  "\"%s\" -q 0 -src=tgp -game_id 29 -zone_id 83886082 +set dw_username %s %s", path, name, extra);
        /* inherited by the game; read by r1-mod.dll in DllMain */
        if (skip_intro < 0)
            skip_intro = GetPrivateProfileIntA(SECTION, "skip_intro", 0, g_ini) != 0;
        SetEnvironmentVariableA("R1MOD_SKIP_INTRO", skip_intro ? "1" : NULL);
    } else {
        if (backend_dir(path, sizeof path))
            SetEnvironmentVariableA("R1MOD_BACKEND_DIR", path);
        switch (start_backend(name, 8443, 3075, "backend_cmd_319", BACKEND_CMD_319)) {
        case -1:
            return 1;
        case 0:
            printf("continuing without a confirmed backend; the client will stop with a lobby service error\n");
        }
        if (game_exe[0] && (strchr(game_exe, ':') || game_exe[0] == '\\'))
            _snprintf(path, sizeof path, "%s", game_exe);
        else
            _snprintf(path, sizeof path, "%s\\%s", game_dir, game_exe);
    }

    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    if (!CreateProcessA(path, cmdline, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, game_dir, &si, &pi)) {
        printf("could not start %s (error %lu)\n", path, GetLastError());
        return 1;
    }
    if (is319)
        printf("client: pid %lu (3.19.26.22, console only)\n", pi.dwProcessId);
    else
        printf("client: pid %lu, player \"%s\"\n", pi.dwProcessId, name);
    if (is319 && !patch_mem_319(pi.hProcess)) {
        printf("patching failed; terminating the client\n");
        TerminateProcess(pi.hProcess, 1);
        return 1;
    }
    if (!inject(&pi, dll)) {
        printf("injection failed; terminating the client\n");
        TerminateProcess(pi.hProcess, 1);
        return 1;
    }
    if (wait) {
        printf("waiting for the client to exit (Ctrl+C leaves it running)\n");
        WaitForSingleObject(pi.hProcess, INFINITE);
        GetExitCodeProcess(pi.hProcess, &code);
        printf("client exited with code 0x%08lx\n", code);
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}
