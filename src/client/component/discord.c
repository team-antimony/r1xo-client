/* ---- Discord rich presence (3.19, off by default) ----
 * Discord's desktop client listens on \\.\pipe\discord-ipc-0..9. A frame is a little-endian opcode (0 handshake,
 * 1 frame, 2 close, 3 ping, 4 pong), a payload length and JSON. After the handshake {"v":1,"client_id":"<app id>"}
 * Discord answers with a READY dispatch, and SET_ACTIVITY frames set what friends see under "Playing <app name>".
 * The app name and the images come from a Discord application (discord.com/developers/applications): its
 * Application ID goes in r1xo.ini as discord_app_id=, images uploaded under Rich Presence > Art Assets are named
 * by discord_image= (default "logo"). No Discord SDK is shipped or loaded.
 *
 * What it shows: in the menus "In the menus"; loading or in a match "<mode> on <map>" (g_gametype and mapname
 * dvars, both registered by name on 3.19), with the time since the match (or the menus) started. The line under
 * the details names the build: the SemVer version (R1_VERSION_LONG; a release is
 * "1.0.0", a pre-release "1.0.0-dev.39+f1fd4ea").
 * It checks every
 * 5 s and sends only on a change (Discord allows 5 updates per 20 s), and reconnects when Discord restarts.
 *
 * r1xo.ini [r1xo] discord=1 turns it on; cx_discord [0|1] toggles it in game, cx_discord alone shows the state. */
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"
#include <time.h>
#include "version.h"

#define OP_HANDSHAKE 0
#define OP_FRAME     1
#define OP_CLOSE     2
#define OP_PING      3
#define OP_PONG      4

static HANDLE g_pipe = INVALID_HANDLE_VALUE;
static volatile LONG g_want;
static char g_app_id[32], g_image[300] = "logo"; /* an asset key, or an https:// image URL (up to 256 chars for Discord) */
static char g_sent[2048];  /* the activity JSON last sent, to send only changes */
static char g_state[240] = "off";
static int g_invite = 1;   /* discord_invite: party + join secret in the activity */
static HANDLE g_wake;
static int g_nonce;
static time_t g_menu_since, g_match_since;
static int g_last_conn = -1;
#define CONNSTATE_ACTIVE  10 /* in a match, as hudinfo.c / thirdperson.c */
#define EA319_ASSET_FIND  0x49CA70u /* cdecl entry (type, name), lookup only (card319.c) */
#define ASSET_STRINGTABLE 37

/* the string body of "key":"..." in one Discord frame (no escapes beyond \\ and \") */
static int json_string(const char *json, const char *key, char *out, size_t n)
{
    char pattern[64];
    const char *s;
    size_t i = 0;
    _snprintf(pattern, sizeof pattern - 1, "\"%s\":\"", key);
    pattern[sizeof pattern - 1] = 0;
    if (!(s = strstr(json, pattern)))
        return 0;
    s += strlen(pattern);
    while (*s && *s != '"' && i + 1 < n) {
        if (*s == '\\' && s[1])
            s++;
        out[i++] = *s++;
    }
    out[i] = 0;
    return i > 0;
}

