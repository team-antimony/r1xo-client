/* ---- chat emojis, 3.19 only: ":heart:" in a chat line becomes the game's own inline icon ----
 * 3.19's text renderer draws an inline icon from a 12-byte code (found in the text glyph loop 0xBDE0F0, the width
 * function 0xBE9080 and the icon builder 0xBDE030; the game's own "##<digit>" chat icons are built by 0x529920):
 *
 *   '^'  type  w  h  <8 hex digits>
 *
 * type is 1 (2 = flipped), w / h are the size in 1/32 of the text height plus 16 (0x30 = as tall as the text), and
 * the eight digits are the Material pointer, printed with %08lx and read back with strtoul(.., 16). The renderer
 * never looks a name up, so any loaded material can be drawn. The chat window (0x529440) keeps the 12 bytes whole
 * through its copy and word wrap, and the renderer scales the quad with the font, so nothing else needs to change.
 *
 * Where: the server command "c" / "g" (a chat line, 0x613A40) calls the chat window's add (0x44D1C0, channel 2)
 * with the already localized text. That call is pointed at emoji_chat_add, which swaps every known ":name:" for its
 * icon (at most EMOJI_MAX per line, never a partly written code) and calls the original. Every client does this on
 * its own, so a player without r1-mod sees the plain ":heart:" text.
 *
 * Which art: only materials the game already registers by name (the exe asks for them by string, so they sit in the
 * common zones). A name is used only when the material exists right now (DB_XAssetExists 0x49CDA0, which does not
 * wait for a load); the lookup runs for every line, so a map change needs nothing. Icons are not recoloured: the
 * quad takes the colour of the text around it (^7 is white).
 *
 * cx_emoji            list the names (and which ones resolve now)
 * cx_emoji 0|1        switch the replacement off / on; saved as chat_emoji in r1-mod.ini */
#include "std_include.h"
#include "game/game.h"
#include "utils/hook.h"
#include "component/components.h"

#define EA319_CHAT_ADD_SITE 0x613B48u /* call sub_44D1C0 in the server command "c" / "g" */
#define EA319_CHAT_ADD      0x44D1C0u /* cdecl (int localClient, char *text) */
#define EA319_XASSET_EXISTS 0x49CDA0u /* cdecl (int type, const char *name) -> BOOL, no waiting */
#define EA319_MATERIAL_REG  0xBD9C00u /* cdecl (const char *name) -> Material * */
#define XASSET_MATERIAL     5
#define EMOJI_MAX           8
#define TEXT_MAX            255       /* what the game keeps of a chat line (0x538210) */

struct emoji {
    const char *name;
    const char *material;
    float w, h; /* size relative to the text height */
};

/* Materials 3.19 registers by name (read from the calls to 0xBD9C00). All 1x1 until the art is seen in play. */
static const struct emoji g_table[] = {
    {"heart", "heart_full", 1.f, 1.f},
    {"skull", "killicondied", 1.f, 1.f},
    {"headshot", "killiconheadshot", 1.f, 1.f},
    {"knife", "killiconmelee", 1.f, 1.f},
    {"suicide", "killiconsuicide", 1.f, 1.f},
    {"crush", "killiconcrush", 1.f, 1.f},
    {"fall", "killiconfalling", 1.f, 1.f},
    {"yes", "hud_checkbox_checked", 1.f, 1.f},
    {"no", "hud_checkbox_fail", 1.f, 1.f},
    {"box", "hud_checkbox_clear", 1.f, 1.f},
    {"grenade", "hud_grenadeicon", 1.f, 1.f},
    {"flash", "hud_flashbangicon", 1.f, 1.f},
    {"nvg", "hud_icon_nvg", 1.f, 1.f},
    {"up", "hud_arrow_up", 1.f, 1.f},
    {"down", "hud_arrow_down", 1.f, 1.f},
    {"enemy", "compassping_enemy", 1.f, 1.f},
    {"friend", "compassping_friendly_mp", 1.f, 1.f},
    {"talk", "headicontalkballoon", 1.f, 1.f},
    {"mouse1", "mouse_left_btn", 1.f, 1.f},
    {"mouse2", "mouse_right_btn", 1.f, 1.f},
    {"stand", "stance_stand", 1.f, 1.f},
    {"crouch", "stance_crouch", 1.f, 1.f},
    {"prone", "stance_prone", 1.f, 1.f},
    {"juggernaut", "compassping_jugg_enemy_mp", 1.f, 1.f},
    {"radar", "compassping_portable_radar_friendly", 1.f, 1.f},
    {"boom", "compassping_explosion", 1.f, 1.f},
    {"zombie", "compassping_enemy_zombie", 1.f, 1.f},
    {"dog", "hud_obit_dogs", 1.f, 1.f},
    {"health", "hint_health", 1.f, 1.f},
    {"mantle", "hint_mantle", 1.f, 1.f},
    {"ammo", "dmz_pickup_ammo", 1.f, 1.f},
    {"armor", "dmz_pickup_armor", 1.f, 1.f},
    {"shield", "dmz_pickup_shield", 1.f, 1.f},
    {"perk", "dmz_pickup_perk", 1.f, 1.f},
    {"smg", "dmz_pickup_smg", 1.f, 1.f},
    {"assault", "dmz_pickup_assault", 1.f, 1.f},
    {"lmg", "dmz_pickup_lmg", 1.f, 1.f},
    {"sniper", "dmz_pickup_sniper", 1.f, 1.f},
    {"shotgun", "dmz_pickup_shotgun", 1.f, 1.f},
    {"pistol", "dmz_pickup_pistol", 1.f, 1.f},
    {"launcher", "dmz_pickup_launcher", 1.f, 1.f},
    {"prestige", "cardicon_prestige_classic10", 1.f, 1.f},
    {"blastshield", "teamperk_blast_shield", 1.f, 1.f},
    {"target", "remotemissile_target_hostile", 1.f, 1.f},
    {"star", "hud_zod_generic_gold", 1.f, 1.f},
    {"lag", "lagometer", 1.f, 1.f},
    {"windows", "server_hardware_win_dedicated", 1.f, 1.f},
    {"linux", "server_hardware_linux_dedicated", 1.f, 1.f},
};
#define TABLE_N ((int)(sizeof g_table / sizeof g_table[0]))

