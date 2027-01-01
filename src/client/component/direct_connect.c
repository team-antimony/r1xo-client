/* ---- connect, and the debug-only direct transport ----
 * `connect <ip>[:port]` (or "connect ip port") joins exactly like cx_match and the server browser: the backend's
 * control channel checks the match key, the client makes a room, preloads the server's map and the backend pushes the
 * StartGame (match.c). `cx_net direct <ip>[:port]` is the old raw path, kept for debugging only: it replaces the
 * Demonware transport for one peer with a plain UDP socket, unencrypted, and stays on until `cx_net off`. */
#include "std_include.h"
#include "game/game.h"
#include "utils/hook.h"
#include "component/components.h"
#include "component/listen.h"

/* The addresses, per build. Both builds keep the Demonware peer transport (a 157-entry peer table, handle 157 =
 * loopback) behind the same six functions, so the hooks are the same; 3.19 was found by their shapes (2026-11-16):
 *   connect_host  thiscall CL_ConnectToHost(host *this), host is 0x130 bytes
 *   xnaddr        usercall: eax = out netadr, stack = host, key; returns al (3.19 sub_7F5B50)
 *   send          cdecl int(size, data, type, ip, port, x, y, handle): DW_SendPacket (3.19 sub_622040, called by
 *                 the stats wrapper sub_77FB80)
 *   recv          cdecl int(netadr *out, char *buf, int maxlen) (3.19 sub_621E50)
 *   netstr        usercall: edi = DW handle, esi = char[64] out; returns al (3.19 sub_7F56A0)
 *   peerstate     cdecl int(handle): 2 = connected (3.19 sub_7F4F10) */
struct dc_build {
    unsigned connect_host, xnaddr_site, xnaddr, send_site, send, recv_site[2], recv, netstr, netstr_site[4],
        peerstate, peerstate_site[4];
    int default_port, gdvars; /* gdvars: a QA client joining a remote match needs G_RegisterDvars (cx_gdvars) */
};

static const struct dc_build g_dc_qa = {
    0x46B8D0u, 0x46BA49u, 0x6D6F90u, 0x6429C0u, 0x6D5CF0u, {0x598915u, 0x598AE5u}, 0x6D5B00u, 0x6D6A40u,
    {0x46BA6Au, 0x640CC0u, 0x6D6337u, 0x6D63F7u}, 0x6D61D0u, {0x465C55u, 0x685D80u, 0x685E11u, 0x6E75A8u},
    DEFAULT_JOIN_PORT, 1,
};

static const struct dc_build g_dc_319 = {
    0x470360u, 0x4704EAu, 0x7F5B50u, 0x77FBB0u, 0x622040u, {0x4F8F25u, 0x4F9075u}, 0x621E50u, 0x7F56A0u,
    {0x47050Bu, 0x77DC60u, 0x7F5077u, 0u}, 0x7F4F10u, {0x5C0666u, 0x632DD8u, 0x7C03D8u, 0x7C0C34u},
    DEFAULT_JOIN_PORT, 0,
};

static const struct dc_build *dc(void)
{
    return g_engine && g_engine->build == BUILD_RETAIL_319 ? &g_dc_319 : &g_dc_qa;
}
/* Netadr handle marking a direct (non-Demonware) peer. It must be out of range for both the
 * signed (handle < 157) and unsigned (handle <= 0x9C) checks in the DW table code. */
#define DIRECT_HANDLE       0x7FFFFFFFu
#define LISTEN_HANDLE       0x7FFFFFFEu

typedef int (__cdecl *DwSend_t)(int, const void *, unsigned, unsigned, unsigned, unsigned, unsigned,
                                unsigned);
typedef int (__cdecl *DwRecv_t)(unsigned *, char *, int);

static volatile LONG g_direct_active;
static volatile LONG g_listen_peer_active;
static volatile LONG g_listen_left_lobby;
static unsigned g_direct_ip;           /* network order */
static unsigned short g_direct_port;   /* network order */
static SOCKET g_sock = INVALID_SOCKET;
static void *g_orig_xnaddr;
static DwSend_t g_orig_send;
static DwRecv_t g_orig_recv;
static long g_sent, g_received;
static volatile LONG g_left_lobby;     /* the client has left connstate 0 since the last connect */
static volatile DWORD g_connect_tick;  /* GetTickCount() of the last connect */

