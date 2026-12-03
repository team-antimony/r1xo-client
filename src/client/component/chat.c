/* ---- in-game chat goes to the game server ----
 * QA has two chat inputs and both end in the lobby's room object (dwRoomImp, dword 0x78B0708, vftable 0xC7EBA4):
 *   - the engine's message mode (chatmodepublic / chatmodeteam; key handler 0x462150): on Enter it asks the room
 *     whether its chat channel is up (vfunc +80, 0x6E4EA0) and then calls the room's send (vfunc +64 all, +68 team);
 *     only when the channel is down does it send  say "<text>"  to the game server (0x463A20, the reliable command)
 *   - the Scaleform chat box (AS SendChatMessage, 0x5E4760): channel 3 "Room Chat" and 5 "Room Team Chat" call the
 *     same two sends
 * The sends (0x6E4D80, 0x6E4DE0) post the line to the Demonware chat channel "chat.room" / "chat.roomteam". With
 * r1-mod that lobby is each player's own local backend, so the line reached nobody: no other player, and not the
 * game server (reported 2026-11-10; `say` typed in the console did work).
 *
 * The two vftable slots are replaced. In a match (connection state 10) the text goes to the game server as the
 * engine's own  say "<text>"  /  say_team "<text>"  reliable command, which r1-server broadcasts under the
 * player's name; outside a match the original send runs, so the room and lobby are unchanged. [r1-mod]
 * chat_to_server=0 in r1-mod.ini leaves the game as it was. */
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"

#define VA_ROOM_VFTABLE   0xC7EBA4u
#define SLOT_SEND_ROOM    16        /* +64: 0x6E4D80 */
#define SLOT_SEND_TEAM    17        /* +68: 0x6E4DE0 */
#define VA_SEND_ROOM      0x6E4D80u
#define VA_SEND_TEAM      0x6E4DE0u
#define VA_RELIABLE_CMD   0x463A20u /* cdecl (const char *command) */
#define VA_CONNSTATE      0x1A2E7ECu

/* thiscall (this in ecx, the text on the stack, callee pops) written as fastcall with an unused edx */
typedef int(__fastcall *room_send_t)(void *self, void *edx, const char *text);

static room_send_t g_orig_room, g_orig_team;
static volatile LONG g_sent;
static int g_installed;

