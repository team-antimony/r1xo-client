/* ---- remote console ----
 * The QA client has no rcon command (only map_restart and devmap, which start a local map). cx_rcon sends
 * "rcon <password> <command>" out of band to the server in [r1xo] rcon_address (unset: the server last joined
 * through cx_match or the browser, else 127.0.0.1:28960) with
 * rcon_password (default r1modlocal, what tools\dev\run_native.ps1 sets) and prints the server's replies. The reply
 * wait runs on its own thread so the game never blocks on it. */
#include "std_include.h"
#include <ctype.h>
#include "game/game.h"
#include "component/components.h"
#include "component/listen.h"
#include "cfgpath.h"
#include "utils/hook.h"

/* Sends one rcon command and waits up to first_wait_ms for the first reply packet (blocking: call it off the game
 * thread). The reply text, without the "print\n" prefixes, goes to reply when it is given, else to the console.
 * Returns 1 once the server answered, 0 otherwise (the reason is printed, unless quiet). A server loading a map does
 * not answer for several seconds (a 3.19 map load blocked it for 5.7 s on 2026-11-18) and answers its queued packets
 * in order afterwards, so a command sent after a map change can wait that long. */
static char g_password_override[64]; /* a private server reachable beyond this PC gets its own random password */
static char g_target_override[64]; /* set by `devmap` while a private match server is in use: rcon goes there */
static char g_ctl_target[64]; /* last owned custom-game server proxied via backend control.py */

/* where rcon goes and with which password: rcon_address, else a private server in use, else the server last joined, else
 * 127.0.0.1:28960; the password from rcon_password, default r1modlocal (what run_native.ps1 sets) */
static void rcon_resolve(char *target, size_t target_size, char *password, size_t password_size)
{
    char ini[MAX_PATH];
    r1cfg_ini_path(ini, sizeof ini);
    /* rcon_address when set; else the server last joined through cx_match / the browser ("ip port"); else 28960 */
    r1cfg_get(ini, "rcon_address", "", target, target_size);
    if (g_target_override[0])
        _snprintf(target, target_size - 1, "%s", g_target_override);
    else if (!target[0] && g_ctl_target[0])
        _snprintf(target, target_size - 1, "%s", g_ctl_target);
    if (!target[0]) {
        const char *last = match_last_target(), *sp = strchr(last, ' ');
        if (last[0] && sp)
            _snprintf(target, target_size - 1, "%.*s:%s", (int)(sp - last), last, sp + 1);
        else
            _snprintf(target, target_size - 1, "127.0.0.1:28960");
        target[target_size - 1] = 0;
    }
    r1cfg_get(ini, "rcon_password", "r1modlocal", password, password_size);
    if (g_password_override[0])
        _snprintf(password, password_size - 1, "%s", g_password_override);
}

/* for callers that act on the server's behalf: where rcon goes, whether that is this PC, and whether the password is
 * still the built-in default (anyone who knows the project can send rcon commands to such a server) */
void rcon_target_info(char *target, size_t target_size, int *is_local, int *default_password)
{
    char password[64];
    unsigned ip;
    unsigned short port;
    rcon_resolve(target, target_size, password, sizeof password);
    if (is_local)
        *is_local = parse_target(target, &ip, &port) && (ip & 0xFF) == 127;
    if (default_password)
        *default_password = !g_ctl_target[0] && !strcmp(password, "r1modlocal");
}

static int rcon_send(const char *line, char *reply, size_t reply_size, ULONGLONG first_wait_ms, int quiet)
{
    char ini[MAX_PATH], explicit_addr[128], target[128], password[64], buf[4096];
    struct sockaddr_in to;
    unsigned ip;
    unsigned short port;
    SOCKET s;
    DWORD timeout = 250;
    ULONGLONG until;
    size_t used = 0;
    int sent, got = 0;
    if (reply && reply_size)
        reply[0] = 0;
    r1cfg_ini_path(ini, sizeof ini);
    r1cfg_get(ini, "rcon_address", "", explicit_addr, sizeof explicit_addr);
    if (!explicit_addr[0] && !g_target_override[0]) {
        char ctl_buf[8192], ctl_addr[64];
        char *dst = (reply && reply_size) ? reply : ctl_buf;
        size_t dst_size = (reply && reply_size) ? reply_size : sizeof ctl_buf;
        int ctl_rc = ctl_rcon(line, first_wait_ms, dst, dst_size, ctl_addr, sizeof ctl_addr);
        if (ctl_rc >= 0) {
            _snprintf(g_ctl_target, sizeof g_ctl_target - 1, "%s", ctl_addr);
            g_ctl_target[sizeof g_ctl_target - 1] = 0;
            if (ctl_rc == 1) {
                if (!(reply && reply_size) && ctl_buf[0])
                    out("%s%s", ctl_buf, ctl_buf[strlen(ctl_buf) - 1] == '\n' ? "" : "\n");
                return 1;
            }
            if (!quiet)
                out("cx_rcon: no reply from %s (is the server running, is rcon_password right?)\n",
                    ctl_addr[0] ? ctl_addr : "custom server");
            return 0;
        }
        g_ctl_target[0] = 0;
    }
    rcon_resolve(target, sizeof target, password, sizeof password);
    if (!parse_target(target, &ip, &port)) {
        out("cx_rcon: bad rcon_address \"%s\" in r1xo.ini\n", target);
        return 0;
    }
    if (!strchr(target, ':'))
        port = htons(28960);
    s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) {
        out("cx_rcon: no UDP socket\n");
        return 0;
    }
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof timeout);
    memset(&to, 0, sizeof to);
    to.sin_family = AF_INET;
    to.sin_addr.s_addr = ip;
    to.sin_port = port;
    _snprintf(buf, sizeof buf - 1, "\xff\xff\xff\xffrcon %s %s\n", password, line);
    buf[sizeof buf - 1] = 0;
    sent = sendto(s, buf, (int)strlen(buf), 0, (struct sockaddr *)&to, sizeof to);
    if (sent <= 0) {
        out("cx_rcon: send to %s failed (%d)\n", target, WSAGetLastError());
    } else {
        /* the server answers with one or more "print\n<text>" datagrams; stop once it has gone quiet */
        until = GetTickCount64() + first_wait_ms;
        while (GetTickCount64() < until) {
            int n = recvfrom(s, buf, sizeof buf - 1, 0, NULL, NULL);
            if (n <= 0) {
                if (got)
                    break;
                continue;
            }
            buf[n] = 0;
            if (n > 4 && !memcmp(buf, "\xff\xff\xff\xff", 4)) {
                const char *text = buf + 4;
                if (!strncmp(text, "print\n", 6))
                    text += 6;
                if (reply && reply_size) {
                    _snprintf(reply + used, reply_size - used - 1, "%s", text);
                    reply[reply_size - 1] = 0;
                    used = strlen(reply);
                } else if (*text) {
                    out("%s%s", text, text[strlen(text) - 1] == '\n' ? "" : "\n");
                }
                got = 1;
                until = GetTickCount64() + 1000;
            }
        }
        if (!got && !quiet)
            out("cx_rcon: no reply from %s (is the server running, is rcon_password right?)\n", target);
    }
    closesocket(s);
    return got;
}