/* client connection state: 0 lobby, 1..8 connecting / loading, 9 primed, 10 in a match (same address as hudinfo.c) */
static int connstate(void)
{
    return *(volatile int *)A(g_engine && g_engine->build == BUILD_RETAIL_319 ? 0x76446B0u : 0x1A2E7ECu);
}

/* Direct mode used to stay on after a failed connect or a disconnect and sent every later lobby start to the old
 * target. Called from the receive hook (game thread, every frame): once the client has left the lobby state and
 * returns to it, or never left it within 10 s of the connect, direct mode ends. */
static void direct_watch(void)
{
    /* direct mode is explicit now (cx_net direct / cx_net off): nothing ends it behind the player's back, and nothing
     * but cx_net direct starts it. Track listen-peer teardown so recv_hook skips cross-DLL polling in the lobby. */
    if (g_listen_peer_active) {
        int st = connstate();
        if (st >= 2)
            g_listen_left_lobby = 1;
        else if (st == 0 && g_listen_left_lobby) {
            InterlockedExchange(&g_listen_peer_active, 0);
            g_listen_left_lobby = 0;
        }
    }
}

static void fill_direct_netadr(unsigned *na, unsigned ip, unsigned short port)
{
    memset(na, 0, 24);
    na[0] = 4; /* NA_IP */
    na[1] = ip;
    *(unsigned short *)(na + 2) = port;
    na[5] = DIRECT_HANDLE;
}

static void __cdecl fill_direct_for_xnaddr(unsigned *out)
{
    fill_direct_netadr(out, g_direct_ip, g_direct_port);
}

static void fill_listen_netadr(unsigned *na, unsigned short port_host)
{
    memset(na, 0, 24);
    na[0] = 4; /* NA_IP */
    na[1] = 0x0100007Fu; /* 127.0.0.1 in network byte order */
    *(unsigned short *)(na + 2) = htons(port_host);
    na[5] = LISTEN_HANDLE;
}

static int __cdecl try_fill_listen_xnaddr(unsigned *out, const unsigned char *common_addr)
{
    unsigned short lport;
    int match = 0;
    if (!listen_loopback_enabled() || !out || !common_addr)
        return 0;
    lport = (unsigned short)listen_port();
    __try {
        if (common_addr[0] == 127 && common_addr[1] == 0 && common_addr[2] == 0 && common_addr[3] == 1 &&
            *(const unsigned short *)(common_addr + 4) == lport)
            match = 1;
        else if (common_addr[60] == 127 && common_addr[61] == 0 && common_addr[62] == 0 && common_addr[63] == 1 &&
                 *(const unsigned short *)(common_addr + 64) == lport)
            match = 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        match = 0;
    }
    if (!match)
        return 0;
    listen_reset_loopback();
    InterlockedExchange(&g_listen_peer_active, 1);
    InterlockedExchange(&g_listen_left_lobby, 0);
    fill_listen_netadr(out, lport);
    return 1;
}

static __declspec(naked) void xnaddr_hook(void)
{
    __asm {
        cmp g_direct_active, 0
        je check_listen
        push eax
        call fill_direct_for_xnaddr
        add esp, 4
        mov al, 1
        ret
    check_listen:
        push eax
        push ecx
        push edx
        push dword ptr [esp + 16]
        push eax
        call try_fill_listen_xnaddr
        add esp, 8
        test eax, eax
        pop edx
        pop ecx
        pop eax
        jz orig
        mov al, 1
        ret
    orig:
        jmp dword ptr [g_orig_xnaddr]
    }
}

static void __cdecl fill_direct_name(char *out)
{
    memset(out, 0, 64);
    strcpy(out, "direct");
}

static void __cdecl fill_listen_name(char *out)
{
    memset(out, 0, 64);
    strcpy(out, "listen");
}

static void *g_orig_netstr;

typedef int (__cdecl *PeerState_t)(unsigned);
static PeerState_t g_orig_peerstate;

static int __cdecl peerstate_hook(unsigned handle)
{
    if (handle == DIRECT_HANDLE || handle == LISTEN_HANDLE)
        return 2; /* connected */
    return g_orig_peerstate(handle);
}

