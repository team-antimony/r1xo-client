/* SPDX-License-Identifier: GPL-3.0-or-later */
/* In-process 3.19 listen-server component: loads r1xo-listen.dll, pre-warms
 * startup archives & cached v461 tables on a background thread, exposes
 * cx_listen / killserver console commands, and serves a token-authenticated
 * loopback TCP control channel (<backend_dir>\state\listen_server.json) for
 * the local backend's CustomGameServers. */

#include "std_include.h"
#include "game/game.h"
#include "cfgpath.h"
#include "component/components.h"
#include "component/listen.h"
#include "r1xo_listen_api.h"

#include <wincrypt.h>
#include <psapi.h>
#pragma comment(lib, "psapi.lib")

typedef struct {
    HMODULE mod;
    r1xo_listen_api_version_fn api_version;
    r1xo_listen_init_fn init;
    r1xo_listen_wait_ready_fn wait_ready;
    r1xo_listen_spawn_fn spawn;
    r1xo_listen_exec_fn exec;
    r1xo_listen_killserver_fn killserver;
    r1xo_listen_status_fn status;
    r1xo_listen_shutdown_fn shutdown;
    r1xo_listen_client_to_server_fn c2s;
    r1xo_listen_server_to_client_fn s2c;
    r1xo_listen_reset_loopback_fn reset_lb;
} listen_api_t;

static listen_api_t g_api;
static volatile LONG g_active;
static volatile LONG g_available;
static volatile LONG g_loopback_on = 1;
static volatile LONG g_stopping;
static int g_game_port = 28971;
static SOCKET g_ctl_sock = INVALID_SOCKET;
static HANDLE g_ctl_thread;
static HANDLE g_login_event;
static HANDLE g_prewarm_thread;
static volatile LONG g_login_seen;
static CRITICAL_SECTION g_load_lock;
static volatile LONG g_load_lock_init;
static char g_dll_path[MAX_PATH];
static char g_ctl_token[40];
static char g_state_file[MAX_PATH];

static int ensure_engine_loaded(void);