/* the usual call: 3 s for the first reply */
int rcon_exec(const char *line, char *reply, size_t reply_size)
{
    return rcon_send(line, reply, reply_size, 3000, 0);
}

static DWORD WINAPI rcon_thread(LPVOID param)
{
    rcon_exec((char *)param, NULL, 0);
    free(param);
    return 0;
}

/* cx_rcon <command...>   e.g. cx_rcon map mp_seatown */
static void __cdecl cmd_cx_rcon(void)
{
    char line[1024];
    size_t len = 0;
    int i;
    HANDLE t;
    if (Cmd_Argc() < 2) {
        out("usage: cx_rcon <command>   e.g. cx_rcon map mp_seatown (server from [r1xo] rcon_address)\n");
        return;
    }
    line[0] = 0;
    for (i = 1; i < Cmd_Argc() && len < sizeof line - 2; i++) {
        _snprintf(line + len, sizeof line - len - 1, "%s%s", i > 1 ? " " : "", Cmd_Argv(i));
        line[sizeof line - 1] = 0;
        len = strlen(line);
    }
    t = CreateThread(NULL, 0, rcon_thread, _strdup(line), 0, NULL);
    if (t)
        CloseHandle(t);
}

/* ---- host shortcuts over rcon ----
 * For the player who holds the server's rcon password (the match host): the server-side commands r1-server added for
 * hosts, typed without the slot or the rcon prefix.
 *   cx_devmap <map> [gametype]   load a map with cheats on (the server's devmap); a game type is set first
 *   cx_god | cx_noclip | cx_ufo [slot]   toggle it for a player, by default yourself (server: god/noclip/ufo <slot>)
 *   cx_endgame                   end the match now (server: endgame)
 * The local client number is cg+13656 (cg = 0x1A19510[*0x7817BA8] ^ 0xFBB2C97A), valid in a match (state 10). */
static void rcon_async(const char *line)
{
    HANDLE t = CreateThread(NULL, 0, rcon_thread, _strdup(line), 0, NULL);
    if (t)
        CloseHandle(t);
}

static void strip_color_codes(char *dst, size_t n, const char *src)
{
    size_t o = 0;
    if (!n)
        return;
    while (src && *src && o + 1 < n) {
        if (src[0] == '^' && src[1] && src[1] != '^') {
            src += 2;
            continue;
        }
        if (src[0] == '^' && src[1] == '^')
            src++;
        dst[o++] = *src++;
    }
    dst[o] = 0;
}

/* 3.19: the slot of the status row that carries this player's name (r1xo.ini name=, which r1-mod gives the game);
 * blocking (an rcon round trip), so only from a worker thread. Falls back to the first active slot when name=
 * is unset or does not match (e.g. local custom/listen host in slot 0). -1 when status is empty. */
static int own_slot_from_status(void)
{
    char ini[MAX_PATH], name[64], clean[64], reply[8192], *line, *next;
    int first_slot = -1;
    r1cfg_ini_path(ini, sizeof ini);
    r1cfg_get(ini, "name", "", name, sizeof name);
    strip_color_codes(clean, sizeof clean, name);
    if (!rcon_exec("status", reply, sizeof reply))
        return -1;
    for (line = reply; line && *line; line = next) {
        const char *p = line;
        next = strchr(line, '\n');
        if (next)
            *next++ = 0;
        while (*p == ' ')
            p++;
        if (isdigit((unsigned char)*p)) {
            int slot = atoi(p);
            if (first_slot < 0)
                first_slot = slot;
            if ((name[0] && strstr(line, name)) || (clean[0] && strstr(line, clean)))
                return slot;
        }
    }
    return first_slot;
}