static int in_match(void)
{
    __try {
        return *(volatile int *)A(VA_CONNSTATE) == 10;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

/* say "<text>": the text without quotes, control characters or a trailing backslash, at most 150 bytes as the
 * engine's own input allows. Returns 0 for an empty line. */
static int to_server(const char *text, int team)
{
    char line[224];
    size_t n = 0, i;
    if (!text)
        return 0;
    n = (size_t)_snprintf(line, sizeof line - 1, team ? "say_team \"" : "say \"");
    for (i = 0; text[i] && i < 150 && n < sizeof line - 3; i++) {
        unsigned char c = (unsigned char)text[i];
        if (c < 0x20 || c == 0x7F)
            continue;
        line[n++] = c == '"' ? '\'' : (char)c;
    }
    while (n > 0 && (line[n - 1] == '\\' || line[n - 1] == ' '))
        n--;
    if (line[n - 1] == '"') /* nothing but the opening quote is left */
        return 0;
    line[n++] = '"';
    line[n] = 0;
    __try {
        ((void(__cdecl *)(const char *))A(VA_RELIABLE_CMD))(line);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    InterlockedIncrement(&g_sent);
    return 1;
}

static int __fastcall room_send_hook(void *self, void *edx, const char *text)
{
    if (in_match()) {
        to_server(text, 0);
        return 0;
    }
    return g_orig_room(self, edx, text);
}

static int __fastcall team_send_hook(void *self, void *edx, const char *text)
{
    if (in_match()) {
        to_server(text, 1);
        return 0;
    }
    return g_orig_team(self, edx, text);
}

static int set_slot(int slot, void *fn, uintptr_t expect, room_send_t *orig)
{
    void **entry = (void **)A(VA_ROOM_VFTABLE) + slot;
    DWORD old;
    if ((uintptr_t)*entry != A(expect))
        return 0; /* not the build this was written for */
    *orig = (room_send_t)*entry;
    if (!VirtualProtect(entry, sizeof *entry, PAGE_READWRITE, &old))
        return 0;
    *entry = fn;
    VirtualProtect(entry, sizeof *entry, old, &old);
    return 1;
}

/* cx_chat               say whether chat goes to the game server and how many lines were sent
 * cx_chat test <text>   send <text> through the room's chat function (the path the chat box takes) */
static void __cdecl cmd_cx_chat(void)
{
    /* cx_chat test <text>: call the room's send through its vftable, exactly as the chat box and message mode do,
     * to check the reroute without typing in the box */
    if (Cmd_Argc() >= 3 && !strcmp(Cmd_Argv(1), "test")) {
        if (g_installed <= 0 || !in_match()) {
            /* outside a match the room's own send would run, and it faults without a joined room */
            out("cx_chat test: only in a match with the reroute on\n");
            return;
        }
        __try {
            void **room = *(void ***)A(0x78B0708u);
            if (!room) {
                out("cx_chat test: the room object does not exist yet\n");
                return;
            }
            ((room_send_t)(*(void ***)room)[SLOT_SEND_ROOM])(room, NULL, Cmd_Argv(2));
            out("cx_chat test: sent through the room's chat function (%s; %ld to the server so far)\n",
                in_match() ? "in a match" : "not in a match: the lobby channel got it", g_sent);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            out("cx_chat test: the call failed\n");
        }
        return;
    }
    if (g_installed > 0)
        out("chat: in a match the chat box and message mode send say / say_team to the game server (%ld sent)\n", g_sent);
    else if (g_installed < 0)
        out("chat: not installed (the room's chat functions were not recognised)\n");
    else
        out("chat: off (chat_to_server=0 in r1-mod.ini): the game sends chat to the lobby channel\n");
}

/* ---- 3.19: the same choice, one branch ----
 * 3.19's message mode on Enter (0x5B57E0) builds  say "<text>"  /  say_team "<text>"  in a match and asks the room
 * (dword 0x82E13FC, vfunc +92) whether its chat channel is up: if so the line goes to the Demonware room (+76 all,
 * +80 team; the lobby backend then relays it to the match server, with the room's flood limit, "你不能频繁的发送信息"),
 * else the game hands the line to the server itself (the forward at 0x5B58E5). r1-mod turns the branch after that
 * check (0x5B58C0 jz -> jmp) so a match always takes the server path. Outside a match the function does not get
 * there, so the lobby's chat is unchanged. cx_chat 0|1 switches at run time and saves chat_to_server. */
#define EA319_CHAT_BRANCH 0x5B58C0u /* 74 23: jz to the server path when the room's channel is down */

static int set_branch_319(int to_server)
{
    unsigned char *p = (unsigned char *)A(EA319_CHAT_BRANCH);
    unsigned char want = to_server ? 0xEB : 0x74;
    DWORD old;
    if ((p[0] != 0x74 && p[0] != 0xEB) || p[1] != 0x23)
        return 0;
    if (p[0] == want)
        return 1;
    if (!VirtualProtect(p, 1, PAGE_EXECUTE_READWRITE, &old))
        return 0;
    p[0] = want;
    VirtualProtect(p, 1, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 2);
    return 1;
}

static void __cdecl cmd_cx_chat_319(void)
{
    unsigned char *p = (unsigned char *)A(EA319_CHAT_BRANCH);
    if (Cmd_Argc() >= 2) {
        char ini[MAX_PATH];
        int on = atoi(Cmd_Argv(1)) != 0;
        if (!set_branch_319(on)) {
            out("cx_chat: 3.19's chat branch at 0x%x was not recognised\n", EA319_CHAT_BRANCH);
            return;
        }
        _snprintf(ini, sizeof ini, "%sr1-mod.ini", g_dir);
        WritePrivateProfileStringA("r1-mod", "chat_to_server", on ? "1" : "0", ini);
    }
    out("chat in a match: %s\n", p[0] == 0xEB ? "to the game server (say / say_team), cx_chat 0 for the room"
                                              : "through the lobby room (the game's own), cx_chat 1 for the server");
}

/* ---- 3.19: chatmodepublic / chatmodeteam open the engine's message line instead of the Scaleform chat box ----
 * 3.19 kept IW's message mode whole: the keycatcher bit 0x20 (dword 0x76446A8), the per-client chat field
 * (0x7508B98, stride 0xD28, team flag at +0x118), the key routing to 0x5B57E0 (Enter sends, Esc closes) and the
 * "Say: " / "Say Team: " line in every HUD draw (0x54B3F0, 0x5722B0, ...). Only the way in is gone: both commands
 * (0x528300 public, 0x528320 team; Enter / the team-chat key end in one of them) now open UI menu 12, the Scaleform
 * chat box (Tencent's lobby chat). In a match r1-mod opens the message line the way IW4 does (iw4mp 0x5A2140:
 * clear the field, set the team flag, width 588 / 543, charHeight 16, keycatcher ^= 0x20); outside a match, and
 * with cx_chatbox 1, the game's own handler runs. The typed line leaves through 0x5B57E0, so with cx_chat 1 it is a
 * say / say_team to the game server. */
#define EA319_CMD_CHATPUBLIC 0x528300u /* 51 83 3D <state 0x34F41A4> 07 ... */
#define EA319_CMD_CHATTEAM   0x528320u /* 51 A1 <dvar 0x765878C> ... */
#define EA319_UI_STATE       0x34F41A4u
#define EA319_TEAMCHAT_DVAR  0x765878Cu
#define EA319_OPEN_MENU      0x60B800u /* cdecl (int localClient, int menu) */
#define EA319_KEYCATCHERS    0x76446A8u
#define EA319_CONNSTATE      0x76446B0u
#define EA319_CHAT_FIELD     0x7508B98u
#define CHAT_FIELD_STRIDE    0xD28u

#define EA319_KEY_CLEARSTATES 0x5B6830u /* cdecl (int localClient): a key-up for every held key */
#define EA319_STR_EXE_SAYTEAM 0xDBE66Cu
#define EA319_STR_EXE_SAY     0xDBE680u
#define CHAT_LINE_SIZE_DEFAULT 10

static int g_iw_chat = 1; /* 1: the IW message line in a match, 0: the Scaleform chat box */
static int g_line_size = CHAT_LINE_SIZE_DEFAULT; /* the line's charHeight in 480-line units; IW4 used 16 */

/* The line's label is "%s: " with the localized EXE_SAY / EXE_SAYTEAM, which 3.19's string tables no longer have,
 * so the raw key was drawn ("EXE_SAYTEAM: ..." 2026-11-18). The lookup (0x750010) hands back its input when the key
 * is missing, so the draws (HUD 0x54B3F0, 0x5722B0: mov esi / push <string>) are pointed at plain text instead. */
static const char g_say[] = "Say", g_say_team[] = "Say Team";
static const unsigned g_label_sites[] = {0x55A302u, 0x55A309u, 0x571697u, 0x57169Eu, 0x573778u,
                                         0x57378Eu, 0x573795u, 0x5737ABu, 0x58C0F3u, 0x58C0FAu};

static int patch_say_labels_319(void)
{
    unsigned i, done = 0;
    for (i = 0; i < sizeof g_label_sites / sizeof g_label_sites[0]; i++) {
        unsigned char *p = (unsigned char *)A(g_label_sites[i]);
        unsigned cur, want;
        DWORD old;
        if (p[0] != 0xBE && p[0] != 0x68) /* mov esi, imm32 / push imm32 */
            continue;
        cur = *(unsigned *)(p + 1);
        if (cur == (unsigned)A(EA319_STR_EXE_SAYTEAM))
            want = (unsigned)(uintptr_t)g_say_team;
        else if (cur == (unsigned)A(EA319_STR_EXE_SAY))
            want = (unsigned)(uintptr_t)g_say;
        else
            continue;
        if (!VirtualProtect(p + 1, 4, PAGE_EXECUTE_READWRITE, &old))
            continue;
        *(unsigned *)(p + 1) = want;
        VirtualProtect(p + 1, 4, old, &old);
        FlushInstructionCache(GetCurrentProcess(), p, 5);
        done++;
    }
    return (int)done;
}

/* rawmouse.c: no view movement while the line takes the keyboard (3.19 CL_MouseEvent only stops for menus) */
int chat_line_open_319(void)
{
    __try {
        return g_engine && g_engine->build == BUILD_RETAIL_319 && (*(volatile int *)A(0x76446A8u) & 0x20) != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

static int connected_319(void)
{
    __try {
        return *(volatile int *)A(EA319_CONNSTATE) == 10;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

static void open_message_mode_319(int team)
{
    unsigned char *f = (unsigned char *)A(EA319_CHAT_FIELD); /* local client 0 */
    volatile int *kc = (volatile int *)A(EA319_KEYCATCHERS);
    if (*kc & 0x20)
        return;
    /* release what is held first (walking, firing, aiming...): with the line open the key-ups would no longer reach
     * their binds, and the player would keep running while typing */
    ((void(__cdecl *)(int))A(EA319_KEY_CLEARSTATES))(0);
    *(int *)(f + 0x00) = 0;              /* cursor */
    *(int *)(f + 0x04) = 0;              /* scroll */
    *(int *)(f + 0x08) = 256;            /* drawWidth, as 0x5B57E0 leaves it */
    *(int *)(f + 0x0C) = team ? 543 : 588; /* widthInChars (IW4's values) */
    *(float *)(f + 0x10) = (float)g_line_size; /* charHeight: drawn at charHeight / 48 text scale */
    *(int *)(f + 0x14) = 0;              /* fixedSize */
    memset(f + 0x18, 0, 0x100);          /* buffer */
    *(int *)(f + 0x118) = team;
    *kc |= 0x20;
}

static void __cdecl chatmode_public_319(void)
{
    if (g_iw_chat && connected_319()) {
        open_message_mode_319(0);
        return;
    }
    if (*(volatile int *)A(EA319_UI_STATE) != 7)
        ((int(__cdecl *)(int, int))A(EA319_OPEN_MENU))(0, 12);
}

static void __cdecl chatmode_team_319(void)
{
    if (*(volatile int *)(*(uintptr_t *)A(EA319_TEAMCHAT_DVAR) + 12) != 0)
        return; /* the game's own gate: team chat is off */
    if (g_iw_chat && connected_319()) {
        open_message_mode_319(1);
        return;
    }
    if (*(volatile int *)A(EA319_UI_STATE) != 7)
        ((int(__cdecl *)(int, int))A(EA319_OPEN_MENU))(0, 12);
}

static int jmp_to(unsigned va, void *fn)
{
    unsigned char *p = (unsigned char *)A(va);
    DWORD old;
    int rel = (int)((uintptr_t)fn - ((uintptr_t)p + 5));
    if (!VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old))
        return 0;
    p[0] = 0xE9;
    memcpy(p + 1, &rel, 4);
    VirtualProtect(p, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 5);
    return 1;
}

static int hook_chatmode_319(void)
{
    const unsigned char *pub = (const unsigned char *)A(EA319_CMD_CHATPUBLIC);
    const unsigned char *team = (const unsigned char *)A(EA319_CMD_CHATTEAM);
    if (pub[0] == 0xE9 && team[0] == 0xE9)
        return 1; /* already in place */
    if (!(pub[0] == 0x51 && pub[1] == 0x83 && pub[2] == 0x3D && *(const unsigned *)(pub + 3) == (unsigned)A(EA319_UI_STATE)))
        return 0;
    if (!(team[0] == 0x51 && team[1] == 0xA1 && *(const unsigned *)(team + 2) == (unsigned)A(EA319_TEAMCHAT_DVAR)))
        return 0;
    return jmp_to(EA319_CMD_CHATPUBLIC, chatmode_public_319) && jmp_to(EA319_CMD_CHATTEAM, chatmode_team_319);
}

/* cx_chatbox         say which chat input a match uses
 * cx_chatbox 0|1     0: the IW message line (default), 1: the Scaleform chat box; saved as chat_box */
static void __cdecl cmd_cx_chatbox_319(void)
{
    if (Cmd_Argc() >= 2) {
        char ini[MAX_PATH];
        g_iw_chat = atoi(Cmd_Argv(1)) == 0;
        _snprintf(ini, sizeof ini, "%sr1-mod.ini", g_dir);
        ini[sizeof ini - 1] = 0;
        WritePrivateProfileStringA("r1-mod", "chat_box", g_iw_chat ? "0" : "1", ini);
    }
    out("chat input in a match: %s\n", g_iw_chat ? "the IW message line (cx_chatbox 1 for the Scaleform chat box)"
                                                : "the Scaleform chat box (cx_chatbox 0 for the IW message line)");
}

/* cx_chatsize [6-24]   text size of the IW chat line (charHeight in 480-line units, default 10; IW4 used 16);
 *                       saved as chat_line_size, used the next time the line opens */
static void __cdecl cmd_cx_chatsize_319(void)
{
    if (Cmd_Argc() >= 2) {
        char ini[MAX_PATH], text[16];
        int v = atoi(Cmd_Argv(1));
        g_line_size = v < 6 ? 6 : v > 24 ? 24 : v;
        _snprintf(ini, sizeof ini, "%sr1-mod.ini", g_dir);
        ini[sizeof ini - 1] = 0;
        _snprintf(text, sizeof text, "%d", g_line_size);
        WritePrivateProfileStringA("r1-mod", "chat_line_size", text, ini);
    }
    out("chat line size %d (6-24, default %d; cx_chatsize <n>)\n", g_line_size, CHAT_LINE_SIZE_DEFAULT);
}

static void chat_register_319(const char *ini)
{
    command_add("cx_chat", cmd_cx_chat_319);
    command_add("cx_chatbox", cmd_cx_chatbox_319);
    command_add("cx_chatsize", cmd_cx_chatsize_319);
    g_iw_chat = !GetPrivateProfileIntA("r1-mod", "chat_box", 0, ini);
    g_line_size = GetPrivateProfileIntA("r1-mod", "chat_line_size", CHAT_LINE_SIZE_DEFAULT, ini);
    if (g_line_size < 6 || g_line_size > 24)
        g_line_size = CHAT_LINE_SIZE_DEFAULT;
    __try {
        if (patch_say_labels_319() != (int)(sizeof g_label_sites / sizeof g_label_sites[0]))
            out(BRAND_LOG_PREFIX "some 3.19 chat line labels not recognised; they may still read EXE_SAY\n");
        if (!hook_chatmode_319())
            out(BRAND_LOG_PREFIX "3.19 chatmode commands not recognised; chat keys open the Scaleform chat box\n");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out(BRAND_LOG_PREFIX "3.19 chatmode hook failed\n");
    }
    if (!GetPrivateProfileIntA("r1-mod", "chat_to_server", 1, ini))
        return;
    if (set_branch_319(1))
        out(BRAND_LOG_PREFIX "chat in a match goes to the game server (cx_chat)\n");
    else
        out(BRAND_LOG_PREFIX "3.19 chat branch not recognised; chat goes through the lobby room\n");
}

void chat_register(void)
{
    char ini[MAX_PATH];
    _snprintf(ini, sizeof ini, "%sr1-mod.ini", g_dir);
    ini[sizeof ini - 1] = 0;
    if (g_engine && g_engine->build == BUILD_RETAIL_319) {
        chat_register_319(ini);
        return;
    }
    command_add("cx_chat", cmd_cx_chat);
    if (!GetPrivateProfileIntA("r1-mod", "chat_to_server", 1, ini))
        return;
    __try {
        if (set_slot(SLOT_SEND_ROOM, room_send_hook, VA_SEND_ROOM, &g_orig_room) &&
            set_slot(SLOT_SEND_TEAM, team_send_hook, VA_SEND_TEAM, &g_orig_team))
            g_installed = 1;
        else
            g_installed = -1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_installed = -1;
    }
    if (g_installed > 0)
        out(BRAND_LOG_PREFIX "chat box sends to the game server in a match (cx_chat)\n");
    else
        out(BRAND_LOG_PREFIX "chat box not rerouted (room chat functions not recognised)\n");
}