static int file_exists(const char *path)
{
    DWORD attr;
    if (!path || !path[0])
        return 0;
    attr = GetFileAttributesA(path);
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

static int dir_exists(const char *path)
{
    DWORD attr;
    if (!path || !path[0])
        return 0;
    attr = GetFileAttributesA(path);
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

static void mkdir_p(const char *dir)
{
    char buf[MAX_PATH];
    size_t i, n;
    if (!dir || !dir[0])
        return;
    n = strlen(dir);
    if (n >= sizeof buf)
        return;
    memcpy(buf, dir, n + 1);
    for (i = 0; i < n; ++i)
        if (buf[i] == '/')
            buf[i] = '\\';
    for (i = 1; i < n; ++i) {
        if (buf[i] == '\\') {
            if (i == 2 && buf[1] == ':')
                continue;
            buf[i] = '\0';
            CreateDirectoryA(buf, NULL);
            buf[i] = '\\';
        }
    }
    CreateDirectoryA(buf, NULL);
}

static void get_exe_dir(char *out, size_t n)
{
    char *sep;
    out[0] = 0;
    if (!GetModuleFileNameA(NULL, out, (DWORD)n))
        return;
    sep = strrchr(out, '\\');
    if (sep)
        *sep = 0;
}

static void get_backend_dir(char *out, size_t n)
{
    char ini[MAX_PATH];
    out[0] = 0;
    r1cfg_ini_path(ini, sizeof ini);
    r1cfg_get(ini, "backend_dir", "", out, (DWORD)n);
    if (!out[0])
        GetEnvironmentVariableA("R1MOD_BACKEND_DIR", out, (DWORD)n);
    cfgpath_resolve(g_dir, out, n);
}

static int find_listen_dll(char *out, size_t n)
{
    char ini[MAX_PATH], override_path[MAX_PATH], exe_dir[MAX_PATH], cand[MAX_PATH];
    r1cfg_ini_path(ini, sizeof ini);
    override_path[0] = 0;
    if (!GetEnvironmentVariableA("R1XO_LISTEN_DLL", override_path, sizeof override_path) || !override_path[0])
        r1cfg_get(ini, "listen_dll", "", override_path, sizeof override_path);
    if (override_path[0]) {
        cfgpath_resolve(g_dir, override_path, sizeof override_path);
        if (file_exists(override_path)) {
            _snprintf(out, n - 1, "%s", override_path);
            out[n - 1] = 0;
            return 1;
        }
    }

    /* 1) Built-in r1xo-client listen server (ProgramData flattened layout:
     *    <client>\listen\bin\r1xo-listen.dll, and staged layout:
     *    <r1xo-client>\client\r1xo.dll -> ..\listen\bin\r1xo-listen.dll). */
    _snprintf(cand, sizeof cand - 1, "%slisten\\bin\\r1xo-listen.dll", g_dir);
    cand[sizeof cand - 1] = 0;
    if (file_exists(cand)) {
        GetFullPathNameA(cand, (DWORD)n, out, NULL);
        return 1;
    }

    _snprintf(cand, sizeof cand - 1, "%s..\\listen\\bin\\r1xo-listen.dll", g_dir);
    cand[sizeof cand - 1] = 0;
    if (file_exists(cand)) {
        GetFullPathNameA(cand, (DWORD)n, out, NULL);
        return 1;
    }

    /* 2) Fallback: sibling staged server layout (..\server\bin\r1xo-listen.dll). */
    _snprintf(cand, sizeof cand - 1, "%s..\\server\\bin\\r1xo-listen.dll", g_dir);
    cand[sizeof cand - 1] = 0;
    if (file_exists(cand)) {
        GetFullPathNameA(cand, (DWORD)n, out, NULL);
        return 1;
    }

    _snprintf(cand, sizeof cand - 1, "%s..\\r1xo-server\\server\\bin\\r1xo-listen.dll", g_dir);
    cand[sizeof cand - 1] = 0;
    if (file_exists(cand)) {
        GetFullPathNameA(cand, (DWORD)n, out, NULL);
        return 1;
    }

    _snprintf(cand, sizeof cand - 1, "%s..\\..\\r1xo-server\\server\\bin\\r1xo-listen.dll", g_dir);
    cand[sizeof cand - 1] = 0;
    if (file_exists(cand)) {
        GetFullPathNameA(cand, (DWORD)n, out, NULL);
        return 1;
    }

    _snprintf(cand, sizeof cand - 1, "%s..\\r1xo-server\\bin\\r1xo-listen.dll", g_dir);
    cand[sizeof cand - 1] = 0;
    if (file_exists(cand)) {
        GetFullPathNameA(cand, (DWORD)n, out, NULL);
        return 1;
    }

    _snprintf(cand, sizeof cand - 1, "%sr1xo-listen.dll", g_dir);
    cand[sizeof cand - 1] = 0;
    if (file_exists(cand)) {
        _snprintf(out, n - 1, "%s", cand);
        out[n - 1] = 0;
        return 1;
    }

    get_exe_dir(exe_dir, sizeof exe_dir);
    if (exe_dir[0]) {
        _snprintf(cand, sizeof cand - 1, "%s\\r1xo-listen.dll", exe_dir);
        cand[sizeof cand - 1] = 0;
        if (file_exists(cand)) {
            _snprintf(out, n - 1, "%s", cand);
            out[n - 1] = 0;
            return 1;
        }
    }
    return 0;
}

static void resolve_server_base_dir(const char *dll_path, char *out, size_t n)
{
    char tmp[MAX_PATH], *sep, *parent, probe[MAX_PATH];
    _snprintf(tmp, sizeof tmp - 1, "%s", dll_path);
    tmp[sizeof tmp - 1] = 0;
    sep = strrchr(tmp, '\\');
    if (sep)
        *sep = 0;
    /* If the DLL sits in ...\bin\r1xo-listen.dll, check its parent for scripts/ or base/. */
    parent = strrchr(tmp, '\\');
    if (parent && _stricmp(parent + 1, "bin") == 0) {
        *parent = 0;
        _snprintf(probe, sizeof probe - 1, "%s\\scripts", tmp);
        probe[sizeof probe - 1] = 0;
        if (dir_exists(probe)) {
            _snprintf(out, n - 1, "%s", tmp);
            out[n - 1] = 0;
            return;
        }
    }
    _snprintf(out, n - 1, "%s", tmp[0] ? tmp : g_dir);
    out[n - 1] = 0;
}

static void extract_json_str_field(const char *buf, const char *key, char *out, size_t n)
{
    char pat[64];
    const char *p, *q;
    size_t len;
    out[0] = 0;
    _snprintf(pat, sizeof pat - 1, "\"%s\"", key);
    pat[sizeof pat - 1] = 0;
    p = strstr(buf, pat);
    if (!p)
        return;
    p = strchr(p + strlen(pat), ':');
    if (!p)
        return;
    p = strchr(p + 1, '"');
    if (!p)
        return;
    ++p;
    q = strchr(p, '"');
    if (!q || q <= p)
        return;
    len = (size_t)(q - p);
    if (len >= n)
        len = n - 1;
    memcpy(out, p, len);
    out[len] = 0;
}

static void log_listen_manifest_info(const char *base_dir)
{
    char mpath[MAX_PATH], buf[4096], comp[64], ver[64], tree[80];
    HANDLE h;
    DWORD rd = 0;
    _snprintf(mpath, sizeof mpath - 1, "%s\\manifest.json", base_dir);
    mpath[sizeof mpath - 1] = 0;
    h = CreateFileA(mpath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        log_warn("listen", "manifest.json not found under %s (unverified listen payload)", base_dir);
        return;
    }
    if (!ReadFile(h, buf, sizeof buf - 1, &rd, NULL))
        rd = 0;
    CloseHandle(h);
    buf[rd] = 0;
    extract_json_str_field(buf, "component", comp, sizeof comp);
    extract_json_str_field(buf, "version", ver, sizeof ver);
    extract_json_str_field(buf, "tree_sha256", tree, sizeof tree);
    if (strcmp(comp, "r1xo-listen") != 0 || !ver[0]) {
        log_warn("listen", "unexpected listen manifest %s (component='%s' version='%s')", mpath, comp, ver);
        return;
    }
    if (tree[0])
        log_info("listen", "manifest verified: %s v%s scripts=%.12s", comp, ver, tree);
    else
        log_info("listen", "manifest loaded: %s v%s (no scripts hash)", comp, ver);
}

static void __cdecl on_listen_log(const char *line, void *user)
{
    (void)user;
    if (!line || !line[0])
        return;
    if (strstr(line, "boot timing") || strstr(line, "ERROR") || strstr(line, "Error:") ||
        strstr(line, "CoDOL map ") || strstr(line, "Listen server"))
        log_info("listen", "%s", line);
}

static void generate_token(char out[40])
{
    unsigned char raw[16];
    HCRYPTPROV prov = 0;
    int i, ok = 0;
    if (CryptAcquireContextA(&prov, NULL, NULL, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT)) {
        ok = CryptGenRandom(prov, sizeof raw, raw) != 0;
        CryptReleaseContext(prov, 0);
    }
    if (!ok) {
        DWORD s = GetTickCount() ^ (GetCurrentProcessId() << 16);
        for (i = 0; i < 16; ++i) {
            s = s * 1664525u + 1013904223u;
            raw[i] = (unsigned char)(s >> 24);
        }
    }
    for (i = 0; i < 16; ++i)
        _snprintf(out + i * 2, 3, "%02x", raw[i]);
    out[32] = 0;
}

static int json_get_str(const char *json, const char *key, char *out, size_t n)
{
    char pat[64];
    const char *p;
    size_t o = 0;
    out[0] = 0;
    _snprintf(pat, sizeof pat - 1, "\"%s\"", key);
    pat[sizeof pat - 1] = 0;
    p = strstr(json, pat);
    if (!p)
        return 0;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == ':')
        ++p;
    if (*p != '"')
        return 0;
    for (++p; *p && *p != '"' && o + 1 < n; ++p) {
        if (*p == '\\' && p[1]) {
            ++p;
            if (*p == 'n')
                out[o++] = '\n';
            else if (*p == 'r')
                out[o++] = '\r';
            else if (*p == 't')
                out[o++] = '\t';
            else
                out[o++] = *p;
            continue;
        }
        out[o++] = *p;
    }
    out[o] = 0;
    return 1;
}

static int json_get_int(const char *json, const char *key, int defval)
{
    char pat[64];
    const char *p;
    _snprintf(pat, sizeof pat - 1, "\"%s\"", key);
    pat[sizeof pat - 1] = 0;
    p = strstr(json, pat);
    if (!p)
        return defval;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == ':')
        ++p;
    if (*p == 't')
        return 1;
    if (*p == 'f')
        return 0;
    return atoi(p);
}