static int own_slot(void)
{
    if (g_engine && g_engine->build == BUILD_RETAIL_319)
        return -2; /* worked out on the worker thread (own_slot_from_status) */
    __try {
        unsigned key = *(volatile unsigned *)A(0x7817BA8u);
        unsigned cg = ((volatile unsigned *)A(0x1A19510u))[key] ^ 0xFBB2C97Au;
        int slot = *(volatile int *)(cg + 13656);
        if (*(volatile int *)A(0x1A2E7ECu) == 10 && slot >= 0 && slot < 64)
            return slot;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return -1;
}

static DWORD WINAPI toggle_by_name_thread(LPVOID param)
{
    char line[64];
    int slot = own_slot_from_status();
    if (slot < 0) {
        out("cx_%s: your name (r1xo.ini name=) is not in the server's status; give a slot: cx_%s <slot>\n",
            (char *)param, (char *)param);
    } else {
        _snprintf(line, sizeof line - 1, "%s %d", (char *)param, slot);
        line[sizeof line - 1] = 0;
        rcon_exec(line, NULL, 0);
    }
    free(param);
    return 0;
}

static void host_toggle(const char *what)
{
    char line[64];
    int slot = Cmd_Argc() >= 2 ? atoi(Cmd_Argv(1)) : own_slot();
    if (slot == -2) {
        HANDLE t = CreateThread(NULL, 0, toggle_by_name_thread, _strdup(what), 0, NULL);
        if (t)
            CloseHandle(t);
        return;
    }
    if (slot < 0) {
        out("cx_%s: not in a match (or give a player slot: cx_%s <slot>)\n", what, what);
        return;
    }
    _snprintf(line, sizeof line - 1, "%s %d", what, slot);
    line[sizeof line - 1] = 0;
    rcon_async(line);
}

static void __cdecl cmd_cx_god(void) { host_toggle("god"); }
static void __cdecl cmd_cx_noclip(void) { host_toggle("noclip"); }
static void __cdecl cmd_cx_ufo(void) { host_toggle("ufo"); }

static void __cdecl cmd_cx_endgame(void)
{
    rcon_async("endgame");
}

static int plain_name(const char *s)
{
    if (!*s || strlen(s) > 48)
        return 0;
    for (; *s; s++)
        if (!isalnum((unsigned char)*s) && *s != '_')
            return 0;
    return 1;
}

static DWORD WINAPI devmap_thread(LPVOID param)
{
    char *args = (char *)param, *type = strchr(args, ' '), line[96];
    if (type) {
        *type++ = 0;
        _snprintf(line, sizeof line - 1, "set g_gametype %s", type);
        line[sizeof line - 1] = 0;
        if (!rcon_exec(line, NULL, 0)) {
            free(param);
            return 0;
        }
    }
    _snprintf(line, sizeof line - 1, "devmap %s", args);
    line[sizeof line - 1] = 0;
    /* devmap loads the map before it returns and prints nothing, so there is no reply to wait for; the questions
     * below queue behind it and are answered once the server is back, up to 40 s later */
    rcon_send(line, NULL, 0, 500, 1);
    {
        char map[256], cheats[256];
        const char *v; /* args holds just the map name here: the game type was split off above */
        if (rcon_send("mapname", map, sizeof map, 40000, 1) && rcon_send("sv_cheats", cheats, sizeof cheats, 5000, 1)) {
            v = strstr(cheats, "is: \"");
            out("cx_devmap: the server is on %s now, sv_cheats %c (%s)\n",
                strstr(map, args) ? args : "another map", v ? v[5] : '?',
                v && v[5] == '1' ? "cheats on: the strafe bar and debug collision draw" : "cheats are OFF");
        } else
            out("cx_devmap: sent, but the server did not answer within 40 s (loading a map, or not running)\n");
    }
    free(param);
    return 0;
}

static void __cdecl cmd_cx_devmap(void)
{
    char args[112];
    HANDLE t;
    if (Cmd_Argc() < 2 || !plain_name(Cmd_Argv(1)) || (Cmd_Argc() >= 3 && !plain_name(Cmd_Argv(2)))) {
        out("usage: cx_devmap <map> [gametype]   e.g. cx_devmap mp_rust_long dm (cheats on; needs the rcon password)\n");
        return;
    }
    _snprintf(args, sizeof args - 1, Cmd_Argc() >= 3 ? "%s %s" : "%s", Cmd_Argv(1), Cmd_Argc() >= 3 ? Cmd_Argv(2) : "");
    args[sizeof args - 1] = 0;
    t = CreateThread(NULL, 0, devmap_thread, _strdup(args), 0, NULL);
    if (t)
        CloseHandle(t);
}

/* ---- devmap: a private match with cheats, started from the console (IW4x style) ----
 *   devmap <map> [gametype]   starts your own private server if it is not running, loads the map on it with
 *                             sv_cheats 1 and joins it. Run again to change the map or mode on the same server.
 *   cx_stopserver             stops that server (it also stops when the game closes)
 * private_bind= (default 127.0.0.1) is the address it listens on, the fifth launcher argument: your VPN address
 * (Hamachi, Tailscale, Evolve) or 0.0.0.0 lets friends join with `cx_match <your vpn ip> <port>`; the rcon password
 * is then random per session. The server is whatever [r1xo] private_server= in r1xo.ini points to: a launcher called as
 *   <launcher> <port> <map> <gametype> <rcon password>
 * that starts a dedicated server on 127.0.0.1:<port> (private_port=, default 28970), not listed with any master,
 * and returns at once (tools\dev\private_match.cmd is the template). Its process tree is tied to a job object, so
 * it ends with the game. The joining goes through a room started by the client (room.create, then the backend answers Ready) and
 * the local backend, which finds the server in <backend_dir>\private_server.txt. */
static HANDLE g_job;

static int private_port(void)
{
    char ini[MAX_PATH];
    int port;
    r1cfg_ini_path(ini, sizeof ini);
    port = (int)r1cfg_int(ini, "private_port", 28970);
    return port > 1024 && port < 65535 ? port : 28970;
}

/* the quoted value of a dvar query reply: "name" is: "value^7" ... */
static int reply_value(const char *reply, char *out, size_t n)
{
    const char *v = strstr(reply, "is: \"");
    size_t i = 0;
    out[0] = 0;
    if (!v)
        return 0;
    for (v += 5; *v && *v != '"' && *v != '^' && i < n - 1; v++)
        out[i++] = *v;
    out[i] = 0;
    return 1;
}

/* The server launcher `devmap` and `host` start: [r1xo] private_server= in r1xo.ini when set; else
 * start-server.ps1 or server\start-server.ps1 one folder above the game. kind: 0 = positional contract
 * (<port> <map> <gametype> <rcon> [bind] [master|-] [join password|-] [map|devmap]),
 * 1 = start-server.ps1 (named PowerShell parameters, auto-selected for *.ps1). */
static int is_ps1_path(const char *path)
{
    size_t len = strlen(path);
    return len >= 4 && _stricmp(path + len - 4, ".ps1") == 0;
}

static int find_server_launcher(char *out, size_t n, int *kind)
{
    char ini[MAX_PATH], path[MAX_PATH], dir[MAX_PATH], *slash;
    size_t len;
    r1cfg_ini_path(ini, sizeof ini);
    r1cfg_get(ini, "private_server", "", path, sizeof path);
    cfgpath_resolve(g_dir, path, sizeof path);
    if (path[0] && GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) {
        _snprintf(out, n - 1, "%s", path), out[n - 1] = 0;
        *kind = is_ps1_path(path) ? 1 : 0;
        return 1;
    }
    /* g_dir ends with a backslash: its parent */
    _snprintf(dir, sizeof dir - 1, "%s", g_dir);
    dir[sizeof dir - 1] = 0;
    len = strlen(dir);
    if (len && dir[len - 1] == '\\')
        dir[len - 1] = 0;
    if ((slash = strrchr(dir, '\\')) != NULL) {
        static const char *const rels[] = { "start-server.ps1", "server\\start-server.ps1" };
        size_t i;
        *slash = 0;
        for (i = 0; i < sizeof(rels) / sizeof(rels[0]); i++) {
            _snprintf(path, sizeof path - 1, "%s\\%s", dir, rels[i]);
            path[sizeof path - 1] = 0;
            if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) {
                _snprintf(out, n - 1, "%s", path), out[n - 1] = 0;
                *kind = 1;
                return 1;
            }
        }
    }
    return 0;
}

/* plain argument for the launcher command line (no quotes, spaces or shell characters) */
static int plain_arg(const char *s)
{
    return s && *s && strlen(s) < 64 &&
           strspn(s, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-.:") == strlen(s);
}

/* bind / master / joinpw NULL: devmap's defaults (private_bind from r1xo.ini, no master, no join password).
 * cheats: 1 = devmap (sv_cheats 1), 0 = map. The rcon password is random per session unless the server stays on
 * 127.0.0.1 for a devmap. */
static int start_private_server_opts(int port, const char *map, const char *type, const char *bind_in,
                                     const char *master, const char *joinpw, int cheats)
{
    char ini[MAX_PATH], launcher[MAX_PATH], password[64], bind[48], cmd[1400];
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    int kind = 0;
    r1cfg_ini_path(ini, sizeof ini);
    if (!find_server_launcher(launcher, sizeof launcher, &kind)) {
        out("^1%s: no server launcher found: set net_private_server=<path\\to\\start-server.ps1> in r1xo.ini\n",
            cheats ? "devmap" : "host");
        return 0;
    }
    r1cfg_get(ini, "rcon_password", "r1modlocal", password, sizeof password);
    if (bind_in)
        _snprintf(bind, sizeof bind - 1, "%s", bind_in), bind[sizeof bind - 1] = 0;
    else
        r1cfg_get(ini, "private_bind", "127.0.0.1", bind, sizeof bind);
    if (strcmp(bind, "127.0.0.1") || !cheats) {
        /* open to a VPN or the internet, or a hosted match: this session gets its own rcon password */
        _snprintf(password, sizeof password - 1, "r1p%08lx%08lx", GetTickCount() * 2654435761u,
                  GetCurrentProcessId() * 40503u ^ (unsigned long)GetTickCount64());
        _snprintf(g_password_override, sizeof g_password_override - 1, "%s", password);
    } else
        g_password_override[0] = 0;
    if (!plain_arg(map) || !plain_arg(type) || !plain_arg(bind) || (master && *master && !plain_arg(master)) ||
        (joinpw && *joinpw && !plain_arg(joinpw))) {
        out("^1%s: map, mode, bind address, master and join password may hold only letters, digits and _-.:\n",
            cheats ? "devmap" : "host");
        return 0;
    }
    if (!g_job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION li;
        g_job = CreateJobObjectA(NULL, NULL);
        if (g_job) {
            memset(&li, 0, sizeof li);
            li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            SetInformationJobObject(g_job, JobObjectExtendedLimitInformation, &li, sizeof li);
        }
    }
    if (kind == 1)
        _snprintf(cmd, sizeof cmd - 1, "powershell.exe -NoProfile -ExecutionPolicy Bypass -File \"%s\" -Port %d -Map %s "
                  "-Gametype %s -Rcon %s -BindIp %s -Master \"%s\" %s%s %s -Hidden", launcher, port, map, type, password,
                  bind, master && *master ? master : "", joinpw && *joinpw ? "-JoinPassword " : "",
                  joinpw && *joinpw ? joinpw : "", cheats ? "-Cheats" : "");
    else
        _snprintf(cmd, sizeof cmd - 1, "cmd.exe /c \"\"%s\" %d %s %s %s %s %s %s %s\"", launcher, port, map, type,
                  password, bind, master && *master ? master : "-", joinpw && *joinpw ? joinpw : "-",
                  cheats ? "devmap" : "map");
    cmd[sizeof cmd - 1] = 0;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED, NULL, NULL, &si, &pi)) {
        out("^1%s: cannot start %s (%lu)\n", cheats ? "devmap" : "host", launcher, GetLastError());
        SecureZeroMemory(cmd, sizeof cmd);
        return 0;
    }
    SecureZeroMemory(cmd, sizeof cmd);
    if (g_job)
        AssignProcessToJobObject(g_job, pi.hProcess); /* the server it starts stays in the job */
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    out("%s: server launcher %s\n", cheats ? "devmap" : "host", launcher);
    return 1;
}

