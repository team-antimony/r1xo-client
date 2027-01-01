/* ---- 3.19 menu start-up dvars: buttons with no backend, customization switches, and the menu theme ----
 * The 3.19 frontend movie (scaleform/default/codo.gfx) reads these dvars when it builds its bars, so they are set
 * as soon as the engine has registered them, before the menus are built:
 *   ui_enable_supply_drops      PersistentView top bar "Supply Drops" and the drop counter
 *   ui_enable_crafting          LoadoutView "Crafting" tab
 *   cl_demo_enabled             MatchSelectView "Theater" tab (left at game default 1)
 *   ui_lockESports              PersistentView "Esports" button (hidden when 1)
 *   dw_lockGlobalChat           ChattingController: 1 = skips global / big-speaker channels
 *   ui_theme                    ThemeController: 0 CODO, 1 ESport, 2 SDP, 3 Dystopic, 4 Battle City,
 *                               5 Space Station, 6 Custom (when patched codo.gfx is loaded). Read once at start-up.
 *   ui_lockCPCounter            Hide COD Points balance in PersistentView / Pause Menu (opt-in)
 *   ui_lockCPCharger            Hide COD Points recharge button (opt-in)
 *   ui_lock_in_game_complaints  Hide in-game report button in Pause Menu (opt-in)
 *   ui_scaleform_log            Scaleform Logger verbosity 0..3 (opt-in)
 *   ui_enable_hudkit            Enable modular HUD kit in codoingame.gfx (default 1)
 *   ui_unlock_allplaylists      Show every playlist/mode/map in the lobby menus without
 *                                profile gate or console command (set 1 before menus build;
 *                                modes with no server stay refused by the backend)
 *
 * r1xo.ini [r1xo]:
 *   ui_hide_unsupported=1 (default) hides crafting, esports, global chat and dead Tencent buttons
 *                         (supply drops stay enabled by default for local simulation; set
 *                         ui_enable_supply_drops=0 in r1xo.ini to hide them)
 *   ui_theme=0..6 picks a theme; unset or empty leaves the game's own value
 *   ui_lock_cp_counter=0|1, ui_lock_cp_charger=0|1, ui_lock_complaints=0|1,
 *   ui_scaleform_log=0..3, ui_enable_hudkit=0|1 (unset = leave game default)
 *
 * Dvar pointers from tools/data/dvars319.tsv. */
#include "std_include.h"
#include <stdlib.h>
#include "game/game.h"
#include "component/components.h"

#define UI_THEME_PTR   0x33E7948u
#define UI_THEME_COUNT 7
#define UNLOCK_ALLPLAYLISTS_PTR 0x3401E64u

/* 3.19 retail supply drop error callback (sub_4AFA00, __cdecl(char ok, uint32_t err)).
 * sm_ConsumeSupplyDrop (0x4AF7C0) sets word_82C4EF8 = count before sending 139/4 and
 * refuses any new open while word_82C4EF8 != 0 (firing code 2 = "The system is busy").
 * Only the success handler (sub_4B0B80) clears word_82C4EF8 / word_82C4EFC; retail
 * sub_4AFA00 forgets to reset them on error, permanently wedging the UI for the session. */
#define VA319_SUPPLY_CB         0x4AFA00u
#define VA319_SUPPLY_PENDING    0x82C4EF8u
#define VA319_SUPPLY_RECEIVED   0x82C4EFCu
#define VA319_REWARD_LISTENERS  0xC1C85C8u

static const unsigned char g_supply_cb_orig_319[7] = {
    0x55, 0x8B, 0xEC, 0x80, 0x7D, 0x08, 0x00
};

typedef void (__fastcall *r1xo_supply_listener_fn)(void *self, void *edx_unused,
                                                   int ok, int err_code,
                                                   void *items, unsigned int count);

static void __cdecl r1xo_supply_drop_cb_319(char ok, unsigned int err)
{
    int code;
    unsigned int node;
    if (ok)
        return;
    *(unsigned short *)A(VA319_SUPPLY_PENDING) = 0;
    *(unsigned short *)A(VA319_SUPPLY_RECEIVED) = 0;
    if (err == 5u)
        code = 2;       /* @SF_UI_ERROR_REWARD_TASK_FAILED */
    else if (err == 8001u)
        code = 4;       /* @SF_UI_ERROR_REWARD_SUPPLY_DROP_NOT_FOUND */
    else
        code = 1;       /* @SF_UI_ERROR_UKNOWN */
    node = *(unsigned int *)A(VA319_REWARD_LISTENERS);
    while (node) {
        void *listener = *(void **)node;
        r1xo_supply_listener_fn fn = **(r1xo_supply_listener_fn **)listener;
        node = *(unsigned int *)(node + 4);
        fn(listener, NULL, 0, code, NULL, 0);
    }
}