static __declspec(naked) void netstr_hook(void)
{
    __asm {
        cmp edi, DIRECT_HANDLE
        je direct_nm
        cmp edi, LISTEN_HANDLE
        je listen_nm
        jmp dword ptr [g_orig_netstr]
    direct_nm:
        push esi
        call fill_direct_name
        add esp, 4
        mov al, 1
        ret
    listen_nm:
        push esi
        call fill_listen_name
        add esp, 4
        mov al, 1
        ret
    }
}

static int ensure_socket(void)
{
    u_long nonblock = 1;
    struct sockaddr_in any;
    if (g_sock != INVALID_SOCKET)
        return 1;
    g_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (g_sock == INVALID_SOCKET)
        return 0;
    ioctlsocket(g_sock, FIONBIO, &nonblock);
    memset(&any, 0, sizeof any);
    any.sin_family = AF_INET;
    if (bind(g_sock, (struct sockaddr *)&any, sizeof any) != 0) {
        closesocket(g_sock);
        g_sock = INVALID_SOCKET;
        return 0;
    }
    return 1;
}

static int __cdecl send_hook(int size, const void *data, unsigned a0, unsigned a1, unsigned a2,
                             unsigned a3, unsigned a4, unsigned handle)
{
    if (handle == LISTEN_HANDLE) {
        int rc = listen_c2s(data, size);
        if (rc > 0) {
            g_sent++;
            hudinfo_packet_out(data, size);
            return size;
        }
        if (rc == 0) {
            /* Transient SPSC C2S ring full while the in-process server is healthy:
             * drop the unreliable datagram silently like Winsock UDP sendto() so
             * CL_Netchan_Transmit (0x00470AD0) never throws EXE_CLIENT_TRANSMITERROR. */
            static unsigned long s_drops;
            static DWORD s_last_warn;
            DWORD now = GetTickCount();
            s_drops++;
            if (!s_last_warn || (DWORD)(now - s_last_warn) >= 5000u) {
                s_last_warn = now;
                log_warn("net", "listen c2s ring full; dropped %lu packet(s) (last=%d B)",
                         s_drops, size);
            }
            return size;
        }
        return -7;
    }
    if (handle == DIRECT_HANDLE) {
        struct sockaddr_in to;
        int n;
        if (!ensure_socket())
            return -7;
        memset(&to, 0, sizeof to);
        to.sin_family = AF_INET;
        to.sin_addr.s_addr = a1;
        to.sin_port = *(unsigned short *)&a2;
        n = sendto(g_sock, (const char *)data, size, 0, (struct sockaddr *)&to, sizeof to);
        if (n >= 0) {
            g_sent++;
            hudinfo_packet_out(data, size);
            return n;
        }
        if (WSAGetLastError() == WSAEWOULDBLOCK)
            return size;
        return -7;
    }
    hudinfo_packet_out(data, size);
    return g_orig_send(size, data, a0, a1, a2, a3, a4, handle);
}

static int is_voice_oob(const char *buf, int n)
{
    return n >= 7 &&
           (unsigned char)buf[0] == 0xFFu && (unsigned char)buf[1] == 0xFFu &&
           (unsigned char)buf[2] == 0xFFu && (unsigned char)buf[3] == 0xFFu &&
           buf[4] == 'v' && buf[5] == 0;
}

int direct_connect_send_raw(const unsigned na[6], const void *data, int size)
{
    if (!na || !data || size <= 0)
        return -1;
    if (na[5] == DIRECT_HANDLE || g_orig_send)
        return send_hook(size, data, na[0], na[1], na[2], na[3], na[4], na[5]);
    return -1;
}

static int __cdecl recv_hook(unsigned *out, char *buf, int maxlen)
{
    int guard;
    direct_watch();
    for (guard = 0; guard < 16; ++guard) {
        if (g_listen_peer_active && listen_loopback_enabled()) {
            int n = listen_s2c(buf, maxlen);
            if (n > 0) {
                fill_listen_netadr(out, (unsigned short)listen_port());
                g_received++;
                hudinfo_packet_in(out, buf, n);
                if (is_voice_oob(buf, n)) {
                    voice_on_packet_in(out, (const unsigned char *)buf + 6, n - 6);
                    continue;
                }
                return n;
            }
        }
        if (InterlockedCompareExchange(&g_direct_active, 0, 0) && g_sock != INVALID_SOCKET) {
            struct sockaddr_in from;
            int fromlen = sizeof from;
            int n = recvfrom(g_sock, buf, maxlen, 0, (struct sockaddr *)&from, &fromlen);
            if (n > 0) {
                fill_direct_netadr(out, from.sin_addr.s_addr, from.sin_port);
                g_received++;
                hudinfo_packet_in(out, buf, n);
                if (is_voice_oob(buf, n)) {
                    voice_on_packet_in(out, (const unsigned char *)buf + 6, n - 6);
                    continue;
                }
                return n;
            }
        }
        {
            int n = g_orig_recv(out, buf, maxlen);
            if (n > 0) {
                hudinfo_packet_in(out, buf, n);
                if (is_voice_oob(buf, n)) {
                    voice_on_packet_in(out, (const unsigned char *)buf + 6, n - 6);
                    continue;
                }
            }
            return n;
        }
    }
    return 0;
}