static int start_private_server(int port, const char *map, const char *type)
{
    return start_private_server_opts(port, map, type, NULL, NULL, NULL, 1);
}

/* 3.19 room start: sub_5C7D70 / sub_5C8150 call sub_5C7C70 (fastcall map, gametype), which preloads the map and the
 * mode's common_gametype_* zone and sets byte_76446A4 so the gamestate skips its own zone load. A `devmap` room
 * names no mode (crc 0) and the room's default map, so it preloaded no common_gametype_mp: composed guns numbered
 * from 1136 against the server's 1224 (error 181), and the backend moved the server to the room's map. While a
 * devmap room starts, the preload gets the devmap's map and mode instead. */
#define VA_PRELOAD       0x5C7C70u
#define VA_PRELOAD_ROOM1 0x5C7E63u /* in sub_5C7D70 */
#define VA_PRELOAD_ROOM2 0x5C82A9u /* in sub_5C8150 */
typedef int(__fastcall *preload_fn)(const char *map, const char *gametype);
static preload_fn g_orig_preload;
static char g_devmap_map[64], g_devmap_type[32];
static volatile ULONGLONG g_devmap_until; /* the devmap room's start is expected before this tick */
static volatile ULONGLONG g_devmap_keep_until; /* its gamestate is expected before this tick */
static const char *g_devmap_gt = "common_gametype_mp";

static int __fastcall preload_hook(const char *map, const char *gametype)
{
    ULONGLONG until = g_devmap_until;
    if (until && GetTickCount64() < until) {
        g_devmap_until = 0;
        out("devmap: room preload %s / %s -> %s / %s\n", map ? map : "", gametype ? gametype : "", g_devmap_map,
            g_devmap_type);
        map = g_devmap_map;
        gametype = g_devmap_type;
    }
    return g_orig_preload(map, gametype);
}

static void devmap_expect_room(const char *map, const char *type)
{
    rcon_expect_room(map, type);
}

/* The next room start (within 90 s) preloads map / type instead of the room's own choice: a room made without the menu
 * (devmap's, cx_room's) names its default map and no mode. Used by devmap and cx_ready <map> <mode>. */
void rcon_expect_room(const char *map, const char *type)
{
    g_devmap_until = 0;
    MemoryBarrier();
    _snprintf(g_devmap_map, sizeof g_devmap_map - 1, "%s", map);
    _snprintf(g_devmap_type, sizeof g_devmap_type - 1, "%s", type);
    MemoryBarrier();
    g_devmap_until = GetTickCount64() + 90000;
}

#define VA_ZONE_LOADED 0x49F180u /* cdecl bool (const char *zone) */

static int zone_is_loaded(const char *zone)
{
    int r = 0;
    __try {
        r = ((char(__cdecl *)(const char *))A(VA_ZONE_LOADED))(zone) != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        r = 0;
    }
    return r;
}

/* The devmap room's own start does not preload (it names no mode): the join then loads no common_gametype_mp
 * before the gamestate and numbers composed guns from 1136 (error 181). The engine's `preloadmap <map> <gametype>`
 * (sub_470750) does what a room start does: loads the map and the mode's zones and marks them preloaded. Waits
 * until both zones are in, so the join cannot overtake the load. */
int rcon_preload_keep(const char *map, const char *mode);
static int devmap_preload(const char *map, const char *mode)
{
    return rcon_preload_keep(map, mode);
}

/* Match retail 3.19 sub_484370 gametype zone names so preload wait does not
 * spin 30s waiting for common_gametype_mp on zarena/zm/coop/dmz joins. */
static const char *gametype_zone_for_mode(const char *mode, const char *map)
{
    if (!mode) return "common_gametype_mp";
    if (!strcmp(mode, "zm")) return "common_gametype_zm";
    if (!strcmp(mode, "zarena")) return "common_gametype_zombie_arena";
    if (!strcmp(mode, "survival")) return "common_gametype_survival";
    if (!strcmp(mode, "coop"))
        return (map && !strncmp(map, "coop_survival", 13))
            ? "common_gametype_survival" : "common_gametype_coop";
    if (!strcmp(mode, "dmz") || !strcmp(mode, "tdmz")) return "common_gametype_dmz";
    if (!strcmp(mode, "zhunt")) return "common_gametype_zombie_hunter";
    if (!strcmp(mode, "zsurv")) return "common_gametype_zombie_survival";
    if (!strcmp(mode, "zchamp")) return "common_gametype_zombie_champions";
    if (!strcmp(mode, "td")) return "common_gametype_td";
    if (!strcmp(mode, "hostage")) return "common_gametype_hostage";
    if (!strcmp(mode, "asym") || !strcmp(mode, "borg")) return "common_gametype_asym";
    if (!strcmp(mode, "clash")) return "common_gametype_clash";
    if (!strcmp(mode, "spy")) return "common_gametype_spy";
    return "common_gametype_mp";
}

/* Also used by cx_match (server browser joins): preload, wait for the zones, and keep the preload through the join's
 * gamestate. Call from a worker thread. */
