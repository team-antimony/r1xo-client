/* ---- control channel to the local backend (backend/local_auth/control.py) ----
 * One TCP connection to 127.0.0.1:<[r1xo] backend_port, default 20812> per request: the client sends one JSON line
 * ({"op":"join",...}), the backend answers with one line per state ({"id":"j3","state":"matchkey_ok"}) until the job
 * ends. A reader thread prints every state to the console (out(): overlay console and r1xo.log) and wakes whoever
 * waits on the request. When the port does not answer, callers fall back to the older files (startgame.trigger,
 * private_server.txt) and say so. Passwords are sent, never printed or logged. */
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"

struct ctl_req {
    SOCKET sock;
    CRITICAL_SECTION cs;
    HANDLE changed;            /* auto-reset: a state arrived or the connection closed */
    volatile LONG refs;
    char what[32];             /* "join", "devmap": the console prefix */
    char id[24];
    char state[32];
    char reason[256];
    int count;                 /* states seen */
    int closed;
};

#define CTL_DEFAULT_PORT 20812

int backend_ctl_port(void)
{
    char ini[MAX_PATH];
    int port;
    r1cfg_ini_path(ini, sizeof ini);
    port = (int)r1cfg_int(ini, "backend_port", CTL_DEFAULT_PORT);
    return port > 1024 && port < 65536 ? port : CTL_DEFAULT_PORT;
}

/* JSON string escaping for values the client sends (names, hosts, passwords) */
void ctl_json_str(char *out, size_t n, const char *in)
{
    size_t o = 0;
    if (!n)
        return;
    for (; in && *in && o + 7 < n; in++) {
        unsigned char c = (unsigned char)*in;
        if (c == '"' || c == '\\') {
            out[o++] = '\\';
            out[o++] = (char)c;
        } else if (c < 0x20) {
            o += (size_t)_snprintf(out + o, n - o, "\\u%04x", c);
        } else
            out[o++] = (char)c;
    }
    out[o] = 0;
}

/* the string value of "key" in a one-line JSON object from the backend (ensure_ascii: \uXXXX becomes '?') */
static int json_value(const char *line, const char *key, char *out, size_t n)
{
    char pattern[48];
    const char *p;
    size_t o = 0;
    _snprintf(pattern, sizeof pattern - 1, "\"%s\": ", key);
    pattern[sizeof pattern - 1] = 0;
    out[0] = 0;
    p = strstr(line, pattern);
    if (!p)
        return 0;
    p += strlen(pattern);
    if (*p != '"')
        return 0; /* null or a number */
    for (p++; *p && *p != '"' && o + 1 < n; p++) {
        if (*p == '\\' && p[1]) {
            p++;
            if (*p == 'u') {
                out[o++] = '?';
                p += strlen(p) >= 5 ? 4 : strlen(p) - 1;
                continue;
            }
            out[o++] = *p == 'n' ? ' ' : *p;
            continue;
        }
        out[o++] = *p;
    }
    out[o] = 0;
    return 1;
}

static void ctl_release(struct ctl_req *r)
{
    if (r && InterlockedDecrement(&r->refs) == 0) {
        if (r->sock != INVALID_SOCKET)
            closesocket(r->sock);
        CloseHandle(r->changed);
        DeleteCriticalSection(&r->cs);
        free(r);
    }
}

static const char *ctl_explain(const char *state)
{
    if (!strcmp(state, "queued"))
        return "the backend took the request";
    if (!strcmp(state, "matchkey_ok"))
        return "the server accepted the join";
    if (!strcmp(state, "refused"))
        return "REFUSED";
    if (!strcmp(state, "unreachable"))
        return "the server did not answer";
    if (!strcmp(state, "unsupported_mode"))
        return "no server runs this mode";
    if (!strcmp(state, "prepared"))
        return "the server is on the map";
    if (!strcmp(state, "pushed"))
        return "the backend started the match, joining";
    if (!strcmp(state, "cancelled"))
        return "cancelled";
    if (!strcmp(state, "failed"))
        return "FAILED";
    return state;
}