static void handle_ctl_request(SOCKET cli, const char *line)
{
    char tok[64], op[32], resp[1024];
    char jmap[128], jgt[64], jerr[512];
    int len;

    if (!json_get_str(line, "token", tok, sizeof tok) || strcmp(tok, g_ctl_token) != 0) {
        const char *unauth = "{\"ok\":false,\"error\":\"unauthorized\"}\n";
        send(cli, unauth, (int)strlen(unauth), 0);
        return;
    }
    if (!json_get_str(line, "op", op, sizeof op)) {
        const char *bad = "{\"ok\":false,\"error\":\"missing op\"}\n";
        send(cli, bad, (int)strlen(bad), 0);
        return;
    }

    if (strcmp(op, "ping") == 0) {
        r1xo_listen_status_t st;
        int state = R1XO_LISTEN_STATE_IDLE;
        memset(&st, 0, sizeof st);
        st.struct_size = sizeof st;
        if (listen_is_active() && g_api.status && g_api.status(&st))
            state = (int)st.state;
        len = _snprintf(resp, sizeof resp - 1,
                        "{\"ok\":true,\"state\":%d,\"game_port\":%d}\n",
                        state, g_game_port);
        resp[sizeof resp - 1] = 0;
        send(cli, resp, len, 0);
        return;
    }

    if (strcmp(op, "status") == 0) {
        r1xo_listen_status_t st;
        int state = R1XO_LISTEN_STATE_IDLE;
        memset(&st, 0, sizeof st);
        st.struct_size = sizeof st;
        if (listen_is_active() && g_api.status && g_api.status(&st))
            state = (int)st.state;
        ctl_json_str(jmap, sizeof jmap, st.mapname);
        ctl_json_str(jgt, sizeof jgt, st.gametype);
        ctl_json_str(jerr, sizeof jerr, st.last_error);
        len = _snprintf(resp, sizeof resp - 1,
                        "{\"ok\":true,\"state\":%d,\"game_port\":%d,"
                        "\"mapname\":\"%s\",\"gametype\":\"%s\","
                        "\"clients\":%d,\"maxclients\":%d,\"last_error\":\"%s\"}\n",
                        state, st.net_port ? (int)st.net_port : g_game_port, jmap, jgt,
                        (int)st.client_count, (int)st.max_clients, jerr);
        resp[sizeof resp - 1] = 0;
        send(cli, resp, len, 0);
        return;
    }

    if (strcmp(op, "ensure") == 0) {
        char map[64], mode[32], pre[3072];
        r1xo_listen_spawn_cfg_t scfg;
        int ok = 0;
        if (!json_get_str(line, "map", map, sizeof map) || !map[0]) {
            const char *bad = "{\"ok\":false,\"error\":\"missing map\"}\n";
            send(cli, bad, (int)strlen(bad), 0);
            return;
        }
        if (!json_get_str(line, "mode", mode, sizeof mode) || !mode[0])
            lstrcpynA(mode, "war", sizeof mode);
        json_get_str(line, "pre_commands", pre, sizeof pre);
        if (ensure_engine_loaded() && g_api.spawn) {
            memset(&scfg, 0, sizeof scfg);
            scfg.struct_size = sizeof scfg;
            scfg.mapname = map;
            scfg.gametype = mode;
            scfg.cheats = json_get_int(line, "cheats", 0);
            scfg.maxclients = json_get_int(line, "maxclients", 18);
            scfg.pre_commands = pre[0] ? pre : NULL;
            ok = g_api.spawn(&scfg);
        }
        len = _snprintf(resp, sizeof resp - 1,
                        "{\"ok\":%s,\"game_port\":%d}\n",
                        ok ? "true" : "false", g_game_port);
        resp[sizeof resp - 1] = 0;
        send(cli, resp, len, 0);
        return;
    }

    if (strcmp(op, "exec") == 0) {
        char cmd[1024];
        int ok = 0;
        if (listen_is_active()) {
            ok = json_get_str(line, "cmd", cmd, sizeof cmd) && cmd[0] &&
                 g_api.exec && g_api.exec(cmd);
        }
        len = _snprintf(resp, sizeof resp - 1, "{\"ok\":%s}\n", ok ? "true" : "false");
        resp[sizeof resp - 1] = 0;
        send(cli, resp, len, 0);
        return;
    }

    if (strcmp(op, "kill") == 0) {
        int ok = 1;
        if (listen_is_active())
            ok = g_api.killserver && g_api.killserver();
        len = _snprintf(resp, sizeof resp - 1, "{\"ok\":%s}\n", ok ? "true" : "false");
        resp[sizeof resp - 1] = 0;
        send(cli, resp, len, 0);
        return;
    }

    if (strcmp(op, "client_info") == 0) {
        int cstate = -1;
        unsigned zpending = 0, room_ptr = 0;
        MEMORYSTATUSEX ms;
        PROCESS_MEMORY_COUNTERS_EX pmc;
        unsigned va_used_mb = 0, va_avail_mb = 0, va_total_mb = 0, ws_mb = 0, priv_mb = 0;
        if (g_engine && g_engine->build == BUILD_RETAIL_319) {
            __try {
                cstate = *(volatile int *)A(0x76446B0u);
                zpending = *(volatile unsigned *)A(0x239B11Cu);
                {
                    unsigned mgr = *(volatile unsigned *)A(0x82E13FCu);
                    room_ptr = mgr ? *(volatile unsigned *)(mgr + 28) : 0;
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                cstate = -1;
            }
        }
        memset(&ms, 0, sizeof ms);
        ms.dwLength = sizeof ms;
        if (GlobalMemoryStatusEx(&ms)) {
            va_total_mb = (unsigned)(ms.ullTotalVirtual / (1024u * 1024u));
            va_avail_mb = (unsigned)(ms.ullAvailVirtual / (1024u * 1024u));
            va_used_mb = va_total_mb >= va_avail_mb ? (va_total_mb - va_avail_mb) : 0;
        }
        memset(&pmc, 0, sizeof pmc);
        pmc.cb = sizeof pmc;
        if (GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS *)&pmc, sizeof pmc)) {
            ws_mb = (unsigned)(pmc.WorkingSetSize / (1024u * 1024u));
            priv_mb = (unsigned)(pmc.PrivateUsage / (1024u * 1024u));
        }
        len = _snprintf(resp, sizeof resp - 1,
                        "{\"ok\":true,\"connstate\":%d,\"zone_pending\":%u,\"in_room\":%d,"
                        "\"listen_active\":%d,\"va_used_mb\":%u,\"va_avail_mb\":%u,"
                        "\"va_total_mb\":%u,\"working_set_mb\":%u,\"private_mb\":%u}\n",
                        cstate, zpending, room_ptr != 0 ? 1 : 0, listen_is_active(),
                        va_used_mb, va_avail_mb, va_total_mb, ws_mb, priv_mb);
        resp[sizeof resp - 1] = 0;
        send(cli, resp, len, 0);
        return;
    }

    if (strcmp(op, "client_cmd") == 0) {
        char cmd[1024];
        int ok = json_get_str(line, "cmd", cmd, sizeof cmd) && cmd[0];
        if (ok) {
            Cbuf_AddText(cmd);
            Cbuf_AddText("\n");
        }
        len = _snprintf(resp, sizeof resp - 1, "{\"ok\":%s}\n", ok ? "true" : "false");
        resp[sizeof resp - 1] = 0;
        send(cli, resp, len, 0);
        return;
    }

    {
        const char *unk = "{\"ok\":false,\"error\":\"unknown op\"}\n";
        send(cli, unk, (int)strlen(unk), 0);
    }
}