int rcon_preload_keep(const char *map, const char *mode)
{
    char line[160];
    _snprintf(g_devmap_map, sizeof g_devmap_map - 1, "%s", map);
    const char *gt = gametype_zone_for_mode(mode, map);
    ULONGLONG until;
    _snprintf(line, sizeof line - 1, "preloadmap %s %s\n", map, mode);
    line[sizeof line - 1] = 0;
    Cbuf_AddText(line);
    for (until = GetTickCount64() + 30000; GetTickCount64() < until; Sleep(250))
        if (zone_is_loaded(map) && zone_is_loaded(gt))
            break;
    out("devmap: preloaded %s / %s (%s %s, %s %s)\n", map, mode, map, zone_is_loaded(map) ? "loaded" : "NOT loaded", gt,
        zone_is_loaded(gt) ? "loaded" : "NOT loaded");
    if (zone_is_loaded(map) && zone_is_loaded(gt)) {
        g_devmap_keep_until = 0;
        MemoryBarrier();
        g_devmap_gt = gt;
        MemoryBarrier();
        g_devmap_keep_until = GetTickCount64() + 120000;
        return 1;
    }
    return 0;
}

/* preloadmap sets the "preloaded" flag byte_76446A4, but CL_ConnectToHost (0x470360) clears it again when the join
 * starts. CL_ParseGamestate (sub_473260) then builds the net-const tables (sub_473180) from the preloaded zones, and
 * with the flag clear sub_5C0310 -> sub_515340 loads the zones once more (sub_49E600) before the weapon check
 * (sub_453760 -> sub_59B560): the tables point into the old zone memory, and weapon slot 1136 read a sound string
 * ("181 sound_dogstep_run_default... 0 1136", live 2026-11-19). The party connect (sub_5C8150) sets the flag after
 * connecting; for the devmap join it is set again here, at the gamestate, while the preloaded zones are still in. */
#define VA_PRELOADED 0x76446A4u

#define VA_GS_SITE    0x473523u /* CL_ParseGamestate (sub_473260): call sub_5C0310 (fastcall local client) */
#define VA_GS_LOAD    0x5C0310u
#define VA_CS_OFFSETS 0xC86DD28u /* gamestate configstring offsets; [0] = serverinfo */
#define VA_CS_POOL    0xC87A48Cu
typedef int(__fastcall *gs_load_fn)(int local_client);
static gs_load_fn g_orig_gs_load;

