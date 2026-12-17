/* ---- configstring checksum ----
 * CL_ParseGamestate compares the server's u32 against the client's checksum of its net-const-string assets
 * (QA: 0x46DEA0 against g_csChecksum 0x2DF7D90, computed by sub_5850B0; 3.19.26.22: 0x473180 against 0x77D8240,
 * computed by sub_661A30 from the ncs_* type-44 assets). The value differs by lobby path (QA Free For All
 * matchmaking 3852334052, room.create something else), so a private server cannot know it up front. Turning the
 * `jz` after the compare (QA 0x46E071, 3.19 0x4731B3) into `jmp` accepts any value; cx_cs shows the client's value
 * afterwards. On 3.19 that value is computed only when the first gamestate arrives. */
#include "std_include.h"
#include "game/game.h"
#include "utils/hook.h"
#include "component/components.h"

struct cs_build {
    unsigned jz, checksum;
    unsigned char rel; /* the jz's displacement, the byte after 0x74 */
};
static const struct cs_build g_cs_qa = {0x46E071u, 0x2DF7D90u, 0x0F};
static const struct cs_build g_cs_319 = {0x4731B3u, 0x77D8240u, 0x3A};
static volatile LONG g_cschk_off;

static const struct cs_build *csb(void)
{
    return g_engine && g_engine->build == BUILD_RETAIL_319 ? &g_cs_319 : &g_cs_qa;
}

static int set_cschk(int off)
{
    unsigned char *p = (unsigned char *)A(csb()->jz);
    unsigned char want = off ? 0xEB : 0x74;
    DWORD old;
    if ((p[0] != 0x74 && p[0] != 0xEB) || p[1] != csb()->rel)
        return 0;
    if (!VirtualProtect(p, 1, PAGE_EXECUTE_READWRITE, &old))
        return 0;
    p[0] = want;
    VirtualProtect(p, 1, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 1);
    g_cschk_off = off;
    return 1;
}

void checksum_startup(void)
{
    if (!set_cschk(1))
        out(BRAND_LOG_PREFIX "configstring checksum compare not recognised, cx_cs unavailable\n");
}

/* cx_cs [0|1]   configstring checksum check off (1, default) or on (0); prints the client's value */
static void __cdecl cmd_cx_cs(void)
{
    if (Cmd_Argc() >= 2 && !set_cschk(atoi(Cmd_Argv(1)) != 0))
        out("cx_cs: unexpected code at the checksum compare, not changed\n");
    out("configstring checksum check: %s, client value %u\n", g_cschk_off ? "ignored" : "enforced",
        *(unsigned *)A(csb()->checksum));
}

void checksum_register(void)
{
    command_add("cx_cs", cmd_cx_cs);
}

/* ---- 3.19: dump the net-const configstring tables whenever the client builds them ----
 * sub_661A30 (called from CL_ParseGamestate 0x4731A6 and from 0x456784) fills, once per connection (sub_661610
 * clears them on disconnect, map change and a rejected gamestate; the next gamestate builds them again):
 *   - per-category lists of NetConstStrings assets: heads at 0x77D8188, pairs {first node, running count}; a node is
 *     {asset, next}; an asset is {name, category, ?, count, strings};
 *   - byte_77D8250[12761]: the category of every configstring index the client treats as a net-const (255 = free),
 *     the 3.19 twin of QA's g_csTypes (r1-server's codol_qaTypesPath file);
 *   - the checksum at 0x77D8240 (cx_cs).
 * Index of string i of a category's assets: base + offset + running + i, from the layout rows at 0xDA9808
 * {base, capacity, offset} (base 12761 = no configstring range). Written next to the DLL as r1-mod_ncs319.tsv
 * (index, category, string, asset; the format of r1-mod tools\data\dump_ncs.py for QA) and r1-mod_cstypes319.bin,
 * for r1-server's 3.19 gamestate. `cx_ncs319` writes them again on demand. */
#define EA319_NCS_BUILD 0x661A30u
#define EA319_NCS_BUILD_SITE1 0x4731A6u
#define EA319_NCS_BUILD_SITE2 0x456784u
#define EA319_NCS_LISTS 0x77D8188u
#define EA319_NCS_LAYOUT 0xDA9808u
#define EA319_CS_TYPES 0x77D8250u
#define NCS319_CS_COUNT 12761
#define NCS319_CATEGORIES 23
static const char *const g_ncs319_names[NCS319_CATEGORIES] = {
    "mdl", "mat", "veh", "vfx", "loc", "snd", "snl", "shk", "mnu", "tag", "hic", "mic", "sel", "wep",
    "hnt", "fxt", "ntk", "sts", "ani", "atr", "codinfo_dvar", "codinfovalue_dvar", "network_dvar"};
static void *g_orig_ncs_build;
static unsigned char g_ncs319_last[NCS319_CS_COUNT];
static int g_ncs319_have_last;

/* The lobby (0x456784) and a gamestate (0x4731A6) build different tables: the gamestate's adds the map's and the
 * game mode's net-const assets (e.g. 5610 strings, checksum 1516030578, against the lobby's 5342 and 4290080126 on
 * mp_killhouse_sh; 1055 slots differ). r1-server needs the gamestate's, so the lobby's goes to *_lobby files. */
static int g_ncs319_lobby;

