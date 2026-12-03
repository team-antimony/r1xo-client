/* ---- Discord rich presence (3.19, off by default) ----
 * Discord's desktop client listens on \\.\pipe\discord-ipc-0..9. A frame is a little-endian opcode (0 handshake,
 * 1 frame, 2 close, 3 ping, 4 pong), a payload length and JSON. After the handshake {"v":1,"client_id":"<app id>"}
 * Discord answers with a READY dispatch, and SET_ACTIVITY frames set what friends see under "Playing <app name>".
 * The app name and the images come from a Discord application (discord.com/developers/applications): its
 * Application ID goes in r1-mod.ini as discord_app_id=, images uploaded under Rich Presence > Art Assets are named
 * by discord_image= (default "logo"). No Discord SDK is shipped or loaded.
 *
 * What it shows: in the menus "In the menus"; loading or in a match "<mode> on <map>" (g_gametype and mapname
 * dvars, both registered by name on 3.19), with the time since the match (or the menus) started. The line under
 * the details names the build: "dev <git commit>" (R1_BRANCH, R1_VERSION_LONG; only a dev build exists so far).
 * It checks every
 * 5 s and sends only on a change (Discord allows 5 updates per 20 s), and reconnects when Discord restarts.
 *
 * r1-mod.ini [r1-mod] discord=1 turns it on; cx_discord [0|1] toggles it in game, cx_discord alone shows the state. */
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
static char g_sent[512];  /* the activity JSON last sent, to send only changes */
static char g_state[200] = "off";
static HANDLE g_wake;
static int g_nonce;
static time_t g_menu_since, g_match_since;
static int g_last_conn = -1;
#define CONNSTATE_ACTIVE 10 /* in a match, as hudinfo.c / thirdperson.c */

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
        if (op == OP_FRAME && strstr(buf, "\"evt\":\"ERROR\""))
            set_state("Discord rejected the activity: %.160s", buf);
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

static const char *mode_name(const char *gt)
{
    static const char *const names[][2] = {
        {"war", "Team Deathmatch"}, {"dm", "Free-for-all"},      {"dom", "Domination"},
        {"sd", "Search and Destroy"}, {"sab", "Sabotage"},       {"koth", "Headquarters"},
        {"ctf", "Capture the Flag"}, {"conf", "Kill Confirmed"}, {"hns", "Hide and Seek"},
    };
    int i;
    for (i = 0; gt && i < (int)(sizeof names / sizeof names[0]); i++)
        if (_stricmp(gt, names[i][0]) == 0)
            return names[i][1];
    return gt;
}

/* the activity JSON for the game's current state */
static void build_activity(char *out_json, size_t size)
{
    int conn = *(volatile int *)A(EA319_CONNSTATE);
    const char *map = dvar_string("mapname"), *gt = dvar_string("g_gametype");
    char details[128], map_esc[96], mode_esc[96], image[320];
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
    if (map && !strncmp(map, "mp_", 3))
        map += 3;
    {
        /* "highrise" -> "Highrise", "crash_tropical" -> "Crash Tropical" */
        char pretty[64];
        size_t i = 0;
        int up = 1;
        for (; map && map[i] && i + 1 < sizeof pretty; i++) {
            char c = map[i] == '_' ? ' ' : map[i];
            pretty[i] = up && c >= 'a' && c <= 'z' ? (char)(c - 32) : c;
            up = c == ' ';
        }
        pretty[i] = 0;
        json_escape(map_esc, sizeof map_esc, map ? pretty : "?");
    }
    json_escape(mode_esc, sizeof mode_esc, gt ? mode_name(gt) : "Match");
    json_escape(image, sizeof image, g_image);
    if (conn == 0 || !map || strstr(map, "ui_viewer")) {
        _snprintf(details, sizeof details, "In the menus");
        since = g_menu_since;
    } else {
        _snprintf(details, sizeof details, "%s on %s", mode_esc, map_esc);
        since = conn == CONNSTATE_ACTIVE ? g_match_since : g_menu_since;
    }
    {
        /* the build, on the line friends see under the details: "<R1_BRANCH> <version>" (without -dirty),
         * with "Loading - " in front until the match runs. The image hover keeps the full R1_VERSION_LONG. */
        char ver[48], state[96], *dirty;
        _snprintf(ver, sizeof ver, "%s", R1_VERSION_LONG);
        ver[sizeof ver - 1] = 0;
        if ((dirty = strstr(ver, "-dirty")) != NULL)
            *dirty = 0;
        _snprintf(state, sizeof state, "%s%s %s", conn > 0 && conn < CONNSTATE_ACTIVE ? "Loading - " : "", R1_BRANCH, ver);
        state[sizeof state - 1] = 0;
        _snprintf(out_json, size, "{\"details\":\"%s\",\"state\":\"%s\",\"timestamps\":{\"start\":%lld},"
                  "\"assets\":{\"large_image\":\"%s\",\"large_text\":\"" BRAND_NAME " %s | %s\"}}",
                  details, state, (long long)since, image, R1_VERSION_LONG, details);
    }
}

static int send_activity(const char *activity)
{
    char json[1536];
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
            char activity[1024];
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
            out("discord: set discord_app_id= in r1-mod.ini first (your Discord application's ID), then restart\n");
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
    _snprintf(ini, sizeof ini, "%sr1-mod.ini", g_dir);
    GetPrivateProfileStringA("r1-mod", "discord_app_id", "", g_app_id, sizeof g_app_id, ini);
    GetPrivateProfileStringA("r1-mod", "discord_image", "logo", g_image, sizeof g_image, ini);
    InterlockedExchange(&g_want, GetPrivateProfileIntA("r1-mod", "discord", 0, ini) != 0);
    g_menu_since = time(NULL);
    g_wake = CreateEventA(NULL, FALSE, FALSE, NULL);
    CreateThread(NULL, 0, discord_thread, NULL, 0, NULL);
    if (g_want && !g_app_id[0])
        out("discord: discord=1 but no discord_app_id= in r1-mod.ini; rich presence stays off\n");
    else if (g_want)
        out("discord: rich presence on (app %s)\n", g_app_id);
}

void discord_register(void)
{
    command_add("cx_discord", cmd_cx_discord);
}