/* serverinfo's mapname (configstring 0, parsed by now) equals the devmap's */
static int gamestate_is_devmap(void)
{
    char info[1024], key[80];
    const char *v;
    size_t n = strlen(g_devmap_map);
    info[0] = 0;
    __try {
        lstrcpynA(info, (const char *)A(VA_CS_POOL) + ((const unsigned *)A(VA_CS_OFFSETS))[0], sizeof info);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    _snprintf(key, sizeof key - 1, "\\mapname\\%s", g_devmap_map);
    key[sizeof key - 1] = 0;
    v = strstr(info, key);
    return v && (v[9 + n] == 0 || v[9 + n] == '\\'); /* "\mapname\" is 9 characters */
}

static int __fastcall gs_load_hook(int local_client)
{
    ULONGLONG until = g_devmap_keep_until;
    if (until) {
        if (GetTickCount64() >= until)
            g_devmap_keep_until = 0;
        else if (!gamestate_is_devmap()) {
            /* the server is on another map than the one preloaded (rotation, or a second join): keeping the flag
             * would pair the preloaded zones with a foreign gamestate. Drop the keep; the join loads its own. */
            g_devmap_keep_until = 0;
            out("devmap: the gamestate is not for the preloaded %s; the preload is not kept (join loads its own zones)\n",
                g_devmap_map);
        } else {
            g_devmap_keep_until = 0;
            if (*(volatile char *)A(VA_PRELOADED))
                out("devmap: the gamestate keeps the preload (flag already set)\n");
            else if (zone_is_loaded(g_devmap_map) && zone_is_loaded(g_devmap_gt)) {
                *(volatile char *)A(VA_PRELOADED) = 1;
                out("devmap: the gamestate keeps the preloaded %s / %s zones\n", g_devmap_map, g_devmap_gt);
            } else
                out("devmap: the preloaded zones are gone (%s %d, %s %d); the join loads them itself\n", g_devmap_map,
                    zone_is_loaded(g_devmap_map), g_devmap_gt, zone_is_loaded(g_devmap_gt));
        }
    }
    return g_orig_gs_load(local_client);
}

/* private_server.txt makes the backend start every room on the devmap server (auto-Ready, prepare_server). It used to
 * outlive the devmap: a later cx_match room then joined 28970 while cx_match's own StartGame went to the real target
 * (two joins at once: error 181, CANTJOINSESSION, WIN_MAPBSP_ERROR; 2026-11-20). It is removed by every join that is
 * not a devmap, and by cx_stopserver. */
void rcon_forget_private(void)
{
    char ini[MAX_PATH], dir[MAX_PATH], file[MAX_PATH];
    r1cfg_ini_path(ini, sizeof ini);
    r1cfg_get(ini, "backend_dir", "", dir, sizeof dir);
    if (!dir[0])
        GetEnvironmentVariableA("R1MOD_BACKEND_DIR", dir, sizeof dir);
    cfgpath_resolve(g_dir, dir, sizeof dir);
    if (!dir[0])
        return;
    _snprintf(file, sizeof file - 1, "%s%sprivate_server.txt", dir, dir[strlen(dir) - 1] != '\\' ? "\\" : "");
    file[sizeof file - 1] = 0;
    if (DeleteFileA(file))
        out(BRAND_LOG_PREFIX "removed the stale devmap override (private_server.txt)\n");
}

/* An older backend without the control channel reads the devmap server from private_server.txt. */
static int write_private_file(int port, const char *password, const char *map, const char *mode)
{
    char ini[MAX_PATH], dir[MAX_PATH], file[MAX_PATH];
    FILE *f;
    r1cfg_ini_path(ini, sizeof ini);
    r1cfg_get(ini, "backend_dir", "", dir, sizeof dir);
    if (!dir[0])
        GetEnvironmentVariableA("R1MOD_BACKEND_DIR", dir, sizeof dir);
    cfgpath_resolve(g_dir, dir, sizeof dir);
    _snprintf(file, sizeof file - 1, "%s%sprivate_server.txt", dir, dir[0] && dir[strlen(dir) - 1] != '\\' ? "\\" : "");
    file[sizeof file - 1] = 0;
    f = fopen(file, "wb");
    if (!f) {
        out("^1devmap: cannot write %s (backend_dir in r1xo.ini)\n", file);
        return 0;
    }
    /* map and mode too: the backend keeps the server on them rather than the room's default map */
    fprintf(f, "127.0.0.1 %d %s %s %s\n", port, password[0] ? password : "-", map, mode);
    fclose(f);
    out("devmap: no control channel on 127.0.0.1:%d; fell back to private_server.txt\n", backend_ctl_port());
    return 1;
}

static int rcon_reply_rejected(const char *reply)
{
    if (!reply || !*reply)
        return 0;
    return strstr(reply, "Bad rcon") != NULL || strstr(reply, "Invalid password") != NULL ||
           strstr(reply, "No rconpassword") != NULL;
}

static volatile LONG g_private_busy;

/* Join this game's private server through the room's own start, not cx_match: the start preloads the map's zones,
 * which cx_match's direct StartGame does not (error 181, 1136 / 1224). The backend sends the room to the private
 * server with its rcon password: told over the control channel (host_private, backend_ctl.c), or, for an older
 * backend, in private_server.txt next to startgame.trigger. cheats: the backend reloads maps with devmap (1) or map (0).
 * joinpw: the server's r1_joinPassword, for the backend's getmatchkey. */
static int private_join(const char *who, int port, const char *map, const char *mode, const char *rcon,
                        const char *joinpw, int cheats)
{
    char json[600], jpw[160], jjoin[160];
    struct ctl_req *req;
    match_set_last_target("127.0.0.1", port);
    ctl_json_str(jpw, sizeof jpw, rcon);
    ctl_json_str(jjoin, sizeof jjoin, joinpw ? joinpw : "");
    _snprintf(json, sizeof json - 1, "{\"op\": \"host_private\", \"host\": \"127.0.0.1\", \"port\": %d, "
              "\"rcon_password\": \"%s\", \"join_password\": \"%s\", \"cheats\": %s, \"map\": \"%s\", \"mode\": \"%s\"}",
              port, jpw, jjoin, cheats ? "true" : "false", map, mode);
    json[sizeof json - 1] = 0;
    req = ctl_open(who, json);
    SecureZeroMemory(json, sizeof json);
    SecureZeroMemory(jpw, sizeof jpw);
    SecureZeroMemory(jjoin, sizeof jjoin);
    if (req) {
        char state[32];
        if (ctl_wait(req, "queued", 3000, state, sizeof state) != 1) {
            out("^1%s: the backend did not take the private server (last state '%s')\n", who, state);
            ctl_close(req);
            return 0;
        }
        ctl_close(req); /* its reader keeps printing prepared / pushed */
    } else if (!write_private_file(port, rcon, map, mode)) {
        return 0;
    }
    if (g_orig_preload)
        devmap_expect_room(map, mode);
    out("%s: %s is up on the private server%s, starting the room\n", who, map, cheats ? " (sv_cheats 1)" : "");
    if (!match_leave_match(who))
        return 0;
    if (!match_room_leave(who))
        return 0;
    if (g_orig_preload && !devmap_preload(map, mode)) {
        out("^1%s: step 'preload' timed out: the %s zones did not load in 30 s\n", who, map);
        return 0;
    }
    if (!match_room_create(who))
        return 0;
    out("%s: room created; the backend starts it on the private server (press Start in the room if it does not)\n", who);
    return 1;
}

static DWORD WINAPI private_devmap_thread(LPVOID param)
{
    char *args = (char *)param, *type = strchr(args, ' '), reply[512], cur_map[64], ini[MAX_PATH], pw[64];
    const char *mode;
    int port = private_port(), alive = 0;
    ULONGLONG until;
    if (type)
        *type++ = 0;
    mode = (type && *type) ? type : "war";
    /* Always disconnect cleanly before replacing any running server on the private port so the client does not
     * stall on a dying match or fail room.create / preload. */
    if (!match_leave_match("devmap"))
        goto done;
    if (g_engine && g_engine->build == BUILD_RETAIL_319 && listen_is_available()) {
        int lport = listen_port();
        r1cfg_ini_path(ini, sizeof ini);
        r1cfg_get(ini, "rcon_password", "r1modlocal", pw, sizeof pw);
        _snprintf(g_target_override, sizeof g_target_override - 1, "127.0.0.1:%d", lport);
        g_target_override[sizeof g_target_override - 1] = 0;
        _snprintf(g_password_override, sizeof g_password_override - 1, "%s", pw);
        g_password_override[sizeof g_password_override - 1] = 0;
        out("devmap: spawning %s %s on in-process listen server (:%d)...\n", args, mode, lport);
        if (!listen_spawn_blocking(args, mode, 1, pw, NULL, NULL, 60000)) {
            out("^1devmap: in-process listen server did not start %s within 60 s\n", args);
            goto done;
        }
        private_join("devmap", lport, args, mode, pw, NULL, 1);
        goto done;
    }
    g_password_override[0] = 0;
    _snprintf(g_target_override, sizeof g_target_override - 1, "127.0.0.1:%d", port);
    g_target_override[sizeof g_target_override - 1] = 0;
    /* Override any currently running server on the private port (28970) rather than mutating it over RCON:
     * a fresh start guarantees clean codol_sessionMap, composed-weapon state, sv_cheats 1, and matching rcon_password. */
    if (g_job) {
        TerminateJobObject(g_job, 0);
        CloseHandle(g_job);
        g_job = NULL;
        out("devmap: stopped the previous server on port %d\n", port);
        Sleep(500);
    } else if (rcon_send("mapname", reply, sizeof reply, 800, 1)) {
        if (!rcon_reply_rejected(reply)) {
            out("devmap: shutting down the running server on port %d...\n", port);
            rcon_send("quit", NULL, 0, 500, 1);
            for (until = GetTickCount64() + 3000; GetTickCount64() < until; Sleep(200))
                if (!rcon_send("mapname", reply, sizeof reply, 300, 1))
                    break;
        } else {
            out("devmap: replacing existing server on port %d (different rcon password)\n", port);
        }
    }
    out("devmap: starting the private server on port %d (%s %s)...\n", port, args, mode);
    if (!start_private_server(port, args, mode))
        goto done;
    for (until = GetTickCount64() + 120000; !alive && GetTickCount64() < until;) {
        reply[0] = 0;
        if (rcon_send("mapname", reply, sizeof reply, 1500, 1) && !rcon_reply_rejected(reply))
            alive = 1;
    }
    cur_map[0] = 0;
    if (!alive || !reply_value(reply, cur_map, sizeof cur_map) || strcmp(cur_map, args)) {
        out("^1devmap: the private server is not on %s within 2 minutes (see its qconsole.log)\n", args);
        goto done;
    }
    r1cfg_ini_path(ini, sizeof ini);
    r1cfg_get(ini, "rcon_password", "r1modlocal", pw, sizeof pw);
    private_join("devmap", port, args, mode, g_password_override[0] ? g_password_override : pw, NULL, 1);
done:
    free(param);
    InterlockedExchange(&g_private_busy, 0);
    return 0;
}

/* ---- host <map> [mode] [public] [password]: a match on your own server, listed in the browser ----
 * Starts the server launcher (find_server_launcher) on private_port (28970) with `map` (no cheats), a random rcon
 * password and the given join password (r1_joinPassword; none = anyone may join), lists it with the master in
 * r1xo.ini (master=, default R1_DEFAULT_MASTER; a loopback value starts the bundled master), and joins it. public: binds 0.0.0.0 so players
 * outside this PC can reach it, and asks the master whether they can (its reachability probe, `getreach`). A server
 * this game started before (devmap or host) is stopped first. */
struct host_args {
    char map[64], mode[32], joinpw[64];
    int pub;
};

static void master_address(char *out, size_t n)
{
    char ini[MAX_PATH];
    r1cfg_ini_path(ini, sizeof ini);
    r1cfg_get(ini, "master", R1_DEFAULT_MASTER, out, (DWORD)n);
}

/* the master's verdict on ip:port (its own view of this PC's address): reachable / unreachable / probing / unknown */
static int master_getreach(int port, char *state, size_t n, char *seen_as, size_t seen_n)
{
    char master[128], req[48], reply[256];
    unsigned ip;
    unsigned short mport;
    struct sockaddr_in to;
    SOCKET s;
    DWORD timeout = 1500;
    int got;
    state[0] = seen_as[0] = 0;
    master_address(master, sizeof master);
    if (!parse_target(master, &ip, &mport))
        return 0;
    if (!strchr(master, ':'))
        mport = htons(R1_DEFAULT_MASTER_PORT);
    if ((s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP)) == INVALID_SOCKET)
        return 0;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof timeout);
    memset(&to, 0, sizeof to);
    to.sin_family = AF_INET;
    to.sin_addr.s_addr = ip;
    to.sin_port = mport;
    got = _snprintf(req, sizeof req - 1, "\xff\xff\xff\xffgetreach %d", port);
    sendto(s, req, got, 0, (struct sockaddr *)&to, sizeof to);
    got = recvfrom(s, reply, sizeof reply - 1, 0, NULL, NULL);
    closesocket(s);
    if (got <= 4)
        return 0;
    reply[got] = 0;
    if (strncmp(reply + 4, "reachResponse ", 14))
        return 0;
    if (sscanf(reply + 18, "%47s %31s", seen_as, state) != 2)
        return 0;
    (void)n;
    (void)seen_n;
    return 1;
}