static void install_supply_drop_cb_fix_319(void)
{
    unsigned char *p = (unsigned char *)A(VA319_SUPPLY_CB);
    unsigned char jmp[7];
    DWORD old;
    if (memcmp(p, g_supply_cb_orig_319, sizeof g_supply_cb_orig_319) != 0) {
        out("menu_features: sub_4AFA00 prologue mismatch; supply drop wedge fix skipped\n");
        return;
    }
    if (!VirtualProtect(p, sizeof jmp, PAGE_EXECUTE_READWRITE, &old))
        return;
    memset(jmp, 0x90, sizeof jmp);
    jmp[0] = 0xE9;
    *(int *)(jmp + 1) = (int)((uintptr_t)&r1xo_supply_drop_cb_319 - ((uintptr_t)p + 5));
    memcpy(p, jmp, sizeof jmp);
    VirtualProtect(p, sizeof jmp, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, sizeof jmp);
}

static const char *const g_theme_names[UI_THEME_COUNT] = {
    "CODO", "ESport", "SDP", "Dystopic", "Battle City", "Space Station", "Custom"};

static const struct {
    const char *name, *value;
    unsigned ptr; /* global holding the dvar_t * */
} g_switches[] = {
    {"ui_enable_supply_drops", "1", 0x7658744u},
    {"ui_enable_crafting", "0", 0x33821ACu},
    {"ui_lockESports", "1", 0x849B9B8u},
    {"dw_lockGlobalChat", "1", 0x849B8E8u},
    /* Dead Tencent / F2P UI buttons (Steam Friends UI uses TCLS_LOGON_FLAG 0x331C5C0, untouched) */
    {"ui_lock_blue_diamond_deluxe", "1", 0x849B98Cu},
    {"ui_lockQuestionnaire", "1", 0x849B964u},
    {"ui_lockRecruitmentBtn", "1", 0x849B97Cu},
    {"ui_lockWeb", "1", 0x849B978u},
    {"ui_lock_clan", "1", 0x849B9A4u},
    {"ui_lock_bestClan", "1", 0x849B9A0u},
    {"ui_lock_purchaseRobot", "1", 0x849B960u},
    {"ui_lock_dmz_leaderboard", "1", 0x849B9C0u},
};
#define SWITCH_COUNT (sizeof g_switches / sizeof g_switches[0])
#define EXCEPTION_TLOG_PTR 0x7658760u

static const struct {
    const char *ini_key;
    const char *dvar_name;
    unsigned ptr;
    int min_val, max_val;
} g_opt_dvars[] = {
    {"ui_enable_supply_drops", "ui_enable_supply_drops", 0x7658744u, 0, 1},
    {"ui_lock_cp_counter", "ui_lockCPCounter", 0x849B970u, 0, 1},
    {"ui_lock_cp_charger", "ui_lockCPCharger", 0x849B974u, 0, 1},
    {"ui_lock_complaints", "ui_lock_in_game_complaints", 0x849B988u, 0, 1},
    {"ui_scaleform_log", "ui_scaleform_log", 0x849B880u, 0, 3},
    {"ui_enable_hudkit", "ui_enable_hudkit", 0x333A010u, 0, 1},
};
#define OPT_COUNT (sizeof g_opt_dvars / sizeof g_opt_dvars[0])

static int g_hide = 1, g_theme = -1;
static int g_opt_vals[OPT_COUNT];

static int registered(unsigned ptr)
{
    return *(void *volatile *)A(ptr) != NULL;
}

static int all_registered(void)
{
    unsigned i;
    if (!registered(UNLOCK_ALLPLAYLISTS_PTR))
        return 0;
    if (g_theme >= 0 && !registered(UI_THEME_PTR))
        return 0;
    for (i = 0; g_hide && i < SWITCH_COUNT; i++)
        if (!registered(g_switches[i].ptr))
            return 0;
    for (i = 0; i < OPT_COUNT; i++)
        if (g_opt_vals[i] >= 0 && !registered(g_opt_dvars[i].ptr))
            return 0;
    return 1;
}

