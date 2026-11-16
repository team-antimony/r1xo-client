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
        out("r1-mod: configstring checksum compare not recognised, cx_cs unavailable\n");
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

/* ---- 3.19: dump the net-const configstring tables the first time the client builds them ----
 * sub_661A30 (called from CL_ParseGamestate 0x4731A6 and from 0x456784) fills, once per connection:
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
static volatile LONG g_ncs319_dumped;

static int ncs319_dump(void)
{
    char path[MAX_PATH];
    FILE *f;
    int t, rows = 0, ok = 1;
    unsigned checksum;
    _snprintf(path, sizeof path, "%sr1-mod_ncs319.tsv", g_dir);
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
    _snprintf(path, sizeof path, "%sr1-mod_cstypes319.bin", g_dir);
    f = fopen(path, "wb");
    if (f) {
        __try {
            fwrite((const void *)A(EA319_CS_TYPES), 1, NCS319_CS_COUNT, f);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            ok = 0;
        }
        fclose(f);
    }
    out("r1-mod: 3.19 net-const configstrings: %d string(s) to r1-mod_ncs319.tsv, types to r1-mod_cstypes319.bin, "
        "checksum %u%s\n", rows, checksum, ok ? "" : " (a read faulted; the files are incomplete)");
    return rows;
}

static void __cdecl ncs319_after_build(void)
{
    if (*(const int *)A(0x77DB42Cu) && !InterlockedExchange(&g_ncs319_dumped, 1))
        ncs319_dump();
}

/* sub_661A30 takes its only argument in dil and returns in eax; the caller ignores the result */
static __declspec(naked) void ncs_build_hook(void)
{
    __asm {
        call dword ptr [g_orig_ncs_build]
        pushad
        call ncs319_after_build
        popad
        ret
    }
}

/* cx_ncs319   write r1-mod_ncs319.tsv and r1-mod_cstypes319.bin again (after a gamestate has arrived) */
static void __cdecl cmd_cx_ncs319(void)
{
    if (!*(const int *)A(0x77DB42Cu)) {
        out("cx_ncs319: the net-const tables are built when a gamestate arrives; join a server first\n");
        return;
    }
    ncs319_dump();
}

void checksum_install_319(void)
{
    void *orig = NULL;
    int a, b;
    /* both sites call the same function: the original is set before either call can reach the hook */
    g_orig_ncs_build = (void *)A(EA319_NCS_BUILD);
    a = patch_call(EA319_NCS_BUILD_SITE1, EA319_NCS_BUILD, (void *)ncs_build_hook, &orig);
    b = patch_call(EA319_NCS_BUILD_SITE2, EA319_NCS_BUILD, (void *)ncs_build_hook, &orig);
    if (!a || !b)
        out("r1-mod: 3.19 net-const build calls not recognised (%d/%d); the tables are not dumped\n", a, b);
    command_add("cx_ncs319", cmd_cx_ncs319);
}