static DWORD WINAPI listen_ctl_thread(LPVOID unused)
{
    (void)unused;
    while (!g_stopping && g_ctl_sock != INVALID_SOCKET) {
        struct sockaddr_in peer;
        int peerlen = sizeof peer;
        SOCKET cli = accept(g_ctl_sock, (struct sockaddr *)&peer, &peerlen);
        if (cli == INVALID_SOCKET)
            break;
        if (peer.sin_addr.s_addr == htonl(INADDR_LOOPBACK)) {
            char buf[4096];
            int total = 0, got;
            DWORD tv = 2000;
            setsockopt(cli, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof tv);
            while (total + 1 < (int)sizeof buf) {
                got = recv(cli, buf + total, (int)sizeof buf - 1 - total, 0);
                if (got <= 0)
                    break;
                total += got;
                buf[total] = 0;
                if (strchr(buf, '\n'))
                    break;
            }
            if (total > 0)
                handle_ctl_request(cli, buf);
        }
        closesocket(cli);
    }
    return 0;
}

static void write_state_file(int ctl_port)
{
    char bdir[MAX_PATH], sdir[MAX_PATH], tmp[MAX_PATH];
    FILE *f;
    get_backend_dir(bdir, sizeof bdir);
    if (!bdir[0])
        return;
    _snprintf(sdir, sizeof sdir - 1, "%s%sstate", bdir,
              bdir[strlen(bdir) - 1] == '\\' ? "" : "\\");
    sdir[sizeof sdir - 1] = 0;
    mkdir_p(sdir);
    _snprintf(g_state_file, sizeof g_state_file - 1, "%s\\listen_server.json", sdir);
    g_state_file[sizeof g_state_file - 1] = 0;
    _snprintf(tmp, sizeof tmp - 1, "%s\\listen_server.json.tmp", sdir);
    tmp[sizeof tmp - 1] = 0;
    f = fopen(tmp, "wb");
    if (!f)
        return;
    fprintf(f,
            "{\"schema\":1,\"pid\":%lu,\"control_port\":%d,\"game_port\":%d,\"token\":\"%s\"}\n",
            (unsigned long)GetCurrentProcessId(), ctl_port, g_game_port, g_ctl_token);
    fclose(f);
    MoveFileExA(tmp, g_state_file, MOVEFILE_REPLACE_EXISTING);
}