static int g_on = 1;
static int g_hooked;
static void(__cdecl *g_orig_add)(int, char *);

/* the material for an entry, or 0 when it is not loaded right now */
static uintptr_t material_of(const struct emoji *e)
{
    __try {
        if (!((int(__cdecl *)(int, const char *))A(EA319_XASSET_EXISTS))(XASSET_MATERIAL, e->material))
            return 0;
        return ((uintptr_t(__cdecl *)(const char *))A(EA319_MATERIAL_REG))(e->material);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

static int size_byte(float scale)
{
    int v = (int)(scale * 32.f + 0.5f);
    if (v < 16)
        v = 16;
    if (v > 127)
        v = 127;
    return v + 16;
}

static const struct emoji *find(const char *name, size_t n)
{
    char low[24];
    size_t i;
    int k;
    if (n < 2 || n >= sizeof low)
        return NULL;
    for (i = 0; i < n; i++) {
        char c = name[i];
        if (c >= 'A' && c <= 'Z')
            c = (char)(c + 32);
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'))
            return NULL;
        low[i] = c;
    }
    low[n] = 0;
    for (k = 0; k < TABLE_N; k++)
        if (!strcmp(low, g_table[k].name))
            return &g_table[k];
    return NULL;
}

/* Writes the line with the known ":name:" swapped for icon codes to out (TEXT_MAX + 1 bytes). Returns the number
 * of icons. A code is written only when all 12 bytes fit, so the renderer never reads past a cut-off code. */
static int expand(const char *in, char *out)
{
    size_t o = 0, i = 0;
    int icons = 0;
    while (in[i] && o < TEXT_MAX) {
        if (in[i] == ':' && icons < EMOJI_MAX && (i == 0 || in[i - 1] != '^')) {
            size_t n = 0;
            const struct emoji *e;
            uintptr_t mat;
            while (in[i + 1 + n] && in[i + 1 + n] != ':' && n < 20)
                n++;
            if (in[i + 1 + n] == ':' && (e = find(in + i + 1, n)) != NULL && o + 12 <= TEXT_MAX &&
                (mat = material_of(e)) != 0) {
                char hex[16];
                out[o++] = '^';
                out[o++] = 1;
                out[o++] = (char)size_byte(e->w);
                out[o++] = (char)size_byte(e->h);
                _snprintf(hex, sizeof hex, "%08lx", (unsigned long)mat);
                memcpy(out + o, hex, 8);
                o += 8;
                i += n + 2;
                icons++;
                continue;
            }
        }
        out[o++] = in[i++];
    }
    out[o] = 0;
    return icons;
}

static void __cdecl emoji_chat_add(int local_client, char *text)
{
    char buf[TEXT_MAX + 2];
    if (g_on && text && strchr(text, ':') && expand(text, buf) > 0)
        text = buf;
    g_orig_add(local_client, text);
}

static void __cdecl cmd_cx_emoji(void)
{
    int k, up = 0;
    if (Cmd_Argc() >= 2) {
        char ini[MAX_PATH];
        g_on = atoi(Cmd_Argv(1)) != 0;
        _snprintf(ini, sizeof ini, "%sr1-mod.ini", g_dir);
        ini[sizeof ini - 1] = 0;
        WritePrivateProfileStringA("r1-mod", "chat_emoji", g_on ? "1" : "0", ini);
    }
    for (k = 0; k < TABLE_N; k++) {
        int ok = material_of(&g_table[k]) != 0;
        up += ok;
        out(" %s:%s%s", g_table[k].name, ok ? "" : "(not loaded)", k % 6 == 5 ? "\n" : "");
    }
    out("\nchat emojis %s%s: %d of %d names resolve right now (cx_emoji 0|1)\n", g_on ? "on" : "off",
        g_hooked ? "" : " (hook not installed)", up, TABLE_N);
}

void emoji_register(void)
{
    char ini[MAX_PATH];
    if (!g_engine || g_engine->build != BUILD_RETAIL_319)
        return;
    _snprintf(ini, sizeof ini, "%sr1-mod.ini", g_dir);
    ini[sizeof ini - 1] = 0;
    g_on = GetPrivateProfileIntA("r1-mod", "chat_emoji", 1, ini) != 0;
    command_add("cx_emoji", cmd_cx_emoji);
    __try {
        g_hooked = patch_call(EA319_CHAT_ADD_SITE, EA319_CHAT_ADD, (void *)emoji_chat_add, (void **)&g_orig_add);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_hooked = 0;
    }
    if (!g_hooked)
        out(BRAND_LOG_PREFIX "3.19 chat window call not recognised, chat emojis are off\n");
}