static DWORD WINAPI ctl_reader(LPVOID param)
{
    struct ctl_req *r = (struct ctl_req *)param;
    char buf[2048], line[1024];
    size_t have = 0;
    for (;;) {
        int n = recv(r->sock, buf + have, (int)(sizeof buf - 1 - have), 0);
        char *nl;
        if (n <= 0)
            break;
        have += (size_t)n;
        buf[have] = 0;
        while ((nl = strchr(buf, '\n')) != NULL) {
            char id[24], state[32], reason[256];
            size_t len = (size_t)(nl - buf);
            if (len >= sizeof line)
                len = sizeof line - 1;
            memcpy(line, buf, len);
            line[len] = 0;
            memmove(buf, nl + 1, have - (size_t)(nl + 1 - buf) + 1);
            have -= (size_t)(nl + 1 - buf);
            json_value(line, "id", id, sizeof id);
            json_value(line, "state", state, sizeof state);
            json_value(line, "reason", reason, sizeof reason);
            EnterCriticalSection(&r->cs);
            if (id[0])
                _snprintf(r->id, sizeof r->id - 1, "%s", id);
            _snprintf(r->state, sizeof r->state - 1, "%s", state);
            _snprintf(r->reason, sizeof r->reason - 1, "%s", reason);
            r->count++;
            LeaveCriticalSection(&r->cs);
            out("%s%s: %s (%s)%s%s\n", !strcmp(state, "refused") || !strcmp(state, "failed") ||
                !strcmp(state, "unreachable") || !strcmp(state, "unsupported_mode") ? "^1" : "^3", r->what,
                state, ctl_explain(state), reason[0] ? ": " : "", reason);
            SetEvent(r->changed);
        }
        if (have >= sizeof buf - 1)
            have = 0; /* a line longer than the buffer: drop it */
    }
    EnterCriticalSection(&r->cs);
    r->closed = 1;
    LeaveCriticalSection(&r->cs);
    SetEvent(r->changed);
    ctl_release(r);
    return 0;
}

static SOCKET ctl_connect(DWORD timeout_ms)
{
    struct sockaddr_in to;
    SOCKET s;
    u_long nonblock = 1, block = 0;
    fd_set w, e;
    struct timeval tv;
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET)
        return s;
    memset(&to, 0, sizeof to);
    to.sin_family = AF_INET;
    to.sin_port = htons((unsigned short)backend_ctl_port());
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ioctlsocket(s, FIONBIO, &nonblock);
    if (connect(s, (struct sockaddr *)&to, sizeof to) != 0 && WSAGetLastError() != WSAEWOULDBLOCK) {
        closesocket(s);
        return INVALID_SOCKET;
    }
    FD_ZERO(&w);
    FD_ZERO(&e);
    FD_SET(s, &w);
    FD_SET(s, &e);
    tv.tv_sec = (long)(timeout_ms / 1000);
    tv.tv_usec = (long)(timeout_ms % 1000) * 1000;
    if (select(0, NULL, &w, &e, &tv) != 1 || FD_ISSET(s, &e)) {
        closesocket(s);
        return INVALID_SOCKET;
    }
    ioctlsocket(s, FIONBIO, &block);
    return s;
}

/* Opens a request: json = one JSON object without the newline. NULL when the backend's control port does not answer
 * (the caller falls back to the files). The reader thread prints every state as "<what>: <state> (...)". */
struct ctl_req *ctl_open(const char *what, const char *json)
{
    struct ctl_req *r;
    SOCKET s = ctl_connect(500);
    HANDLE t;
    size_t len = strlen(json);
    if (s == INVALID_SOCKET)
        return NULL;
    if (send(s, json, (int)len, 0) != (int)len || send(s, "\n", 1, 0) != 1) {
        closesocket(s);
        return NULL;
    }
    r = (struct ctl_req *)calloc(1, sizeof *r);
    if (!r) {
        closesocket(s);
        return NULL;
    }
    r->sock = s;
    r->refs = 2; /* the caller and the reader */
    InitializeCriticalSection(&r->cs);
    r->changed = CreateEventA(NULL, FALSE, FALSE, NULL);
    _snprintf(r->what, sizeof r->what - 1, "%s", what);
    t = CreateThread(NULL, 0, ctl_reader, r, 0, NULL);
    if (!t) {
        r->refs = 1;
        ctl_release(r);
        return NULL;
    }
    CloseHandle(t);
    return r;
}

