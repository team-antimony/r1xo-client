/* ---- 3.19 menu start-up dvars: buttons with no backend, and the menu theme ----
 * The 3.19 frontend movie (scaleform/default/codo.gfx) reads these dvars when it builds its bars, so they are set
 * as soon as the engine has registered them, before the menus are built:
 *   ui_enable_supply_drops  PersistentView top bar "Supply Drops" and the drop counter (SupplyDropsEnabled)
 *   ui_enable_crafting      LoadoutView "Crafting" tab (CraftingEnabled)
 *   cl_demo_enabled         MatchSelectView "Theater" tab (TheaterEnabled)
 *   ui_lockESports          PersistentView "Esports" button, hidden when 1 (UIUnlockController.isESportsLocked);
 *                           the button only opens a hosted web page (WebImgData.ESPORTS, id 24), nothing local
 *   dw_lockGlobalChat       ChattingController: 1 = the client does not join the global / big-speaker channels and the chat
 *                           view shows "not in service" (the backend relays no global chat; room chat is untouched)
 * cl_demo_enabled is left at the game's default (1) on purpose: Theater stays visible.
 *   ui_theme                ThemeController: 0 CODO, 1 ESport, 2 SDP, 3 Dystopic, 4 Battle City, 5 Space Station.
 *                           A theme swaps the logo, top bar, social button background, control panel, chat panel,
 *                           chat list, speak button, popup frame, plain background and web image refresh button,
 *                           and sets the main colour. Read once when the menus start.
 * r1-mod.ini [r1-mod]:
 *   ui_hide_unsupported=1 (default) hides supply drops, crafting, esports and global chat, which have nothing behind them
 *     yet (rewards319 answers 8001 for drops); 0 leaves the game's values. Mail, clan, leaderboard, live,
 *     recruitment, Battle City and War God have no switch in the movie; see private\ui319\UI_INVENTORY_319.md.
 *   ui_theme=0..5 picks a theme; unset or empty leaves the game's own value.
 * Dvar pointers from tools/data/dvars319.tsv (registered by the UI init 0x602445 / 0x602478 / 0x6024AF, 0x81374F,
 * 0x7E942A). */
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"

#define UI_THEME_PTR   0x33E7948u
#define UI_THEME_COUNT 6

static const char *const g_theme_names[UI_THEME_COUNT] = {
    "CODO", "ESport", "SDP", "Dystopic", "Battle City", "Space Station"};

static const struct {
    const char *name, *value;
    unsigned ptr; /* global holding the dvar_t * */
} g_switches[] = {
    {"ui_enable_supply_drops", "0", 0x7658744u},
    {"ui_enable_crafting", "0", 0x33821ACu},
    {"ui_lockESports", "1", 0x849B9B8u},
    {"dw_lockGlobalChat", "1", 0x849B8E8u},
};
#define SWITCH_COUNT (sizeof g_switches / sizeof g_switches[0])

static int g_hide = 1, g_theme = -1;

static int registered(unsigned ptr)
{
    return *(void *volatile *)A(ptr) != NULL;
}

static int all_registered(void)
{
    unsigned i;
    if (g_theme >= 0 && !registered(UI_THEME_PTR))
        return 0;
    for (i = 0; g_hide && i < SWITCH_COUNT; i++)
        if (!registered(g_switches[i].ptr))
            return 0;
    return 1;
}

static DWORD WINAPI menu_features_thread(LPVOID unused)
{
    char cmd[320];
    size_t len = 0;
    unsigned i;
    int tries;
    (void)unused;
    /* registered during start-up; check every 20 ms for up to two minutes */
    for (tries = 0; tries < 6000 && !all_registered(); tries++)
        Sleep(20);
    for (i = 0; g_hide && i < SWITCH_COUNT; i++) {
        if (registered(g_switches[i].ptr))
            len += _snprintf(cmd + len, sizeof cmd - len - 1, "set %s %s;", g_switches[i].name, g_switches[i].value);
    }
    if (g_theme >= 0 && registered(UI_THEME_PTR))
        len += _snprintf(cmd + len, sizeof cmd - len - 1, "set ui_theme %d;", g_theme);
    if (!len) {
        out("menu_features: the menu dvars were never registered; nothing set\n");
        return 0;
    }
    cmd[len - 1] = '\n';
    cmd[len] = 0;
    Cbuf_AddText(cmd);
    if (g_hide)
        out("menu_features: hid supply drops, crafting, esports and global chat\n");
    if (g_theme >= 0)
        out("menu_features: menu theme %d (%s)\n", g_theme, g_theme_names[g_theme]);
    return 0;
}

void menu_features_start_319(void)
{
    char ini[MAX_PATH], theme[16], *end;
    long t;
    _snprintf(ini, sizeof ini, "%sr1-mod.ini", g_dir);
    g_hide = GetPrivateProfileIntA("r1-mod", "ui_hide_unsupported", 1, ini) != 0;
    if (!g_hide)
        out("menu_features: ui_hide_unsupported=0, menu buttons left as the game sets them\n");
    GetPrivateProfileStringA("r1-mod", "ui_theme", "", theme, sizeof theme, ini);
    if (theme[0]) {
        t = strtol(theme, &end, 10);
        if (*end || t < 0 || t >= UI_THEME_COUNT)
            out("menu_features: ui_theme=%s is not 0..%d; the game's theme is kept\n", theme, UI_THEME_COUNT - 1);
        else
            g_theme = (int)t;
    }
    if (g_hide || g_theme >= 0)
        CreateThread(NULL, 0, menu_features_thread, NULL, 0, NULL);
}
