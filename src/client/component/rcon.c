/* ---- remote console ----
 * The QA client has no rcon command (only map_restart and devmap, which start a local map). cx_rcon sends
 * "rcon <password> <command>" out of band to the server in [r1-mod] rcon_address (default 127.0.0.1:28960) with
 * rcon_password (default r1modlocal, what tools\dev\run_native.ps1 sets) and prints the server's replies. The reply
 * wait runs on its own thread so the game never blocks on it. */
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"

/* Sends one rcon command and waits for the reply (up to 3 s, blocking: call it off the game thread). The reply text,
 * without the "print\n" prefixes, goes to reply when it is given, else to the console. Returns 1 once the server
 * answered, 0 otherwise (the reason is printed). */
int rcon_exec(const char *line, char *reply, size_t reply_size)
{
    char ini[MAX_PATH], target[128], password[64], buf[4096];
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
    _snprintf(ini, sizeof ini, "%sr1-mod.ini", g_dir);
    GetPrivateProfileStringA("r1-mod", "rcon_address", "127.0.0.1:28960", target, sizeof target, ini);
    GetPrivateProfileStringA("r1-mod", "rcon_password", "r1modlocal", password, sizeof password, ini);
    if (!parse_target(target, &ip, &port)) {
        out("cx_rcon: bad rcon_address \"%s\" in r1-mod.ini\n", target);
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
        until = GetTickCount64() + 3000;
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
        if (!got)
            out("cx_rcon: no reply from %s (is the server running, is rcon_password right?)\n", target);
    }
    closesocket(s);
    return got;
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
        out("usage: cx_rcon <command>   e.g. cx_rcon map mp_seatown (server from [r1-mod] rcon_address)\n");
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

void rcon_register(void)
{
    command_add("cx_rcon", cmd_cx_rcon);
}