int direct_connect_install(void)
{
    WSADATA wsa;
    int ok = 1, i;
    const struct dc_build *b = dc();
    WSAStartup(MAKEWORD(2, 2), &wsa);
    ok &= patch_call(b->xnaddr_site, b->xnaddr, (void *)xnaddr_hook, &g_orig_xnaddr);
    for (i = 0; i < 4; i++)
        if (b->netstr_site[i])
            ok &= patch_call(b->netstr_site[i], b->netstr, (void *)netstr_hook, i ? NULL : &g_orig_netstr);
    for (i = 0; i < 4; i++)
        ok &= patch_call(b->peerstate_site[i], b->peerstate, (void *)peerstate_hook,
                         i ? NULL : (void **)&g_orig_peerstate);
    ok &= patch_call(b->send_site, b->send, (void *)send_hook, (void **)&g_orig_send);
    ok &= patch_call(b->recv_site[0], b->recv, (void *)recv_hook, (void **)&g_orig_recv);
    ok &= patch_call(b->recv_site[1], b->recv, (void *)recv_hook, NULL);
    return ok;
}

static void CL_ConnectToHost(void *host)
{
    void *fn = (void *)A(dc()->connect_host);
    __asm {
        mov ecx, host
        call fn
    }
}

int parse_target(const char *arg, unsigned *ip, unsigned short *port)
{
    char host[128];
    const char *colon = strrchr(arg, ':');
    size_t n = colon ? (size_t)(colon - arg) : strlen(arg);
    unsigned long addr;
    int p = dc()->default_port;
    if (n == 0 || n >= sizeof host)
        return 0;
    memcpy(host, arg, n);
    host[n] = 0;
    addr = inet_addr(host);
    /* inet_addr also takes "1" or "1.2" (as 0.0.0.1), so only a full dotted quad counts as an address; anything else
     * is a host name ("localhost", a DNS name). 255.255.255.255 is no server and doubles as INADDR_NONE. */
    if (addr == INADDR_NONE || strspn(host, "0123456789.") != n || strchr(host, '.') == NULL ||
        strchr(strchr(host, '.') + 1, '.') == NULL || strchr(strchr(strchr(host, '.') + 1, '.') + 1, '.') == NULL) {
        struct hostent *he = gethostbyname(host);
        if (!he || he->h_addrtype != AF_INET || !he->h_addr_list[0])
            return 0;
        memcpy(&addr, he->h_addr_list[0], sizeof addr);
    }
    if (colon) {
        p = atoi(colon + 1);
        if (p <= 0 || p > 65535)
            return 0;
    }
    *ip = (unsigned)addr;
    *port = htons((unsigned short)p);
    return 1;
}

#define VA_G_GAMETYPE_PTR 0x2C1A564u /* QA: cached g_gametype dvar pointer, set by G_RegisterDvars */

static unsigned gametype_ptr(void)
{
    unsigned v = 0;
    __try {
        v = *(volatile unsigned *)A(VA_G_GAMETYPE_PTR);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        v = 0;
    }
    return v;
}

static DWORD WINAPI gdvars_later(LPVOID unused)
{
    ULONGLONG until = GetTickCount64() + 60000;
    int asked = 0;
    (void)unused;
    /* State-driven, no fixed delay: once the client is connecting (connstate >= 2), register the game dvars whenever
     * the cached g_gametype pointer is null, until the match is live (10) or the connect failed (direct mode ended,
     * or back in the lobby). The first snapshot reads the pointer (0x574D60). */
    while (g_direct_active && GetTickCount64() < until) {
        int state = connstate();
        if (state >= 10)
            return 0;
        if (state >= 2 && !gametype_ptr() && asked < 5) {
            Cbuf_AddText("cx_gdvars\n");
            asked++;
        }
        Sleep(100);
    }
    if (g_direct_active && connstate() < 10)
        out("^1connect: step 'game dvars' timed out: not in the match after 60 s (connstate %d)\n", connstate());
    return 0;
}