static void start_ctl_server(void)
{
    struct sockaddr_in addr;
    int addrlen = sizeof addr;
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET)
        return;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (bind(s, (struct sockaddr *)&addr, sizeof addr) != 0 || listen(s, 4) != 0) {
        closesocket(s);
        return;
    }
    if (getsockname(s, (struct sockaddr *)&addr, &addrlen) != 0) {
        closesocket(s);
        return;
    }
    generate_token(g_ctl_token);
    g_ctl_sock = s;
    write_state_file(ntohs(addr.sin_port));
    g_ctl_thread = CreateThread(NULL, 0, listen_ctl_thread, NULL, 0, NULL);
}

static int ensure_engine_loaded(void)
{
    char base_dir[MAX_PATH], exe_dir[MAX_PATH], bdir[MAX_PATH], cache_dir[MAX_PATH];
    r1xo_listen_init_cfg_t cfg;
    DWORD t0;

    if (listen_is_active())
        return 1;
    if (g_stopping || !g_dll_path[0] || !g_load_lock_init)
        return 0;

    EnterCriticalSection(&g_load_lock);
    if (listen_is_active()) {
        LeaveCriticalSection(&g_load_lock);
        return 1;
    }
    if (g_stopping) {
        LeaveCriticalSection(&g_load_lock);
        return 0;
    }

    g_api.mod = LoadLibraryA(g_dll_path);
    if (!g_api.mod) {
        log_warn("listen", "LoadLibraryA(%s) failed (%lu); falling back to external server mode",
                 g_dll_path, (unsigned long)GetLastError());
        LeaveCriticalSection(&g_load_lock);
        return 0;
    }

    g_api.api_version = (r1xo_listen_api_version_fn)(void *)GetProcAddress(g_api.mod, "r1xo_listen_api_version");
    g_api.init = (r1xo_listen_init_fn)(void *)GetProcAddress(g_api.mod, "r1xo_listen_init");
    g_api.wait_ready = (r1xo_listen_wait_ready_fn)(void *)GetProcAddress(g_api.mod, "r1xo_listen_wait_ready");
    g_api.spawn = (r1xo_listen_spawn_fn)(void *)GetProcAddress(g_api.mod, "r1xo_listen_spawn");
    g_api.exec = (r1xo_listen_exec_fn)(void *)GetProcAddress(g_api.mod, "r1xo_listen_exec");
    g_api.killserver = (r1xo_listen_killserver_fn)(void *)GetProcAddress(g_api.mod, "r1xo_listen_killserver");
    g_api.status = (r1xo_listen_status_fn)(void *)GetProcAddress(g_api.mod, "r1xo_listen_status");
    g_api.shutdown = (r1xo_listen_shutdown_fn)(void *)GetProcAddress(g_api.mod, "r1xo_listen_shutdown");
    g_api.c2s = (r1xo_listen_client_to_server_fn)(void *)GetProcAddress(g_api.mod, "r1xo_listen_client_to_server");
    g_api.s2c = (r1xo_listen_server_to_client_fn)(void *)GetProcAddress(g_api.mod, "r1xo_listen_server_to_client");
    g_api.reset_lb = (r1xo_listen_reset_loopback_fn)(void *)GetProcAddress(g_api.mod, "r1xo_listen_reset_loopback");

    if (!g_api.api_version || !g_api.init || !g_api.wait_ready || !g_api.spawn ||
        !g_api.exec || !g_api.killserver || !g_api.status || !g_api.shutdown ||
        !g_api.c2s || !g_api.s2c || !g_api.reset_lb ||
        g_api.api_version() != R1XO_LISTEN_API_VERSION) {
        log_warn("listen", "r1xo-listen.dll ABI mismatch; falling back to external server mode");
        FreeLibrary(g_api.mod);
        memset(&g_api, 0, sizeof g_api);
        LeaveCriticalSection(&g_load_lock);
        return 0;
    }

    resolve_server_base_dir(g_dll_path, base_dir, sizeof base_dir);
    log_listen_manifest_info(base_dir);
    get_exe_dir(exe_dir, sizeof exe_dir);
    get_backend_dir(bdir, sizeof bdir);
    if (bdir[0])
        _snprintf(cache_dir, sizeof cache_dir - 1, "%s%scache\\zones", bdir,
                  bdir[strlen(bdir) - 1] == '\\' ? "" : "\\");
    else
        _snprintf(cache_dir, sizeof cache_dir - 1, "%scache\\zones", g_dir);
    cache_dir[sizeof cache_dir - 1] = 0;

    memset(&cfg, 0, sizeof cfg);
    cfg.struct_size = sizeof cfg;
    cfg.base_path = base_dir;
    cfg.iips_path = exe_dir;
    cfg.cache_path = cache_dir;
    cfg.net_port = (uint16_t)g_game_port;
    cfg.log_cb = on_listen_log;

    t0 = GetTickCount();
    if (!g_api.init(&cfg) || !g_api.wait_ready(60000)) {
        log_warn("listen", "r1xo_listen_init failed; falling back to external server mode");
        if (g_api.shutdown)
            g_api.shutdown();
        FreeLibrary(g_api.mod);
        memset(&g_api, 0, sizeof g_api);
        LeaveCriticalSection(&g_load_lock);
        return 0;
    }

    if (bdir[0]) {
        char pcmd[MAX_PATH * 2 + 128];
        const char *sep = bdir[strlen(bdir) - 1] == '\\' ? "" : "\\";
        _snprintf(pcmd, sizeof pcmd - 1,
                  "set codol_profilePath \"%s%sstate\\profiles\"\n"
                  "set codol_securityKeyPath \"%s%sstate\\securitykey.bin\"\n",
                  bdir, sep, bdir, sep);
        pcmd[sizeof pcmd - 1] = 0;
        g_api.exec(pcmd);
    }

    InterlockedExchange(&g_active, 1);
    out(BRAND_LOG_PREFIX "in-process listen server ready on :%d in %lu ms (%s, loopback=%s)\n",
        g_game_port, (unsigned long)(GetTickCount() - t0), g_dll_path,
        g_loopback_on ? "spsc" : "udp");
    LeaveCriticalSection(&g_load_lock);
    return 1;
}

