/* ---- bind any command to a key (after h1-mod's binding component) ----
 * The games' own bindings are numbers into a fixed list of actions (3.19: 105 names at 0xE582AC, QA: 99 at 0xCE1CC0),
 * and they are saved in playerdata, so a binding cannot hold command text there. r1-mod keeps its own:
 *   cx_bind <key> <command ...>   e.g. cx_bind f5 say !help, cx_bind mouse4 cx_thirdperson 1, cx_bind kp_plus +attack
 *   cx_unbind <key>, cx_binds     (saved in r1-mod_binds.txt next to the DLL: one "key command" per line)
 * The key is taken from the game window (overlay.cpp's window hook calls binds_key): it fires only while the game has
 * no input catcher set (in a match, not in a menu, chat or the console), and the game does not also see a bound key.
 * A command starting with + runs again with - when the key goes up (IW's +/- pairs). Commands go through the same
 * line runner as the console (console.c), so engine commands, dvars and cx_ commands all work.
 * Keys: a-z, 0-9, f1-f12, kp_0..kp_9, kp_plus, kp_minus, kp_star, kp_slash, kp_enter, kp_del, ins, del, home, end,
 * pgup, pgdn, up, down, left, right, tab, space, backspace, mouse3, mouse4, mouse5, mwheelup, mwheeldown, and the
 * punctuation keys by their character. */
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"
#include "component/overlay.h"

#define VA_QA_KEYCATCHERS  0x1A2E7E4u
#define VA319_KEYCATCHERS  0x76446A8u
#define KEYCATCH_CONSOLE   1u /* r1-mod's own panels set it too; they take the keys before this runs */

/* a code per bindable key: a virtual-key code, or one of these for the mouse */
enum { K_MOUSE3 = 0x100, K_MOUSE4, K_MOUSE5, K_WHEELUP, K_WHEELDOWN, K_KPENTER, K_COUNT };

static const struct {
    const char *name;
    int code;
} g_names[] = {
    {"f1", VK_F1}, {"f2", VK_F2}, {"f3", VK_F3}, {"f4", VK_F4}, {"f5", VK_F5}, {"f6", VK_F6}, {"f7", VK_F7},
    {"f8", VK_F8}, {"f9", VK_F9}, {"f10", VK_F10}, {"f11", VK_F11}, {"f12", VK_F12},
    {"kp_0", VK_NUMPAD0}, {"kp_1", VK_NUMPAD1}, {"kp_2", VK_NUMPAD2}, {"kp_3", VK_NUMPAD3}, {"kp_4", VK_NUMPAD4},
    {"kp_5", VK_NUMPAD5}, {"kp_6", VK_NUMPAD6}, {"kp_7", VK_NUMPAD7}, {"kp_8", VK_NUMPAD8}, {"kp_9", VK_NUMPAD9},
    {"kp_plus", VK_ADD}, {"kp_minus", VK_SUBTRACT}, {"kp_star", VK_MULTIPLY}, {"kp_slash", VK_DIVIDE},
    {"kp_del", VK_DECIMAL}, {"kp_enter", K_KPENTER}, /* enter with the extended bit */
    {"ins", VK_INSERT}, {"del", VK_DELETE}, {"home", VK_HOME}, {"end", VK_END}, {"pgup", VK_PRIOR},
    {"pgdn", VK_NEXT}, {"up", VK_UP}, {"down", VK_DOWN}, {"left", VK_LEFT}, {"right", VK_RIGHT},
    {"tab", VK_TAB}, {"space", VK_SPACE}, {"backspace", VK_BACK}, {"enter", VK_RETURN},
    {"mouse3", K_MOUSE3}, {"mouse4", K_MOUSE4}, {"mouse5", K_MOUSE5}, {"mwheelup", K_WHEELUP},
    {"mwheeldown", K_WHEELDOWN},
    {";", VK_OEM_1}, {"=", VK_OEM_PLUS}, {",", VK_OEM_COMMA}, {"-", VK_OEM_MINUS}, {".", VK_OEM_PERIOD},
    {"/", VK_OEM_2}, {"[", VK_OEM_4}, {"\\", VK_OEM_5}, {"]", VK_OEM_6}, {"'", VK_OEM_7},
};