static char g_host[0x130];

/* "ip[:port]" or "ip port" from the command's arguments starting at `first` -> 1 */
static int target_from_args(int first, char *target, size_t n)
{
    if (Cmd_Argc() >= first + 2 && !strchr(Cmd_Argv(first), ':')) /* "connect 127.0.0.1 28962" */
        _snprintf(target, n - 1, "%s:%s", Cmd_Argv(first), Cmd_Argv(first + 1));
    else
        _snprintf(target, n - 1, "%s", Cmd_Argc() > first ? Cmd_Argv(first) : "");
    target[n - 1] = 0;
    return target[0] != 0;
}

/* connect <ip>[:port] [password]: the same join as cx_match and the browser (match.c), through the backend */
static void __cdecl cmd_connect(void)
{
    unsigned ip;
    unsigned short port;
    char target[160], addr[32];
    int pw_arg = Cmd_Argc() >= 3 && !strchr(Cmd_Argv(1), ':') ? 3 : 2;
    if (!target_from_args(1, target, sizeof target) || !parse_target(target, &ip, &port)) {
        out("usage: connect <ip>[:port] [join password]   (default port %d; the raw transport is cx_net direct)\n",
            dc()->default_port);
        return;
    }
    _snprintf(addr, sizeof addr - 1, "%s", inet_ntoa(*(struct in_addr *)&ip));
    addr[sizeof addr - 1] = 0;
    out("connect: joining %s:%d through the backend\n", addr, ntohs(port));
    match_join(addr, ntohs(port), Cmd_Argc() > pw_arg ? Cmd_Argv(pw_arg) : NULL, NULL, NULL);
}

/* cx_net direct <ip>[:port]: the raw, unencrypted direct transport (debugging only) */
static void direct_connect(const char *target)
{
    unsigned ip;
    unsigned short port;
    if (!target[0] || !parse_target(target, &ip, &port)) {
        out("usage: cx_net direct <ip>[:port]   (default port %d)\n", dc()->default_port);
        return;
    }
    if (!ensure_socket()) {
        out("connect: socket setup failed (%d)\n", WSAGetLastError());
        return;
    }
    g_direct_ip = ip;
    g_direct_port = port;
    InterlockedExchange(&g_direct_active, 1);
    /* static: the engine may keep the pointer past the call (freeing it here risked a use-after-free) */
    memset(g_host, 0, sizeof g_host);
    g_left_lobby = 0;
    g_connect_tick = GetTickCount();
    out("cx_net: DIRECT (raw, unencrypted, debugging) to %s:%d; every lobby start goes there until cx_net off\n",
        inet_ntoa(*(struct in_addr *)&ip), ntohs(port));
    CL_ConnectToHost(g_host);
    /* a remote match needs the game dvars registered while the map loads (see cx_gdvars) */
    if (dc()->gdvars)
        CreateThread(NULL, 0, gdvars_later, NULL, 0, NULL);
}

/* cx_net [direct <ip>[:port] | off]   direct mode (debugging only) stays on until switched off: while it is on, every
 * host address the game resolves (a lobby start too) is replaced by the direct target and played unencrypted. On 3.19
 * that sent lobby starts for 28962 to an earlier target (2026-11-16). `cx_net off` returns to the lobby path. */

/* cx_joinraw <ip>[:port] [map] [mode]: join a dedicated server whose getstatus
 * is unavailable (a 3.19 server does not answer getinfo/getstatus), supplying
 * the map and mode the caller already knows. Debugging/voice-test path; the
 * normal `connect` goes through the backend preflight. */
