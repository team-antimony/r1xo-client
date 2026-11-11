/* cx_room                create a room (no start timer runs: see apply_room_settings in onboarding.c), so classes can be
 *                        edited in the room's loadout panel for as long as needed
 * cx_start [ip[:port] [port] [password]]   ask the local lobby backend to push StartGame for this server now
 * cx_match [ip[:port] [port] [password]]   both: create a room, then start 3 s later (joins any r1-server: the
 *                        backend fetches its match key first; password = the server's join password)
 * The backend sends the push once <backend_dir>\startgame.trigger exists ([r1-mod] backend_dir in r1-mod.ini, else
 * R1MOD_BACKEND_DIR, the repository's backend\ folder the launcher found); the client only routes it while in a room. Class edits in the room
 * are written straight to playerdata (everything is owned, so nothing is a preview) and reach the server with the
 * stats the client sends when it connects. Pressing the room's own start button alone in the room also starts at
 * once: the host's all-Ready path, which the backend answers with StartGame. */
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"
#include "component/overlay.h"

static char g_match_target[64];

/* The client keeps its rooms in a fixed pool of two (IDA 0xC8032B0, 9680 bytes each, byte 0 = in use).
 * room.create takes a slot with sub_6C9A90 and dwRoomImp::create (0x6E2650) writes through it without a
 * null check, so a third cx_match in one session (each one created a room and never left it) faulted at
 * 0x6E268D writing 0x25C8. room.leave frees the slot, through the backend when connected (sub_6E4580 ->
 * sub_6E87D0), so wait for a free one before creating. */
#define VA_ROOM_POOL       0xC8032B0u
#define ROOM_POOL_STRIDE   9680u
#define ROOM_POOL_SLOTS    2

static int room_slot_free(void)
{
    int i;
    __try {
        for (i = 0; i < ROOM_POOL_SLOTS; i++)
            if (*(volatile unsigned char *)(A(VA_ROOM_POOL) + ROOM_POOL_STRIDE * i) == 0)
                return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    return 0;
}

static void trigger_path(char *path, size_t n)
{
    char ini[MAX_PATH], dir[MAX_PATH];
    size_t len;
    _snprintf(ini, sizeof ini, "%sr1-mod.ini", g_dir);
    GetPrivateProfileStringA("r1-mod", "backend_dir", "", dir, sizeof dir, ini);
    if (!dir[0] && !GetEnvironmentVariableA("R1MOD_BACKEND_DIR", dir, sizeof dir))
        dir[0] = 0;
    len = strlen(dir);
    _snprintf(path, n, "%s%sstartgame.trigger", dir, len && dir[len - 1] == '\\' ? "" : "\\");
    path[n - 1] = 0;
}

static char g_match_password[64];

/* target from the command's arguments: [ip[:port] [port] [password]], default 127.0.0.1 28960. The password is
 * the server's join password (r1_joinPassword); without one, [r1-mod] join_password in r1-mod.ini. The backend
 * asks that server for its match key with it before it starts the join. */
static void set_target(void)
{
    char ip[48], ini[MAX_PATH];
    const char *port = "28960", *colon;
    int next = 2;
    _snprintf(ip, sizeof ip - 1, "%s", Cmd_Argc() >= 2 ? Cmd_Argv(1) : "127.0.0.1");
    ip[sizeof ip - 1] = 0;
    colon = strchr(ip, ':');
    if (colon) {
        port = Cmd_Argv(1) + (colon - ip) + 1;
        ip[colon - ip] = 0;
    } else if (Cmd_Argc() >= 3) {
        port = Cmd_Argv(2);
        next = 3;
    }
    if (Cmd_Argc() > next) {
        _snprintf(g_match_password, sizeof g_match_password - 1, "%s", Cmd_Argv(next));
    } else {
        _snprintf(ini, sizeof ini, "%sr1-mod.ini", g_dir);
        GetPrivateProfileStringA("r1-mod", "join_password", "", g_match_password, sizeof g_match_password, ini);
    }
    g_match_password[sizeof g_match_password - 1] = 0;
    _snprintf(g_match_target, sizeof g_match_target - 1, "%s %s", ip, port);
    overlay_motd_query(ip, (unsigned short)atoi(port)); /* server name and message of the day for the loading screen */
}

static void request_start(const char *who)
{
    char path[MAX_PATH];
    FILE *f;
    trigger_path(path, sizeof path);
    f = fopen(path, "wb");
    if (!f) {
        out("%s: cannot write %s\n", who, path);
        return;
    }
    fputs(g_match_target, f);
    if (g_match_password[0]) {
        fputc(' ', f);
        fputs(g_match_password, f);
    }
    fclose(f);
    out("%s: StartGame requested for %s%s\n", who, g_match_target, g_match_password[0] ? " (with join password)" : "");
}

/* param: 1 = start the match once the room exists (cx_match), 0 = only the room (cx_room) */
static DWORD WINAPI room_later(LPVOID param)
{
    int waited;
    for (waited = 0; !room_slot_free() && waited < 5000; waited += 100)
        Sleep(100);
    if (!room_slot_free()) {
        out("cx_room: both room slots are still held after room.leave; not creating a room (restart the client)\n");
        return 0;
    }
    Cbuf_AddText("room.create\n");
    if (!param) {
        out("cx_room: room created; edit classes in the room, then cx_start (or the room's start button)\n");
        return 0;
    }
    Sleep(3000);
    request_start("cx_match");
    return 0;
}

static void create_room(int start)
{
    /* leave the room an earlier cx_room / cx_match (or the last match) left behind; room_later creates the new
     * one once the pool has a free slot */
    Cbuf_AddText("room.leave\n");
    CreateThread(NULL, 0, room_later, (LPVOID)(intptr_t)start, 0, NULL);
}

static void __cdecl cmd_cx_room(void)
{
    create_room(0);
}

static void __cdecl cmd_cx_start(void)
{
    set_target();
    request_start("cx_start");
}

static void __cdecl cmd_cx_match(void)
{
    set_target();
    create_room(1);
}

void match_register(void)
{
    command_add("cx_room", cmd_cx_room);
    command_add("cx_start", cmd_cx_start);
    command_add("cx_match", cmd_cx_match);
}

/* "ip port" of the last cx_match / cx_start target, "" before the first (fsmod.c rejoins with it) */
const char *match_last_target(void)
{
    return g_match_target;
}
