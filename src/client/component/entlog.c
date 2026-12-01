/* ---- cx_entlog <entity> [seconds]: where 3.19 draws an entity each frame, against its snapshot position ----
 * Diagnostic for "players slide left and right under a smooth walk animation" (2026-11-26). 3.19 (build 1649370)
 * keeps both positions of a cg entity (table[*0x82C3B60] ^ 0x2168F672, 624 bytes each) obfuscated:
 *   - the drawn origin at +32..+40, stored by sub_524E40 / sub_5251A0 through a per-entity setter and read back
 *     through its getter: getter = [0xE60B38] ^ (ent + 24) ^ [ent + 28], called cdecl (ent + 32, float out[3]);
 *     the getters differ per entity (0x402A60, 0x4039B0, ...), so the game's own one is called here;
 *   - the snapshot position (trBase) at +268..+276: value = address ^ raw ^ ~[key], keys 0xE51A84 / 0xE51B1C /
 *     0xE51B20 (sub_5251A0's fallback).
 * cg time (the interpolation clock sub_524E40 uses) is cg + 0xB7E58, cg = table[*0x82C3B58] ^ 0xFBB2C97A.
 * Every frame (end of the 2D pass) one line goes to r1-mod_entlog.tsv next to the DLL:
 *   wall_ms  cg_time  drawn_x drawn_y drawn_z  snap_x snap_y snap_z
 * Read-only towards the game; off unless asked. */
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"

#define EA319_CG_TABLE      0x1C1D188u
#define EA319_ENT_KEY       0x82C3B60u
#define EA319_CG_KEY        0x82C3B58u
#define EA319_POS_GETTER    0xE60B38u
#define EA319_TRBASE_KEY0   0xE51A84u
#define EA319_TRBASE_KEY1   0xE51B1Cu
#define EA319_TRBASE_KEY2   0xE51B20u
#define EA319_CG_TIME       0xB7E58u
#define CG_ENT_SIZE         624u

typedef void(__cdecl *pos_getter_t)(unsigned src, float *out);

static volatile LONG g_ent = -1;
static volatile ULONGLONG g_until;
static FILE *g_file;
static LONG g_lines;

static float as_float(unsigned v)
{
    float f;
    memcpy(&f, &v, 4);
    return f;
}

void entlog_frame(void)
{
    LONG ent = g_ent;
    unsigned base, p, cg;
    float drawn[3], snap[3];
    int cg_time;
    if (ent < 0 || !g_engine || g_engine->build != BUILD_RETAIL_319)
        return;
    if (GetTickCount64() >= g_until) {
        if (g_file) {
            fclose(g_file);
            g_file = NULL;
        }
        out("cx_entlog: %ld frames of entity %ld written to r1-mod_entlog.tsv\n", g_lines, ent);
        g_ent = -1;
        return;
    }
    __try {
        base = ((const unsigned *)A(EA319_CG_TABLE))[*(const unsigned *)A(EA319_ENT_KEY)] ^ 0x2168F672u;
        p = base + CG_ENT_SIZE * (unsigned)ent;
        ((pos_getter_t)(*(const unsigned *)A(EA319_POS_GETTER) ^ (p + 24) ^ *(const unsigned *)(p + 28)))(p + 32, drawn);
        snap[0] = as_float((p + 268) ^ *(const unsigned *)(p + 268) ^ ~*(const unsigned *)A(EA319_TRBASE_KEY0));
        snap[1] = as_float((p + 272) ^ *(const unsigned *)(p + 272) ^ ~*(const unsigned *)A(EA319_TRBASE_KEY1));
        snap[2] = as_float((p + 276) ^ *(const unsigned *)(p + 276) ^ ~*(const unsigned *)A(EA319_TRBASE_KEY2));
        cg = ((const unsigned *)A(EA319_CG_TABLE))[*(const unsigned *)A(EA319_CG_KEY)] ^ 0xFBB2C97Au;
        cg_time = *(const int *)(cg + EA319_CG_TIME);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return;
    }
    if (g_file) {
        LARGE_INTEGER t, f;
        QueryPerformanceCounter(&t);
        QueryPerformanceFrequency(&f);
        fprintf(g_file, "%.3f\t%d\t%.3f\t%.3f\t%.3f\t%.3f\t%.3f\t%.3f\n", (double)t.QuadPart * 1000.0 / (double)f.QuadPart,
                cg_time, drawn[0], drawn[1], drawn[2], snap[0], snap[1], snap[2]);
        g_lines++;
    }
}

static void __cdecl cmd_cx_entlog(void)
{
    char path[MAX_PATH];
    int seconds = Cmd_Argc() >= 3 ? atoi(Cmd_Argv(2)) : 10;
    if (Cmd_Argc() < 2) {
        out("usage: cx_entlog <entity number> [seconds, default 10]   (3.19: drawn vs snapshot position per frame)\n");
        return;
    }
    if (g_file) {
        fclose(g_file);
        g_file = NULL;
    }
    _snprintf(path, sizeof path - 1, "%sr1-mod_entlog.tsv", g_dir);
    path[sizeof path - 1] = 0;
    g_file = fopen(path, "wb");
    if (!g_file) {
        out("cx_entlog: cannot write %s\n", path);
        return;
    }
    fputs("wall_ms\tcg_time\tdrawn_x\tdrawn_y\tdrawn_z\tsnap_x\tsnap_y\tsnap_z\n", g_file);
    g_lines = 0;
    g_until = GetTickCount64() + (ULONGLONG)(seconds > 0 && seconds < 600 ? seconds : 10) * 1000;
    InterlockedExchange(&g_ent, atoi(Cmd_Argv(1)));
    out("cx_entlog: logging entity %s for %d s\n", Cmd_Argv(1), seconds);
}

void entlog_register(void)
{
    command_add("cx_entlog", cmd_cx_entlog);
}
