/* ---- direct connect: replaces the Demonware transport for one peer with a plain UDP socket ---- */
#include "std_include.h"
#include "game/game.h"
#include "utils/hook.h"
#include "component/components.h"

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
    28969, 1,
};

static const struct dc_build g_dc_319 = {
    0x470360u, 0x4704EAu, 0x7F5B50u, 0x77FBB0u, 0x622040u, {0x4F8F25u, 0x4F9075u}, 0x621E50u, 0x7F56A0u,
    {0x47050Bu, 0x77DC60u, 0x7F5077u, 0u}, 0x7F4F10u, {0x5C0666u, 0x632DD8u, 0x7C03D8u, 0x7C0C34u},
    28969, 0,
};

static const struct dc_build *dc(void)
{
    return g_engine && g_engine->build == BUILD_RETAIL_319 ? &g_dc_319 : &g_dc_qa;
}
/* Netadr handle marking a direct (non-Demonware) peer. It must be out of range for both the
 * signed (handle < 157) and unsigned (handle <= 0x9C) checks in the DW table code. */
#define DIRECT_HANDLE       0x7FFFFFFFu

typedef int (__cdecl *DwSend_t)(int, const void *, unsigned, unsigned, unsigned, unsigned, unsigned,
                                unsigned);
typedef int (__cdecl *DwRecv_t)(unsigned *, char *, int);

static volatile LONG g_direct_active;
static unsigned g_direct_ip;           /* network order */
static unsigned short g_direct_port;   /* network order */
static SOCKET g_sock = INVALID_SOCKET;
static void *g_orig_xnaddr;
static DwSend_t g_orig_send;
static DwRecv_t g_orig_recv;
static long g_sent, g_received;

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

static __declspec(naked) void xnaddr_hook(void)
{
    __asm {
        cmp g_direct_active, 0
        je orig
        push eax
        call fill_direct_for_xnaddr
        add esp, 4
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

static void *g_orig_netstr;

typedef int (__cdecl *PeerState_t)(unsigned);
static PeerState_t g_orig_peerstate;

static int __cdecl peerstate_hook(unsigned handle)
{
    if (handle == DIRECT_HANDLE)
        return 2; /* connected */
    return g_orig_peerstate(handle);
}

static __declspec(naked) void netstr_hook(void)
{
    __asm {
        cmp edi, DIRECT_HANDLE
        jne orig
        push esi
        call fill_direct_name
        add esp, 4
        mov al, 1
        ret
    orig:
        jmp dword ptr [g_orig_netstr]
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
        }
        return n >= 0 ? n : -7;
    }
    hudinfo_packet_out(data, size);
    return g_orig_send(size, data, a0, a1, a2, a3, a4, handle);
}

static int __cdecl recv_hook(unsigned *out, char *buf, int maxlen)
{
    if (InterlockedCompareExchange(&g_direct_active, 0, 0) && g_sock != INVALID_SOCKET) {
        struct sockaddr_in from;
        int fromlen = sizeof from;
        int n = recvfrom(g_sock, buf, maxlen, 0, (struct sockaddr *)&from, &fromlen);
        if (n > 0) {
            fill_direct_netadr(out, from.sin_addr.s_addr, from.sin_port);
            g_received++;
            hudinfo_packet_in(out, buf, n);
            return n;
        }
    }
    {
        int n = g_orig_recv(out, buf, maxlen);
        if (n > 0)
            hudinfo_packet_in(out, buf, n);
        return n;
    }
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
    if (addr == INADDR_NONE)
        return 0;
    if (colon) {
        p = atoi(colon + 1);
        if (p <= 0 || p > 65535)
            return 0;
    }
    *ip = (unsigned)addr;
    *port = htons((unsigned short)p);
    return 1;
}

static DWORD WINAPI gdvars_later(LPVOID unused)
{
    (void)unused;
    Sleep(8000);
    Cbuf_AddText("cx_gdvars\n");
    return 0;
}

/* runs on the game thread through the command buffer */
static void __cdecl cmd_connect(void)
{
    unsigned ip;
    unsigned short port;
    void *host;
    if (Cmd_Argc() < 2 || !parse_target(Cmd_Argv(1), &ip, &port)) {
        out("usage: connect <ip>[:port]   (default port %d)\n", dc()->default_port);
        return;
    }
    if (!ensure_socket()) {
        out("connect: socket setup failed (%d)\n", WSAGetLastError());
        return;
    }
    g_direct_ip = ip;
    g_direct_port = port;
    InterlockedExchange(&g_direct_active, 1);
    host = calloc(1, 0x130);
    out("connect: direct to %s:%d\n", inet_ntoa(*(struct in_addr *)&ip), ntohs(port));
    CL_ConnectToHost(host);
    free(host);
    /* a remote match needs the game dvars registered while the map loads (see cx_gdvars) */
    if (dc()->gdvars)
        CreateThread(NULL, 0, gdvars_later, NULL, 0, NULL);
}

/* cx_net [off]   direct mode stays on after a `connect` until switched off: while it is on, every host address the
 * game resolves (a lobby start too) is replaced by the direct target and played unencrypted. On 3.19 that sent
 * lobby starts for 28962 to an earlier `connect` target (2026-11-16). `cx_net off` returns to the lobby path. */
static void __cdecl cmd_cx_net(void)
{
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
    unsigned *gt = (unsigned *)A(0x2C1A564u);
    ((Fn)A(VA_G_REGISTER_DVARS))();
    out("cx_gdvars: g_gametype pointer now 0x%08x\n", *gt);
}

void direct_connect_register(void)
{
    command_add("connect", cmd_connect);
    command_add("cx_net", cmd_cx_net);
    if (dc()->gdvars)
        command_add("cx_gdvars", cmd_cx_gdvars);
}