static DWORD WINAPI host_thread(LPVOID param)
{
    struct host_args *h = (struct host_args *)param;
    char master[128], reply[512], cur[64], ini[MAX_PATH], bind[48];
    int port = private_port(), alive = 0;
    ULONGLONG until;
    r1cfg_ini_path(ini, sizeof ini);
    if (h->pub)
        _snprintf(bind, sizeof bind - 1, "0.0.0.0");
    else
        r1cfg_get(ini, "private_bind", "127.0.0.1", bind, sizeof bind);
    bind[sizeof bind - 1] = 0;
    master_address(master, sizeof master);
    if (!match_leave_match("host"))
        goto done;
    if (g_engine && g_engine->build == BUILD_RETAIL_319 && !h->pub && listen_is_available()) {
        int lport = listen_port();
        char pw[64];
        r1cfg_get(ini, "rcon_password", "r1modlocal", pw, sizeof pw);
        _snprintf(g_target_override, sizeof g_target_override - 1, "127.0.0.1:%d", lport);
        g_target_override[sizeof g_target_override - 1] = 0;
        _snprintf(g_password_override, sizeof g_password_override - 1, "%s", pw);
        g_password_override[sizeof g_password_override - 1] = 0;
        out("host: spawning %s %s on in-process listen server (:%d)...\n", h->map, h->mode, lport);
        if (!listen_spawn_blocking(h->map, h->mode, 0, pw, h->joinpw, NULL, 60000)) {
            out("^1host: in-process listen server did not start %s within 60 s\n", h->map);
            goto done;
        }
        private_join("host", lport, h->map, h->mode, pw, h->joinpw, 0);
        goto done;
    }
    if (g_job) {
        /* one server per game: the earlier devmap / host one goes */
        TerminateJobObject(g_job, 0);
        CloseHandle(g_job);
        g_job = NULL;
        out("host: stopped the server this game started before\n");
        Sleep(500); /* its UDP port must be free before the new server binds it */
    }
    _snprintf(g_target_override, sizeof g_target_override - 1, "127.0.0.1:%d", port);
    out("host: starting %s %s on %s:%d (listed with the master %s)%s...\n", h->map, h->mode, bind, port, master,
        h->joinpw[0] ? ", join password set" : "");
    if (!start_private_server_opts(port, h->map, h->mode, bind, master, h->joinpw, 0))
        goto done;
    for (until = GetTickCount64() + 120000; !alive && GetTickCount64() < until;) {
        reply[0] = 0;
        if (rcon_send("mapname", reply, sizeof reply, 1500, 1) && !rcon_reply_rejected(reply))
            alive = 1;
    }
    cur[0] = 0;
    if (!alive || !reply_value(reply, cur, sizeof cur) || strcmp(cur, h->map)) {
        out("^1host: step 'server start' failed: the server did not answer on %s within 2 minutes (its qconsole.log "
            "says why)\n", h->map);
        goto done;
    }
    out("^2host: %s %s is up on port %d. Join password: %s. rcon password: %s\n", h->map, h->mode, port,
        h->joinpw[0] ? h->joinpw : "none (anyone may join)", g_password_override);
    out("host: other players join from the server browser (F6) or with: cx_match <your address> %d%s\n", port,
        h->joinpw[0] ? " <join password>" : "");
    if (h->pub) {
        char state[32], seen[48];
        int asked = 0;
        state[0] = 0;
        /* the server heartbeats when its map starts; the master probes it from another port within seconds */
        for (until = GetTickCount64() + 30000; GetTickCount64() < until; Sleep(2000)) {
            if (master_getreach(port, state, sizeof state, seen, sizeof seen)) {
                asked = 1;
                if (strcmp(state, "probing") && strcmp(state, "unknown"))
                    break;
            }
        }
        if (!asked)
            out("^1host: the master %s did not answer getreach (an older master?): reachability unknown\n", master);
        else if (!strcmp(state, "reachable"))
            out("^2host: reachable from outside: the master reached %s from another port\n", seen);
        else if (!strcmp(state, "unreachable"))
            out("^1host: NOT reachable from outside at %s: open / forward UDP port %d to this PC (router, Windows "
                "firewall), or use a VPN address\n", seen, port);
        else
            out("^3host: reachability not known yet (%s at %s); the master has not listed the server\n", state, seen);
    }
    private_join("host", port, h->map, h->mode, g_password_override, h->joinpw, 0);
done:
    SecureZeroMemory(h, sizeof *h);
    free(h);
    InterlockedExchange(&g_private_busy, 0);
    return 0;
}

static void __cdecl cmd_host(void)
{
    struct host_args *h;
    int i;
    HANDLE t;
    if (Cmd_Argc() < 2 || !plain_name(Cmd_Argv(1))) {
        out("usage: host <map> [mode] [public] [password]   e.g. host mp_nuked war public secret\n"
            "  starts your own server on port %d, lists it in the server browser and joins it; public = reachable from "
            "the internet (UDP %d forwarded); password = the join password\n", private_port(), private_port());
        return;
    }
    if (InterlockedCompareExchange(&g_private_busy, 1, 0) != 0) {
        out("^1host: a private server start is already running\n");
        return;
    }
    h = (struct host_args *)calloc(1, sizeof *h);
    if (!h) {
        InterlockedExchange(&g_private_busy, 0);
        return;
    }
    _snprintf(h->map, sizeof h->map - 1, "%s", Cmd_Argv(1));
    _snprintf(h->mode, sizeof h->mode - 1, "war");
    for (i = 2; i < Cmd_Argc(); i++) {
        const char *a = Cmd_Argv(i);
        if (!_stricmp(a, "public"))
            h->pub = 1;
        else if (i == 2 && plain_name(a))
            _snprintf(h->mode, sizeof h->mode - 1, "%s", a);
        else
            _snprintf(h->joinpw, sizeof h->joinpw - 1, "%s", a);
    }
    if (h->joinpw[0] && !plain_arg(h->joinpw)) {
        out("^1host: the join password may hold only letters, digits and _-.:\n");
        free(h);
        InterlockedExchange(&g_private_busy, 0);
        return;
    }
    t = CreateThread(NULL, 0, host_thread, h, 0, NULL);
    if (t)
        CloseHandle(t);
    else {
        free(h);
        InterlockedExchange(&g_private_busy, 0);
    }
}