static DWORD WINAPI menu_features_thread(LPVOID unused)
{
    char cmd[1024];
    size_t len = 0;
    unsigned i;
    int tries;
    (void)unused;
    /* registered during start-up; wait for the playlist unlock and every
     * requested switch, checking every 20 ms for up to two minutes */
    for (tries = 0; tries < 6000 && !all_registered(); tries++)
        Sleep(20);
    for (i = 0; g_hide && i < SWITCH_COUNT; i++) {
        if (registered(g_switches[i].ptr))
            len += _snprintf(cmd + len, sizeof cmd - len - 1, "set %s %s;", g_switches[i].name, g_switches[i].value);
    }
    /* Always silence Tencent exception TLog telemetry */
    if (registered(EXCEPTION_TLOG_PTR))
        len += _snprintf(cmd + len, sizeof cmd - len - 1, "set ui_enable_exception_tlog 0;");
    /* Playlist/mode gates are independent of the cosmetic ui_hide_unsupported
     * switch: always publish the full playlist list before the lobby builds.
     * Unsupported modes stay visible; lobby.py refuses them without a server. */
    if (registered(UNLOCK_ALLPLAYLISTS_PTR))
        len += _snprintf(cmd + len, sizeof cmd - len - 1, "set ui_unlock_allplaylists 1;");
    else
        out("menu_features: ui_unlock_allplaylists was never registered; playlist unlock not applied\n");
    if (g_theme >= 0 && registered(UI_THEME_PTR))
        len += _snprintf(cmd + len, sizeof cmd - len - 1, "set ui_theme %d;", g_theme);
    for (i = 0; i < OPT_COUNT; i++) {
        if (g_opt_vals[i] >= 0 && registered(g_opt_dvars[i].ptr))
            len += _snprintf(cmd + len, sizeof cmd - len - 1, "set %s %d;", g_opt_dvars[i].dvar_name, g_opt_vals[i]);
    }
    if (!len) {
        out("menu_features: the menu dvars were never registered; nothing set\n");
        return 0;
    }
    cmd[len - 1] = '\n';
    cmd[len] = 0;
    Cbuf_AddText(cmd);
    if (g_hide)
        out("menu_features: enabled supply drop simulation; hid crafting, esports, global chat and dead Tencent UI buttons\n");
    if (g_theme >= 0)
        out("menu_features: menu theme %d (%s)\n", g_theme, g_theme_names[g_theme]);
    return 0;
}

void menu_features_start_319(void)
{
    char ini[MAX_PATH], buf[32], *end;
    unsigned i;
    int any_opt = 0;
    long v;
    r1cfg_ini_path(ini, sizeof ini);
    g_hide = r1cfg_int(ini, "ui_hide_unsupported", 1) != 0;
    if (!g_hide)
        out("menu_features: ui_hide_unsupported=0, menu buttons left as the game sets them\n");
    r1cfg_get(ini, "ui_theme", "", buf, sizeof buf);
    if (buf[0]) {
        v = strtol(buf, &end, 10);
        if (*end || v < 0 || v >= UI_THEME_COUNT)
            out("menu_features: ui_theme=%s is not 0..%d; the game's theme is kept\n", buf, UI_THEME_COUNT - 1);
        else
            g_theme = (int)v;
    }
    for (i = 0; i < OPT_COUNT; i++) {
        g_opt_vals[i] = -1;
        r1cfg_get(ini, g_opt_dvars[i].ini_key, "", buf, sizeof buf);
        if (buf[0]) {
            v = strtol(buf, &end, 10);
            if (!*end && v >= g_opt_dvars[i].min_val && v <= g_opt_dvars[i].max_val) {
                g_opt_vals[i] = (int)v;
                any_opt = 1;
            }
        }
    }
    /* Always install the retail sub_4AFA00 supply-drop error wedge fix on 3.19. */
    install_supply_drop_cb_fix_319();
    /* Always run once: ui_unlock_allplaylists is required even when the
     * optional ui_hide_unsupported/theme switches are disabled. */
    CreateThread(NULL, 0, menu_features_thread, NULL, 0, NULL);
}

static void print_dvar_int(const char *name)
{
    unsigned char *d = Dvar_FindVar(name);
    if (!d)
        out("  %-28s (not registered)\n", name);
    else
        out("  %-28s = %d\n", name, *(int *)(d + 0x0C));
}

static void __cdecl cmd_cx_menu(void)
{
    unsigned i;
    out("menu_features: ui_hide_unsupported=%d\n", g_hide);
    print_dvar_int("ui_theme");
    for (i = 0; i < SWITCH_COUNT; i++)
        print_dvar_int(g_switches[i].name);
    print_dvar_int("ui_unlock_allplaylists");
    for (i = 0; i < OPT_COUNT; i++)
        print_dvar_int(g_opt_dvars[i].dvar_name);
}

static void __cdecl cmd_cx_uitheme(void)
{
    int i;
    if (Cmd_Argc() < 2) {
        unsigned char *d = Dvar_FindVar("ui_theme");
        int cur = d ? *(int *)(d + 0x0C) : -1;
        out("ui_theme = %d (%s)\n", cur, (cur >= 0 && cur < UI_THEME_COUNT) ? g_theme_names[cur] : "unknown");
        for (i = 0; i < UI_THEME_COUNT; i++)
            out("  %d: %s\n", i, g_theme_names[i]);
        out("note: ui_theme is read once when codo.gfx starts; set in r1xo.ini for next launch\n");
        return;
    }
    i = atoi(Cmd_Argv(1));
    if (i < 0 || i >= UI_THEME_COUNT) {
        out("cx_uitheme: value must be 0..%d\n", UI_THEME_COUNT - 1);
        return;
    }
    ini_save("ui_theme", Cmd_Argv(1));
    out("cx_uitheme: saved ui_theme=%d (%s) to r1xo.ini (takes effect on next launch)\n", i, g_theme_names[i]);
}

void menu_features_register(void)
{
    command_add("cx_menu", cmd_cx_menu);
    command_add("cx_uitheme", cmd_cx_uitheme);
}