static void __cdecl cmd_cx_listen(void)
{
    if (!g_available) {
        out("cx_listen: inactive (r1xo-listen.dll not found or disabled via listen=0)\n");
        return;
    }
    if (Cmd_Argc() < 2 || _stricmp(Cmd_Argv(1), "status") == 0) {
        r1xo_listen_status_t st;
        if (!listen_is_active()) {
            out("cx_listen: armed (lazy, not yet loaded; port=%d loopback=%ld)\n",
                g_game_port, (long)g_loopback_on);
            return;
        }
        memset(&st, 0, sizeof st);
        st.struct_size = sizeof st;
        g_api.status(&st);
        out("cx_listen: state=%d port=%u map='%s' mode='%s' clients=%d/%d loopback=%ld err='%s'\n",
            (int)st.state, (unsigned)st.net_port, st.mapname, st.gametype,
            (int)st.client_count, (int)st.max_clients, (long)g_loopback_on, st.last_error);
        return;
    }
    if (_stricmp(Cmd_Argv(1), "kill") == 0) {
        listen_killserver();
        out("cx_listen: killserver sent\n");
        return;
    }
    if (_stricmp(Cmd_Argv(1), "exec") == 0 && Cmd_Argc() >= 3) {
        char cmd[512];
        int i, pos = 0;
        if (!listen_is_active()) {
            out("cx_listen: engine not loaded yet (start a match first)\n");
            return;
        }
        cmd[0] = 0;
        for (i = 2; i < Cmd_Argc() && pos + 2 < (int)sizeof cmd; ++i)
            pos += _snprintf(cmd + pos, sizeof cmd - 1 - (size_t)pos,
                             i > 2 ? " %s" : "%s", Cmd_Argv(i));
        cmd[sizeof cmd - 1] = 0;
        listen_exec(cmd);
        out("cx_listen: queued '%s'\n", cmd);
        return;
    }
    if (_stricmp(Cmd_Argv(1), "spawn") == 0 && Cmd_Argc() >= 3) {
        r1xo_listen_spawn_cfg_t scfg;
        if (!ensure_engine_loaded()) {
            out("cx_listen: failed to initialize r1xo-listen.dll\n");
            return;
        }
        memset(&scfg, 0, sizeof scfg);
        scfg.struct_size = sizeof scfg;
        scfg.mapname = Cmd_Argv(2);
        scfg.gametype = Cmd_Argc() >= 4 ? Cmd_Argv(3) : "war";
        scfg.cheats = Cmd_Argc() >= 5 ? atoi(Cmd_Argv(4)) : 0;
        scfg.maxclients = 18;
        g_api.spawn(&scfg);
        out("cx_listen: spawning %s (%s, cheats=%d)\n", scfg.mapname, scfg.gametype, scfg.cheats);
        return;
    }
    out("usage: cx_listen [status | spawn <map> [mode] [0|1] | exec <cmd> | kill]\n");
}

static void __cdecl cmd_killserver(void)
{
    if (!listen_is_active()) {
        out("killserver: no in-process listen server active\n");
        return;
    }
    listen_killserver();
    out("killserver: in-process listen server returned to idle\n");
}

void listen_register(void)
{
    command_add("cx_listen", cmd_cx_listen);
    command_add("killserver", cmd_killserver);
}

static int listen_prewarm_enabled(void)
{
    char ini[MAX_PATH], env[32];
    int enabled;
    r1cfg_ini_path(ini, sizeof ini);
    enabled = (int)r1cfg_int(ini, "listen_prewarm", 1);
    if (GetEnvironmentVariableA("R1XO_LISTEN_PREWARM", env, sizeof env) && env[0])
        enabled = atoi(env) != 0;
    return enabled != 0;
}