static int state_in(const char *state, const char *list)
{
    /* list: space separated */
    size_t n = strlen(state);
    const char *p = list;
    if (!n)
        return 0;
    while ((p = strstr(p, state)) != NULL) {
        if ((p == list || p[-1] == ' ') && (p[n] == 0 || p[n] == ' '))
            return 1;
        p += n;
    }
    return 0;
}

#define CTL_TERMINAL "pushed refused unreachable unsupported_mode failed cancelled"

/* Waits until the request reaches one of `wanted` (space separated), ends, or timeout_ms passes.
 * -> 1 = a wanted state, 0 = it ended (terminal state or closed) in another state, -1 = timeout.
 * state (optional) receives the last state, "" when there was none. */
int ctl_wait(struct ctl_req *r, const char *wanted, DWORD timeout_ms, char *state, size_t n)
{
    ULONGLONG until = GetTickCount64() + timeout_ms;
    for (;;) {
        char cur[32];
        int closed, result = -2;
        EnterCriticalSection(&r->cs);
        _snprintf(cur, sizeof cur - 1, "%s", r->state);
        cur[sizeof cur - 1] = 0;
        closed = r->closed;
        LeaveCriticalSection(&r->cs);
        if (state && n)
            _snprintf(state, n - 1, "%s", cur), state[n - 1] = 0;
        if (state_in(cur, wanted))
            result = 1;
        else if (closed || state_in(cur, CTL_TERMINAL))
            result = 0;
        else if (GetTickCount64() >= until)
            result = -1;
        if (result != -2)
            return result;
        WaitForSingleObject(r->changed, (DWORD)(until - GetTickCount64() > 250 ? 250 : until - GetTickCount64()));
    }
}

void ctl_id(struct ctl_req *r, char *id, size_t n)
{
    EnterCriticalSection(&r->cs);
    _snprintf(id, n - 1, "%s", r->id);
    id[n - 1] = 0;
    LeaveCriticalSection(&r->cs);
}

void ctl_close(struct ctl_req *r)
{
    ctl_release(r);
}

/* start / cancel a job by id: one short request -> 1 when the backend answered with the expected state */
int ctl_simple(const char *op, const char *id)
{
    char line[128], reply[256];
    SOCKET s = ctl_connect(500);
    int n, got = 0;
    DWORD timeout = 2000;
    if (s == INVALID_SOCKET)
        return 0;
    _snprintf(line, sizeof line - 1, "{\"op\": \"%s\", \"id\": \"%s\"}\n", op, id);
    line[sizeof line - 1] = 0;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof timeout);
    send(s, line, (int)strlen(line), 0);
    while (got < (int)sizeof reply - 1 && (n = recv(s, reply + got, (int)sizeof reply - 1 - got, 0)) > 0)
        got += n;
    closesocket(s);
    reply[got > 0 ? got : 0] = 0;
    return strstr(reply, !strcmp(op, "start") ? "\"started\"" : "\"cancelled\"") != NULL;
}

/* Unescapes a JSON string field while preserving real newlines and tabs (unlike json_value, which flattens \n for
 * single-line console state messages). */
static int json_text_value(const char *line, const char *key, char *out, size_t n)
{
    char pattern[48];
    const char *p;
    size_t o = 0;
    if (!out || !n)
        return 0;
    out[0] = 0;
    _snprintf(pattern, sizeof pattern - 1, "\"%s\": ", key);
    pattern[sizeof pattern - 1] = 0;
    p = strstr(line, pattern);
    if (!p)
        return 0;
    p += strlen(pattern);
    if (*p != '"')
        return 0;
    for (p++; *p && *p != '"' && o + 1 < n; p++) {
        if (*p == '\\' && p[1]) {
            p++;
            if (*p == 'n')
                out[o++] = '\n';
            else if (*p == 'r')
                out[o++] = '\r';
            else if (*p == 't')
                out[o++] = '\t';
            else if (*p == 'u') {
                unsigned code = 0;
                if (strlen(p) >= 5 && sscanf(p + 1, "%4x", &code) == 1 && code > 0 && code < 128)
                    out[o++] = (char)code;
                else
                    out[o++] = '?';
                p += strlen(p) >= 5 ? 4 : strlen(p) - 1;
            } else
                out[o++] = *p;
            continue;
        }
        out[o++] = *p;
    }
    out[o] = 0;
    return 1;
}