static char *g_bind[K_COUNT]; /* command per key code (heap strings) */
static unsigned char g_down[K_COUNT];
static CRITICAL_SECTION g_cs;
static int g_cs_ready;

static int key_code(const char *name)
{
    size_t i;
    if (name[0] && !name[1]) {
        char c = (char)tolower((unsigned char)name[0]);
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
            return toupper((unsigned char)c);
    }
    for (i = 0; i < sizeof g_names / sizeof g_names[0]; i++)
        if (!_stricmp(name, g_names[i].name))
            return g_names[i].code;
    return -1;
}

static void key_name(int code, char *out_name, size_t size)
{
    size_t i;
    if ((code >= 'A' && code <= 'Z') || (code >= '0' && code <= '9')) {
        _snprintf(out_name, size, "%c", tolower(code));
        return;
    }
    for (i = 0; i < sizeof g_names / sizeof g_names[0]; i++)
        if (g_names[i].code == code) {
            _snprintf(out_name, size, "%s", g_names[i].name);
            return;
        }
    _snprintf(out_name, size, "0x%x", code);
}

static void file_path(char *path, size_t size)
{
    _snprintf(path, size, "%sr1-mod_binds.txt", g_dir);
}

static void save(void)
{
    char path[MAX_PATH], name[32];
    FILE *f;
    int k;
    file_path(path, sizeof path);
    f = fopen(path, "w");
    if (!f)
        return;
    fprintf(f, "# r1-mod key bindings (cx_bind): key command\n");
    for (k = 0; k < K_COUNT; k++)
        if (g_bind[k]) {
            key_name(k, name, sizeof name);
            fprintf(f, "%s %s\n", name, g_bind[k]);
        }
    fclose(f);
}

static void set_bind(int code, const char *command)
{
    EnterCriticalSection(&g_cs);
    free(g_bind[code]);
    g_bind[code] = command && command[0] ? _strdup(command) : NULL;
    LeaveCriticalSection(&g_cs);
}

static void load(void)
{
    char path[MAX_PATH], line[512];
    FILE *f;
    int n = 0;
    file_path(path, sizeof path);
    f = fopen(path, "r");
    if (!f)
        return;
    while (fgets(line, sizeof line, f)) {
        char *cmd, *end = line + strlen(line);
        int code;
        while (end > line && (end[-1] == '\n' || end[-1] == '\r' || end[-1] == ' '))
            *--end = 0;
        if (!line[0] || line[0] == '#')
            continue;
        cmd = strchr(line, ' ');
        if (!cmd)
            continue;
        *cmd++ = 0;
        code = key_code(line);
        if (code >= 0) {
            set_bind(code, cmd);
            n++;
        }
    }
    fclose(f);
    if (n)
        out("r1-mod: %d key binding(s) from r1-mod_binds.txt\n", n);
}

static int game_has_input(void)
{
    unsigned catchers;
    __try {
        catchers = *(volatile unsigned *)A(g_engine && g_engine->build == BUILD_RETAIL_319 ? VA319_KEYCATCHERS
                                                                                           : VA_QA_KEYCATCHERS);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 1;
    }
    return (catchers & ~KEYCATCH_CONSOLE) != 0;
}

static void run(const char *command, int release)
{
    char line[600];
    if (release) {
        if (command[0] != '+')
            return;
        _snprintf(line, sizeof line - 1, "-%s", command + 1);
    } else {
        _snprintf(line, sizeof line - 1, "%s", command);
    }
    line[sizeof line - 1] = 0;
    console_run_line(line, 0);
}