static void __cdecl cmd_joinraw(void)
{
    unsigned ip;
    unsigned short port;
    char target[160], host[64];
    const char *colon;
    size_t n;
    if (!target_from_args(1, target, sizeof target) || !parse_target(target, &ip, &port)) {
        out("usage: cx_joinraw <ip>[:port] [map] [mode]   (bypasses the status preflight)\n");
        return;
    }
    colon = strrchr(target, ':');
    n = colon ? (size_t)(colon - target) : strlen(target);
    if (n >= sizeof host) n = sizeof host - 1;
    memcpy(host, target, n);
    host[n] = 0;
    out("cx_joinraw: %s:%d map=%s mode=%s (no getstatus preflight)\n", host, ntohs(port),
        Cmd_Argc() > 2 ? Cmd_Argv(2) : "mp_nuked", Cmd_Argc() > 3 ? Cmd_Argv(3) : "war");
    match_join_direct(host, ntohs(port), NULL,
                      Cmd_Argc() > 2 ? Cmd_Argv(2) : "mp_nuked",
                      Cmd_Argc() > 3 ? Cmd_Argv(3) : "war");
}

static void __cdecl cmd_cx_net(void)
{
    if (Cmd_Argc() >= 2 && !strcmp(Cmd_Argv(1), "direct")) {
        char target[160];
        target_from_args(2, target, sizeof target);
        direct_connect(target);
        return;
    }
    if (Cmd_Argc() >= 2 && !strcmp(Cmd_Argv(1), "off")) {
        InterlockedExchange(&g_direct_active, 0);
        out("net: direct connect off; joins go through the lobby again\n");
        return;
    }
    out("net: direct=%ld sent=%ld received=%ld hooks installed%s\n", (long)g_direct_active, g_sent,
        g_received, g_direct_active ? " (lobby starts are redirected to the direct target; cx_net off)" : "");
}

/* A client that joins a remote server never runs the level start path (0x566940) that calls
 * G_RegisterDvars (0x4E2AC0), so cached dvar pointers such as g_gametype (0x2C1A564) stay null and the
 * first snapshot crashes the gametype check at 0x574D60. */
#define VA_G_REGISTER_DVARS 0x4E2AC0u

static void __cdecl cmd_cx_gdvars(void)
{
    typedef void (__cdecl *Fn)(void);
    unsigned *gt = (unsigned *)A(VA_G_GAMETYPE_PTR);
    ((Fn)A(VA_G_REGISTER_DVARS))();
    out("cx_gdvars: g_gametype pointer now 0x%08x\n", *gt);
}

static char g_startup_connect[160];

static DWORD WINAPI r1xo_startup_connect_thread(LPVOID unused)
{
    ULONGLONG deadline = GetTickCount64() + 90000;
    unsigned ip;
    unsigned short port;
    char addr[32];
    (void)unused;
    /* Wait until the engine has finished lobby startup (connstate == 0 and dw_username populated)
     * before dispatching the one-shot --connect target through match_join. */
    while (GetTickCount64() < deadline) {
        unsigned char *dv = Dvar_FindVar("dw_username");
        const char *user = dv ? *(const char **)(dv + 12) : NULL;
        if (user && user[0] && strcmp(user, "unknown_user") != 0 && connstate() == 0)
            break;
        Sleep(250);
    }
    Sleep(1500);
    if (!g_startup_connect[0] || connstate() != 0)
        return 0;
    if (!parse_target(g_startup_connect, &ip, &port)) {
        out("^1connect: invalid startup R1XO_CONNECT target \"%s\"\n", g_startup_connect);
        g_startup_connect[0] = 0;
        return 0;
    }
    _snprintf(addr, sizeof addr - 1, "%s", inet_ntoa(*(struct in_addr *)&ip));
    addr[sizeof addr - 1] = 0;
    out("connect: auto-joining %s:%d from --connect\n", addr, ntohs(port));
    g_startup_connect[0] = 0;
    match_join(addr, ntohs(port), NULL, NULL, NULL);
    return 0;
}

void direct_connect_register(void)
{
    command_add("connect", cmd_connect);
    command_add("cx_joinraw", cmd_joinraw);
    command_add("cx_net", cmd_cx_net);
    if (dc()->gdvars)
        command_add("cx_gdvars", cmd_cx_gdvars);
    if (GetEnvironmentVariableA("R1XO_CONNECT", g_startup_connect, sizeof g_startup_connect) > 0 &&
        g_startup_connect[0]) {
        SetEnvironmentVariableA("R1XO_CONNECT", NULL);
        CreateThread(NULL, 0, r1xo_startup_connect_thread, NULL, 0, NULL);
    }
}