/* Proxies one rcon command through the local backend when an owned custom-game server is active (custom_server.py
 * generates a per-session random password that is never written to r1xo.ini). Returns:
 *  -1 = control channel unavailable or no owned custom server is active (caller should send direct UDP rcon)
 *   1 = owned server answered (reply written to reply[0..reply_size-1])
 *   0 = owned server is active (target_out set) but did not answer within wait_ms */
int ctl_rcon(const char *cmd, ULONGLONG wait_ms, char *reply, size_t reply_size,
             char *target_out, size_t target_size)
{
    enum { RAW_MAX = 32768 };
    char esc[1200], req[1400], state[32], *raw;
    SOCKET s;
    DWORD timeout;
    int n, got = 0;
    if (reply && reply_size)
        reply[0] = 0;
    if (target_out && target_size)
        target_out[0] = 0;
    if (!cmd || !*cmd)
        return -1;
    s = ctl_connect(250);
    if (s == INVALID_SOCKET)
        return -1;
    raw = (char *)malloc(RAW_MAX);
    if (!raw) {
        closesocket(s);
        return -1;
    }
    ctl_json_str(esc, sizeof esc, cmd);
    _snprintf(req, sizeof req - 1, "{\"op\": \"rcon\", \"cmd\": \"%s\", \"wait_ms\": %llu}\n",
              esc, (unsigned long long)wait_ms);
    req[sizeof req - 1] = 0;
    timeout = (DWORD)(wait_ms > 45000 ? 48000 : wait_ms + 2500);
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof timeout);
    if (send(s, req, (int)strlen(req), 0) != (int)strlen(req)) {
        closesocket(s);
        free(raw);
        return -1;
    }
    while (got < RAW_MAX - 1 && (n = recv(s, raw + got, RAW_MAX - 1 - got, 0)) > 0) {
        got += n;
        raw[got] = 0;
        if (strchr(raw, '\n'))
            break;
    }
    closesocket(s);
    raw[got > 0 ? got : 0] = 0;
    if (!json_value(raw, "state", state, sizeof state) || strcmp(state, "ok") != 0) {
        free(raw);
        return -1;
    }
    if (target_out && target_size)
        json_value(raw, "target", target_out, target_size);
    if (strstr(raw, "\"got\": true") == NULL) {
        free(raw);
        return 0;
    }
    if (reply && reply_size)
        json_text_value(raw, "reply", reply, reply_size);
    free(raw);
    return 1;
}

static int json_int_value(const char *line, const char *key, int *out)
{
    char pattern[48];
    const char *p;
    char *end = NULL;
    long v;
    if (!line || !key || !out)
        return 0;
    _snprintf(pattern, sizeof pattern - 1, "\"%s\":", key);
    pattern[sizeof pattern - 1] = 0;
    p = strstr(line, pattern);
    if (!p)
        return 0;
    p += strlen(pattern);
    while (*p == ' ' || *p == '\t')
        p++;
    if (!*p || (*p != '-' && (*p < '0' || *p > '9')))
        return 0;
    v = strtol(p, &end, 10);
    if (end == p)
        return 0;
    *out = (int)v;
    return 1;
}

/* Fetches the persisted custom-room options from the local backend so the Scaleform Advanced Options view
 * reflects saved settings on startup instead of resetting to defaults. Returns 1 on state=="ok". */
