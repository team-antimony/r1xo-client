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
    fprintf(f, "# " BRAND_NAME " key bindings (cx_bind): key command\n");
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
        out(BRAND_LOG_PREFIX "%d key binding(s) from r1-mod_binds.txt\n", n);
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
    if (m == WM_KEYDOWN) {
        /* the key is taken: drop the character TranslateMessage already queued for it, or a binding that opens
         * an input (T -> chatmodepublic) would find its own letter typed in */
        MSG msg;
        PeekMessageA(&msg, NULL, WM_CHAR, WM_CHAR, PM_REMOVE | PM_NOYIELD);
    }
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
        out("%s = %s\n", name, g_bind[code] ? g_bind[code] : "(not bound by " BRAND_NAME ")");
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
    out("%s unbound (" BRAND_NAME "'s binding; the game's own stays)\n", Cmd_Argv(1));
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
    out("%d " BRAND_NAME " key binding(s); they fire in a match only, outside menus, chat and the console\n", n);
}

/* ---- the game's own bind / unbind / unbindall, typed in the console, kept across restarts ----
 * The game's key table (256 keys x 12 bytes, first dword = action index into the name table, local client 0) is
 * refilled from the profile when it loads, so a console bind is gone next start. r1-mod records each one in
 * r1-mod_gamebinds.txt and writes it back into the table whenever it differs (a thread, every 250 ms). A command that
 * is not one of the game's actions (bind f5 say hi) goes to cx_bind instead. Keys r1-mod keeps also win over a
 * rebind in the game's controls menu; cx_bindforget <key|all> hands a key back to the game. */
#define VA319_KEYTABLE   0x7508CC4u
#define VA_QA_KEYTABLE   0x1A2762Cu
#define VA319_KEYNAMES   0xE57C58u /* {name, code} pairs, NULL-terminated */
#define VA_QA_KEYNAMES   0xCE1670u
#define VA319_ACTIONS    0xE582A8u /* action names by index; 0 = none */
#define VA_QA_ACTIONS    0xCE1CC0u
#define ACTIONS319_COUNT 106
#define ACTIONS_QA_COUNT 99

static short g_game[256]; /* action r1-mod keeps on the key, 0 = unbound, -1 = left to the game */

static int is319(void)
{
    return g_engine && g_engine->build == BUILD_RETAIL_319;
}

static volatile int *key_table(void)
{
    return (volatile int *)A(is319() ? VA319_KEYTABLE : VA_QA_KEYTABLE);
}

static const char *action_name(int index)
{
    const char *n = NULL;
    if (index <= 0 || index >= (is319() ? ACTIONS319_COUNT : ACTIONS_QA_COUNT))
        return NULL;
    __try {
        n = ((const char *const *)A(is319() ? VA319_ACTIONS : VA_QA_ACTIONS))[index];
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        n = NULL;
    }
    return n;
}

static int action_index(const char *name)
{
    int i, count = is319() ? ACTIONS319_COUNT : ACTIONS_QA_COUNT;
    for (i = 1; i < count; i++) {
        const char *n = action_name(i);
        if (n && !_stricmp(n, name))
            return i;
    }
    return 0;
}

