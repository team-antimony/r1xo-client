/* ---- secure stats overlay (rank, prestige, unlock flags, weapon levels) ----
 * Rank and unlock progress live in the secure playerdata (mp/playersecuredata.def v19, checksum 0x8a317d69), a
 * 32,764-byte buffer at the stats object + 37304 (sub_6DA140() + 9326 dwords). The local backend serves none, so
 * it is all zero and the player is level 1 with every gated item, map and mode locked.
 * - rank is stored 1-based (sub_590720 returns rank - 1 as the rankTable row) and experience is XP within that
 *   rank (sub_590550 adds the row minimum), so level N = rank N, experience 0. rankVersion must equal the table
 *   version (maxrank row, column 3) or experience is clamped.
 * - Every lock (items via sub_692CE0, maps sub_5A8A20, modes sub_5B33B0, notifications sub_5C63B0, per-weapon
 *   attachment/camo levels via uf_<weapon>_mp_rank) tests unlockFlagsNew[flag] >= tier (sub_4A4CA0), a short[2048]
 *   at byte 8291 + 2 * index; the index is column 1 of mp/unlockFlags.csv. Only gate flags are raised (*_rank,
 *   cf_ch_*, uf_mp_*, *_completed_*); state flags such as uf_item_hide and uf_idip_levelup are left alone.
 * - Weapon level is item XP (item info out[28], WL_GetWeaponRank -> sub_46EB20 over coWeapon*RankTable). Items
 *   owned only through the cx_unlock patch have no inventory record, and sub_695BC0 zeroes out[28] on that path;
 *   its owned tail at 0x695C32 is redirected to a stub that also writes the configured weapon XP.
 * The thread re-applies the values every 2 s, since a backend reload or the engine may overwrite the buffer.
 * On by default; r1-mod_nostats.txt next to the DLL starts with it off. */
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"

#define SD_OFFSET       37304
#define SD_EXPERIENCE   4840
#define SD_PRESTIGE     4879
#define SD_RANK         4883
#define SD_RANKVERSION  4887
#define SD_FLAGS_NEW    8291
#define SD_FLAGS_COUNT  2048
#define VA_ITEM_OWNED_TAIL 0x695C32u
static const unsigned char g_tail_orig[9] = {0x83, 0xC9, 0xFF, 0x66, 0xC7, 0x40, 0x04, 0x01, 0x00};

static volatile LONG g_stats_on;
static int g_level = 70, g_prestige = 0, g_flag_level = 100;
static int g_weapon_xp = 121230; /* top of coWeaponPrimaryRankTable (level 30); above the secondary table's top */
static int g_rank_version = -1, g_max_level = 70, g_max_prestige = 3;
static short g_flag_index[SD_FLAGS_COUNT];
static int g_flag_count = -1;

static unsigned char *sd_buf(void)
{
    return (unsigned char *)A(VA_PD_OBJECT) + SD_OFFSET;
}

static int gate_flag(const char *name)
{
    size_t n = strlen(name);
    return (n > 5 && !strcmp(name + n - 5, "_rank")) || !strncmp(name, "cf_ch_", 6) ||
           !strncmp(name, "uf_mp_", 6) || strstr(name, "_completed_") != NULL;
}

static void stats_load_tables(void)
{
    const unsigned char *t = find_table("mp/rankTable.csv");
    int r, rows;
    if (t) {
        rows = *(const int *)(t + 8);
        for (r = 0; r < rows; r++) {
            if (!strcmp(table_cell(t, r, 0), "maxrank")) {
                g_max_level = atoi(table_cell(t, r, 1)) + 1;
                g_rank_version = atoi(table_cell(t, r, 3));
            } else if (!strcmp(table_cell(t, r, 0), "maxprestige")) {
                g_max_prestige = atoi(table_cell(t, r, 1));
            }
        }
    }
    t = find_table("mp/unlockFlags.csv");
    g_flag_count = 0;
    if (t) {
        rows = *(const int *)(t + 8);
        for (r = 0; r < rows && g_flag_count < SD_FLAGS_COUNT; r++) {
            int idx = atoi(table_cell(t, r, 1));
            if (idx > 0 && idx < SD_FLAGS_COUNT && gate_flag(table_cell(t, r, 0)))
                g_flag_index[g_flag_count++] = (short)idx;
        }
    }
    out("r1-mod: stats tables: max level %d, prestige %d, rank version %d, %d gate flags\n", g_max_level,
        g_max_prestige, g_rank_version, g_flag_count);
}