/* "r1xo:<host>:<port>" -> ip/port; 0 on anything unexpected */
static int parse_join_secret(const char *secret, char *ip, size_t ipn, unsigned short *port)
{
    const char *s, *colon, *q;
    int p = 0;
    size_t hostn, digits = 0;
    if (!secret || strncmp(secret, "r1xo:", 5) != 0)
        return 0;
    s = secret + 5;
    colon = strrchr(s, ':');
    if (!colon)
        return 0;
    hostn = (size_t)(colon - s);
    if (hostn == 0 || hostn >= ipn || hostn > 127)
        return 0;
    if (strspn(s, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.-_") < hostn)
        return 0;
    for (q = colon + 1; *q; q++) {
        if (*q < '0' || *q > '9' || ++digits > 5)
            return 0;
        p = p * 10 + (*q - '0');
    }
    if (digits == 0 || p <= 0 || p > 65535)
        return 0;
    memcpy(ip, s, hostn);
    ip[hostn] = 0;
    *port = (unsigned short)p;
    return 1;
}

/* ACTIVITY_JOIN_REQUEST carries {"user":{"id":"..."}}; the id lives inside the user object
 * and must be a numeric Discord snowflake before it is interpolated back into JSON. */
static int json_user_id(const char *json, char *out, size_t n)
{
    const char *user = strstr(json, "\"user\""), *q;
    if (!user || !json_string(user, "id", out, n))
        return 0;
    for (q = out; *q; q++)
        if (*q < '0' || *q > '9')
            return 0;
    return q > out;
}

static void set_state(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf(g_state, sizeof g_state - 1, fmt, ap);
    va_end(ap);
    out("discord: %s\n", g_state);
}

static void close_pipe(void)
{
    if (g_pipe != INVALID_HANDLE_VALUE)
        CloseHandle(g_pipe);
    g_pipe = INVALID_HANDLE_VALUE;
    g_sent[0] = 0;
}

static int write_frame(int op, const char *json)
{
    DWORD len = (DWORD)strlen(json), done = 0;
    char *buf = (char *)malloc(8 + len);
    int ok;
    if (!buf)
        return 0;
    memcpy(buf, &op, 4);
    memcpy(buf + 4, &len, 4);
    memcpy(buf + 8, json, len);
    ok = WriteFile(g_pipe, buf, 8 + len, &done, NULL) && done == 8 + len;
    free(buf);
    return ok;
}

/* one frame into buf (NUL-terminated, cut to size); returns the opcode, -1 on a broken pipe */
static int read_frame(char *buf, DWORD size)
{
    DWORD head[2], got = 0, left;
    if (!ReadFile(g_pipe, head, sizeof head, &got, NULL) || got != sizeof head)
        return -1;
    left = head[1];
    buf[0] = 0;
    while (left) {
        char chunk[512];
        DWORD want = left < sizeof chunk ? left : sizeof chunk, n = 0;
        if (!ReadFile(g_pipe, chunk, want, &n, NULL) || !n)
            return -1;
        if (strlen(buf) + n < size) {
            size_t at = strlen(buf);
            memcpy(buf + at, chunk, n);
            buf[at + n] = 0;
        }
        left -= n;
    }
    return (int)head[0];
}

/* answers pings and drops other frames waiting in the pipe; 0 when the pipe broke */
static int drain(void)
{
    DWORD avail = 0;
    char buf[2048];
    while (PeekNamedPipe(g_pipe, NULL, 0, NULL, &avail, NULL)) {
        int op;
        if (avail < 8)
            return 1;
        op = read_frame(buf, sizeof buf);
        if (op < 0 || op == OP_CLOSE)
            return 0;
        if (op == OP_PING && !write_frame(OP_PONG, buf))
            return 0;
        if (op != OP_FRAME)
            continue;
        if (strstr(buf, "\"evt\":\"ERROR\"")) {
            set_state("Discord rejected the activity: %.160s", buf);
            continue;
        }
        if (strstr(buf, "\"evt\":\"ACTIVITY_JOIN\"")) {
            char secret[192], ip[128];
            unsigned short port;
            if (json_string(buf, "secret", secret, sizeof secret) &&
                parse_join_secret(secret, ip, sizeof ip, &port)) {
                out("discord: join secret accepted for %s:%u\n", ip, port);
                match_join(ip, port, NULL, NULL, NULL);
            } else {
                out("^1discord: refused a join secret that is not r1xo:<host>:<port>\n");
            }
            continue;
        }
        if (strstr(buf, "\"evt\":\"ACTIVITY_JOIN_REQUEST\"")) {
            /* a friend asked to join: send them the invite; the game only acts
             * on the ACTIVITY_JOIN that comes back with a validated secret */
            char uid[48], json[256];
            if (json_user_id(buf, uid, sizeof uid) && g_pipe != INVALID_HANDLE_VALUE) {
                _snprintf(json, sizeof json,
                          "{\"cmd\":\"SEND_ACTIVITY_JOIN_INVITE\",\"args\":{\"user_id\":\"%s\"},"
                          "\"nonce\":\"%d\"}", uid, ++g_nonce);
                json[sizeof json - 1] = 0;
                if (!write_frame(OP_FRAME, json))
                    return 0;
                out("discord: accepted a join request from %s\n", uid);
            }
            continue;
        }
    }
    return 0;
}

static int connect_discord(void)
{
    char name[64], json[128], reply[2048];
    int i, op;
    for (i = 0; i < 10 && g_pipe == INVALID_HANDLE_VALUE; i++) {
        _snprintf(name, sizeof name, "\\\\.\\pipe\\discord-ipc-%d", i);
        g_pipe = CreateFileA(name, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    }
    if (g_pipe == INVALID_HANDLE_VALUE)
        return 0;
    _snprintf(json, sizeof json, "{\"v\":1,\"client_id\":\"%s\"}", g_app_id);
    if (!write_frame(OP_HANDSHAKE, json) || (op = read_frame(reply, sizeof reply)) < 0) {
        close_pipe();
        set_state("Discord closed the pipe during the handshake");
        return 0;
    }
    if (op == OP_CLOSE || !strstr(reply, "\"READY\"")) {
        close_pipe();
        set_state("Discord refused the handshake: %.150s", reply); /* e.g. code 4000, invalid client id */
        InterlockedExchange(&g_want, 0);
        return 0;
    }
    set_state("connected (%s)", name);
    return 1;
}

/* JSON string body for s (quotes and backslashes escaped, control characters dropped) */
static void json_escape(char *dst, size_t size, const char *s)
{
    size_t n = 0;
    for (; *s && n + 2 < size; s++) {
        if (*s == '"' || *s == '\\')
            dst[n++] = '\\';
        if ((unsigned char)*s >= 0x20)
            dst[n++] = *s;
    }
    dst[n] = 0;
}

static const char *dvar_string(const char *name)
{
    const char *value = NULL;
    __try {
        unsigned char *d = Dvar_FindVar(name);
        if (d)
            value = *(const char **)(d + 0x0C);
        if (value && !value[0])
            value = NULL;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        value = NULL;
    }
    return value;
}

static int dvar_int(const char *name, int fallback)
{
    int value = fallback;
    __try {
        unsigned char *d = Dvar_FindVar(name);
        if (d && d[8] == 5)
            value = *(const int *)(d + 0x0C);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        value = fallback;
    }
    return value;
}

/* Live match player count from 3.19 cgame clientinfo (same verified offsets as card319.c).
 * Returns 0 when not in a match or unreadable; caller falls back to 1. */
#define CG319_TABLE 0x1C1D188u
#define CG319_KEY   0x82C3B58u
#define CG319_XOR   0xFBB2C97Au
#define CG319_CI    0x180C50u
#define CI_STRIDE   1104u
static int match_player_count(void)
{
    int count = 0;
    unsigned n;
    if (!g_engine || g_engine->build != BUILD_RETAIL_319)
        return 0;
    __try {
        unsigned key = *(volatile unsigned *)A(CG319_KEY);
        uintptr_t cg;
        if (key > 64)
            return 0;
        cg = ((volatile unsigned *)A(CG319_TABLE))[key] ^ CG319_XOR;
        if (cg < 0x10000)
            return 0;
        for (n = 0; n < 19; n++) {
            const unsigned char *ci = (const unsigned char *)(cg + CG319_CI + CI_STRIDE * n);
            if (*(const int *)ci)
                count++;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    return count;
}

static const char *mode_name(const char *gt)
{
    static const char *const names[][2] = {
        {"war", "Team Deathmatch"}, {"dm", "Free-for-all"},        {"dom", "Domination"},
        {"sd", "Search and Destroy"}, {"sab", "Sabotage"},         {"koth", "Headquarters"},
        {"ctf", "Capture the Flag"}, {"conf", "Kill Confirmed"},   {"hns", "Hide and Seek"},
        {"dem", "Demolition"},      {"dd", "Demolition"},          {"gun", "Gun Game"},
        {"infect", "Infected"},     {"oic", "One in the Chamber"}, {"tdef", "Team Defender"},
        {"grnd", "Drop Zone"},      {"survival", "Survival"},      {"coop", "Co-op"},
        {"zm", "Zombies"},          {"zombies", "Zombies"},        {"zarena", "Zombie Arena"},
    };
    int i;
    for (i = 0; gt && i < (int)(sizeof names / sizeof names[0]); i++)
        if (_stricmp(gt, names[i][0]) == 0)
            return names[i][1];
    return gt;
}

/* Copy a loaded LocalizeEntry value into dst, stripping CoD color codes (^0..^9) and control chars.
 * Returns 1 when a non-empty localized string was found. */
static int copy_localized(const char *key, char *dst, size_t size)
{
    const char **slot;
    const char *src = NULL;
    size_t n = 0;
    if (!key || !key[0] || size < 2)
        return 0;
    __try {
        slot = localize_entry_slot(key);
        if (slot && *slot && (*slot)[0])
            src = *slot;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        src = NULL;
    }
    if (!src)
        return 0;
    __try {
        for (; *src && n + 1 < size; src++) {
            if (src[0] == '^' && src[1] >= '0' && src[1] <= '9') {
                src++;
                continue;
            }
            if ((unsigned char)*src >= 0x20)
                dst[n++] = *src;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        dst[0] = 0;
        return 0;
    }
    while (n > 0 && dst[n - 1] == ' ')
        n--;
    dst[n] = 0;
    return n > 0;
}

/* Build "MPUI_<UPPER(suffix)>" into out; returns 0 if empty. */
static int make_mpui_key(const char *suffix, char *out, size_t size)
{
    size_t n = 5;
    if (!suffix || !suffix[0] || size <= 6)
        return 0;
    memcpy(out, "MPUI_", 5);
    for (; *suffix && n + 1 < size; suffix++) {
        char c = *suffix;
        out[n++] = (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
    }
    out[n] = 0;
    return n > 5;
}

/* Look up mapname in the loaded mp/coMapList.csv StringTable (col 4 = filename, col 5 = MPUI key).
 * Uses lookup-only EA319_ASSET_FIND so it never allocates a default asset on the background thread. */
static int map_localize_key_from_table(const char *mapname, char *key_out, size_t key_size)
{
    typedef const unsigned char *(__cdecl *find_t)(int, const char *);
    if (!mapname || !mapname[0] || key_size < 2 || !g_engine || g_engine->build != BUILD_RETAIL_319)
        return 0;
    __try {
        const unsigned char *entry = ((find_t)A(EA319_ASSET_FIND))(ASSET_STRINGTABLE, "mp/coMapList.csv");
        const unsigned char *t;
        const char *const *cells;
        int cols, rows, r;
        if (!entry || !entry[16])
            return 0;
        t = *(const unsigned char *const *)(entry + 8);
        if (!t)
            return 0;
        cols = *(const int *)(t + 4);
        rows = *(const int *)(t + 8);
        cells = *(const char *const *const *)(t + 12);
        if (cols <= 5 || rows <= 0 || rows > 4096 || !cells)
            return 0;
        for (r = 0; r < rows; r++) {
            const char *file_col = cells[2 * (r * cols + 4)];
            if (file_col && !_stricmp(file_col, mapname)) {
                const char *loc_col = cells[2 * (r * cols + 5)];
                if (loc_col && loc_col[0]) {
                    _snprintf(key_out, key_size - 1, "%s", loc_col);
                    key_out[key_size - 1] = 0;
                    return 1;
                }
                return 0;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    return 0;
}

/* Resolve the player-facing map title from localization:
 *   1. mp/coMapList.csv col 4 -> col 5 localization key (handles aliases like mp_mountain -> MPUI_SUMMIT)
 *   2. Direct MPUI_<MAP> / MPUI_<stripped> keys (handles rows where col 4 is empty, e.g. mp_cargoship -> Wet Work)
 *   3. Prettified map filename fallback for unlocalized custom maps */
static void resolve_map_title(const char *mapname, char *out_title, size_t size)
{
    char key[96];
    const char *raw;
    size_t i = 0;
    int up = 1;
    if (!mapname || !mapname[0] || size < 2) {
        if (size >= 2) {
            out_title[0] = '?';
            out_title[1] = 0;
        }
        return;
    }
    if (map_localize_key_from_table(mapname, key, sizeof key) && copy_localized(key, out_title, size))
        return;
    if (make_mpui_key(mapname, key, sizeof key) && copy_localized(key, out_title, size))
        return;
    if (!_strnicmp(mapname, "mp_", 3) && make_mpui_key(mapname + 3, key, sizeof key) &&
        copy_localized(key, out_title, size))
        return;
    if (!_strnicmp(mapname, "coop_survival_mp_", 17) && make_mpui_key(mapname + 17, key, sizeof key) &&
        copy_localized(key, out_title, size))
        return;
    if (!_strnicmp(mapname, "coop_evac_mp_", 13) && make_mpui_key(mapname + 13, key, sizeof key) &&
        copy_localized(key, out_title, size))
        return;

    /* Fallback: "mp_crash_tropical" -> "Crash Tropical" */
    if (!_strnicmp(mapname, "coop_survival_mp_", 17))
        raw = mapname + 17;
    else if (!_strnicmp(mapname, "coop_evac_mp_", 13))
        raw = mapname + 13;
    else if (!_strnicmp(mapname, "mp_", 3) || !_strnicmp(mapname, "zm_", 3) || !_strnicmp(mapname, "za_", 3))
        raw = mapname + 3;
    else
        raw = mapname;
    for (; raw[i] && i + 1 < size; i++) {
        char c = raw[i] == '_' ? ' ' : raw[i];
        out_title[i] = up && c >= 'a' && c <= 'z' ? (char)(c - 32) : c;
        up = c == ' ';
    }
    out_title[i] = 0;
}

/* the activity JSON for the game's current state */
static void build_activity(char *out_json, size_t size)
{
    int conn = *(volatile int *)A(EA319_CONNSTATE);
    const char *map = dvar_string("mapname"), *gt = dvar_string("g_gametype");
    char details[128], map_title[96], map_esc[128], mode_esc[96], image[320];
    time_t since;
    /* 0 menus, 1..8 connecting and loading, 9 primed (waiting for the first snapshot), 10 in a match: the game itself
     * tests `>= 9` for a loaded cgame and `== 10` / `>= 10` for a running match */
    if (conn != g_last_conn) {
        if (conn == CONNSTATE_ACTIVE && g_last_conn != CONNSTATE_ACTIVE)
            g_match_since = time(NULL);
        if (conn == 0 && g_last_conn != 0)
            g_menu_since = time(NULL);
        g_last_conn = conn;
    }
    json_escape(mode_esc, sizeof mode_esc, gt ? mode_name(gt) : "Match");
    json_escape(image, sizeof image, g_image);
    if (conn == 0 || !map || strstr(map, "ui_viewer")) {
        _snprintf(details, sizeof details, "In the menus");
        since = g_menu_since;
    } else {
        resolve_map_title(map, map_title, sizeof map_title);
        json_escape(map_esc, sizeof map_esc, map_title);
        _snprintf(details, sizeof details, "%s on %s", mode_esc, map_esc);
        since = conn == CONNSTATE_ACTIVE ? g_match_since : g_menu_since;
    }
    {
        /* the build, on the line friends see under the details: the version (without -dirty),
         * with "Loading - " in front until the match runs. The image hover keeps the full R1_VERSION_LONG. */
        char ver[48], state[96], *dirty;
        _snprintf(ver, sizeof ver, "%s", R1_VERSION_LONG);
        ver[sizeof ver - 1] = 0;
        if ((dirty = strstr(ver, "-dirty")) != NULL)
            *dirty = 0;
        _snprintf(state, sizeof state, "%s%s", conn > 0 && conn < CONNSTATE_ACTIVE ? "Loading - " : "", ver);
        state[sizeof state - 1] = 0;
        _snprintf(out_json, size, "{\"details\":\"%s\",\"state\":\"%s\",\"timestamps\":{\"start\":%lld},"
                  "\"assets\":{\"large_image\":\"%s\",\"large_text\":\"" BRAND_NAME " %s | %s\"}",
                  details, state, (long long)since, image, R1_VERSION_LONG, details);
    }
    {
        /* joinable while a cx_match/connect target exists: Discord's Join
         * button sends ACTIVITY_JOIN back with this secret, which drain()
         * validates before match_join(). Party id is the same target. */
        char ip[128], secret[192];
        unsigned short port;
        size_t used = strlen(out_json);
        if (g_invite && match_current_target(ip, sizeof ip, &port)) {
            int players = conn == CONNSTATE_ACTIVE ? match_player_count() : 0;
            int max_players = conn == CONNSTATE_ACTIVE ? dvar_int("sv_maxclients", 18) : 18;
            if (max_players < 1 || max_players > 32)
                max_players = 18;
            if (players < 1)
                players = 1;
            if (players > max_players)
                max_players = players;
            _snprintf(secret, sizeof secret - 1, "r1xo:%s:%u", ip, port);
            secret[sizeof secret - 1] = 0;
            _snprintf(out_json + used, size - used,
                      ",\"party\":{\"id\":\"%s\",\"size\":[%d,%d]},\"secrets\":{\"join\":\"%s\"},"
                      "\"instance\":true}", secret, players, max_players, secret);
        } else {
            _snprintf(out_json + used, size - used, "}");
        }
        out_json[size - 1] = 0;
    }
}

static int send_activity(const char *activity)
{
    char json[2048];
    _snprintf(json, sizeof json, "{\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":%lu,\"activity\":%s},\"nonce\":\"%d\"}",
              GetCurrentProcessId(), activity ? activity : "null", ++g_nonce);
    return write_frame(OP_FRAME, json);
}

static DWORD WINAPI discord_thread(LPVOID unused)
{
    int logged_wait = 0;
    (void)unused;
    for (;;) {
        if (g_want && g_app_id[0]) {
            char activity[2048];
            if (g_pipe == INVALID_HANDLE_VALUE && !connect_discord()) {
                if (!logged_wait && g_want)
                    out("discord: Discord is not running; trying again every 30 s\n");
                logged_wait = 1;
                WaitForSingleObject(g_wake, 30000);
                continue;
            }
            logged_wait = 0;
            if (!drain()) {
                close_pipe();
                set_state("Discord went away; waiting for it");
                continue;
            }
            build_activity(activity, sizeof activity);
            if (strcmp(activity, g_sent) != 0) {
                if (!send_activity(activity)) {
                    close_pipe();
                    continue;
                }
                strncpy(g_sent, activity, sizeof g_sent - 1);
                _snprintf(g_state, sizeof g_state - 1, "showing %.180s", activity);
            }
        } else if (g_pipe != INVALID_HANDLE_VALUE) {
            send_activity(NULL); /* clears the status before the pipe closes */
            close_pipe();
            set_state("off");
        }
        WaitForSingleObject(g_wake, 5000);
    }
    return 0;
}

static void cmd_cx_discord(void)
{
    if (Cmd_Argc() > 1) {
        if (!g_app_id[0]) {
            out("discord: set discord_app_id= in r1xo.ini first (your Discord application's ID), then restart\n");
            return;
        }
        InterlockedExchange(&g_want, atoi(Cmd_Argv(1)) != 0);
        SetEvent(g_wake);
        out("discord: %s\n", g_want ? "turning on" : "turning off");
        return;
    }
    out("cx_discord %d: %s\n", (int)g_want, g_state);
}

void discord_start(void)
{
    char ini[MAX_PATH];
    r1cfg_ini_path(ini, sizeof ini);
    r1cfg_get(ini, "discord_app_id", "", g_app_id, sizeof g_app_id);
    r1cfg_get(ini, "discord_image", "logo", g_image, sizeof g_image);
    g_invite = r1cfg_int(ini, "discord_invite", 1) != 0;
    InterlockedExchange(&g_want, r1cfg_int(ini, "discord", 0) != 0);
    g_menu_since = time(NULL);
    g_wake = CreateEventA(NULL, FALSE, FALSE, NULL);
    CreateThread(NULL, 0, discord_thread, NULL, 0, NULL);
    if (g_want && !g_app_id[0])
        out("discord: discord=1 but no discord_app_id= in r1xo.ini; rich presence stays off\n");
    else if (g_want)
        out("discord: rich presence on (app %s)\n", g_app_id);
}

void discord_register(void)
{
    command_add("cx_discord", cmd_cx_discord);
}