static void __cdecl cmd_devmap(void)
{
    char args[112], *copy;
    HANDLE t;
    if (Cmd_Argc() < 2 || !plain_name(Cmd_Argv(1)) || (Cmd_Argc() >= 3 && !plain_name(Cmd_Argv(2)))) {
        out("usage: devmap <map> [gametype]   e.g. devmap mp_nuked war (your own private server with sv_cheats 1)\n");
        return;
    }
    if (InterlockedCompareExchange(&g_private_busy, 1, 0) != 0) {
        out("^1devmap: a private server start is already running\n");
        return;
    }
    _snprintf(args, sizeof args - 1, Cmd_Argc() >= 3 ? "%s %s" : "%s", Cmd_Argv(1), Cmd_Argc() >= 3 ? Cmd_Argv(2) : "");
    args[sizeof args - 1] = 0;
    copy = _strdup(args);
    if (!copy) {
        InterlockedExchange(&g_private_busy, 0);
        return;
    }
    t = CreateThread(NULL, 0, private_devmap_thread, copy, 0, NULL);
    if (t)
        CloseHandle(t);
    else {
        free(copy);
        InterlockedExchange(&g_private_busy, 0);
    }
}

/* ---- map <map> [mode]: a private match on a server of your own (IW4x's `map`) ----
 * No cheats and not listed. The backend (game_server_319=auto, backend custom_server.py) starts a server for the
 * match on custom_game_port (28971) and stops it once nobody is on it; this game makes the room, preloads the map's
 * zones and the backend readies the room. devmap = the same with sv_cheats 1, host = listed in the server browser. */
struct map_args {
    char map[64], mode[32];
};

static DWORD WINAPI map_thread(LPVOID param)
{
    struct map_args *a = (struct map_args *)param;
    char json[256], state[32];
    struct ctl_req *req;
    /* Clear any stale devmap/host direct-UDP override so cx_rcon routes via
     * backend control.py to the custom/listen server with its session password. */
    g_target_override[0] = 0;
    g_password_override[0] = 0;
    _snprintf(json, sizeof json - 1, "{\"op\": \"custom_game\", \"map\": \"%s\", \"mode\": \"%s\"}", a->map, a->mode);
    json[sizeof json - 1] = 0;
    req = ctl_open("map", json);
    if (!req) {
        out("^1map: no backend control channel on 127.0.0.1:%d (is the backend running?)\n", backend_ctl_port());
        goto done;
    }
    if (ctl_wait(req, "queued", 3000, state, sizeof state) != 1) {
        out("^1map: the backend did not take it (%s)\n", state[0] ? state : "no answer");
        ctl_close(req);
        goto done;
    }
    ctl_close(req); /* its reader keeps printing prepared / pushed / failed */
    out("map: a private match on %s %s; the backend starts a server for it\n", a->map, a->mode);
    if (g_orig_preload)
        devmap_expect_room(a->map, a->mode);
    if (!match_leave_match("map"))
        goto done;
    if (!match_room_leave("map"))
        goto done;
    if (g_orig_preload && !devmap_preload(a->map, a->mode)) {
        out("^1map: step 'preload' timed out: the %s zones did not load in 30 s (does the map exist?)\n", a->map);
        goto done;
    }
    if (!match_room_create("map"))
        goto done;
    out("map: room created; the match starts once the server is up (about 15 s)\n");
done:
    free(a);
    return 0;
}

static void __cdecl cmd_map(void)
{
    struct map_args *a;
    HANDLE t;
    if (!g_engine || g_engine->build != BUILD_RETAIL_319) {
        out("map: 3.19 only\n");
        return;
    }
    if (Cmd_Argc() < 2 || !plain_name(Cmd_Argv(1)) || (Cmd_Argc() >= 3 && !plain_name(Cmd_Argv(2)))) {
        out("usage: map <map> [mode]   e.g. map mp_nuked war (a private match on your own server; devmap = with "
            "cheats, host = listed in the server browser)\n");
        return;
    }
    a = (struct map_args *)calloc(1, sizeof *a);
    if (!a)
        return;
    _snprintf(a->map, sizeof a->map - 1, "%s", Cmd_Argv(1));
    _snprintf(a->mode, sizeof a->mode - 1, "%s", Cmd_Argc() >= 3 ? Cmd_Argv(2) : "war");
    t = CreateThread(NULL, 0, map_thread, a, 0, NULL);
    if (t)
        CloseHandle(t);
    else
        free(a);
}

static void __cdecl cmd_cx_stopserver(void)
{
    if (!g_job) {
        if (listen_is_active()) {
            listen_killserver();
            g_target_override[0] = 0;
            g_password_override[0] = 0;
            rcon_forget_private();
            out("cx_stopserver: in-process listen server returned to idle\n");
            return;
        }
        rcon_forget_private();
        out("cx_stopserver: no private server was started from this game\n");
        return;
    }
    TerminateJobObject(g_job, 0);
    CloseHandle(g_job);
    g_job = NULL;
    g_target_override[0] = 0;
    g_password_override[0] = 0;
    rcon_forget_private();
    out("cx_stopserver: the private server is stopped\n");
}


void rcon_register(void)
{
    command_add("cx_rcon", cmd_cx_rcon);
    command_add("cx_devmap", cmd_cx_devmap);
    command_add("devmap", cmd_devmap);
    command_add("map", cmd_map);
    command_add("host", cmd_host);
    command_add("cx_stopserver", cmd_cx_stopserver);
    command_add("cx_god", cmd_cx_god);
    command_add("cx_noclip", cmd_cx_noclip);
    command_add("cx_ufo", cmd_cx_ufo);
    command_add("cx_endgame", cmd_cx_endgame);
    if (g_engine && g_engine->build == BUILD_RETAIL_319) {
        void *orig2 = NULL;
        int sites = patch_call(VA_PRELOAD_ROOM1, VA_PRELOAD, (void *)preload_hook, (void **)&g_orig_preload) != 0;
        sites += patch_call(VA_PRELOAD_ROOM2, VA_PRELOAD, (void *)preload_hook, &orig2) != 0;
        if (!g_orig_preload)
            g_orig_preload = (preload_fn)orig2; /* site 2 alone patched: it still needs the original */
        if (!patch_call(VA_GS_SITE, VA_GS_LOAD, (void *)gs_load_hook, (void **)&g_orig_gs_load))
            out(BRAND_LOG_PREFIX "devmap gamestate hook not installed (devmap may end in error 181)\n");
        if (sites != 2)
            out(BRAND_LOG_PREFIX "devmap room preload hook: %d of 2 sites (devmap may end in error 181)\n", sites);
    }
}