/* the game's own key names (its bind parser: one character, 0xNN, or a name from its table) */
static int game_key(const char *name)
{
    if (!name || !name[0])
        return -1;
    if (!name[1])
        return tolower((unsigned char)name[0]);
    if (name[0] == '0' && name[1] == 'x' && strlen(name) == 4)
        return (int)strtol(name + 2, NULL, 16) & 0xFF;
    __try {
        const uintptr_t *p = (const uintptr_t *)A(is319() ? VA319_KEYNAMES : VA_QA_KEYNAMES);
        for (; p[0]; p += 2)
            if (!_stricmp((const char *)p[0], name))
                return (int)p[1] & 0xFF;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return -1;
}

static void game_key_name(int key, char *out_name, size_t size)
{
    if (key > 32 && key < 127 && key != '"' && key != ';') {
        _snprintf(out_name, size, "%c", toupper(key));
        return;
    }
    __try {
        const uintptr_t *p = (const uintptr_t *)A(is319() ? VA319_KEYNAMES : VA_QA_KEYNAMES);
        for (; p[0]; p += 2)
            if ((int)p[1] == key) {
                _snprintf(out_name, size, "%s", (const char *)p[0]);
                return;
            }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    _snprintf(out_name, size, "0x%02x", key);
}

/* 1 while a key bound to +scores is held, with the game window in front (hudinfo.c: the fps / net text follows the
 * scoreboard). The game's key codes are ASCII for printable keys, 9 tab, 32 space, 200-204 mouse 1-5. A controller
 * button bound to +scores (gamepad.c) is not seen here. */
int binds_scores_held(void)
{
    static int action;
    DWORD pid = 0;
    int key;
    volatile int *tab;
    if (!action)
        action = action_index("+scores");
    if (!action)
        return 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    if (pid != GetCurrentProcessId())
        return 0;
    tab = key_table();
    for (key = 1; key < 256; key++) {
        int vk;
        if (tab[3 * key] != action)
            continue;
        if (key == 9 || key == 32)
            vk = key;
        else if (key >= 'a' && key <= 'z')
            vk = toupper(key);
        else if (key >= '0' && key <= '9')
            vk = key;
        else if (key >= 200 && key <= 204)
            vk = key == 200 ? VK_LBUTTON : key == 201 ? VK_RBUTTON : key == 202 ? VK_MBUTTON : key == 203 ? VK_XBUTTON1 : VK_XBUTTON2;
        else
            continue;
        if (GetAsyncKeyState(vk) & 0x8000)
            return 1;
    }
    return 0;
}

/* the game key's r1-mod (cx_bind) code, or -1 */
static int r1_code_of(int key, const char *typed)
{
    int code = key_code(typed);
    if (code >= 0)
        return code;
    if (key >= 'a' && key <= 'z')
        return toupper(key);
    if (key >= '0' && key <= '9')
        return key;
    return -1;
}

static void game_file_path(char *path, size_t size)
{
    _snprintf(path, size, "%sr1-mod_gamebinds.txt", g_dir);
}

static void game_save(void)
{
    char path[MAX_PATH], name[32];
    FILE *f;
    int k, all = 1;
    for (k = 1; k < 256; k++)
        if (g_game[k] < 0)
            all = 0;
    game_file_path(path, sizeof path);
    f = fopen(path, "w");
    if (!f)
        return;
    fprintf(f, "# " BRAND_NAME ": the game's key bindings set in the console (bind / unbind / unbindall): key action\n");
    if (all)
        fprintf(f, "unbindall\n");
    for (k = 1; k < 256; k++) {
        const char *a;
        if (g_game[k] < 0 || (all && g_game[k] == 0))
            continue;
        a = action_name(g_game[k]);
        game_key_name(k, name, sizeof name);
        fprintf(f, "%s %s\n", name, a ? a : "none");
    }
    fclose(f);
}

static void game_load(void)
{
    char path[MAX_PATH], line[256];
    FILE *f;
    int n = 0, k;
    for (k = 0; k < 256; k++)
        g_game[k] = -1;
    game_file_path(path, sizeof path);
    f = fopen(path, "r");
    if (!f)
        return;
    while (fgets(line, sizeof line, f)) {
        char *rest, *end = line + strlen(line);
        int key;
        while (end > line && (end[-1] == '\n' || end[-1] == '\r' || end[-1] == ' '))
            *--end = 0;
        if (!line[0] || line[0] == '#')
            continue;
        if (!_stricmp(line, "unbindall")) {
            for (k = 1; k < 256; k++)
                g_game[k] = 0;
            n++;
            continue;
        }
        rest = strchr(line, ' ');
        if (!rest)
            continue;
        *rest++ = 0;
        key = game_key(line);
        if (key <= 0)
            continue;
        g_game[key] = (short)(_stricmp(rest, "none") ? action_index(rest) : 0);
        n++;
    }
    fclose(f);
    if (n)
        out(BRAND_LOG_PREFIX "%d console key binding(s) from r1-mod_gamebinds.txt\n", n);
}

/* puts the kept bindings back after the profile (or anything else) changed them */
static DWORD WINAPI game_keep_thread(LPVOID unused)
{
    (void)unused;
    for (;;) {
        __try {
            volatile int *t = key_table();
            int k;
            for (k = 1; k < 256; k++)
                if (g_game[k] >= 0 && t[3 * k] != g_game[k])
                    t[3 * k] = g_game[k];
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        Sleep(250);
    }
    return 0;
}

static void game_set(int key, int action)
{
    g_game[key] = (short)action;
    __try {
        key_table()[3 * key] = action;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

/* splits a console line into words, "quoted words" kept whole */
static int split(const char *line, char words[][256], int max)
{
    int n = 0;
    while (*line && n < max) {
        size_t len = 0;
        while (*line == ' ' || *line == '\t')
            line++;
        if (!*line)
            break;
        if (*line == '"') {
            line++;
            while (*line && *line != '"' && len < 255)
                words[n][len++] = *line++;
            if (*line == '"')
                line++;
        } else {
            while (*line && *line != ' ' && *line != '\t' && len < 255)
                words[n][len++] = *line++;
        }
        words[n++][len] = 0;
    }
    return n;
}

int binds_console_line(const char *line)
{
    char w[16][256], name[32], command[512] = "";
    int n, key, code, i, action;
    size_t len = 0;
    n = split(line, w, 16);
    if (n < 1 || (_stricmp(w[0], "bind") && _stricmp(w[0], "unbind") && _stricmp(w[0], "unbindall")))
        return 0;
    if (!g_cs_ready)
        return 0;
    if (!_stricmp(w[0], "unbindall")) {
        for (key = 1; key < 256; key++)
            game_set(key, 0);
        for (code = 0; code < K_COUNT; code++)
            set_bind(code, NULL);
        game_save();
        save();
        out("all keys unbound (kept across restarts; bind keys again to use them)\n");
        return 1;
    }
    if (n < 2) {
        out("%s <key>%s\n", w[0], _stricmp(w[0], "bind") ? "" : " <action or command ...>");
        return 1;
    }
    key = game_key(w[1]);
    if (key <= 0) {
        out("%s: unknown key '%s'\n", w[0], w[1]);
        return 1;
    }
    game_key_name(key, name, sizeof name);
    code = r1_code_of(key, w[1]);
    if (!_stricmp(w[0], "unbind")) {
        game_set(key, 0);
        if (code >= 0 && g_bind[code]) {
            set_bind(code, NULL);
            save();
        }
        game_save();
        out("%s unbound (kept across restarts)\n", name);
        return 1;
    }
    if (n < 3) {
        int cur = 0;
        __try {
            cur = key_table()[3 * key];
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        out("%s = %s%s\n", name, action_name(cur) ? action_name(cur) : "(unbound)",
            g_game[key] >= 0 ? " (kept by " BRAND_NAME ")" : "");
        if (code >= 0 && g_bind[code])
            out("%s also runs: %s (" BRAND_NAME " binding)\n", name, g_bind[code]);
        return 1;
    }
    for (i = 2; i < n && len < sizeof command - 2; i++)
        len += _snprintf(command + len, sizeof command - 1 - len, "%s%s", i > 2 ? " " : "", w[i]);
    command[sizeof command - 1] = 0;
    action = action_index(command);
    if (action) {
        game_set(key, action);
        if (code >= 0 && g_bind[code]) {
            set_bind(code, NULL); /* an r1-mod binding on the key would take it first */
            save();
        }
        game_save();
        out("%s -> %s (kept across restarts)\n", name, action_name(action));
        return 1;
    }
    if (code < 0) {
        out("bind: '%s' is not a game action, and " BRAND_NAME " cannot put commands on %s\n", command, name);
        return 1;
    }
    set_bind(code, command);
    save();
    out("%s -> %s (" BRAND_NAME " binding: runs in a match, outside menus, chat and the console; kept across restarts)\n", name,
        command);
    return 1;
}

static void __cdecl cmd_cx_bindforget(void)
{
    const char *what = Cmd_Argc() >= 2 ? Cmd_Argv(1) : "";
    int key;
    if (!_stricmp(what, "all")) {
        for (key = 0; key < 256; key++)
            g_game[key] = -1;
        game_save();
        out(BRAND_NAME " no longer keeps any key; the game's profile decides them from the next load\n");
        return;
    }
    key = game_key(what);
    if (key <= 0) {
        out("cx_bindforget <key|all>   stop keeping a console bind; the game's own binding comes back on next load\n");
        return;
    }
    g_game[key] = -1;
    game_save();
    out("%s left to the game\n", what);
}

/* 3.19: T and Y open chat as in MW2 (chatmodepublic / chatmodeteam, which chat.c turns into the IW message line).
 * The game's own action for chatmodepublic (91) does nothing in its key handler (0x5B3720 default case), so these are
 * r1-mod bindings. Set once (chat_keys_default=1 in r1-mod.ini afterwards), only on keys with no r1-mod binding, so
 * cx_unbind t / bind t ... stay the player's choice. */
static void default_chat_keys_319(void)
{
    char ini[MAX_PATH];
    int changed = 0;
    if (!is319())
        return;
    _snprintf(ini, sizeof ini, "%sr1-mod.ini", g_dir);
    ini[sizeof ini - 1] = 0;
    if (GetPrivateProfileIntA("r1-mod", "chat_keys_default", 0, ini))
        return;
    if (!g_bind['T']) {
        set_bind('T', "chatmodepublic");
        changed = 1;
    }
    if (!g_bind['Y']) {
        set_bind('Y', "chatmodeteam");
        changed = 1;
    }
    if (changed) {
        save();
        out(BRAND_LOG_PREFIX "T = chatmodepublic, Y = chatmodeteam (cx_unbind t / y to undo)\n");
    }
    WritePrivateProfileStringA("r1-mod", "chat_keys_default", "1", ini);
}

void binds_register(void)
{
    InitializeCriticalSection(&g_cs);
    g_cs_ready = 1;
    load();
    default_chat_keys_319();
    game_load();
    CreateThread(NULL, 0, game_keep_thread, NULL, 0, NULL);
    command_add("cx_bind", cmd_cx_bind);
    command_add("cx_unbind", cmd_cx_unbind);
    command_add("cx_binds", cmd_cx_binds);
    command_add("cx_bindforget", cmd_cx_bindforget);
}