static int ncs319_dump(int force)
{
    char path[MAX_PATH], binpath[MAX_PATH];
    FILE *f;
    int t, rows = 0, ok = 1;
    unsigned checksum = 0;
    const char *suffix = g_ncs319_lobby ? "_lobby" : "";
    int slot = g_ncs319_lobby ? 1 : 0;
    static unsigned g_ncs319_dumped_cs[2];

    _snprintf(path, sizeof path, "%sr1-mod_ncs319%s.tsv", g_dir, suffix);
    _snprintf(binpath, sizeof binpath, "%sr1-mod_cstypes319%s.bin", g_dir, suffix);
    __try {
        checksum = *(const unsigned *)A(0x77D8240u);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        checksum = 0;
    }
    if (!force && checksum && checksum == g_ncs319_dumped_cs[slot] &&
        GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES &&
        GetFileAttributesA(binpath) != INVALID_FILE_ATTRIBUTES)
        return 0;

    f = fopen(path, "wb");
    if (!f)
        return -1;
    __try {
        for (t = 0; t < NCS319_CATEGORIES; t++) {
            const unsigned *row = (const unsigned *)A(EA319_NCS_LAYOUT) + 3 * t;
            unsigned base = row[0], off = row[2], running = 0;
            const unsigned char *node = *(const unsigned char *const *)((const unsigned char *)A(EA319_NCS_LISTS) + 8 * t);
            int guard = 0;
            while (node && guard++ < 512) {
                const unsigned *asset = *(const unsigned *const *)node;
                const char *name = asset && asset[0] ? (const char *)asset[0] : "?";
                unsigned count = asset ? asset[3] : 0, i;
                const char *const *strings = asset ? (const char *const *)asset[4] : NULL;
                for (i = 0; strings && i < count && i < 8192; i++) {
                    long index = base == NCS319_CS_COUNT ? -1L : (long)(base + off + running + i);
                    fprintf(f, "%ld\t%s\t%s\t%s\n", index, g_ncs319_names[t], strings[i] ? strings[i] : "", name);
                    rows++;
                }
                running += count;
                node = *(const unsigned char *const *)(node + 4);
            }
        }
        checksum = *(const unsigned *)A(0x77D8240u);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = 0;
        checksum = 0;
    }
    fclose(f);
    f = fopen(binpath, "wb");
    if (f) {
        __try {
            fwrite((const void *)A(EA319_CS_TYPES), 1, NCS319_CS_COUNT, f);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            ok = 0;
        }
        fclose(f);
    }
    if (ok && checksum)
        g_ncs319_dumped_cs[slot] = checksum;
    {
        int changed = -1, i;
        __try {
            const unsigned char *now = (const unsigned char *)A(EA319_CS_TYPES);
            if (g_ncs319_have_last)
                for (changed = 0, i = 0; i < NCS319_CS_COUNT; i++)
                    changed += now[i] != g_ncs319_last[i];
            memcpy(g_ncs319_last, now, NCS319_CS_COUNT);
            g_ncs319_have_last = 1;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        out(BRAND_LOG_PREFIX "3.19 %s net-const configstrings: %d string(s) to r1-mod_ncs319%s.tsv, types to "
            "r1-mod_cstypes319%s.bin, checksum %u%s", g_ncs319_lobby ? "lobby" : "gamestate", rows, suffix, suffix,
            checksum, ok ? "" : " (a read faulted; the files are incomplete)");
        if (changed >= 0)
            out(", %d slot type(s) changed since the last build", changed);
        out("\n");
    }
    return rows;
}

static volatile LONG g_weappredict;   /* below: cx_weappredict */
#define EA319_CS_OFFSETS 0xC86DD28u   /* the gamestate pool (cx_csget, below, uses these too) */
#define EA319_CS_POOL 0xC87A48Cu
/* A server that runs 3.19's own PM_Weapon (codoMP_319, serverinfo "codol_319NativeWeapons\1") predicts exactly what
 * this client predicts: keeping the client's weapon state across snapshots (cx_weappredict) then replays the commands
 * between the snapshot and the prediction twice, and full-auto fired ~1.4x too fast on the client with constant
 * corrections (2026-11-18 prediction log). Every other server (r1-server's stand-in weapons) still needs it.
 * Decided per gamestate from configstring 0 (serverinfo). The net-const build at the start of the gamestate runs before
 * the configstrings are parsed (serverinfo still empty there: the switch never happened, cx_weappredict stayed on
 * against codoMP_319 and reloads / rechambers ran ~1.43x fast, prediction log 2026-11-18), so the gamestate only marks
 * it pending and weappredict_frame decides once the client is in the game. 1 = serverinfo was read. */
#ifndef CONNSTATE_ACTIVE
#define CONNSTATE_ACTIVE 10   /* as hudinfo.c / thirdperson.c */
#endif
static volatile LONG g_weappredict_pending;

/* The table a server reads (r1-mod_ncs319.tsv) is the last map this client joined, but where composed guns start
 * depends on the map: mp_mogadishu_sh adds a level weapon (turret_minigun_mp, 7184), so a server that started from
 * another map's table numbered its guns one slot early and the join ended with "181 *a ... 1233 1234" (2026-11-21).
 * Once the serverinfo has arrived, a copy goes to r1-mod_ncs319_<map>.tsv, which codoMP_319 reads for its own map. */
/* The browser's join check (overlay.cpp): where this client will start composed weapons on `map`, read from its own
 * r1-mod_ncs319_<map>.tsv (the last gamestate it built on that map): one past the highest net-const weapon (configstring
 * 5960 + n), and the FNV-1a checksum codoMP_319 reports as r1_ncs (names of weapons 1..first-1, "\n" after each).
 * -> first, 0 when the client has never been on that map (nothing to compare). Any thread. */
#define NCS319_WEAPON_BASE 5960
#define NCS319_WEAPONS 2048
int ncs319_expected_first(const char *map, unsigned *checksum)
{
    static char names[NCS319_WEAPONS][48];
    static CRITICAL_SECTION cs;
    static volatile LONG cs_ready;
    char path[MAX_PATH], line[512];
    FILE *f;
    int top = 0, i;
    unsigned h = 2166136261u;
    const char *c;
    if (checksum)
        *checksum = 0;
    if (!map || !map[0] || strlen(map) > 63 || strpbrk(map, "\\/.:"))
        return 0;
    _snprintf(path, sizeof path, "%sr1-mod_ncs319_%s.tsv", g_dir, map);
    path[sizeof path - 1] = 0;
    if (!(f = fopen(path, "rb")))
        return 0;
    if (InterlockedCompareExchange(&cs_ready, 1, 0) == 0) {
        InitializeCriticalSection(&cs);
        InterlockedExchange(&cs_ready, 2);
    }
    while (cs_ready != 2)
        Sleep(1);
    EnterCriticalSection(&cs);
    memset(names, 0, sizeof names);
    while (fgets(line, sizeof line, f)) {
        char *cat, *str, *end;
        long index = strtol(line, &cat, 10);
        if (*cat != '\t' || strncmp(cat + 1, "wep\t", 4))
            continue;
        if (index <= NCS319_WEAPON_BASE || index >= NCS319_WEAPON_BASE + NCS319_WEAPONS)
            continue;
        str = cat + 5;
        if ((end = strchr(str, '\t')) != NULL)
            *end = 0;
        if ((end = strpbrk(str, "\r\n")) != NULL)
            *end = 0;
        _snprintf(names[index - NCS319_WEAPON_BASE], sizeof names[0] - 1, "%s", str);
        if ((int)(index - NCS319_WEAPON_BASE) > top)
            top = (int)(index - NCS319_WEAPON_BASE);
    }
    fclose(f);
    for (i = 1; i <= top; i++) {
        for (c = names[i]; *c; c++) {
            h ^= (unsigned char)*c;
            h *= 16777619u;
        }
        h ^= 10u;
        h *= 16777619u;
    }
    LeaveCriticalSection(&cs);
    if (checksum)
        *checksum = top ? h : 0;
    return top ? top + 1 : 0;
}

static int weappredict_from_serverinfo(void)
{
    char info[1024];
    const char *s, *key = "\\codol_319NativeWeapons\\";
    int native = 0;
    info[0] = 0;
    __try {
        unsigned off = ((const unsigned *)A(EA319_CS_OFFSETS))[0];
        lstrcpynA(info, (const char *)A(EA319_CS_POOL) + off, sizeof info);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    if (!info[0] || !strchr(info, '\\')) return 0;
    s = strstr(info, key);
    if (s) native = s[strlen(key)] == '1';
    if (InterlockedExchange(&g_weappredict, native ? 0 : 1) != (native ? 0 : 1))
        out(BRAND_LOG_PREFIX "cx_weappredict %d (server %s 3.19's own weapon code)\n", native ? 0 : 1, native ? "runs" : "does not run");
    return 1;
}

/* main thread, every frame (render.c): the pending serverinfo decision, once in the game */
void weappredict_frame(int connstate)
{
    static unsigned frames;
    if (!g_weappredict_pending || ++frames % 10 || connstate != CONNSTATE_ACTIVE)
        return;
    if (weappredict_from_serverinfo())
        InterlockedExchange(&g_weappredict_pending, 0);
}

static void __cdecl ncs319_after_build(int lobby)
{
    g_ncs319_lobby = lobby;
    if (!lobby) {
        InterlockedExchange(&g_weappredict_pending, 1);
        weappredict_from_serverinfo();
    }
    /* Automatic r1-mod_ncs319*.tsv / r1-mod_cstypes319*.bin dumping retired (codoMP_319 loads v461 zones natively).
     * Manual `cx_ncs319` console command still calls ncs319_dump(1) for offline diagnostics. */
    (void)ncs319_dump;
}

/* sub_661A30 takes its only argument in dil and returns in eax; the caller ignores the result */
static __declspec(naked) void ncs_build_hook_gamestate(void)
{
    __asm {
        call dword ptr [g_orig_ncs_build]
        pushad
        push 0
        call ncs319_after_build
        add esp, 4
        popad
        ret
    }
}

static __declspec(naked) void ncs_build_hook_lobby(void)
{
    __asm {
        call dword ptr [g_orig_ncs_build]
        pushad
        push 1
        call ncs319_after_build
        add esp, 4
        popad
        ret
    }
}

/* CL_ParseGamestate's first configstring block (sub_472D80) ends the join with XBOXLIVE_CANTJOINSESSION when the
 * server sends a full string for a slot the client holds as a net-const (category below 23, not 21); it clears the
 * tables (sub_661610 at 0x472E58) first. The client builds that table per gamestate from what it has loaded, so which
 * slots are net-consts changes with the map and mode (857, 3633, 4802, 7184 in four joins on 2026-11-17; "1033 slot
 * types changed since the last build"), and a server with one fixed table cannot always avoid them.
 * The hook on that call names the slot (edi) and its category (cl). With cs_accept_netconst=1 (default; cx_csaccept)
 * it then goes on to the store path (0x472E6E: sub_472D10 copies the string into the gamestate pool; edi = index,
 * eax = the string) instead of the error, so the join goes through. The game may still answer that slot from its own
 * net-const table; the server's string is in the pool either way. 0 = the game's own check. */
#define EA319_CS_REJECT_SITE 0x472E58u
#define EA319_CS_STORE_PATH 0x472E6Eu
#define EA319_NCS_CLEAR 0x661610u
static void *g_orig_ncs_clear;
static uintptr_t g_cs_store_path;
static volatile LONG g_cs_accept = 1, g_cs_accepted;

static int __cdecl cs319_rejected(unsigned index, unsigned category)
{
    if (g_cs_accept) {
        InterlockedIncrement(&g_cs_accepted);
        out(BRAND_LOG_PREFIX "3.19 gamestate: the server sent configstring %u, which this client holds as a net-const "
            "(category %u %s); kept the server's string and went on (cx_csaccept)\n", index, category,
            category < NCS319_CATEGORIES ? g_ncs319_names[category] : "?");
        return 1;
    }
    out(BRAND_LOG_PREFIX "3.19 gamestate rejected: the server sent configstring %u, which this client holds as a net-const "
        "(category %u %s)\n", index, category,
        category < NCS319_CATEGORIES ? g_ncs319_names[category] : "?");
    return 0;
}

static __declspec(naked) void cs_reject_hook(void)
{
    __asm {
        pushad
        movzx eax, cl
        push eax
        push edi
        call cs319_rejected
        add esp, 8
        test eax, eax
        popad
        jz reject
        add esp, 4                          /* this call's return address: the error path is not taken */
        jmp dword ptr [g_cs_store_path]     /* edi = index, eax = string, as the store path expects */
    reject:
        jmp dword ptr [g_orig_ncs_clear]
    }
}

/* The same check in the run-time configstring setter (sub_514540, the server's "d <index> <string>" commands): a slot
 * with a net-const category (< 23, not 21) ends the match with XBOXLIVE_CANTJOINSESSION (seen 2026-11-21 with
 * "d 2665 defaultweapon" and "d 2769 wea_acr_acr_07" right after a spawn). With cs_accept_netconst the `jnb` at
 * 0x5145CE (73 xx: category >= 23, skip the error) becomes a `jmp` (EB xx), so the string is stored like any other. */
#define EA319_CS_SET_JNB 0x5145CEu
static void cs319_runtime_check(int accept)
{
    unsigned char *p = (unsigned char *)A(EA319_CS_SET_JNB);
    DWORD old;
    if (p[0] != 0x73 && p[0] != 0xEB)
        return;
    if (p[-2] != 0x3C || p[-1] != 0x17) /* cmp al, 17h */
        return;
    if (VirtualProtect(p, 1, PAGE_EXECUTE_READWRITE, &old)) {
        p[0] = accept ? 0xEB : 0x73;
        VirtualProtect(p, 1, old, &old);
    }
}

/* cx_csaccept [0|1] */
static void __cdecl cmd_cx_csaccept(void)
{
    char ini[MAX_PATH];
    if (Cmd_Argc() >= 2) {
        InterlockedExchange(&g_cs_accept, atoi(Cmd_Argv(1)) != 0);
        r1cfg_ini_path(ini, sizeof ini);
        r1cfg_set(ini, "cs_accept_netconst", g_cs_accept ? "1" : "0");
        cs319_runtime_check(g_cs_accept);
    }
    out("cx_csaccept: %s (%ld slot(s) kept so far)\n",
        g_cs_accept ? "a server string for a net-const slot is kept and the join goes on"
                    : "the game's own check: such a gamestate ends the join (XBOXLIVE_CANTJOINSESSION)",
        g_cs_accepted);
}

/* ---- 3.19: the held weapon's presentation stays the client's own ----
 * r1-server runs 3.19 guns on stand-in definitions with its own weapon state machine; every snapshot reset the
 * client's predicted weapon state, animation and timers to the server's, so animations restarted, reloads and
 * inspects were cut off and a raise could play an empty clip (2026-11-16). After CL_ParseSnapshot's player-state
 * reader (sub_671D80, call 0x4723B9; out = third stack argument) the new snapshot takes the client's current
 * prediction (the cg pointer dword_1C1D188[dword_82C3B58] ^ 0xFBB2C97A is the predicted playerState) for the
 * two weapState blocks (+0x2BC .. +0x2F4: anim, time, delay, restrict kick, state, fire latch, shot count per
 * hand), while the snapshot names the same weapon (+0x3F8). Weapon choice, ammo, health and position stay the
 * server's. `cx_weappredict 0` turns it off. */
#define EA319_PS_READ_SITE 0x4723B9u
#define EA319_PS_READ 0x671D80u
#define PS319_WEAPSTATE 0x2BC
#define PS319_WEAPSTATE_END 0x2F4
#define PS319_WEAPON 0x3F8
static void *g_orig_ps_read;
static volatile LONG g_weappredict = 1;

/* cx_wlog [0|1]: per snapshot, the server's weapon fields and the client's prediction at that moment, to
 * r1-mod_wlog.tsv (codoMP_319 weapon parity: every difference is a correction the player sees as a stutter) */
static volatile LONG g_wlog;
static FILE *g_wlog_file;

/* cx_predlog [0|1|status]: opt-in full playerState_t prediction-error telemetry (r1-mod_predlog.tsv).
 * Logs every movement/weapon/view field where retail 3.19 client prediction disagrees with the
 * authoritative server snapshot, plus per-field mismatch counters printed on `cx_predlog status` or `0`. */
static volatile LONG g_predlog;
static FILE *g_predlog_file;
static LONG g_predlog_faults;
static LONG g_predlog_snaps;

struct pred_field_desc {
    const char *name;
    unsigned short off;
    unsigned char is_float;
    float eps;
};

static const struct pred_field_desc g_pred_fields[] = {
    { "pm_type",              4,    0, 0.0f },
    { "pm_time",              8,    0, 0.0f },
    { "pm_flags",             12,   0, 0.0f },
    { "otherFlags",           16,   0, 0.0f },
    { "bobCycle",             44,   0, 0.0f },
    { "origin_x",             48,   1, 0.5f },
    { "origin_y",             52,   1, 0.5f },
    { "origin_z",             56,   1, 0.5f },
    { "vel_x",                60,   1, 1.0f },
    { "vel_y",                64,   1, 1.0f },
    { "vel_z",                68,   1, 1.0f },
    { "gravity",              164,  0, 0.0f },
    { "speed",                168,  0, 0.0f },
    { "groundEntityNum",      192,  0, 0.0f },
    { "legsAnim",             220,  0, 0.0f },
    { "torsoTimer",           224,  0, 0.0f },
    { "torsoAnim",            228,  0, 0.0f },
    { "eFlags",               260,  0, 0.0f },
    { "eventSequence",        264,  0, 0.0f },
    { "clientNum",            344,  0, 0.0f },
    { "viewHeightTarget",     364,  0, 0.0f },
    { "viewHeightCurrent",    368,  1, 0.25f },
    { "viewHeightLerpTime",   372,  0, 0.0f },
    { "viewHeightLerpTarget", 376,  0, 0.0f },
    { "health",               420,  0, 0.0f },
    { "max_health",           428,  0, 0.0f },
    { "armor",                436,  0, 0.0f },
    { "proneDirection",       488,  1, 0.5f },
    { "mantleTransIndex",     692,  0, 0.0f },
    { "mantleFlags",          696,  0, 0.0f },
    { "weapAnim0",            700,  0, 0.0f },
    { "weaponTime0",          704,  0, 0.0f },
    { "weaponDelay0",         708,  0, 0.0f },
    { "restrictKick0",        712,  0, 0.0f },
    { "weaponState0",         716,  0, 0.0f },
    { "fireLatch0",           720,  0, 0.0f },
    { "shotCount0",           724,  0, 0.0f },
    { "weapAnim1",            728,  0, 0.0f },
    { "weaponTime1",          732,  0, 0.0f },
    { "weaponDelay1",         736,  0, 0.0f },
    { "weaponState1",         744,  0, 0.0f },
    { "offHandIndex",         996,  0, 0.0f },
    { "weapon",               1016, 0, 0.0f },
    { "weapFlags",            1024, 0, 0.0f },
    { "fWeaponPosFrac",       1028, 1, 0.02f },
    { "aimSpreadScale",       1032, 1, 0.5f },
    { "dualWield",            1048, 0, 0.0f },
    { "meleeChargeTime",      1396, 0, 0.0f },
};
#define PRED_FIELD_COUNT (sizeof(g_pred_fields) / sizeof(g_pred_fields[0]))
static LONG g_pred_mismatch_counts[PRED_FIELD_COUNT];

/* The row is built in a local buffer first and written with one fwrite + fflush: on 2026-11-17 23:36 the file was
 * opened and stayed at 0 bytes for a whole session (a fault part-way through the many fprintf calls, swallowed by
 * the hook's __except, left the header and every row unflushed). The ADS fraction is printed as integer
 * thousandths, not through the CRT's float formatting, which runs on the game's x87/SSE state inside the hook.
 * A fault is now reported once in the console with its code. */
static LONG g_wlog_faults;
static int wlog_append(char *buf, int len, int cap, const char *fmt, ...)
{
    va_list ap;
    int n;
    if (len < 0 || len >= cap) return len;
    va_start(ap, fmt);
    n = _vsnprintf(buf + len, (size_t)(cap - len), fmt, ap);
    va_end(ap);
    return n < 0 ? cap : len + n;
}
static void wlog_snapshot(const unsigned char *snap_ps, const unsigned char *pred)
{
    /* +0x298 hold-breath / scope sway scale (float), +0x29C breath timer, +0x56C..0x57C the 3.19 block 1388..1404
     * (fields 148..152), for the scope sway reset (2026-11-18) */
    static const unsigned short f[] = {0x3F8, 0x2BC, 0x2C0, 0x2C4, 0x2CC, 0x2D4, 0x404, 0x400, 0x0C, 0x3E4,
                                       0x298, 0x29C, 0x56C, 0x570, 0x574, 0x578, 0x57C,
                                       0x16C, 0x170, 0x174, 0x178}; /* view height target, current, lerp time / target */
    char row[1024];
    int len = 0;
    unsigned i, r;
    if (!g_wlog_file) {
        char path[MAX_PATH], head[1024];
        int hl = 0;
        _snprintf(path, sizeof path, "%sr1-mod_wlog.tsv", g_dir);
        path[sizeof path - 1] = 0;
        if (!(g_wlog_file = fopen(path, "w")))
            return;
        hl = wlog_append(head, hl, sizeof head, "tick\tsnap_cmdtime\tpred_cmdtime");
        for (i = 0; i < sizeof f / sizeof f[0]; i++)
            hl = wlog_append(head, hl, sizeof head, "\tsnap_%X\tpred_%X", f[i], f[i]);
        hl = wlog_append(head, hl, sizeof head, "\n");
        if (hl > (int)sizeof head) hl = sizeof head;
        fwrite(head, 1, (size_t)hl, g_wlog_file);
        fflush(g_wlog_file);
    }
    __try {
        len = wlog_append(row, len, sizeof row, "%lu\t%d\t%d", (unsigned long)GetTickCount(), *(const int *)snap_ps,
                          *(const int *)pred);
        for (i = 0; i < sizeof f / sizeof f[0]; i++) {
            if (f[i] == 0x404 || f[i] == 0x298 || f[i] == 0x56C || f[i] == 0x170) {
                /* ADS fraction 0..1 as x.xxx without float formatting */
                float a = *(const float *)(snap_ps + f[i]), b = *(const float *)(pred + f[i]);
                int ai = (int)(a * 1000.0f + (a < 0 ? -0.5f : 0.5f)), bi = (int)(b * 1000.0f + (b < 0 ? -0.5f : 0.5f));
                len = wlog_append(row, len, sizeof row, "\t%s%d.%03d\t%s%d.%03d", ai < 0 ? "-" : "", abs(ai) / 1000,
                                  abs(ai) % 1000, bi < 0 ? "-" : "", abs(bi) / 1000, abs(bi) % 1000);
            } else {
                len = wlog_append(row, len, sizeof row, "\t%d\t%d", *(const int *)(snap_ps + f[i]), *(const int *)(pred + f[i]));
            }
        }
        /* the clip records (+1172, 12 bytes: key, hand 0, hand 1) and reserves (+1052, 8 bytes: key, count) of the
         * snapshot and of the prediction: the HUD's ammo count comes from these (codoMP_319 ammo parity) */
        len = wlog_append(row, len, sizeof row, "\tclips");
        for (r = 0; r < 6; r++)
            len = wlog_append(row, len, sizeof row, " %d:%d/%d:%d", *(const int *)(snap_ps + 1172 + 12 * r),
                              *(const int *)(snap_ps + 1176 + 12 * r), *(const int *)(pred + 1172 + 12 * r),
                              *(const int *)(pred + 1176 + 12 * r));
        len = wlog_append(row, len, sizeof row, "\treserves");
        for (r = 0; r < 6; r++)
            len = wlog_append(row, len, sizeof row, " %d:%d/%d:%d", *(const int *)(snap_ps + 1052 + 8 * r),
                              *(const int *)(snap_ps + 1056 + 8 * r), *(const int *)(pred + 1052 + 8 * r),
                              *(const int *)(pred + 1056 + 8 * r));
        len = wlog_append(row, len, sizeof row, "\n");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (InterlockedIncrement(&g_wlog_faults) == 1)
            out("cx_wlog: a row faulted (0x%08X); later faults are counted silently\n", GetExceptionCode());
        return;
    }
    if (len > (int)sizeof row) len = sizeof row;
    fwrite(row, 1, (size_t)len, g_wlog_file);
    fflush(g_wlog_file);
}

static void predlog_snapshot(const unsigned char *snap_ps, const unsigned char *pred)
{
    char row[2048];
    int len = 0, diffs = 0;
    unsigned i;
    if (!g_predlog_file) {
        char path[MAX_PATH];
        _snprintf(path, sizeof path, "%sr1-mod_predlog.tsv", g_dir);
        path[sizeof path - 1] = 0;
        if (!(g_predlog_file = fopen(path, "w")))
            return;
        fputs("tick\tsnap_cmdtime\tpred_cmdtime\tdiff_count\tmismatches\n", g_predlog_file);
        fflush(g_predlog_file);
    }
    InterlockedIncrement(&g_predlog_snaps);
    __try {
        len = wlog_append(row, len, sizeof row, "%lu\t%d\t%d\t", (unsigned long)GetTickCount(),
                          *(const int *)snap_ps, *(const int *)pred);
        {
            char diff_buf[1600];
            int dlen = 0;
            diff_buf[0] = 0;
            for (i = 0; i < PRED_FIELD_COUNT; i++) {
                const struct pred_field_desc *d = &g_pred_fields[i];
                if (d->is_float) {
                    float a = *(const float *)(snap_ps + d->off);
                    float b = *(const float *)(pred + d->off);
                    float delta = a - b;
                    if (delta < 0.0f) delta = -delta;
                    if (delta > d->eps) {
                        int ai = (int)(a * 1000.0f + (a < 0 ? -0.5f : 0.5f));
                        int bi = (int)(b * 1000.0f + (b < 0 ? -0.5f : 0.5f));
                        InterlockedIncrement(&g_pred_mismatch_counts[i]);
                        diffs++;
                        dlen = wlog_append(diff_buf, dlen, sizeof diff_buf, "%s%s=%s%d.%03d/%s%d.%03d",
                                           diffs > 1 ? " " : "", d->name,
                                           ai < 0 ? "-" : "", abs(ai) / 1000, abs(ai) % 1000,
                                           bi < 0 ? "-" : "", abs(bi) / 1000, abs(bi) % 1000);
                    }
                } else {
                    int a = *(const int *)(snap_ps + d->off);
                    int b = *(const int *)(pred + d->off);
                    if (a != b) {
                        InterlockedIncrement(&g_pred_mismatch_counts[i]);
                        diffs++;
                        dlen = wlog_append(diff_buf, dlen, sizeof diff_buf, "%s%s=%d/%d",
                                           diffs > 1 ? " " : "", d->name, a, b);
                    }
                }
            }
            if (!diffs)
                return;
            len = wlog_append(row, len, sizeof row, "%d\t%s\n", diffs, diff_buf);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (InterlockedIncrement(&g_predlog_faults) == 1)
            out("cx_predlog: a row faulted (0x%08X); later faults are counted silently\n", GetExceptionCode());
        return;
    }
    if (len > (int)sizeof row) len = sizeof row;
    fwrite(row, 1, (size_t)len, g_predlog_file);
    fflush(g_predlog_file);
}

static void predlog_print_summary(void)
{
    unsigned i;
    int any = 0;
    out("cx_predlog: %ld snapshots sampled\n", g_predlog_snaps);
    for (i = 0; i < PRED_FIELD_COUNT; i++) {
        if (g_pred_mismatch_counts[i] > 0) {
            out("  %-22s (+0x%03X): %ld mismatches\n",
                g_pred_fields[i].name, g_pred_fields[i].off, g_pred_mismatch_counts[i]);
            any = 1;
        }
    }
    if (!any)
        out("  (0 field mismatches recorded)\n");
}

static void __cdecl cmd_cx_predlog(void)
{
    if (Cmd_Argc() >= 2) {
        const char *arg = Cmd_Argv(1);
        if (!_stricmp(arg, "status")) {
            predlog_print_summary();
            return;
        }
        if (!_stricmp(arg, "clear")) {
            memset((void *)g_pred_mismatch_counts, 0, sizeof g_pred_mismatch_counts);
            InterlockedExchange(&g_predlog_snaps, 0);
            out("cx_predlog: counters cleared\n");
            return;
        }
        if (atoi(arg) != 0) {
            memset((void *)g_pred_mismatch_counts, 0, sizeof g_pred_mismatch_counts);
            InterlockedExchange(&g_predlog_snaps, 0);
            InterlockedExchange(&g_predlog, 1);
        } else {
            InterlockedExchange(&g_predlog, 0);
            if (g_predlog_file) {
                fclose(g_predlog_file);
                g_predlog_file = NULL;
            }
            predlog_print_summary();
        }
    }
    out("cx_predlog: %s (r1-mod_predlog.tsv: playerState_t prediction diffs vs server snapshots)\n",
        g_predlog ? "on" : "off");
}

static void __cdecl ps319_keep_weapon(unsigned char *snap_ps)
{
    unsigned char *pred;
    if (!g_wlog && !g_predlog && !g_weappredict)
        return;
    __try {
        unsigned key_index = *(const unsigned *)A(0x82C3B58u);
        /* the slot is drawn at start-up from 8 (sub_44B310: dword_1C1D188[0..7]); > 3 turned the hook off in about
         * half of all sessions, which is why cx_wlog never wrote a file */
        if (!snap_ps || key_index > 7)
            return;
        pred = (unsigned char *)(((const unsigned *)A(0x1C1D188u))[key_index] ^ 0xFBB2C97Au);
        if (!pred || IsBadReadPtr(pred, 0x580))
            return;
        if (g_wlog)
            wlog_snapshot(snap_ps, pred);
        if (g_predlog)
            predlog_snapshot(snap_ps, pred);
        if (!g_weappredict)
            return;
        if (*(const int *)(pred + PS319_WEAPON) != *(const int *)(snap_ps + PS319_WEAPON) ||
            !*(const int *)(snap_ps + PS319_WEAPON))
            return;
        memcpy(snap_ps + PS319_WEAPSTATE, pred + PS319_WEAPSTATE, PS319_WEAPSTATE_END - PS319_WEAPSTATE);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

static __declspec(naked) void ps_read_hook(void)
{
    __asm {
        mov eax, [esp + 4]
        mov ecx, [esp + 8]
        mov edx, [esp + 12]
        push edx
        push ecx
        push eax
        call dword ptr [g_orig_ps_read]
        add esp, 12
        pushad
        push dword ptr [esp + 32 + 12]
        call ps319_keep_weapon
        add esp, 4
        popad
        ret
    }
}

static void __cdecl cmd_cx_wlog(void)
{
    if (Cmd_Argc() >= 2)
        InterlockedExchange(&g_wlog, atoi(Cmd_Argv(1)) != 0);
    if (!g_wlog && g_wlog_file) {
        fclose(g_wlog_file);
        g_wlog_file = NULL;
    }
    out("cx_wlog: %s (r1-mod_wlog.tsv: per snapshot the server's weapon fields beside the client's prediction)\n",
        g_wlog ? "on" : "off");
}

/* cx_attach319: the attachment overrides 3.19 applies when it composes a gun (sub_42E520), for codoMP_319 to apply
 * the same: per weapon (byte_1988638[w] pairs at word_198C0A0[128 * w]: part slot, block index) the override block
 * dword_198B8A0[index] = {?, count at +4, entries at +8}, 12-byte entries (type, op, byte, -, u16 field offset,
 * value at +8). Unknown pairs use the default block dword_198B8A0[word_19DDECC]. File r1-mod_attach319.bin:
 * "R1AT", u32 default count + entries, then per pair u16 weapon, u16 slot, u32 count, entries; ends with weapon 0. */
static void write_block(FILE *f, const unsigned char *block)
{
    unsigned count = 0;
    const unsigned char *entries = NULL;
    __try {
        if (block) {
            count = *(const unsigned *)(block + 4);
            entries = *(const unsigned char *const *)(block + 8);
            if (count > 512 || (count && IsBadReadPtr(entries, 12 * count)))
                count = 0;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        count = 0;
    }
    fwrite(&count, 4, 1, f);
    if (count)
        fwrite(entries, 12, count, f);
}

static void __cdecl cmd_cx_attach319(void)
{
    char path[MAX_PATH];
    FILE *f;
    unsigned w, k, pairs = 0;
    const unsigned char *counts = (const unsigned char *)A(0x1988638u);
    const unsigned short *table = (const unsigned short *)A(0x198C0A0u);
    const unsigned char *const *blocks = (const unsigned char *const *)A(0x198B8A0u);
    unsigned short def_index = *(const unsigned short *)A(0x19DDECCu);
    _snprintf(path, sizeof path, "%sr1-mod_attach319.bin", g_dir);
    path[sizeof path - 1] = 0;
    if (!(f = fopen(path, "wb"))) {
        out("cx_attach319: cannot write %s\n", path);
        return;
    }
    fwrite("R1AT", 1, 4, f);
    write_block(f, blocks[def_index]);
    __try {
        for (w = 1; w < 1304; w++)   /* byte_1988638 ends where dword_1988B50 starts */
            for (k = 0; k < counts[w] && k < 64; k++) {
                unsigned short slot = table[128 * w + 2 * k], index = table[128 * w + 2 * k + 1];
                unsigned short wid = (unsigned short)w;
                fwrite(&wid, 2, 1, f);
                fwrite(&slot, 2, 1, f);
                write_block(f, blocks[index]);
                pairs++;
            }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out("cx_attach319: table read faulted at weapon %u\n", w);
    }
    w = 0;
    fwrite(&w, 2, 1, f);
    fclose(f);
    out("cx_attach319: %u weapon/part override block(s) to %s\n", pairs, path);
}

/* cx_market319: 3.19's own marketplace items (sub_660C90: id -> 40-byte record at dword_779583C via the
 * per-thousand offsets word_779584C), id and every string the record points at, to r1-mod_market319.tsv. The
 * server's marketplace table lacks the 3.19-only ids (claymore skins 14xxx, ...). */
static void __cdecl cmd_cx_market319(void)
{
    char path[MAX_PATH];
    FILE *f;
    unsigned id, rows = 0;
    _snprintf(path, sizeof path, "%sr1-mod_market319.tsv", g_dir);
    path[sizeof path - 1] = 0;
    if (!(f = fopen(path, "w"))) {
        out("cx_market319: cannot write %s\n", path);
        return;
    }
    for (id = 1; id < 65536; id++) {
        __try {
            unsigned short slot = (unsigned short)(id % 1000 + ((const unsigned short *)A(0x779584Cu))[id / 1000]);
            unsigned rec_index, k;
            const unsigned *rec;
            if (slot >= *(const unsigned *)A(0x7795848u))
                continue;
            rec_index = ((const unsigned short *)*(const unsigned *)A(0x7795844u))[slot];
            if (!rec_index || rec_index >= *(const unsigned *)A(0x7795840u))
                continue;
            rec = (const unsigned *)(*(const unsigned *)A(0x779583Cu) + 40 * rec_index);
            fprintf(f, "%u", id);
            for (k = 0; k < 10; k++) {
                const char *s = (const char *)(uintptr_t)rec[k];
                if (rec[k] > 0x10000u && !IsBadReadPtr(s, 4) && s[0] > ' ' && s[0] < 127)
                    fprintf(f, "\t%d:%.80s", k, s);
                else
                    fprintf(f, "\t%d=%u", k, rec[k]);
            }
            fprintf(f, "\n");
            rows++;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
    fclose(f);
    out("cx_market319: %u item(s) to %s\n", rows, path);
}

/* cx_chars319: every 3.19 operator's customization list, for the server's client entries. cgame sub_80E600 builds a
 * player's body from the entry's operator item id (+124) and a 384-bit mask (+76..+123): bit i (word i >> 5, bit
 * 1 << (i & 31)) = the i-th item of that operator's list worn. The list is the zone marketplace asset's character
 * record (52 bytes at dword_77988FC, index = item record +2 when item record +5 == 2): +36 count, +40 u16 item ids,
 * +14 eleven default part ids. Written as "<operator id>\t<count>\t<id,id,...>\t<default,...>" to r1-mod_chars319.tsv. */
static void __cdecl cmd_cx_chars319(void)
{
    char path[MAX_PATH];
    FILE *f;
    unsigned id, rows = 0;
    _snprintf(path, sizeof path, "%sr1-mod_chars319.tsv", g_dir);
    path[sizeof path - 1] = 0;
    if (!(f = fopen(path, "w"))) {
        out("cx_chars319: cannot write %s\n", path);
        return;
    }
    for (id = 1; id < 65536; id++) {
        __try {
            unsigned short slot = (unsigned short)(id % 1000 + ((const unsigned short *)A(0x779584Cu))[id / 1000]);
            unsigned rec_index, char_index, count, k;
            const unsigned char *rec, *chr;
            const unsigned short *list;
            if (slot >= *(const unsigned *)A(0x7795848u))
                continue;
            rec_index = ((const unsigned short *)*(const unsigned *)A(0x7795844u))[slot];
            if (!rec_index || rec_index >= *(const unsigned *)A(0x7795840u))
                continue;
            rec = (const unsigned char *)(*(const unsigned *)A(0x779583Cu) + 40 * rec_index);
            if (rec[5] != 2)
                continue;
            char_index = *(const unsigned short *)(rec + 2);
            if (char_index >= *(const unsigned *)A(0x7798900u))
                continue;
            chr = (const unsigned char *)(*(const unsigned *)A(0x77988FCu) + 52 * char_index);
            count = *(const unsigned *)(chr + 36);
            list = (const unsigned short *)(uintptr_t)*(const unsigned *)(chr + 40);
            if (count > 4096 || (count && IsBadReadPtr(list, 2 * count)))
                continue;
            fprintf(f, "%u\t%u\t", id, count);
            for (k = 0; k < count; k++)
                fprintf(f, k ? ",%u" : "%u", list[k]);
            fprintf(f, "\t");
            for (k = 0; k < 11; k++)
                fprintf(f, k ? ",%u" : "%u", ((const unsigned short *)(chr + 14))[k]);
            /* the raw record (gender / faction / skin bytes are not named yet: cgame 0x80DEF0 reads +2..+4) and the
             * item record's strings, to tell operators apart by name */
            fprintf(f, "\t");
            for (k = 0; k < 52; k++)
                fprintf(f, "%02x", chr[k]);
            for (k = 0; k < 10; k++) {
                const char *s = (const char *)(uintptr_t)((const unsigned *)rec)[k];
                if (((const unsigned *)rec)[k] > 0x10000u && !IsBadReadPtr(s, 4) && s[0] > ' ' && s[0] < 127)
                    fprintf(f, "\t%u:%.64s", k, s);
            }
            fprintf(f, "\n");
            rows++;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
    fclose(f);
    out("cx_chars319: %u operator(s) to %s\n", rows, path);
}

/* cx_action319 <name|index>   3.19: run one bind action as a key would (weapalt, weapnext, +inspectWeapon, ...).
 * A key's binding is an index into the name table 0xE582AC (105 entries); the key handler sub_5B3720 (cdecl
 * action = index + 1, key; ecx = local client) switches on it, so the same words typed in the console go to the
 * server as unknown client commands instead. "+" actions press their button and "-" ones release it. */
#define EA319_BIND_HANDLER 0x5B3720u
#define EA319_BIND_NAMES 0xE582ACu
#define EA319_BIND_COUNT 105

static void __cdecl cmd_cx_action319(void)
{
    const char *want = Cmd_Argc() >= 2 ? Cmd_Argv(1) : "";
    uintptr_t fn = A(EA319_BIND_HANDLER);
    int action = -1, i;
    if (*want >= '0' && *want <= '9') {
        action = atoi(want);
    } else {
        __try {
            for (i = 0; i < EA319_BIND_COUNT && action < 0; i++) {
                const char *n = ((const char *const *)A(EA319_BIND_NAMES))[i];
                if (n && !_stricmp(n, want))
                    action = i + 1;
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
    if (action <= 0 || action > EA319_BIND_COUNT) {
        out("cx_action319 <name|index>: a key action (weapalt, weapnext, +inspectWeapon, +reload, +actionslot 3 ...)\n");
        return;
    }
    __try {
        __asm {
            xor ecx, ecx
            push 0
            push action
            call fn
            add esp, 8
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out("cx_action319: action %d faulted\n", action);
    }
}

/* cx_weappredict [0|1]   3.19: keep the client's own weapon animation/state across snapshots (1, default) */
static void __cdecl cmd_cx_weappredict(void)
{
    if (Cmd_Argc() >= 2)
        InterlockedExchange(&g_weappredict, atoi(Cmd_Argv(1)) != 0);
    out("cx_weappredict: %s\n", g_weappredict ? "on (the client's own weapon presentation)" : "off (the server's)");
}

/* cx_parts319   3.19: the weapon part (attachment) numbers a composed weapon string names ("** base byte int
 * part ...", sub_431810 checks dword_1978640[part]) with each part's name, to r1-mod_parts319.tsv next to the DLL,
 * for r1-server to translate QA's part numbers by name. */
#define EA319_PARTS 0x1978640u
#define PARTS319_MAX 32768
static void __cdecl cmd_cx_parts319(void)
{
    char path[MAX_PATH];
    FILE *f;
    int i, rows = 0, offs[] = {0, 4, 8};
    _snprintf(path, sizeof path, "%sr1-mod_parts319.tsv", g_dir);
    path[sizeof path - 1] = 0;
    if (!(f = fopen(path, "wb")))
        return;
    for (i = 1; i < PARTS319_MAX; i++) {
        __try {
            const unsigned char *part = ((const unsigned char *const *)A(EA319_PARTS))[i];
            int k;
            if (!part || IsBadReadPtr(part, 16))
                continue;
            for (k = 0; k < 3; k++) {
                const char *name = *(const char *const *)(part + offs[k]);
                if (name && !IsBadStringPtrA(name, 64) && name[0] >= 'a' && name[0] <= 'z' && strchr(name, '_')) {
                    fprintf(f, "%d\t%s\n", i, name);
                    rows++;
                    break;
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            break;
        }
    }
    fclose(f);
    out("cx_parts319: %d part(s) to %s\n", rows, path);
}

/* cx_csget <index> [count]   3.19: the configstrings this client holds (its gamestate pool 0xC87A48C, offsets
 * 0xC86DD28) with each slot's net-const category (byte_77D8250, 255 = free); count up to 64 */
static void __cdecl cmd_cx_csget(void)
{
    int first, count, i;
    if (Cmd_Argc() < 2) {
        out("cx_csget <index> [count]   the configstrings this client holds (3.19)\n");
        return;
    }
    first = atoi(Cmd_Argv(1));
    count = Cmd_Argc() >= 3 ? atoi(Cmd_Argv(2)) : 1;
    if (count < 1) count = 1;
    if (count > 64) count = 64;
    for (i = first; i < first + count && i >= 0 && i < NCS319_CS_COUNT; i++) {
        __try {
            unsigned char type = ((const unsigned char *)A(EA319_CS_TYPES))[i];
            unsigned off = ((const unsigned *)A(EA319_CS_OFFSETS))[i];
            const char *s = (const char *)A(EA319_CS_POOL) + off;
            out("%5d %3u %-17s \"%.200s\"\n", i, type, type < NCS319_CATEGORIES ? g_ncs319_names[type] : "", s);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            out("%5d (unreadable)\n", i);
        }
    }
}

/* cx_tables319 <list file>   3.19: write every string table named in the file (one "mp/....csv" per line, relative
 * to the DLL's folder or absolute) to r1-mod_tables319\ next to the DLL, '/' in the name as '_'. For r1-server's
 * view of 3.19's items (marketplace, equipment, perk, killstreak and weapon tables); local files only. */
static void csv_cell(FILE *f, const char *s)
{
    if (!strpbrk(s, ",\"\r\n")) {
        fputs(s, f);
        return;
    }
    fputc('"', f);
    for (; *s; s++) {
        if (*s == '"')
            fputc('"', f);
        fputc(*s, f);
    }
    fputc('"', f);
}

/* A loaded string table, or NULL: 3.19's asset lookup sub_49CA70(type, name) finds an entry without making one.
 * find_table's request (sub_49CF30) makes an empty placeholder for a name no loaded zone holds, and 1,242 such
 * requests ended the game with "超出1200 'stringtable' 资源限制" (2026-11-16). A placeholder's entry byte +16 is 0. */
static const unsigned char *loaded_table319(const char *name)
{
    typedef unsigned char *(__cdecl *lookup_t)(int, const char *);
    __try {
        unsigned char *entry = ((lookup_t)A(0x49CA70u))(37, name);
        if (!entry || !entry[16])
            return NULL;
        return *(const unsigned char **)(entry + 8);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return NULL;
    }
}

/* cx_loaded319 <asset type> <list file>   3.19: which of the listed asset names are loaded (4 = xmodel, 28 = weapon,
 * 37 = string table); lookup only, nothing is requested. Prints the loaded ones and writes them to
 * r1-mod_loaded319.txt next to the DLL. */
static void __cdecl cmd_cx_loaded319(void)
{
    typedef unsigned char *(__cdecl *lookup_t)(int, const char *);
    char list[MAX_PATH], path[MAX_PATH], line[512];
    FILE *in, *outf;
    int type, checked = 0, loaded = 0;
    if (Cmd_Argc() < 3) {
        out("cx_loaded319 <asset type> <list file>   which listed names are loaded (4 xmodel, 28 weapon, 37 table)\n");
        return;
    }
    type = atoi(Cmd_Argv(1));
    if (strchr(Cmd_Argv(2), ':'))
        _snprintf(list, sizeof list, "%s", Cmd_Argv(2));
    else
        _snprintf(list, sizeof list, "%s%s", g_dir, Cmd_Argv(2));
    list[sizeof list - 1] = 0;
    if (!(in = fopen(list, "rb"))) {
        out("cx_loaded319: cannot open %s\n", list);
        return;
    }
    _snprintf(path, sizeof path, "%sr1-mod_loaded319.txt", g_dir);
    path[sizeof path - 1] = 0;
    outf = fopen(path, "wb");
    while (fgets(line, sizeof line, in)) {
        unsigned char *entry = NULL;
        line[strcspn(line, "\r\n")] = 0;
        if (!line[0] || line[0] == '#')
            continue;
        checked++;
        __try {
            entry = ((lookup_t)A(0x49CA70u))(type, line);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            entry = NULL;
        }
        if (entry && entry[16]) {
            loaded++;
            if (loaded <= 40)
                out("  %s\n", line);
            if (outf)
                fprintf(outf, "%s\n", line);
        }
    }
    fclose(in);
    if (outf)
        fclose(outf);
    out("cx_loaded319: %d of %d loaded (type %d), list in %s\n", loaded, checked, type, path);
}

/* cx_weapanims319 <weapon>   3.19: the weapon definition's first animation name table (62 slots at header +0x7C,
 * r1-mod private convert461.c) with slot numbers, to read the weapAnim values a server sends; also the asset
 * entry's state bytes. */
static void __cdecl cmd_cx_weapanims319(void)
{
    typedef unsigned char *(__cdecl *lookup_t)(int, const char *);
    unsigned char *entry = NULL, *def;
    int i;
    if (Cmd_Argc() < 2) {
        out("cx_weapanims319 <weapon>   the weapon's animation slots (3.19)\n");
        return;
    }
    __try {
        entry = ((lookup_t)A(0x49CA70u))(28, Cmd_Argv(1));
        if (!entry) {
            out("cx_weapanims319: no weapon %s\n", Cmd_Argv(1));
            return;
        }
        out("entry %p: +16 %u +17 %u, header %p\n", entry, entry[16], entry[17], *(void **)(entry + 8));
        def = *(unsigned char **)(entry + 8);
        if (!def)
            return;
        for (i = 0; i < 62; i++) {
            /* inline: 62 name pointers (QA: 56 at +0x78, the next table at +0x158) */
            const char *name = *(const char *const *)(def + 0x7C + 4 * i);
            out("%2d %s\n", i, name && !IsBadStringPtrA(name, 128) ? name : "-");
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out("cx_weapanims319: unreadable\n");
    }
}

/* cx_weaptimes319 [find <weapon> <int>]   3.19: weapon timings for r1-server, in the format of r1-mod data\
 * qa_weapon_times.tsv (QA's columns; 3.19 header offsets = QA offset + the shift of its run, r1-mod private
 * convert461.c g_weapon_runs). Every net-const weapon of r1-mod_ncs319.tsv that is loaded is written to
 * r1-mod_weapon_times319.tsv next to the DLL. "find" prints the header offsets holding an int, to check a field. */
static const struct { const char *name; unsigned short off319; } g_wt319[] = {
    {"iFireTime", 0xE70}, {"iFireDelay", 0x828}, {"iRechamberTime", 0x83C}, {"iRechamberBoltTime", 0x844},
    {"iDropTime", 0x88C}, {"iRaiseTime", 0x890}, {"iAltDropTime", 0x894}, {"quickDropTime", 0x898},
    {"quickRaiseTime", 0x89C}, {"iFirstRaiseTime", 0xEB4}, {"iEmptyRaiseTime", 0x8A4}, {"iEmptyDropTime", 0x8A8},
    {"iReloadTime", 0x85C}, {"iReloadEmptyTime", 0x868}, {"iReloadAddTime", 0x870}, {"iReloadStartTime", 0x880},
    {"iReloadStartAddTime", 0x884}, {"iReloadEndTime", 0x888}, {"iMeleeDelay", 0x82C}, {"meleeChargeDelay", 0x830},
    {"iMeleeTime", 0x850}, {"meleeChargeTime", 0x854}, {"iAltRaiseTime", 0x8A0}, {"fireType", 0x598},
    {"sidearmClass", 0x58C},
    /* 2026-11-18, for the IW4 timing diff (r1-mod private notes iw4_vs_319_timings.md). Sprint: IW4's order after
     * iEmptyDropTime, read by 3.19's sprint raise/drop (gen port 0x42A410 +2220, 0x42A510 +2228). ADS: after
     * fAdsZoomFov (+0xC1C); 0xC90 matches IW4 adsReloadTransTime on 4 of 7 guns (likely, not proven). */
    {"sprintInTime", 0x8AC}, {"sprintLoopTime", 0x8B0}, {"sprintOutTime", 0x8B4},
    {"iAdsTransInTime", 0xC28}, {"iAdsTransOutTime", 0xC2C}, {"iPositionReloadTransTime", 0xC90}};

static const unsigned char *weapon_def319(const char *name)
{
    typedef unsigned char *(__cdecl *lookup_t)(int, const char *);
    __try {
        unsigned char *entry = ((lookup_t)A(0x49CA70u))(28, name);
        return entry && entry[16] ? *(const unsigned char **)(entry + 8) : NULL;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return NULL;
    }
}

static void __cdecl cmd_cx_weaptimes319(void)
{
    char path[MAX_PATH], line[512];
    FILE *in, *f, *anims = NULL;
    int rows = 0, missing = 0, i, id = 0;
    if (Cmd_Argc() >= 4 && !strcmp(Cmd_Argv(1), "find")) {
        const unsigned char *def = weapon_def319(Cmd_Argv(2));
        int want = atoi(Cmd_Argv(3)), off, hits = 0;
        if (!def) {
            out("cx_weaptimes319: no weapon %s\n", Cmd_Argv(2));
            return;
        }
        __try {
            for (off = 0; off + 4 <= 4124; off += 4)
                if (*(const int *)(def + off) == want) {
                    out("  +0x%03x\n", off);
                    hits++;
                }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        out("cx_weaptimes319: %d offset(s) of %s hold %d\n", hits, Cmd_Argv(2), want);
        return;
    }
    _snprintf(path, sizeof path, "%sr1-mod_ncs319.tsv", g_dir);
    path[sizeof path - 1] = 0;
    if (!(in = fopen(path, "rb"))) {
        out("cx_weaptimes319: %s missing (join a server once)\n", path);
        return;
    }
    _snprintf(path, sizeof path, "%sr1-mod_weapon_times319.tsv", g_dir);
    path[sizeof path - 1] = 0;
    if (!(f = fopen(path, "wb"))) {
        fclose(in);
        return;
    }
    {
        char apath[MAX_PATH];
        _snprintf(apath, sizeof apath, "%sr1-mod_weapon_anims319.tsv", g_dir);
        apath[sizeof apath - 1] = 0;
        anims = fopen(apath, "wb");
    }
    fprintf(f, "# CoD Online 3.19.26.22 weapon timings (ms), " BRAND_NAME " cx_weaptimes319; QA's columns at 3.19 offsets:");
    for (i = 0; i < (int)(sizeof g_wt319 / sizeof g_wt319[0]); i++)
        fprintf(f, " %s=%u", g_wt319[i].name, g_wt319[i].off319);
    fprintf(f, "\nid\tname");
    for (i = 0; i < (int)(sizeof g_wt319 / sizeof g_wt319[0]); i++)
        fprintf(f, "\t%s", g_wt319[i].name);
    fputc('\n', f);
    while (fgets(line, sizeof line, in)) {
        char *cat, *name, *end;
        long index = strtol(line, &cat, 10);
        const unsigned char *def;
        if (*cat != '\t' || strncmp(cat + 1, "wep\t", 4))
            continue;
        name = cat + 5;
        end = strchr(name, '\t');
        if (end)
            *end = 0;
        if (!(def = weapon_def319(name))) {
            missing++;
            continue;
        }
        id = (int)(index - 5960);
        __try {
            fprintf(f, "%d\t%s", id, name);
            for (i = 0; i < (int)(sizeof g_wt319 / sizeof g_wt319[0]); i++)
                fprintf(f, "\t%d", *(const int *)(def + g_wt319[i].off319));
            fputc('\n', f);
            rows++;
            /* the first animation table (62 name pointers at +0x7C): weapon, slot, clip, for r1-server to send
             * 3.19's slot of the clip its own definition plays */
            if (anims)
                for (i = 0; i < 62; i++) {
                    const char *clip = *(const char *const *)(def + 0x7C + 4 * i);
                    if (clip && !IsBadStringPtrA(clip, 128) && clip[0])
                        fprintf(anims, "%s\t%d\t%s\n", name, i, clip);
                }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            fputc('\n', f);
        }
    }
    fclose(in);
    fclose(f);
    if (anims)
        fclose(anims);
    out("cx_weaptimes319: %d weapon(s) to %s, %d not loaded\n", rows, path, missing);
}

/* cx_weapdefs319   3.19: every loaded net-const weapon's definition remapped to QA's 3,624-byte header layout (QA
 * offset -> 3.19 offset by runs: QA start, shift; r1-mod private convert461.c, derived from 256 weapons both
 * games define), written to r1-mod_weapdefs319.bin next to the DLL: "R1WD" u32 count, then per weapon a 64-byte
 * name and the 3,624 bytes. r1-server applies the scalars (reload type, clip, ammo, damage, recoil, spread,
 * timings) with its QA field table; pointers in the records mean nothing outside this process. */
static const struct { unsigned short qa, shift; } g_runs319[] = {
    {0x000, 0},   {0x038, 4},   {0x08c, 12},  {0x158, 28},  {0x16c, 36},  {0x238, 52},  {0x24c, 60},  {0x318, 76},
    {0x478, 268}, {0x4a4, 288}, {0x578, 308}, {0x6d8, 312}, {0x700, 316}, {0x70c, 317}, {0x713, 319}, {0x716, 320},
    {0x8c0, 324}, {0x8fc, 336}, {0xa6c, 344}, {0xb80, 348}, {0xc6c, 352}, {0xd20, 356}, {0xd43, 360}, {0xd84, 361},
    {0xd85, 362}, {0xd8c, 363}, {0xd9e, 364}, {0xda9, 365}, {0xdb2, 402}, {0xdb8, 408}, {0xe1c, 416}};
#define WEAPON_QA_SIZE 3624
#define WEAPON_319_SIZE 4124

/* r1-mod_weapon_keys319.tsv: "id name ammoKey clipKey", the format of r1-mod data\319\qa_client_weapon_keys.tsv:
 * a weapon's ammo (clip) pool is keyed by the lowest weapon number with the same ammo (clip) name, header
 * strings at 3.19 +0x7E8 / +0x7F0 (QA +0x6B4 / +0x6BC). Sent under the gun's own number, the 3.19 client saw no
 * reserve and dropped every reload at once. */
#define KEYS319_MAX 2048
static void weapon_keys319(void)
{
    static char ammo[KEYS319_MAX][64], clip[KEYS319_MAX][64], names[KEYS319_MAX][64];
    char path[MAX_PATH], line[512];
    FILE *in, *f;
    int id, k, max_id = 0, rows = 0;
    memset(ammo, 0, sizeof ammo);
    memset(clip, 0, sizeof clip);
    memset(names, 0, sizeof names);
    _snprintf(path, sizeof path, "%sr1-mod_ncs319.tsv", g_dir);
    path[sizeof path - 1] = 0;
    if (!(in = fopen(path, "rb")))
        return;
    while (fgets(line, sizeof line, in)) {
        char *cat, *name, *end;
        long index = strtol(line, &cat, 10);
        const unsigned char *def;
        if (*cat != '\t' || strncmp(cat + 1, "wep\t", 4))
            continue;
        name = cat + 5;
        end = strchr(name, '\t');
        if (end)
            *end = 0;
        id = (int)(index - 5960);
        if (id <= 0 || id >= KEYS319_MAX || !(def = weapon_def319(name)))
            continue;
        strncpy(names[id], name, 63);
        __try {
            const char *a = *(const char *const *)(def + 0x7E8), *c = *(const char *const *)(def + 0x7F0);
            if (a && !IsBadStringPtrA(a, 64))
                strncpy(ammo[id], a, 63);
            if (c && !IsBadStringPtrA(c, 64))
                strncpy(clip[id], c, 63);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        if (id > max_id)
            max_id = id;
    }
    fclose(in);
    _snprintf(path, sizeof path, "%sr1-mod_weapon_keys319.tsv", g_dir);
    path[sizeof path - 1] = 0;
    if (!(f = fopen(path, "wb")))
        return;
    for (id = 1; id <= max_id; id++) {
        int ak = -1, ck = -1;
        if (!names[id][0])
            continue;
        for (k = 1; k <= id && (ak < 0 || ck < 0); k++) {
            if (ak < 0 && ammo[id][0] && !strcmp(ammo[k], ammo[id]))
                ak = k;
            if (ck < 0 && clip[id][0] && !strcmp(clip[k], clip[id]))
                ck = k;
        }
        fprintf(f, "%d\t%s\t%d\t%d\t%s\t%s\n", id, names[id], ak, ck, ammo[id], clip[id]);
        rows++;
    }
    fclose(f);
    out("cx_weapdefs319: %d weapon key row(s) to %s\n", rows, path);
}

/* cx_weapdefidx319 [first] [last]: the client's live weapon definitions by index (bg_weaponDefs, dword_1988B50[i]),
 * composed guns included (1224 and up, built at run time and in no name list), to r1-mod_weapdefidx319.bin: "R1WI",
 * count, then per weapon the u32 index, a 64-byte name and the 4,124-byte record. For comparing codoMP_319's own
 * composed definitions with what the client predicts on (2026-11-17: the composed Liberty rechambered on the server
 * and not on the client). */
static void __cdecl cmd_cx_weapdefidx319(void)
{
    char path[MAX_PATH], name64[64];
    static unsigned char rec[WEAPON_319_SIZE];
    unsigned first = Cmd_Argc() >= 2 ? (unsigned)atoi(Cmd_Argv(1)) : 1224u;
    unsigned last = Cmd_Argc() >= 3 ? (unsigned)atoi(Cmd_Argv(2)) : first + 63u, i, count = 0;
    const unsigned *table = (const unsigned *)A(0x1988B50u);
    FILE *f;
    if (last >= 2048u) last = 2047u;
    _snprintf(path, sizeof path, "%sr1-mod_weapdefidx319.bin", g_dir);
    path[sizeof path - 1] = 0;
    if (!(f = fopen(path, "wb")))
        return;
    fwrite("R1WI", 1, 4, f);
    fwrite(&count, 4, 1, f);
    for (i = first; i <= last; i++) {
        const unsigned char *def;
        int ok = 1;
        memset(name64, 0, sizeof name64);
        __try {
            def = (const unsigned char *)table[i];
            if (!def || IsBadReadPtr(def, WEAPON_319_SIZE)) {
                ok = 0;
            } else {
                const char *name = *(const char *const *)def;
                memcpy(rec, def, WEAPON_319_SIZE);
                if (name && !IsBadReadPtr(name, 1))
                    strncpy(name64, name, sizeof name64 - 1);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            ok = 0;
        }
        if (!ok)
            continue;
        fwrite(&i, 4, 1, f);
        fwrite(name64, 1, sizeof name64, f);
        fwrite(rec, 1, WEAPON_319_SIZE, f);
        count++;
    }
    fseek(f, 4, SEEK_SET);
    fwrite(&count, 4, 1, f);
    fclose(f);
    out("cx_weapdefidx319: %u definition(s) of %u..%u to %s\n", count, first, last, path);
}

static void __cdecl cmd_cx_weapdefs319(void)
{
    char path[MAX_PATH], line[512], name64[64];
    static unsigned char qa[WEAPON_QA_SIZE];
    FILE *in, *f, *raw;
    unsigned count = 0;
    int missing = 0, r, n = (int)(sizeof g_runs319 / sizeof g_runs319[0]);
    _snprintf(path, sizeof path, "%sr1-mod_ncs319.tsv", g_dir);
    path[sizeof path - 1] = 0;
    if (!(in = fopen(path, "rb"))) {
        out("cx_weapdefs319: %s missing (join a server once)\n", path);
        return;
    }
    _snprintf(path, sizeof path, "%sr1-mod_weapdefs319.bin", g_dir);
    path[sizeof path - 1] = 0;
    if (!(f = fopen(path, "wb"))) {
        fclose(in);
        return;
    }
    fwrite("R1WD", 1, 4, f);
    fwrite(&count, 4, 1, f);
    /* the same weapons in 3.19's own 4,124-byte layout, for codoMP_319's port of 3.19's PM_Weapon
     * (r1-server docs/CODOMP319_WEAPONS.md): "R1WR", count, then per weapon a 64-byte name and the record */
    _snprintf(path, sizeof path, "%sr1-mod_weapdefs319_raw.bin", g_dir);
    path[sizeof path - 1] = 0;
    if ((raw = fopen(path, "wb")) != NULL) {
        fwrite("R1WR", 1, 4, raw);
        fwrite(&count, 4, 1, raw);
    }
    while (fgets(line, sizeof line, in)) {
        char *cat, *name, *end;
        const unsigned char *def;
        strtol(line, &cat, 10);
        if (*cat != '\t' || strncmp(cat + 1, "wep\t", 4))
            continue;
        name = cat + 5;
        end = strchr(name, '\t');
        if (end)
            *end = 0;
        if (!(def = weapon_def319(name))) {
            missing++;
            continue;
        }
        __try {
            for (r = 0; r < n; r++) {
                unsigned start = g_runs319[r].qa, stop = r + 1 < n ? g_runs319[r + 1].qa : WEAPON_QA_SIZE;
                unsigned src = start + g_runs319[r].shift;
                if (src + (stop - start) > WEAPON_319_SIZE)
                    stop = start + (WEAPON_319_SIZE - src);
                memcpy(qa + start, def + src, stop - start);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            continue;
        }
        memset(name64, 0, sizeof name64);
        strncpy(name64, name, sizeof name64 - 1);
        fwrite(name64, 1, sizeof name64, f);
        fwrite(qa, 1, WEAPON_QA_SIZE, f);
        if (raw) {
            static unsigned char rec[WEAPON_319_SIZE];
            int ok = 1;
            __try {
                memcpy(rec, def, WEAPON_319_SIZE);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                ok = 0;
            }
            if (ok) {
                fwrite(name64, 1, sizeof name64, raw);
                fwrite(rec, 1, WEAPON_319_SIZE, raw);
            }
        }
        count++;
    }
    fclose(in);
    fseek(f, 4, SEEK_SET);
    fwrite(&count, 4, 1, f);
    fclose(f);
    if (raw) {
        fseek(raw, 4, SEEK_SET);
        fwrite(&count, 4, 1, raw);
        fclose(raw);
    }
    out("cx_weapdefs319: %u weapon definition(s) in QA layout to %s, %d not loaded\n", count, path, missing);
    weapon_keys319();
}

static void __cdecl cmd_cx_tables319(void)
{
    char list[MAX_PATH], dir[MAX_PATH], out_path[MAX_PATH], line[512];
    FILE *in;
    int written = 0, missing = 0, cells = 0;
    if (Cmd_Argc() < 2) {
        out("cx_tables319 <list file>   write the listed string tables to r1-mod_tables319\\ (3.19)\n");
        return;
    }
    if (strchr(Cmd_Argv(1), ':'))
        _snprintf(list, sizeof list, "%s", Cmd_Argv(1));
    else
        _snprintf(list, sizeof list, "%s%s", g_dir, Cmd_Argv(1));
    list[sizeof list - 1] = 0;
    if (!(in = fopen(list, "rb"))) {
        out("cx_tables319: cannot open %s\n", list);
        return;
    }
    _snprintf(dir, sizeof dir, "%sr1-mod_tables319", g_dir);
    dir[sizeof dir - 1] = 0;
    CreateDirectoryA(dir, NULL);
    while (fgets(line, sizeof line, in)) {
        char *end = line + strcspn(line, "\r\n"), *p;
        const unsigned char *t;
        FILE *f;
        int rows, cols, r, c;
        *end = 0;
        if (!line[0] || line[0] == '#')
            continue;
        t = loaded_table319(line);
        if (!t || (rows = *(const int *)(t + 8)) <= 0 || (cols = *(const int *)(t + 4)) <= 0) {
            missing++;
            continue;
        }
        _snprintf(out_path, sizeof out_path, "%s\\%s", dir, line);
        out_path[sizeof out_path - 1] = 0;
        for (p = out_path + strlen(dir) + 1; *p; p++)
            if (*p == '/' || *p == '\\')
                *p = '_';
        if (!(f = fopen(out_path, "wb")))
            continue;
        __try {
            for (r = 0; r < rows; r++) {
                for (c = 0; c < cols; c++) {
                    if (c)
                        fputc(',', f);
                    csv_cell(f, table_cell(t, r, c));
                    cells++;
                }
                fputc('\n', f);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            out("cx_tables319: %s unreadable\n", line);
        }
        fclose(f);
        written++;
    }
    fclose(in);
    out("cx_tables319: %d table(s) written to %s (%d cells), %d not loaded or empty\n", written, dir, cells, missing);
}

/* cx_ncs319   write r1-mod_ncs319.tsv and r1-mod_cstypes319.bin again (after a gamestate has arrived) */
/* cx_anims319   3.19: the player-animation index -> name table (pointer 0x827F734, 104-byte records, count at
 * +0x1A000; QA's twin is 0x7817B84) to r1-mod_player_anims319.tsv next to the DLL, for codoMP_319's
 * codol_319AnimsPath. The table is built when a map loads: join a server first. */
static void __cdecl cmd_cx_anims319(void)
{
    char path[MAX_PATH];
    FILE *f;
    unsigned n = 0, i, k;
    const unsigned char *t = NULL;
    __try {
        t = *(const unsigned char *const *)A(0x827F734u);
        if (t)
            n = *(const unsigned *)(t + 0x1A000);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        t = NULL;
    }
    if (!t || !n || n > 1024) {
        out("cx_anims319: the player-animation table is not loaded (join a server first)\n");
        return;
    }
    _snprintf(path, sizeof path, "%sr1-mod_player_anims319.tsv", g_dir);
    if (!(f = fopen(path, "w"))) {
        out("cx_anims319: cannot write %s\n", path);
        return;
    }
    __try {
        for (i = 0; i < n; i++) {
            char name[64];
            for (k = 0; k < 63; k++) {
                unsigned char c = t[104 * i + k];
                if (c < 0x20 || c > 0x7E)
                    break;
                name[k] = (char)c;
            }
            name[k] = 0;
            fprintf(f, "%u\t%s\n", i, name);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out("cx_anims319: table unreadable at %u\n", i);
    }
    fclose(f);
    out("cx_anims319: %u player animations in %s\n", n, path);
}

static void __cdecl cmd_cx_ncs319(void)
{
    if (!*(const int *)A(0x77DB42Cu)) {
        out("cx_ncs319: the net-const tables are built when a gamestate arrives; join a server first\n");
        return;
    }
    ncs319_dump(1);
}

/* 3.19 HUD weapon name (sub_458190, called every frame): it measures the held weapon's display name
 * (weapon info +8, R_TextWidth 0xBE9080) with no check. A weapon whose info the client has not registered yet
 * (registration is queued and loaded on a worker, sub_59B560 -> sub_59AED0; a skin such as magnumncmse_mp right after
 * a class change) has none, and the client crashed at 0xBE90B2 (2026-11-16, twice). The site 0x4582A2
 * (fld [ebp+10h]; mov eax, [edi+8]) jumps here: no name -> the function's own epilogue 0x458346 (nothing drawn this
 * frame), else the two instructions and back to 0x4582A8. */
#define EA319_HUDNAME_SITE 0x4582A2u
#define EA319_HUDNAME_BACK 0x4582A8u
#define EA319_HUDNAME_SKIP 0x458346u
static uintptr_t g_hudname_back, g_hudname_skip;
static __declspec(naked) void hudname_guard(void)
{
    __asm {
        cmp dword ptr [edi + 8], 0
        je skip
        fld dword ptr [ebp + 10h]
        mov eax, [edi + 8]
        jmp dword ptr [g_hudname_back]
    skip:
        jmp dword ptr [g_hudname_skip]
    }
}

static int install_hudname_guard(void)
{
    static const unsigned char expect[6] = {0xD9, 0x45, 0x10, 0x8B, 0x47, 0x08};
    unsigned char code[6] = {0xE9, 0, 0, 0, 0, 0x90};
    unsigned char *p = (unsigned char *)A(EA319_HUDNAME_SITE);
    DWORD old;
    int rel;
    if (memcmp(p, expect, sizeof expect))
        return 0;
    g_hudname_back = A(EA319_HUDNAME_BACK);
    g_hudname_skip = A(EA319_HUDNAME_SKIP);
    rel = (int)((uintptr_t)hudname_guard - ((uintptr_t)p + 5));
    memcpy(code + 1, &rel, 4);
    if (!VirtualProtect(p, sizeof code, PAGE_EXECUTE_READWRITE, &old))
        return 0;
    memcpy(p, code, sizeof code);
    VirtualProtect(p, sizeof code, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, sizeof code);
    return 1;
}

/* 3.19 score bars (HUD_ScoreView_UpdateScore 0x6F9C80): each team's bar is score / ui_scorelimit * 90 + 10 percent,
 * with no check for a limit of 0, which retail never has. On a server without a score limit (scr_war_scorelimit 0) the
 * bar was score / 0 and ran far past the HUD (2026-11-17, 700 points on mp_foundation_sh). The site 0x6F9D62
 * (fild [ebp-4] = the limit; mov ecx, [0x82C3B5C]) jumps here: a limit below the higher of the two scores (+0x44 own
 * team, +0x54 the other; at least 1) becomes that score, so no bar passes 100 %. Limit 0 was not the only case: on
 * 2026-11-18 the bars still ran across the screen at 1600 / 1900 with a small non-zero ui_scorelimit (a kill-count
 * limit against point scores). */
#define EA319_SCOREBAR_SITE 0x6F9D62u
#define EA319_SCOREBAR_BACK 0x6F9D6Bu
#define EA319_SCOREBAR_ECX  0x82C3B5Cu
static uintptr_t g_scorebar_back, g_scorebar_ecx;
static __declspec(naked) void scorebar_guard(void)
{
    __asm {
        push eax
        push edx
        mov eax, [esi + 44h]
        mov edx, [esi + 54h]
        cmp eax, edx
        jge higher
        mov eax, edx
    higher:
        cmp eax, 1
        jge positive
        mov eax, 1
    positive:
        cmp [ebp - 4], eax
        jge limit_ok
        mov [ebp - 4], eax
    limit_ok:
        pop edx
        pop eax
        fild dword ptr [ebp - 4]
        mov ecx, g_scorebar_ecx
        mov ecx, [ecx]
        jmp dword ptr [g_scorebar_back]
    }
}

static int install_scorebar_guard(void)
{
    static const unsigned char expect[9] = {0xDB, 0x45, 0xFC, 0x8B, 0x0D, 0x5C, 0x3B, 0x2C, 0x08};
    unsigned char code[9] = {0xE9, 0, 0, 0, 0, 0x90, 0x90, 0x90, 0x90};
    unsigned char *p = (unsigned char *)A(EA319_SCOREBAR_SITE);
    DWORD old;
    int rel;
    if (memcmp(p, expect, sizeof expect))
        return 0;
    g_scorebar_back = A(EA319_SCOREBAR_BACK);
    g_scorebar_ecx = A(EA319_SCOREBAR_ECX);
    rel = (int)((uintptr_t)scorebar_guard - ((uintptr_t)p + 5));
    memcpy(code + 1, &rel, 4);
    if (!VirtualProtect(p, sizeof code, PAGE_EXECUTE_READWRITE, &old))
        return 0;
    memcpy(p, code, sizeof code);
    VirtualProtect(p, sizeof code, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, sizeof code);
    return 1;
}

/* The match HUD normally shown (ui_hudkitreplacemenu 0) is not the Scaleform score view above but the menu HUD: its
 * team bars are team( "score" ) / dvarint( "ui_scorelimit" ) (menu expression team() 0x5A0590 reads the scores at
 * cg + 0xC6A34). On 2026-11-18 the client had ui_scorelimit 150 (pushed by the server's replicated-dvar table, a QA
 * capture) against 3400 / 1600 points, and the server itself ran without a limit, so both bars ran across the
 * screen. Each frame of a team match the limit is kept at least at the higher team score: a real limit above that
 * is untouched, a missing, zero or too-small one makes the leader's bar full and the other in proportion.
 * Free-for-all bars count kills (ui_DMKillScore) and have no team score, so they are left alone. */
#define CG319_TABLE      0x1C1D188u
#define CG319_KEY        0x82C3B58u
#define CG319_XOR        0xFBB2C97Au
#define CG319_TEAMSCORES 0xC6A34u /* int[]: [1] and [2] are the two teams */
#define DVAR_TYPE_INT    5

void scorebar_frame_319(int connstate)
{
    static unsigned char *dvar;
    if (connstate != 10) {
        dvar = NULL; /* looked up again next match */
        return;
    }
    __try {
        unsigned key = *(volatile unsigned *)A(CG319_KEY);
        const int *team;
        int hi;
        uintptr_t cg;
        if (!dvar)
            dvar = Dvar_FindVar("ui_scorelimit");
        if (!dvar || key > 64 || (dvar[8] != DVAR_TYPE_INT && dvar[8] != DVAR_TYPE_INT + 1))
            return;
        cg = ((volatile unsigned *)A(CG319_TABLE))[key] ^ CG319_XOR;
        if (cg < 0x10000)
            return;
        team = (const int *)(cg + CG319_TEAMSCORES);
        hi = team[1] > team[2] ? team[1] : team[2];
        if (hi > 0 && *(int *)(dvar + 0x0C) < hi)
            *(int *)(dvar + 0x0C) = hi;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        dvar = NULL;
    }
}

/* CG_Init's second weapon pass (0x454b53 pushes 0) registers every composed
 * name through s_181_s_d_d. The server and the client can number a composed
 * gun one slot apart; s_181_s_d_d then jumps to Com_Error(181), which aborts
 * the gamestate, and skipping that check leaves the playerstate's weapon index
 * pointing at a NULL definition (crash at 0x4534be, eax=weapon slot, ecx=0).
 * Keep the registration result instead: on a mismatch, copy the definition
 * the name resolved to onto the expected slot and return. The gun renders
 * from its real definition instead of aborting or crashing. */
#define EA319_COMPOSED_MISMATCH 0x59B596u   /* jnz loc_59B676 after cmp eax, edi */
#define EA319_COMPOSED_NORMAL 0x59B59Cu     /* after the original jnz */
#define EA319_COMPOSED_RESUME 0x59B688u
#define EA319_WEAPON_DEFS 0x1988B50u
#define EA319_WEAPON_COUNT 0x827F738u       /* dword_827F738: highest registered weapon index */
#define EA319_WEAPON_LOOKUP_CACHE 0x827F73Cu /* dword_827F73C: 1-entry cache in sub_42F2F0 */
#define EA319_COMPOSED_COUNT 0x1988634u     /* dword_1988634: composed weapon count (zeroed by sub_42F160) */
#define EA319_CG_WEAPONS_TABLE 0x1C1D188u   /* dword_1C1D188[8] XOR-decoded global pointer table */
#define EA319_CG_WEAPONS_INDEX 0x82C3B64u   /* dword_82C3B64: cg_weaponsArray slot in dword_1C1D188 */
#define EA319_CG_WEAPONS_XOR   0x7A634997u  /* XOR mask for cg_weaponsArray base */
#define EA319_CG_WEAPON_STRIDE 268u         /* sizeof(cg_weaponsArray[i]) in 3.19 (1700 * 268 = 0x6F3B0) */
#define EA319_CG_WEAP_ANIM_CACHE 0x1C166E8u /* unk_1C166E8: per-weapon viewmodel animtree cache (1700 * 16 = 0x6A40) */
#define EA319_CG_WEAP_ANIM_STRIDE 16u       /* sizeof(unk_1C166E8[i]) in 3.19 */
#define EA319_CL_GETCS 0x514880u
#define EA319_CS_WEAPONS_BASE 5960u
#define EA319_CS_WEAPONS_MAX 0x6A4u         /* 1700 weapon CS slots (sub_453760 / sub_60FD80) */
#define EA319_WEAPON_TABLE_CAP 2048
#define EA319_WDEF_SIZE 0x101Cu
#define EA319_WDEF_OFF_INVENTORY_TYPE 1428  /* 3 = WEAPINVENTORY_ALTMODE */
#define EA319_WDEF_OFF_NO_CLIP 2020
#define EA319_WDEF_OFF_AMMO_INDEX 2028      /* sub_42EC80 */
#define EA319_WDEF_OFF_CLIP_INDEX 2036      /* sub_42EE90 / sub_42EF60 */
#define EA319_WDEF_OFF_AMMO_NAME 2048
#define EA319_WDEF_OFF_SHARED_AMMO_CAP 2052 /* sub_42ED80 */
#define EA319_WDEF_OFF_ALT_NAME 3716
#define EA319_WDEF_OFF_ALT_WEAPON_IDX 3720  /* sub_42EF60 */
#define EA319_WDEF_OFF_KILLCAM_NAME 3736
#define EA319_WDEF_OFF_SHARE_PARENT_CLIP 3866 /* sub_42EF60 byte flag */
#define EA319_WDEF_OFF_EXTRA_NAME0 3880
#define EA319_WDEF_OFF_EXTRA_NAME1 3884
#define EA319_WDEF_OFF_EXTRA_NAME2 3888
#define EA319_COMPOSED_NAME 0x59B56Fu       /* mov esi,eax; mov al,[esi]; test al,al */
#define EA319_COMPOSED_NAME_RESUME 0x59B575u /* the original jz after test al,al */
#define EA319_SPAWNED_GRENADES 0x58F3B9u     /* mov ecx, dword_1988B50[ecx*4] */
#define EA319_SPAWNED_GRENADES_RESUME 0x58F3C0u /* mov esi, [ecx] */
#define EA319_SPAWNED_GRENADES_RETURN 0x58F742u /* function epilogue */
#define EA319_GLASS_APPLY_LOAD 0x447760u     /* mov ecx, ds:dword_30003E8 (sub_447720) */
#define EA319_GLASS_APPLY_RESUME 0x447766u   /* xor esi, esi */
#define EA319_GLASS_APPLY_RETURN 0x447886u   /* function epilogue (pop edi; pop esi; pop ebx; ...) */
#define EA319_GLASS_PIECE_PLACES 0x30003E8u  /* fxWorld.glassSys.piecePlaces (NULL on 0-glass maps) */
#define EA319_EMPTY_CS 0x44E012u        /* mov eax,[ebp-0xA0] */
#define EA319_EMPTY_CS_STRING 0x44E046u /* mov cl,[eax] */
#define EA319_EMPTY_CS_NEXT 0x44E062u   /* next configstring iteration */
#define EA319_EMPTY_CS2 0x44EB87u       /* mov eax,[ebp-0xB4] */
#define EA319_EMPTY_CS2_STRING 0x44EBBFu
#define EA319_EMPTY_CS2_NEXT 0x44EBD5u
#define EA319_EMPTY_CS3 0x44ED42u       /* mov esi,[ebp-0xB4] */
#define EA319_EMPTY_CS3_STRING 0x44ED71u
#define EA319_EMPTY_CS3_NEXT 0x44ED9Cu

typedef struct {
    unsigned char *def;
    int last_slot;
} composed_remap_slot319_t;

static composed_remap_slot319_t g_composed_slots319[256];
static unsigned g_composed_slots319_n;
static unsigned g_last_composed_count319;
static unsigned char g_dummy_wdef319[EA319_WDEF_SIZE];
static int g_dummy_wdef319_ready;
static uintptr_t g_composed_normal319;

static unsigned char *get_dummy_wdef319(unsigned char **defs)
{
    static const char empty_str[] = "";
    if (!g_dummy_wdef319_ready && defs && defs[0]) {
        memcpy(g_dummy_wdef319, defs[0], sizeof(g_dummy_wdef319));
        *(const char **)(g_dummy_wdef319 + 0) = empty_str;
        *(const char **)(g_dummy_wdef319 + EA319_WDEF_OFF_AMMO_NAME) = empty_str;
        *(const char **)(g_dummy_wdef319 + EA319_WDEF_OFF_ALT_NAME) = empty_str;
        *(const char **)(g_dummy_wdef319 + EA319_WDEF_OFF_KILLCAM_NAME) = empty_str;
        *(const char **)(g_dummy_wdef319 + EA319_WDEF_OFF_EXTRA_NAME0) = empty_str;
        *(const char **)(g_dummy_wdef319 + EA319_WDEF_OFF_EXTRA_NAME1) = empty_str;
        *(const char **)(g_dummy_wdef319 + EA319_WDEF_OFF_EXTRA_NAME2) = empty_str;
        g_dummy_wdef319[EA319_WDEF_OFF_NO_CLIP] = 1;
        g_dummy_wdef319[3792] = 0;
        g_dummy_wdef319[3793] = 0;
        g_dummy_wdef319[3794] = 0;
        g_dummy_wdef319_ready = 1;
    }
    return g_dummy_wdef319_ready ? g_dummy_wdef319 : defs[0];
}

static const char *get_cs319(unsigned cs_idx)
{
    uintptr_t fn = A(EA319_CL_GETCS);
    const char *res = NULL;
    __asm {
        push esi
        mov esi, cs_idx
        xor ecx, ecx
        call fn
        mov res, eax
        pop esi
    }
    return res;
}

static int track_composed_slot319(unsigned char *def, int alloc_slot, int new_slot)
{
    unsigned i;
    int prev = alloc_slot;
    for (i = 0; i < g_composed_slots319_n; i++) {
        if (g_composed_slots319[i].def == def) {
            prev = g_composed_slots319[i].last_slot;
            g_composed_slots319[i].last_slot = new_slot;
            return prev;
        }
    }
    if (g_composed_slots319_n < 256u) {
        g_composed_slots319[g_composed_slots319_n].def = def;
        g_composed_slots319[g_composed_slots319_n].last_slot = new_slot;
        g_composed_slots319_n++;
    }
    return prev;
}

static void remap_self_field319(unsigned char *def, unsigned off, int a, int b, int target)
{
    int cur = *(int *)(def + off);
    if (cur == a || cur == b)
        *(int *)(def + off) = target;
}

static void remap_alt_field319(unsigned char *def, unsigned off,
                               int p_a, int p_b, int p_target,
                               int a_a, int a_b, int a_target)
{
    int cur = *(int *)(def + off);
    if (cur == p_a || cur == p_b)
        *(int *)(def + off) = p_target;
    else if (cur == a_a || cur == a_b)
        *(int *)(def + off) = a_target;
}

static void clear_cg_weapon_cache_319(int slot)
{
    unsigned idx, raw;
    uintptr_t base;

    if (slot <= 0 || slot >= (int)EA319_CS_WEAPONS_MAX)
        return;
    idx = *(volatile unsigned *)A(EA319_CG_WEAPONS_INDEX);
    if (idx >= 8u)
        return;
    raw = ((volatile unsigned *)A(EA319_CG_WEAPONS_TABLE))[idx];
    if (!raw)
        return;
    base = (uintptr_t)(raw ^ EA319_CG_WEAPONS_XOR);
    if (base < 0x10000u)
        return;
    memset((void *)(base + (uintptr_t)slot * EA319_CG_WEAPON_STRIDE), 0, EA319_CG_WEAPON_STRIDE);
    memset((void *)(A(EA319_CG_WEAP_ANIM_CACHE) + (uintptr_t)slot * EA319_CG_WEAP_ANIM_STRIDE), 0, EA319_CG_WEAP_ANIM_STRIDE);
}

static void __cdecl remap_composed_mismatch_319(int alloc_slot, int cs_slot)
{
    unsigned char **defs;
    unsigned char *def;
    unsigned char *alt_def = NULL;
    unsigned char *dummy;
    const char *name;
    int prev_parent, alt_idx = 0, alt_cs = 0, prev_alt = 0;
    int has_alt = 0, moved = 0, target_max;
    unsigned composed_count, cur_count;

    if (cs_slot <= 0 || cs_slot >= EA319_WEAPON_TABLE_CAP)
        return;

    __try {
        composed_count = *(volatile unsigned *)A(EA319_COMPOSED_COUNT);
        if (composed_count < g_last_composed_count319)
            g_composed_slots319_n = 0;
        g_last_composed_count319 = composed_count;

        defs = (unsigned char **)A(EA319_WEAPON_DEFS);
        def = (alloc_slot > 0 && alloc_slot < EA319_WEAPON_TABLE_CAP) ? defs[alloc_slot] : NULL;
        if (!def) {
            if (!defs[cs_slot])
                defs[cs_slot] = defs[1];
            return;
        }

        name = *(const char *const *)def;
        if (!name || name[0] != '*') {
            defs[cs_slot] = def;
            return;
        }

        /* Read alt_def BEFORE modifying defs[] so alloc_slot == cs_slot - 1
         * (where sub_42EF60 placed alt_def at cs_slot) never self-clobbers. */
        alt_idx = *(int *)(def + EA319_WDEF_OFF_ALT_WEAPON_IDX);
        if (*(int *)(def + EA319_WDEF_OFF_INVENTORY_TYPE) != 3 &&
            alt_idx > 0 && alt_idx < EA319_WEAPON_TABLE_CAP &&
            cs_slot + 1 < (int)EA319_CS_WEAPONS_MAX) {
            unsigned char *cand = defs[alt_idx];
            if (cand && *(int *)(cand + EA319_WDEF_OFF_INVENTORY_TYPE) == 3) {
                const char *next_cs = get_cs319(EA319_CS_WEAPONS_BASE + (unsigned)(cs_slot + 1));
                if (!next_cs || !next_cs[0]) {
                    alt_def = cand;
                    alt_cs = cs_slot + 1;
                    has_alt = 1;
                }
            }
        }

        prev_parent = track_composed_slot319(def, alloc_slot, cs_slot);
        if (has_alt)
            prev_alt = track_composed_slot319(alt_def, alt_idx, alt_cs);

        /* Clear stale source slots to our scratch dummy (not defs[0], which
         * sub_42F240 would mutate) BEFORE writing target slots. */
        dummy = get_dummy_wdef319(defs);
        if (alloc_slot != cs_slot && defs[alloc_slot] == def) {
            defs[alloc_slot] = dummy;
            moved = 1;
        }
        if (prev_parent > 0 && prev_parent < EA319_WEAPON_TABLE_CAP &&
            prev_parent != cs_slot && defs[prev_parent] == def) {
            defs[prev_parent] = dummy;
            moved = 1;
        }
        if (has_alt) {
            if (alt_idx != alt_cs && defs[alt_idx] == alt_def) {
                defs[alt_idx] = dummy;
                moved = 1;
            }
            if (prev_alt > 0 && prev_alt < EA319_WEAPON_TABLE_CAP &&
                prev_alt != alt_cs && defs[prev_alt] == alt_def) {
                defs[prev_alt] = dummy;
                moved = 1;
            }
        }

        defs[cs_slot] = def;
        remap_self_field319(def, EA319_WDEF_OFF_AMMO_INDEX, alloc_slot, prev_parent, cs_slot);
        remap_self_field319(def, EA319_WDEF_OFF_CLIP_INDEX, alloc_slot, prev_parent, cs_slot);
        remap_self_field319(def, EA319_WDEF_OFF_SHARED_AMMO_CAP, alloc_slot, prev_parent, cs_slot);

        /* When a composed primary/secondary has an attached alt-mode weapon (inv == 3),
         * the server places the alt slot at cs_slot + 1 with an empty configstring.
         * Remap defs[cs_slot + 1] and update parent/alt cross-links and clip/ammo indices
         * so Match 2+ reload and ADS prediction stay in sync with server snapshots. */
        if (has_alt) {
            defs[alt_cs] = alt_def;
            *(int *)(def + EA319_WDEF_OFF_ALT_WEAPON_IDX) = alt_cs;

            remap_alt_field319(alt_def, EA319_WDEF_OFF_AMMO_INDEX,
                               alloc_slot, prev_parent, cs_slot,
                               alt_idx, prev_alt, alt_cs);
            remap_alt_field319(alt_def, EA319_WDEF_OFF_CLIP_INDEX,
                               alloc_slot, prev_parent, cs_slot,
                               alt_idx, prev_alt, alt_cs);
            remap_alt_field319(alt_def, EA319_WDEF_OFF_SHARED_AMMO_CAP,
                               alloc_slot, prev_parent, cs_slot,
                               alt_idx, prev_alt, alt_cs);
            *(int *)(alt_def + EA319_WDEF_OFF_ALT_WEAPON_IDX) = cs_slot;
            if (alt_def[EA319_WDEF_OFF_SHARE_PARENT_CLIP] != 0)
                *(int *)(alt_def + EA319_WDEF_OFF_CLIP_INDEX) = *(int *)(def + EA319_WDEF_OFF_CLIP_INDEX);
        }

        if (moved || alloc_slot != cs_slot || (has_alt && alt_idx != alt_cs)) {
            *(unsigned *)A(EA319_WEAPON_LOOKUP_CACHE) = 0;
            if (alloc_slot != cs_slot)
                clear_cg_weapon_cache_319(cs_slot);
            if (has_alt && alt_idx != alt_cs)
                clear_cg_weapon_cache_319(alt_cs);
        }

        target_max = has_alt ? alt_cs : cs_slot;
        cur_count = *(unsigned *)A(EA319_WEAPON_COUNT);
        if ((unsigned)target_max > cur_count) {
            int i;
            for (i = 1; i <= target_max; ++i) {
                if (!defs[i])
                    defs[i] = dummy;
            }
            *(unsigned *)A(EA319_WEAPON_COUNT) = (unsigned)target_max;
        }

        if (alloc_slot != cs_slot || (has_alt && alt_idx != alt_cs)) {
            if (has_alt)
                out(BRAND_LOG_PREFIX "3.19 composed remap: %s slot %d->%d alt %d->%d (max %u)\n",
                    name, alloc_slot, cs_slot, alt_idx, alt_cs,
                    *(unsigned *)A(EA319_WEAPON_COUNT));
            else
                out(BRAND_LOG_PREFIX "3.19 composed remap: %s slot %d->%d (max %u)\n",
                    name, alloc_slot, cs_slot,
                    *(unsigned *)A(EA319_WEAPON_COUNT));
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

static __declspec(naked) void composed_mismatch_319_hook(void)
{
    __asm {
        pushad
        push edi
        push eax
        call remap_composed_mismatch_319
        add esp, 8
        popad
        jmp g_composed_normal319
    }
}

static int patch_composed_mismatch_319(void)
{
    unsigned char *site = (unsigned char *)A(EA319_COMPOSED_MISMATCH);
    unsigned char code[6];
    DWORD old;
    if (site[0] != 0x0F || site[1] != 0x85)
        return 0;
    g_composed_normal319 = A(EA319_COMPOSED_NORMAL);
    code[0] = 0xE9; /* jmp composed_mismatch_319_hook; returns to EA319_COMPOSED_NORMAL */
    *(int *)(code + 1) = (int)((uintptr_t)composed_mismatch_319_hook - ((uintptr_t)site + 5));
    code[5] = 0x90;
    if (!VirtualProtect(site, sizeof code, PAGE_EXECUTE_READWRITE, &old))
        return 0;
    memcpy(site, code, sizeof code);
    VirtualProtect(site, sizeof code, old, &old);
    FlushInstructionCache(GetCurrentProcess(), site, sizeof code);
    return 1;
}

/* s_181_s_d_d fetches the composed name configstring and dereferences it. When
 * the gamestate did not set that slot the fetch returns NULL and the client
 * crashes at 0x59B571 (fault 0) before the mismatch check above can run. Skip
 * a missing name: a slot with no composed name registers nothing. */
static int patch_composed_null_319(void)
{
    unsigned char *site = (unsigned char *)A(EA319_COMPOSED_NAME);
    unsigned char *cave;
    unsigned char code[6];
    DWORD old;
    size_t n = 0;
    if (site[0] != 0x8B || site[1] != 0xF0 || site[2] != 0x8A ||
        site[3] != 0x06 || site[4] != 0x84 || site[5] != 0xC0)
        return 0;
    cave = (unsigned char *)VirtualAlloc(NULL, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!cave)
        return 0;
    cave[n++] = 0x85; /* test eax, eax */
    cave[n++] = 0xC0;
    cave[n++] = 0x0F; /* jz s_181 return */
    cave[n++] = 0x84;
    *(int *)(cave + n) = (int)((uintptr_t)A(EA319_COMPOSED_RESUME) - ((uintptr_t)cave + n + 4));
    n += 4;
    cave[n++] = 0x8B; /* mov esi, eax */
    cave[n++] = 0xF0;
    cave[n++] = 0x8A; /* mov al, [esi] */
    cave[n++] = 0x06;
    cave[n++] = 0x84; /* test al, al */
    cave[n++] = 0xC0;
    cave[n++] = 0xE9; /* jmp the original jz at EA319_COMPOSED_NAME_RESUME */
    *(int *)(cave + n) = (int)((uintptr_t)A(EA319_COMPOSED_NAME_RESUME) - ((uintptr_t)cave + n + 4));
    n += 4;
    VirtualProtect(cave, n, PAGE_EXECUTE_READ, &old);
    FlushInstructionCache(GetCurrentProcess(), cave, n);
    code[0] = 0xE9; /* jmp cave; a present name runs the original pair */
    *(int *)(code + 1) = (int)((uintptr_t)cave - ((uintptr_t)site + 5));
    code[5] = 0x90;
    if (!VirtualProtect(site, sizeof code, PAGE_EXECUTE_READWRITE, &old)) {
        VirtualFree(cave, 0, MEM_RELEASE);
        return 0;
    }
    memcpy(site, code, sizeof code);
    VirtualProtect(site, sizeof code, old, &old);
    FlushInstructionCache(GetCurrentProcess(), site, sizeof code);
    return 1;
}

/* sub_590A60 walks every weapon index up to a numeric configstring and calls
 * s_mp_spawnedGrenadeWeapons_csv for each. A slot whose composed name was
 * missing (the guard above) has no WeaponDef, so sub_58F370 dereferences NULL
 * at 0x58F3C0 and crashes CG_Init at match start. Skip a NULL definition: the
 * slot has no grenade data to build. */
static int patch_spawned_grenades_319(void)
{
    unsigned char *site = (unsigned char *)A(EA319_SPAWNED_GRENADES);
    unsigned char *cave;
    unsigned char code[7];
    DWORD old;
    size_t n = 0;
    if (site[0] != 0x8B || site[1] != 0x0C || site[2] != 0x8D ||
        site[3] != 0x50 || site[4] != 0x8B || site[5] != 0x98 || site[6] != 0x01)
        return 0;
    cave = (unsigned char *)VirtualAlloc(NULL, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!cave)
        return 0;
    cave[n++] = 0x8B; /* mov ecx, dword_1988B50[ecx*4] */
    cave[n++] = 0x0C;
    cave[n++] = 0x8D;
    *(unsigned *)(cave + n) = (unsigned)(uintptr_t)A(EA319_WEAPON_DEFS);
    n += 4;
    cave[n++] = 0x85; /* test ecx, ecx */
    cave[n++] = 0xC9;
    cave[n++] = 0x0F; /* jz function return */
    cave[n++] = 0x84;
    *(int *)(cave + n) = (int)((uintptr_t)A(EA319_SPAWNED_GRENADES_RETURN) - ((uintptr_t)cave + n + 4));
    n += 4;
    cave[n++] = 0xE9; /* jmp mov esi, [ecx] */
    *(int *)(cave + n) = (int)((uintptr_t)A(EA319_SPAWNED_GRENADES_RESUME) - ((uintptr_t)cave + n + 4));
    n += 4;
    VirtualProtect(cave, n, PAGE_EXECUTE_READ, &old);
    FlushInstructionCache(GetCurrentProcess(), cave, n);
    code[0] = 0xE9; /* jmp cave; a present definition runs the original read */
    *(int *)(code + 1) = (int)((uintptr_t)cave - ((uintptr_t)site + 5));
    code[5] = 0x90;
    code[6] = 0x90;
    if (!VirtualProtect(site, sizeof code, PAGE_EXECUTE_READWRITE, &old)) {
        VirtualFree(cave, 0, MEM_RELEASE);
        return 0;
    }
    memcpy(site, code, sizeof code);
    VirtualProtect(site, sizeof code, old, &old);
    FlushInstructionCache(GetCurrentProcess(), site, sizeof code);
    return 1;
}

/* sub_447720 (CG_Glass_ApplyUpdate, build 1649370) loads fxWorld.glassSys.piecePlaces
 * from dword_30003E8 without a NULL check and adds 0x60. On maps with 0 glass pieces
 * (e.g. mp_killhouse_sh after a map with broken glass), a stale state==2 byte in
 * unk_1C1061E dereferences 0x00000164 at 0x0044781D. Return cleanly when piecePlaces
 * is NULL. */
static int patch_glass_apply_null_319(void)
{
    unsigned char *site = (unsigned char *)A(EA319_GLASS_APPLY_LOAD);
    unsigned expected_addr = (unsigned)(uintptr_t)A(EA319_GLASS_PIECE_PLACES);
    unsigned char *cave;
    unsigned char code[6];
    DWORD old;
    size_t n = 0;
    if (site[0] != 0x8B || site[1] != 0x0D || *(unsigned *)(site + 2) != expected_addr)
        return 0;
    cave = (unsigned char *)VirtualAlloc(NULL, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!cave)
        return 0;
    cave[n++] = 0x8B; /* mov ecx, dword ptr [EA319_GLASS_PIECE_PLACES] */
    cave[n++] = 0x0D;
    *(unsigned *)(cave + n) = expected_addr;
    n += 4;
    cave[n++] = 0x85; /* test ecx, ecx */
    cave[n++] = 0xC9;
    cave[n++] = 0x0F; /* jz EA319_GLASS_APPLY_RETURN */
    cave[n++] = 0x84;
    *(int *)(cave + n) = (int)((uintptr_t)A(EA319_GLASS_APPLY_RETURN) - ((uintptr_t)cave + n + 4));
    n += 4;
    cave[n++] = 0xE9; /* jmp EA319_GLASS_APPLY_RESUME */
    *(int *)(cave + n) = (int)((uintptr_t)A(EA319_GLASS_APPLY_RESUME) - ((uintptr_t)cave + n + 4));
    n += 4;
    VirtualProtect(cave, n, PAGE_EXECUTE_READ, &old);
    FlushInstructionCache(GetCurrentProcess(), cave, n);
    code[0] = 0xE9; /* jmp cave */
    *(int *)(code + 1) = (int)((uintptr_t)cave - ((uintptr_t)site + 5));
    code[5] = 0x90; /* nop */
    if (!VirtualProtect(site, sizeof code, PAGE_EXECUTE_READWRITE, &old)) {
        VirtualFree(cave, 0, MEM_RELEASE);
        return 0;
    }
    memcpy(site, code, sizeof code);
    VirtualProtect(site, sizeof code, old, &old);
    FlushInstructionCache(GetCurrentProcess(), site, sizeof code);
    return 1;
}

/* sub_44D540's net-const precache walks every configstring. When a slot's
 * category has no asset list, or its loaded bit is already set, the code jumps
 * back to loc_44E012 with var_A0 unset (0) and then treats it as the string
 * pointer at 0x44E046. An empty net-const value at 2818 (category 21) crashed
 * CG_Init at 0x44E046 (fault 0) on 2026-12-06. Skip an unset value: the loop
 * has nothing to precache for it. */
static int patch_empty_configstring_319(void)
{
    unsigned char *site = (unsigned char *)A(EA319_EMPTY_CS);
    unsigned char *cave;
    unsigned char code[6];
    DWORD old;
    size_t n = 0;
    if (site[0] != 0x8B || site[1] != 0x85 || site[2] != 0x60 ||
        site[3] != 0xFF || site[4] != 0xFF || site[5] != 0xFF)
        return 0;
    cave = (unsigned char *)VirtualAlloc(NULL, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!cave)
        return 0;
    cave[n++] = 0x8B; /* mov eax, [ebp-0xA0] */
    cave[n++] = 0x85;
    *(int *)(cave + n) = -0xA0;
    n += 4;
    cave[n++] = 0x8B; /* mov esi, [ebp-0xA4] */
    cave[n++] = 0xB5;
    *(int *)(cave + n) = -0xA4;
    n += 4;
    cave[n++] = 0x8B; /* mov edi, [ebp-0xB0] */
    cave[n++] = 0xBD;
    *(int *)(cave + n) = -0xB0;
    n += 4;
    cave[n++] = 0x8B; /* mov ebx, [ebp-0xCC] */
    cave[n++] = 0x9D;
    *(int *)(cave + n) = -0xCC;
    n += 4;
    cave[n++] = 0x85; /* test eax, eax */
    cave[n++] = 0xC0;
    cave[n++] = 0x0F; /* jz next configstring */
    cave[n++] = 0x84;
    *(int *)(cave + n) = (int)((uintptr_t)A(EA319_EMPTY_CS_NEXT) - ((uintptr_t)cave + n + 4));
    n += 4;
    cave[n++] = 0xE9; /* jmp the original string read */
    *(int *)(cave + n) = (int)((uintptr_t)A(EA319_EMPTY_CS_STRING) - ((uintptr_t)cave + n + 4));
    n += 4;
    VirtualProtect(cave, n, PAGE_EXECUTE_READ, &old);
    FlushInstructionCache(GetCurrentProcess(), cave, n);
    code[0] = 0xE9; /* jmp cave; a set value runs the original loads */
    *(int *)(code + 1) = (int)((uintptr_t)cave - ((uintptr_t)site + 5));
    code[5] = 0x90;
    if (!VirtualProtect(site, sizeof code, PAGE_EXECUTE_READWRITE, &old)) {
        VirtualFree(cave, 0, MEM_RELEASE);
        return 0;
    }
    memcpy(site, code, sizeof code);
    VirtualProtect(site, sizeof code, old, &old);
    FlushInstructionCache(GetCurrentProcess(), site, sizeof code);
    /* The second loop (4137..) has the same unset-value path; the 2026-12-06
     * 14:41 retest crashed at 0x44EBBF after the first site was guarded. */
    site = (unsigned char *)A(EA319_EMPTY_CS2);
    if (site[0] != 0x8B || site[1] != 0x85 || site[2] != 0x4C ||
        site[3] != 0xFF || site[4] != 0xFF || site[5] != 0xFF)
        return 0;
    cave = (unsigned char *)VirtualAlloc(NULL, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!cave)
        return 0;
    n = 0;
    cave[n++] = 0x8B; /* mov eax, [ebp-0xB4] */
    cave[n++] = 0x85;
    *(int *)(cave + n) = -0xB4;
    n += 4;
    cave[n++] = 0x8B; /* mov esi, [ebp-0xBC] */
    cave[n++] = 0xB5;
    *(int *)(cave + n) = -0xBC;
    n += 4;
    cave[n++] = 0x8B; /* mov edi, [ebp-0xA0] */
    cave[n++] = 0xBD;
    *(int *)(cave + n) = -0xA0;
    n += 4;
    cave[n++] = 0x8B; /* mov ebx, [ebp-0xCC] */
    cave[n++] = 0x9D;
    *(int *)(cave + n) = -0xCC;
    n += 4;
    cave[n++] = 0x85; /* test eax, eax */
    cave[n++] = 0xC0;
    cave[n++] = 0x0F; /* jz next configstring */
    cave[n++] = 0x84;
    *(int *)(cave + n) = (int)((uintptr_t)A(EA319_EMPTY_CS2_NEXT) - ((uintptr_t)cave + n + 4));
    n += 4;
    cave[n++] = 0xE9; /* jmp the original string read */
    *(int *)(cave + n) = (int)((uintptr_t)A(EA319_EMPTY_CS2_STRING) - ((uintptr_t)cave + n + 4));
    n += 4;
    VirtualProtect(cave, n, PAGE_EXECUTE_READ, &old);
    FlushInstructionCache(GetCurrentProcess(), cave, n);
    code[0] = 0xE9;
    *(int *)(code + 1) = (int)((uintptr_t)cave - ((uintptr_t)site + 5));
    code[5] = 0x90;
    if (!VirtualProtect(site, sizeof code, PAGE_EXECUTE_READWRITE, &old)) {
        VirtualFree(cave, 0, MEM_RELEASE);
        return 0;
    }
    memcpy(site, code, sizeof code);
    VirtualProtect(site, sizeof code, old, &old);
    FlushInstructionCache(GetCurrentProcess(), site, sizeof code);
    /* The third loop (4793..) uses the same unset ArgList as esi at 0x44ED42. */
    site = (unsigned char *)A(EA319_EMPTY_CS3);
    if (site[0] != 0x8B || site[1] != 0xB5 || site[2] != 0x4C ||
        site[3] != 0xFF || site[4] != 0xFF || site[5] != 0xFF)
        return 0;
    cave = (unsigned char *)VirtualAlloc(NULL, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!cave)
        return 0;
    n = 0;
    cave[n++] = 0x8B; /* mov esi, [ebp-0xB4] */
    cave[n++] = 0xB5;
    *(int *)(cave + n) = -0xB4;
    n += 4;
    cave[n++] = 0x8B; /* mov ebx, [ebp-0xBC] */
    cave[n++] = 0x9D;
    *(int *)(cave + n) = -0xBC;
    n += 4;
    cave[n++] = 0x8B; /* mov edi, [ebp-0xA0] */
    cave[n++] = 0xBD;
    *(int *)(cave + n) = -0xA0;
    n += 4;
    cave[n++] = 0x85; /* test esi, esi */
    cave[n++] = 0xF6;
    cave[n++] = 0x0F; /* jz next configstring */
    cave[n++] = 0x84;
    *(int *)(cave + n) = (int)((uintptr_t)A(EA319_EMPTY_CS3_NEXT) - ((uintptr_t)cave + n + 4));
    n += 4;
    cave[n++] = 0xE9; /* jmp the original string read */
    *(int *)(cave + n) = (int)((uintptr_t)A(EA319_EMPTY_CS3_STRING) - ((uintptr_t)cave + n + 4));
    n += 4;
    VirtualProtect(cave, n, PAGE_EXECUTE_READ, &old);
    FlushInstructionCache(GetCurrentProcess(), cave, n);
    code[0] = 0xE9;
    *(int *)(code + 1) = (int)((uintptr_t)cave - ((uintptr_t)site + 5));
    code[5] = 0x90;
    if (!VirtualProtect(site, sizeof code, PAGE_EXECUTE_READWRITE, &old)) {
        VirtualFree(cave, 0, MEM_RELEASE);
        return 0;
    }
    memcpy(site, code, sizeof code);
    VirtualProtect(site, sizeof code, old, &old);
    FlushInstructionCache(GetCurrentProcess(), site, sizeof code);
    return 1;
}

/* CL_GetConfigString (0x514880): when a slot is marked as a net-const in
 * byte_77D8250 but sub_661C50 returns 0, out_str ([ebp-4]) is NULL and the
 * getter returns NULL directly to callers that immediately read *s (e.g.
 * sub_7BDDE0 at 0x7BDE1B, s_181_s_d_d at 0x59B571). Return "" instead of NULL,
 * matching the gamestate-pool branch at 0x5148DB. */
#define EA319_CL_GETCS_RET 0x5148D4u /* mov eax,[ebp-4]; mov esp,ebp; pop ebp; ret */
static const char g_empty_cs[1] = "";

static int patch_getcs_null_319(void)
{
    unsigned char *site = (unsigned char *)A(EA319_CL_GETCS_RET);
    unsigned char *cave;
    unsigned char code[7];
    DWORD old;
    size_t n = 0;
    if (site[0] != 0x8B || site[1] != 0x45 || site[2] != 0xFC ||
        site[3] != 0x8B || site[4] != 0xE5 || site[5] != 0x5D || site[6] != 0xC3)
        return 0;
    cave = (unsigned char *)VirtualAlloc(NULL, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!cave)
        return 0;
    cave[n++] = 0x8B; /* mov eax, [ebp-4] */
    cave[n++] = 0x45;
    cave[n++] = 0xFC;
    cave[n++] = 0x85; /* test eax, eax */
    cave[n++] = 0xC0;
    cave[n++] = 0x75; /* jnz +5 (skip mov eax, offset g_empty_cs) */
    cave[n++] = 0x05;
    cave[n++] = 0xB8; /* mov eax, offset g_empty_cs */
    *(unsigned *)(cave + n) = (unsigned)(uintptr_t)g_empty_cs;
    n += 4;
    cave[n++] = 0x8B; /* mov esp, ebp */
    cave[n++] = 0xE5;
    cave[n++] = 0x5D; /* pop ebp */
    cave[n++] = 0xC3; /* ret */
    VirtualProtect(cave, n, PAGE_EXECUTE_READ, &old);
    FlushInstructionCache(GetCurrentProcess(), cave, n);
    code[0] = 0xE9;
    *(int *)(code + 1) = (int)((uintptr_t)cave - ((uintptr_t)site + 5));
    code[5] = 0x90;
    code[6] = 0x90;
    if (!VirtualProtect(site, sizeof code, PAGE_EXECUTE_READWRITE, &old)) {
        VirtualFree(cave, 0, MEM_RELEASE);
        return 0;
    }
    memcpy(site, code, sizeof code);
    VirtualProtect(site, sizeof code, old, &old);
    FlushInstructionCache(GetCurrentProcess(), site, sizeof code);
    return 1;
}

/* Non-preloaded join (byte_76446A4 == 0, e.g. custom-lobby private match):
 * CL_ParseGamestate builds the net-const tables (0x4731A6) BEFORE sub_5C0310 ->
 * sub_5BFBB0 unloads ui_mp / frontend common_gametype_mp (free_flags 0x1A) and
 * CL_InitCGame calls sub_49E600 (0x5156BF) to load the map + gametype zones.
 * Retail never rebuilds NetConstStrings after sub_49E600, leaving 0x77D8188
 * pointing into unloaded zone memory and byte_77D8250 missing the map's NCS
 * assets when CG_Init (0x453760) runs. Sync the newly queued zones and rebuild
 * the net-const tables before CG_Init reads any configstring. */
#define EA319_CG_ZONE_LOAD_SITE 0x5156BFu /* CL_InitCGame: call sub_49E600 */
#define EA319_DB_LOAD_LEVEL     0x49E600u /* ecx = gametype, [esp+4] = mapname, caller cleans */
#define EA319_DB_SYNC_XASSETS   0x49F970u /* cdecl void DB_SyncXAssets(void) */
static void *g_orig_cg_zone_load;

static void __cdecl cg_rebuild_ncs_after_zone_load(void)
{
    ((void(__cdecl *)(void))A(EA319_DB_SYNC_XASSETS))();
    ((void(__cdecl *)(void))g_orig_ncs_clear)();
    ((void(__cdecl *)(void))g_orig_ncs_build)();
    ncs319_after_build(0);
    out(BRAND_LOG_PREFIX "3.19 CG_Init: rebuilt net-const tables after non-preloaded zone load (checksum %u)\n",
        *(const unsigned *)A(0x77D8240u));
}

static __declspec(naked) void cg_zone_load_hook(void)
{
    __asm {
        push dword ptr [esp+4]
        call dword ptr [g_orig_cg_zone_load]
        add esp, 4
        pushad
        call cg_rebuild_ncs_after_zone_load
        popad
        ret
    }
}

void checksum_install_319(void)
{
    void *orig = NULL;
    int a, b;
    if (!patch_composed_mismatch_319())
        out(BRAND_LOG_PREFIX "3.19 composed weapon mismatch site not recognised; a bad class gun can still abort CG_Init\n");
    else
        out(BRAND_LOG_PREFIX "3.19 composed weapon mismatch repaired; a class gun uses its resolved definition instead of error 181\n");
    if (!patch_composed_null_319())
        out(BRAND_LOG_PREFIX "3.19 composed weapon name site not recognised; a missing name can still crash CG_Init\n");
    else
        out(BRAND_LOG_PREFIX "3.19 composed weapon name guard installed; a missing name is skipped instead of crashing\n");
    if (!patch_spawned_grenades_319())
        out(BRAND_LOG_PREFIX "3.19 spawned-grenade weapon site not recognised; a missing definition can still crash CG_Init\n");
    else
        out(BRAND_LOG_PREFIX "3.19 spawned-grenade weapon guard installed; a missing definition is skipped\n");
    if (!patch_glass_apply_null_319())
        out(BRAND_LOG_PREFIX "3.19 glass apply site not recognised; 0-glass maps can still crash on stale glass state\n");
    else
        out(BRAND_LOG_PREFIX "3.19 glass apply NULL guard installed (skips CG_Glass_ApplyUpdate when piecePlaces is NULL)\n");
    if (!patch_empty_configstring_319())
        out(BRAND_LOG_PREFIX "3.19 empty net-const configstring site not recognised; an unset value can still crash CG_Init\n");
    else
        out(BRAND_LOG_PREFIX "3.19 empty net-const configstring guard installed; an unset value is skipped\n");
    if (!patch_getcs_null_319())
        out(BRAND_LOG_PREFIX "3.19 CL_GetConfigString return site not recognised; an unset net-const can still return NULL\n");
    else
        out(BRAND_LOG_PREFIX "3.19 CL_GetConfigString NULL guard installed; an unset net-const returns empty string\n");
    if (!install_hudname_guard())
        out(BRAND_LOG_PREFIX "3.19 HUD weapon-name site not recognised; an unregistered weapon can still crash the HUD\n");
    if (!install_scorebar_guard())
        out(BRAND_LOG_PREFIX "3.19 score bar site not recognised; without a score limit the bars run past the HUD\n");
    /* both sites call the same function: the original is set before either call can reach the hook */
    g_orig_ncs_build = (void *)A(EA319_NCS_BUILD);
    a = patch_call(EA319_NCS_BUILD_SITE1, EA319_NCS_BUILD, (void *)ncs_build_hook_gamestate, &orig);
    b = patch_call(EA319_NCS_BUILD_SITE2, EA319_NCS_BUILD, (void *)ncs_build_hook_lobby, &orig);
    if (!a || !b)
        out(BRAND_LOG_PREFIX "3.19 net-const build calls not recognised (%d/%d); the tables are not dumped\n", a, b);
    g_orig_ncs_clear = (void *)A(EA319_NCS_CLEAR);
    g_orig_cg_zone_load = (void *)A(EA319_DB_LOAD_LEVEL);
    if (!patch_call(EA319_CG_ZONE_LOAD_SITE, EA319_DB_LOAD_LEVEL, (void *)cg_zone_load_hook, &g_orig_cg_zone_load))
        out(BRAND_LOG_PREFIX "3.19 CG_Init zone-load call not recognised; non-preloaded joins may keep stale net-const tables\n");
    else
        out(BRAND_LOG_PREFIX "3.19 CG_Init net-const rebuild hook installed (rebuilds after non-preloaded zone load)\n");
    g_cs_store_path = A(EA319_CS_STORE_PATH);
    {
        char ini[MAX_PATH];
        r1cfg_ini_path(ini, sizeof ini);
        g_cs_accept = r1cfg_int(ini, "cs_accept_netconst", 1) != 0;
    }
    {
        const unsigned char *sp = (const unsigned char *)g_cs_store_path; /* push edi; mov edi, eax */
        if (sp[0] != 0x57 || sp[1] != 0x8B || sp[2] != 0xF8) {
            g_cs_accept = 0;
            out(BRAND_LOG_PREFIX "3.19 gamestate store path not recognised; cx_csaccept off\n");
        }
    }
    cs319_runtime_check(g_cs_accept);
    if (!patch_call(EA319_CS_REJECT_SITE, EA319_NCS_CLEAR, (void *)cs_reject_hook, &orig))
        out(BRAND_LOG_PREFIX "3.19 gamestate reject call not recognised; a rejected slot is not named\n");
    command_add("cx_ncs319", cmd_cx_ncs319);
    command_add("cx_csaccept", cmd_cx_csaccept);
    command_add("cx_csget", cmd_cx_csget);
    command_add("cx_tables319", cmd_cx_tables319);
    command_add("cx_loaded319", cmd_cx_loaded319);
    command_add("cx_weapanims319", cmd_cx_weapanims319);
    command_add("cx_weaptimes319", cmd_cx_weaptimes319);
    command_add("cx_weapdefs319", cmd_cx_weapdefs319);
    command_add("cx_weapdefidx319", cmd_cx_weapdefidx319);
    command_add("cx_weappredict", cmd_cx_weappredict);
    command_add("cx_wlog", cmd_cx_wlog);
    command_add("cx_predlog", cmd_cx_predlog);
    command_add("cx_action319", cmd_cx_action319);
    command_add("cx_attach319", cmd_cx_attach319);
    command_add("cx_market319", cmd_cx_market319);
    command_add("cx_chars319", cmd_cx_chars319);
    command_add("cx_parts319", cmd_cx_parts319);
    command_add("cx_anims319", cmd_cx_anims319);
    g_orig_ps_read = (void *)A(EA319_PS_READ);
    if (!patch_call(EA319_PS_READ_SITE, EA319_PS_READ, (void *)ps_read_hook, &orig))
        out(BRAND_LOG_PREFIX "3.19 player-state reader call not recognised; cx_weappredict unavailable\n");
}