static DWORD WINAPI listen_prewarm_thread(LPVOID unused)
{
    DWORD waited = 0;
    DWORD idle_ms = 0;
    (void)unused;

    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);

    /* Wait until Demonware login / onboarding settles (or 45 s fallback) so
     * game startup and menu login see zero listen-server overhead. */
    while (!g_stopping && !listen_is_active() && waited < 45000u) {
        if (g_login_seen)
            break;
        if (g_login_event) {
            if (WaitForSingleObject(g_login_event, 250) == WAIT_OBJECT_0)
                break;
        } else {
            Sleep(250);
        }
        waited += 250u;
    }

    /* Wait until the frontend is continuously idle (disconnected and no fastfile
     * zone loads pending) for 2.5 s before warming r1xo-listen.dll in the background. */
    while (!g_stopping && !listen_is_active()) {
        int cstate = 0;
        unsigned zpending = 0;
        if (g_engine && g_engine->build == BUILD_RETAIL_319) {
            __try {
                cstate = *(volatile int *)A(0x76446B0u);
                zpending = *(volatile unsigned *)A(0x239B11Cu);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                cstate = -1;
            }
        }
        if (cstate == 0 && zpending == 0) {
            idle_ms += 250u;
            if (idle_ms >= 2500u) {
                if (!g_stopping && !listen_is_active()) {
                    log_info("listen", "frontend idle; pre-warming in-process listen server in background");
                    ensure_engine_loaded();
                }
                break;
            }
        } else {
            idle_ms = 0;
        }
        Sleep(250);
    }
    return 0;
}

void listen_notify_login_seen(void)
{
    if (InterlockedExchange(&g_login_seen, 1) == 0 && g_login_event)
        SetEvent(g_login_event);
}

void listen_start_319(void)
{
    char ini[MAX_PATH], env[32];
    int enabled, lb, port;

    r1cfg_ini_path(ini, sizeof ini);
    enabled = (int)r1cfg_int(ini, "listen", 1);
    if (GetEnvironmentVariableA("R1_LISTEN", env, sizeof env) && env[0])
        enabled = atoi(env) != 0;
    if (!enabled) {
        log_info("listen", "disabled via config (listen=0 / R1_LISTEN=0)");
        return;
    }

    lb = (int)r1cfg_int(ini, "listen_loopback", 1);
    if (GetEnvironmentVariableA("R1XO_LISTEN_LOOPBACK", env, sizeof env) && env[0])
        lb = atoi(env) != 0;
    InterlockedExchange(&g_loopback_on, lb ? 1 : 0);

    port = (int)r1cfg_int(ini, "listen_port", 28971);
    if (GetEnvironmentVariableA("R1XO_LISTEN_PORT", env, sizeof env) && env[0])
        port = atoi(env);
    if (port > 1024 && port < 65536)
        g_game_port = port;

    if (!find_listen_dll(g_dll_path, sizeof g_dll_path)) {
        log_info("listen", "r1xo-listen.dll not found; custom games will use external server mode");
        return;
    }

    /* Publish listen_server.json immediately so the backend's warm() stays on
     * the in-process path. Actual LoadLibraryA / Com_Init happens either on the
     * low-priority post-login pre-warm thread once the frontend is idle, or on
     * demand if the user starts a match before pre-warm finishes. */
    InitializeCriticalSection(&g_load_lock);
    InterlockedExchange(&g_load_lock_init, 1);
    InterlockedExchange(&g_available, 1);
    start_ctl_server();
    g_login_event = CreateEventA(NULL, TRUE, g_login_seen != 0 ? TRUE : FALSE, NULL);
    if (listen_prewarm_enabled()) {
        g_prewarm_thread = CreateThread(NULL, 0, listen_prewarm_thread, NULL, 0, NULL);
    }
    atexit(listen_shutdown);
    log_info("listen", "in-process listen server armed on :%d (%s, prewarm=%s)",
             g_game_port, g_dll_path, g_prewarm_thread ? "post-login" : "lazy");
}

void listen_shutdown(void)
{
    if (InterlockedExchange(&g_stopping, 1) != 0)
        return;
    InterlockedExchange(&g_active, 0);
    InterlockedExchange(&g_available, 0);
    if (g_login_event)
        SetEvent(g_login_event);
    if (g_prewarm_thread) {
        WaitForSingleObject(g_prewarm_thread, 2000);
        CloseHandle(g_prewarm_thread);
        g_prewarm_thread = NULL;
    }
    if (g_login_event) {
        CloseHandle(g_login_event);
        g_login_event = NULL;
    }
    if (g_state_file[0]) {
        DeleteFileA(g_state_file);
        g_state_file[0] = 0;
    }
    if (g_ctl_sock != INVALID_SOCKET) {
        closesocket(g_ctl_sock);
        g_ctl_sock = INVALID_SOCKET;
    }
    if (g_ctl_thread) {
        WaitForSingleObject(g_ctl_thread, 2000);
        CloseHandle(g_ctl_thread);
        g_ctl_thread = NULL;
    }
    if (g_api.shutdown)
        g_api.shutdown();
    if (g_api.mod) {
        FreeLibrary(g_api.mod);
        memset(&g_api, 0, sizeof g_api);
    }
    if (InterlockedExchange(&g_load_lock_init, 0) != 0)
        DeleteCriticalSection(&g_load_lock);
}

int listen_is_available(void) { return InterlockedCompareExchange(&g_available, 0, 0) != 0; }
int listen_is_active(void) { return InterlockedCompareExchange(&g_active, 0, 0) != 0; }