/* returns the number of values changed, -1 if the buffer is not readable */
static int stats_apply(void)
{
    int changed = 0, i;
    __try {
        unsigned char *b = sd_buf();
        int want[4][2] = {{SD_RANK, g_level}, {SD_EXPERIENCE, 0}, {SD_PRESTIGE, g_prestige},
                          {SD_RANKVERSION, g_rank_version}};
        for (i = 0; i < 4; i++) {
            if (want[i][1] < 0)
                continue; /* rank version unknown: leave it */
            if (*(int *)(b + want[i][0]) != want[i][1]) {
                *(int *)(b + want[i][0]) = want[i][1];
                changed++;
            }
        }
        for (i = 0; g_flag_level > 0 && i < g_flag_count; i++) {
            short *f = (short *)(b + SD_FLAGS_NEW + 2 * g_flag_index[i]);
            if (*f < g_flag_level) {
                *f = (short)g_flag_level;
                changed++;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
    return changed;
}

static __declspec(naked) void item_owned_tail(void)
{
    __asm {
        or ecx, 0FFFFFFFFh
        mov word ptr [eax + 4], 1
        mov [eax + 20h], ecx
        mov [eax + 24h], ebx
        mov [eax + 8], ecx
        mov [eax + 10h], ecx
        mov ecx, g_weapon_xp
        mov [eax + 1Ch], ecx
        pop esi
        pop ebx
        mov esp, ebp
        pop ebp
        ret
    }
}

static int set_weapon_xp_patch(int on)
{
    unsigned char *p = (unsigned char *)A(VA_ITEM_OWNED_TAIL);
    unsigned char jmp[5];
    DWORD old;
    jmp[0] = 0xE9;
    *(int *)(jmp + 1) = (int)((uintptr_t)item_owned_tail - ((uintptr_t)p + 5));
    if (memcmp(p, g_tail_orig, sizeof g_tail_orig) != 0 && p[0] != 0xE9)
        return 0; /* unknown code at this address: wrong build */
    if (!VirtualProtect(p, sizeof g_tail_orig, PAGE_EXECUTE_READWRITE, &old))
        return 0;
    if (on)
        memcpy(p, jmp, sizeof jmp);
    else
        memcpy(p, g_tail_orig, sizeof g_tail_orig);
    VirtualProtect(p, sizeof g_tail_orig, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, sizeof g_tail_orig);
    return 1;
}

static void stats_path(char *path, size_t n)
{
    _snprintf(path, n, "%sr1-mod_stats.txt", g_dir);
}

/* r1-mod_stats.txt: one "key value" per line (level, prestige, flags, weaponxp, enabled) */
static int stats_set(const char *key, int v)
{
    if (!strcmp(key, "level"))
        g_level = v < 1 ? 1 : v > g_max_level ? g_max_level : v;
    else if (!strcmp(key, "prestige"))
        g_prestige = v < 0 ? 0 : v > g_max_prestige ? g_max_prestige : v;
    else if (!strcmp(key, "flags"))
        g_flag_level = v < 0 ? 0 : v > 32767 ? 32767 : v;
    else if (!strcmp(key, "weaponxp"))
        g_weapon_xp = v < 0 ? 0 : v;
    else if (!strcmp(key, "enabled"))
        g_stats_on = v != 0;
    else
        return 0;
    return 1;
}

static void stats_read_config(void)
{
    char path[MAX_PATH], line[128], key[32];
    FILE *f;
    int v;
    stats_path(path, sizeof path);
    f = fopen(path, "rb");
    if (!f)
        return;
    while (fgets(line, sizeof line, f))
        if (sscanf(line, "%31s %d", key, &v) == 2)
            stats_set(key, v);
    fclose(f);
}

static void stats_write_config(void)
{
    char path[MAX_PATH];
    FILE *f;
    stats_path(path, sizeof path);
    f = fopen(path, "wb");
    if (!f)
        return;
    fprintf(f, "enabled %d\nlevel %d\nprestige %d\nflags %d\nweaponxp %d\n", (int)g_stats_on, g_level,
            g_prestige, g_flag_level, g_weapon_xp);
    fclose(f);
}

void stats_startup(void)
{
    char noun[MAX_PATH];
    _snprintf(noun, sizeof noun, "%sr1-mod_nostats.txt", g_dir);
    if (GetFileAttributesA(noun) == INVALID_FILE_ATTRIBUTES) {
        g_stats_on = 1;
        stats_read_config();
        if (g_stats_on && !set_weapon_xp_patch(1))
            out("r1-mod: item info tail not recognised, weapon levels not raised\n");
    }
}

DWORD WINAPI stats_thread(LPVOID unused)
{
    int i, first = 1;
    (void)unused;
    for (i = 0; i < 480 && dw_live_state() != 2; i++)
        Sleep(250);
    Sleep(2000);
    stats_load_tables();
    stats_read_config(); /* again, now that the table limits are known */
    for (;;) {
        if (g_stats_on) {
            int n = stats_apply();
            if (n > 0)
                out("r1-mod: stats %s (level %d, prestige %d, flags >= %d, %d values)\n",
                    first ? "applied" : "re-applied", g_level, g_prestige, g_flag_level, n);
            if (n >= 0)
                first = 0;
        }
        Sleep(2000);
    }
}

/* cx_stats [0|1] | [level N] [prestige N] [flags N] [weaponxp N]   settings are saved to r1-mod_stats.txt */
static void __cdecl cmd_cx_stats(void)
{
    int i, argc = Cmd_Argc();
    if (argc == 2) {
        stats_set("enabled", atoi(Cmd_Argv(1)));
        if (!set_weapon_xp_patch(g_stats_on))
            out("cx_stats: item info tail not recognised, weapon levels unchanged\n");
    } else {
        for (i = 1; i + 1 < argc; i += 2)
            if (!stats_set(Cmd_Argv(i), atoi(Cmd_Argv(i + 1))))
                out("cx_stats: unknown setting '%s'\n", Cmd_Argv(i));
    }
    if (argc >= 2) {
        stats_write_config();
        if (g_stats_on && stats_apply() < 0)
            out("cx_stats: secure buffer not readable\n");
    }
    out("stats overlay: %s, level %d/%d, prestige %d/%d, flags >= %d (%d gate flags), weapon xp %d\n",
        g_stats_on ? "on" : "off", g_level, g_max_level, g_prestige, g_max_prestige, g_flag_level, g_flag_count,
        g_weapon_xp);
    out("  (turning it off stops re-applying; values already written stay until the profile reloads)\n");
}

void stats_register(void)
{
    command_add("cx_stats", cmd_cx_stats);
}