int ctl_get_room_options(int *cheats, int *bots, int *botfill, char *botdiff,
                         size_t botdiff_size, int *legacy)
{
    static const char req[] = "{\"op\": \"get_room_options\"}\n";
    char raw[512], state[32];
    SOCKET s = ctl_connect(300);
    DWORD timeout = 1500;
    int n, got = 0;
    if (s == INVALID_SOCKET)
        return 0;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof timeout);
    if (send(s, req, (int)(sizeof req - 1), 0) != (int)(sizeof req - 1)) {
        closesocket(s);
        return 0;
    }
    while (got < (int)sizeof raw - 1 && (n = recv(s, raw + got, (int)sizeof raw - 1 - got, 0)) > 0) {
        got += n;
        raw[got] = 0;
        if (strchr(raw, '\n'))
            break;
    }
    closesocket(s);
    raw[got > 0 ? got : 0] = 0;
    if (!json_value(raw, "state", state, sizeof state) || strcmp(state, "ok") != 0)
        return 0;
    if (cheats)
        json_int_value(raw, "cheats", cheats);
    if (bots)
        json_int_value(raw, "bots", bots);
    if (botfill)
        json_int_value(raw, "botfill", botfill);
    if (botdiff && botdiff_size)
        json_value(raw, "bot_difficulty", botdiff, botdiff_size);
    if (legacy)
        json_int_value(raw, "legacy", legacy);
    return 1;
}

/* Query a single item's quantity from the local backend's store319.sqlite via control channel. */
int ctl_inventory_get_item(int item_id, int *out_qty)
{
    char req[96], raw[512], state[32];
    SOCKET s;
    DWORD timeout = 800;
    int len, n, got = 0;
    len = _snprintf(req, sizeof req, "{\"op\": \"inventory_get\", \"item_id\": %d}\n", item_id);
    if (len <= 0 || len >= (int)sizeof req)
        return 0;
    s = ctl_connect(200);
    if (s == INVALID_SOCKET)
        return 0;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof timeout);
    if (send(s, req, len, 0) != len) {
        closesocket(s);
        return 0;
    }
    while (got < (int)sizeof raw - 1 && (n = recv(s, raw + got, (int)sizeof raw - 1 - got, 0)) > 0) {
        got += n;
        raw[got] = 0;
        if (strchr(raw, '\n'))
            break;
    }
    closesocket(s);
    raw[got > 0 ? got : 0] = 0;
    if (!json_value(raw, "state", state, sizeof state) || strcmp(state, "ok") != 0)
        return 0;
    return out_qty ? json_int_value(raw, "quantity", out_qty) : 1;
}

/* Set (is_delta == 0) or add a signed pending delta (is_delta != 0) to an item in store319.sqlite. */
int ctl_inventory_mutate(int item_id, int value, int is_delta, int *out_qty)
{
    char req[160], raw[512], state[32];
    SOCKET s;
    DWORD timeout = 1500;
    int len, n, got = 0;
    if (is_delta)
        len = _snprintf(req, sizeof req, "{\"op\": \"inventory_adjust\", \"item_id\": %d, \"delta\": %d}\n",
                        item_id, value);
    else
        len = _snprintf(req, sizeof req, "{\"op\": \"inventory_set\", \"item_id\": %d, \"quantity\": %d}\n",
                        item_id, value);
    if (len <= 0 || len >= (int)sizeof req)
        return 0;
    s = ctl_connect(300);
    if (s == INVALID_SOCKET)
        return 0;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof timeout);
    if (send(s, req, len, 0) != len) {
        closesocket(s);
        return 0;
    }
    while (got < (int)sizeof raw - 1 && (n = recv(s, raw + got, (int)sizeof raw - 1 - got, 0)) > 0) {
        got += n;
        raw[got] = 0;
        if (strchr(raw, '\n'))
            break;
    }
    closesocket(s);
    raw[got > 0 ? got : 0] = 0;
    if (!json_value(raw, "state", state, sizeof state) || strcmp(state, "ok") != 0)
        return 0;
    if (out_qty)
        json_int_value(raw, "quantity", out_qty);
    return 1;
}

/* cx_backend: is the control channel there? */
static void __cdecl cmd_cx_backend(void)
{
    SOCKET s = ctl_connect(500);
    if (s == INVALID_SOCKET) {
        out("cx_backend: no control channel on 127.0.0.1:%d (older backend, or it is not running); joins use "
            "startgame.trigger\n", backend_ctl_port());
        return;
    }
    closesocket(s);
    out("cx_backend: control channel on 127.0.0.1:%d answers\n", backend_ctl_port());
}

void backend_ctl_register(void)
{
    command_add("cx_backend", cmd_cx_backend);
}