/* window thread (= the game's main thread); 1 = the message was a bound key and is taken */
int binds_key(unsigned m, uintptr_t w, intptr_t l)
{
    int code = -1, release = 0;
    char command[512];
    switch (m) {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        if (l & (1 << 30))
            return 0; /* auto-repeat */
        code = (int)w == VK_RETURN && (l & (1 << 24)) ? K_KPENTER : (int)w;
        break;
    case WM_KEYUP:
    case WM_SYSKEYUP:
        code = (int)w == VK_RETURN && (l & (1 << 24)) ? K_KPENTER : (int)w;
        release = 1;
        break;
    case WM_MBUTTONDOWN: code = K_MOUSE3; break;
    case WM_MBUTTONUP: code = K_MOUSE3; release = 1; break;
    case WM_XBUTTONDOWN: code = HIWORD(w) == XBUTTON1 ? K_MOUSE4 : K_MOUSE5; break;
    case WM_XBUTTONUP: code = HIWORD(w) == XBUTTON1 ? K_MOUSE4 : K_MOUSE5; release = 1; break;
    case WM_MOUSEWHEEL: code = GET_WHEEL_DELTA_WPARAM(w) > 0 ? K_WHEELUP : K_WHEELDOWN; break;
    default:
        return 0;
    }
    if (code < 0 || code >= K_COUNT || !g_cs_ready)
        return 0;
    EnterCriticalSection(&g_cs);
    if (!g_bind[code]) {
        LeaveCriticalSection(&g_cs);
        return 0;
    }
    _snprintf(command, sizeof command - 1, "%s", g_bind[code]);
    command[sizeof command - 1] = 0;
    LeaveCriticalSection(&g_cs);
    if (release) {
        if (!g_down[code])
            return 0; /* pressed while the game had input: its release is the game's too */
        g_down[code] = 0;
        run(command, 1);
        return 1;
    }
    if (game_has_input())
        return 0;
    if (code != K_WHEELUP && code != K_WHEELDOWN)
        g_down[code] = 1;
    run(command, 0);
    return 1;
}

static void __cdecl cmd_cx_bind(void)
{
    char command[512] = "", name[32];
    int code, i;
    size_t len = 0;
    if (Cmd_Argc() < 2) {
        out("cx_bind <key> <command ...>   (cx_binds lists them, cx_unbind <key> removes one)\n");
        return;
    }
    code = key_code(Cmd_Argv(1));
    if (code < 0) {
        out("cx_bind: unknown key '%s' (a-z, 0-9, f1-f12, kp_*, mouse3-5, mwheelup/down, ins/del/home/end/pgup/pgdn, ...)\n",
            Cmd_Argv(1));
        return;
    }
    key_name(code, name, sizeof name);
    if (Cmd_Argc() < 3) {
        out("%s = %s\n", name, g_bind[code] ? g_bind[code] : "(not bound by r1-mod)");
        return;
    }
    for (i = 2; i < Cmd_Argc() && len < sizeof command - 2; i++)
        len += _snprintf(command + len, sizeof command - 1 - len, "%s%s", i > 2 ? " " : "", Cmd_Argv(i));
    command[sizeof command - 1] = 0;
    set_bind(code, command);
    save();
    out("%s -> %s\n", name, command);
}

static void __cdecl cmd_cx_unbind(void)
{
    int code = Cmd_Argc() >= 2 ? key_code(Cmd_Argv(1)) : -1;
    if (code < 0) {
        out("cx_unbind <key>\n");
        return;
    }
    set_bind(code, NULL);
    save();
    out("%s unbound (r1-mod's binding; the game's own stays)\n", Cmd_Argv(1));
}

static void __cdecl cmd_cx_binds(void)
{
    char name[32];
    int k, n = 0;
    for (k = 0; k < K_COUNT; k++)
        if (g_bind[k]) {
            key_name(k, name, sizeof name);
            out("  %-10s %s\n", name, g_bind[k]);
            n++;
        }
    out("%d r1-mod key binding(s); they fire in a match only, outside menus, chat and the console\n", n);
}

void binds_register(void)
{
    InitializeCriticalSection(&g_cs);
    g_cs_ready = 1;
    load();
    command_add("cx_bind", cmd_cx_bind);
    command_add("cx_unbind", cmd_cx_unbind);
    command_add("cx_binds", cmd_cx_binds);
}