int listen_is_running_match(void)
{
    r1xo_listen_status_t st;
    char ip[64];
    unsigned short port = 0, lport;
    if (!listen_is_active() || !g_api.status)
        return 0;
    memset(&st, 0, sizeof st);
    st.struct_size = sizeof st;
    if (!g_api.status(&st) || st.state != R1XO_LISTEN_STATE_RUNNING || st.client_count <= 0)
        return 0;
    lport = st.net_port ? st.net_port : (unsigned short)g_game_port;
    if (match_current_target(ip, sizeof ip, &port)) {
        if ((strcmp(ip, "127.0.0.1") != 0 && _stricmp(ip, "localhost") != 0) || port != lport)
            return 0;
    }
    return 1;
}
int listen_loopback_enabled(void) { return listen_is_active() && InterlockedCompareExchange(&g_loopback_on, 0, 0) != 0; }
int listen_port(void) { return g_game_port; }

int listen_wait_ready(DWORD timeout_ms)
{
    if (!g_api.wait_ready)
        return 0;
    return g_api.wait_ready((uint32_t)timeout_ms);
}

int listen_spawn_blocking(const char *mapname, const char *gametype, int cheats,
                          const char *rcon_password, const char *join_password,
                          const char *extra_commands, DWORD timeout_ms)
{
    const char *spawn_map = mapname;
    char pre[2048];
    int pos = 0;
    r1xo_listen_spawn_cfg_t scfg;
    ULONGLONG deadline;

    if (!mapname || !mapname[0] || !ensure_engine_loaded())
        return 0;

    pre[0] = 0;
    if (_strnicmp(mapname, "coop_survival_", 14) == 0 && mapname[14]) {
        spawn_map = mapname + 14;
        pos += _snprintf(pre + pos, sizeof pre - 1 - (size_t)pos,
                         "set fs_game coop\nset codol_sessionMap \"%s\"\n", mapname);
    } else if (_strnicmp(mapname, "coop_training_", 14) == 0 && mapname[14]) {
        spawn_map = mapname + 14;
        pos += _snprintf(pre + pos, sizeof pre - 1 - (size_t)pos,
                         "set fs_game coop\nset codol_sessionMap \"%s\"\n", mapname);
    } else if (_strnicmp(mapname, "coop_train_", 11) == 0 && mapname[11]) {
        spawn_map = mapname + 11;
        pos += _snprintf(pre + pos, sizeof pre - 1 - (size_t)pos,
                         "set fs_game coop\nset codol_sessionMap \"%s\"\n", mapname);
    } else if (gametype && _stricmp(gametype, "zhunt") == 0) {
        pos += _snprintf(pre + pos, sizeof pre - 1 - (size_t)pos, "set fs_game zhunt\n");
    } else if (gametype && (_stricmp(gametype, "dmz") == 0 || _stricmp(gametype, "tdmz") == 0)) {
        pos += _snprintf(pre + pos, sizeof pre - 1 - (size_t)pos, "set fs_game dmz\n");
    }
    if (rcon_password && rcon_password[0])
        pos += _snprintf(pre + pos, sizeof pre - 1 - (size_t)pos,
                         "set rcon_password \"%s\"\n", rcon_password);
    if (join_password && join_password[0])
        pos += _snprintf(pre + pos, sizeof pre - 1 - (size_t)pos,
                         "set r1_joinPassword \"%s\"\n", join_password);
    else
        pos += _snprintf(pre + pos, sizeof pre - 1 - (size_t)pos,
                         "set r1_joinPassword \"\"\n");
    if (extra_commands && extra_commands[0] && pos + 2 < (int)sizeof pre)
        pos += _snprintf(pre + pos, sizeof pre - 1 - (size_t)pos, "%s\n", extra_commands);
    pre[sizeof pre - 1] = 0;

    memset(&scfg, 0, sizeof scfg);
    scfg.struct_size = sizeof scfg;
    scfg.mapname = spawn_map;
    scfg.gametype = (gametype && gametype[0]) ? gametype : "war";
    scfg.cheats = cheats;
    scfg.maxclients = 18;
    scfg.pre_commands = pre;

    if (!g_api.spawn(&scfg))
        return 0;

    deadline = GetTickCount64() + timeout_ms;
    while (GetTickCount64() < deadline) {
        r1xo_listen_status_t st;
        memset(&st, 0, sizeof st);
        st.struct_size = sizeof st;
        if (g_api.status(&st) && st.state == R1XO_LISTEN_STATE_RUNNING &&
            _stricmp(st.mapname, spawn_map) == 0)
            return 1;
        Sleep(40);
    }
    return 0;
}

int listen_exec(const char *cmd)
{
    if (!listen_is_active() || !g_api.exec)
        return 0;
    return g_api.exec(cmd);
}

int listen_killserver(void)
{
    if (!listen_is_active() || !g_api.killserver)
        return 0;
    return g_api.killserver();
}

int listen_c2s(const void *data, int len)
{
    r1xo_listen_status_t st;
    if (!data || len <= 0 || !listen_is_active() || !g_api.c2s)
        return -1;
    if (g_api.c2s(data, len))
        return 1;
    /* Cold path: ring push returned 0. Distinguish a dead/errored listen
     * server (-1, fail fast) from a transient ring-full drop (0, drop like UDP). */
    if (g_api.status) {
        memset(&st, 0, sizeof st);
        st.struct_size = sizeof st;
        if (g_api.status(&st) &&
            (st.state == R1XO_LISTEN_STATE_UNINIT ||
             st.state == R1XO_LISTEN_STATE_ERROR ||
             st.state == R1XO_LISTEN_STATE_STOPPING))
            return -1;
    }
    return 0;
}

int listen_s2c(void *buf, int cap)
{
    if (!listen_is_active() || !g_api.s2c)
        return 0;
    return g_api.s2c(buf, cap);
}

void listen_reset_loopback(void)
{
    if (listen_is_active() && g_api.reset_lb)
        g_api.reset_lb();
}
