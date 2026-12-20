/* ---- 3.19: a missing effect definition does not crash the client ----
 * sub_4DB270 (FX spawn of an oriented effect; usercall edx = FxEffectDef *, esi = start msec, origin on the stack)
 * reads through the definition without a check. The looping-effect entity code (sub_525990) passes the client's
 * registered effect for the entity's index (dword_1C243BC[index]); when the match server's effect index has no
 * effect on this client the slot is empty, the spawn reads offset 0x18 of NULL and the client crashes
 * (0x4DAE7D, seen joining Raid and Terminal on 2026-11-17/18, minidumps r1-mod-319-*.txt). Every call of the spawn
 * goes through a stub that returns "no effect" for a NULL definition and runs the original otherwise. The
 * effect is then simply missing, as the server's index named nothing this client has. */
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"
#include "utils/hook.h"

#define VA_FX_SPAWN_ORIENTED 0x4DB270u
static const unsigned g_sites[] = {0x43D45Fu, 0x43D4A7u, 0x43E2B1u, 0x43E2BFu, 0x453059u, 0x46BEA5u,
                                   0x4BBAC9u, 0x4C5BA7u, 0x4DB3D7u, 0x4DC2B7u, 0x521E9Eu, 0x525AEBu,
                                   0x531C7Bu, 0x532881u, 0x5328AEu, 0x541EBBu, 0x592FB3u, 0x595A44u};
static void *g_orig_spawn;
static volatile LONG g_skipped;

static void __cdecl note_skip(void)
{
    if (InterlockedIncrement(&g_skipped) <= 3)
        out(BRAND_LOG_PREFIX "an effect with no definition on this client was skipped (the server's effect index is not "
            "registered here; it used to crash at 0x4DAE7D)\n");
}

static __declspec(naked) void spawn_guard(void)
{
    __asm {
        test edx, edx
        jz skip
        jmp dword ptr [g_orig_spawn]
    skip:
        pushad
        call note_skip
        popad
        xor eax, eax
        ret
    }
}

/* ---- 3.19: a brush model the client's collision map does not have ----
 * sub_667F00 (trace against an entity; usercall ecx = brush model index, esi = trace work, one stack arg, caller
 * cleans) indexes cm.cmodels (dword_77E1C94, 72 bytes each) without checking cm.numSubModels (dword_77E1C90).
 * Joining Terminal crashed at 0x663019 inside the trace (2026-11-18, minidumps r1-mod-319-20261118-0259/0306):
 * the server named "*274" and the leaf read from the table led into unmapped memory. An index past the table is
 * now traced as "no hit" and reported. */
#define VA_CM_TRACE_ENTITY 0x667F00u
#define VA_CM_NUMSUBMODELS 0x77E1C90u
#define VA_CM_CMODELS      0x77E1C94u
static const unsigned g_trace_sites[] = {0x4D8121u, 0x4DF382u, 0x66818Cu, 0x668202u, 0x668296u};
static void *g_orig_trace;
static volatile LONG g_trace_skipped;

static void __cdecl note_trace_skip(unsigned index)
{
    if (InterlockedIncrement(&g_trace_skipped) <= 3)
        out(BRAND_LOG_PREFIX "a trace against brush model *%u was skipped; this client's collision map has %u (it used to "
            "crash at 0x663019)\n", index, *(unsigned *)VA_CM_NUMSUBMODELS);
}

static __declspec(naked) void trace_guard(void)
{
    __asm {
        cmp ecx, dword ptr ds:[VA_CM_NUMSUBMODELS]
        jae skip
        jmp dword ptr [g_orig_trace]
    skip:
        pushad
        push ecx
        call note_trace_skip
        add esp, 4
        popad
        ret
    }
}

/* ---- 3.19: impact marks on a brush model the client's world does not have ----
 * sub_4D2BC0 (marks: gather the brush entities near an impact) takes the entity's brush model as
 * gfxWorld.models (dword_10C02B0 +0xE4, 60 bytes each) + 60 x index, unchecked against gfxWorld.modelCount (+0xE0),
 * and hands it to sub_BFC3C0 (append to the mark's list). sub_BFBFD0 then walks that model's surfaces and crashed
 * at 0xBFC0CF on Terminal (2026-11-18 07:04, minidump r1-mod-319-20261118-070432-171), the server's *190 against
 * the client's 143. A model past the table is left out of the list. */
#define VA_MARK_ADD_MODEL 0xBFC3C0u
#define VA_MARK_ADD_SITE  0x4D2DD2u
#define VA_GFXWORLD_PTR   0x10C02B0u
static char(__cdecl *g_orig_mark_add)(int, int, int, short);
static volatile LONG g_mark_skipped;

static char __cdecl mark_add_hook(int mark, int model, int ent, short entnum)
{
    char *w = *(char **)VA_GFXWORLD_PTR;
    if (w) {
        unsigned base = *(unsigned *)(w + 0xE4), count = *(unsigned *)(w + 0xE0);
        if ((unsigned)model < base || (unsigned)model >= base + 60u * count) {
            if (InterlockedIncrement(&g_mark_skipped) <= 3)
                out(BRAND_LOG_PREFIX "an impact mark on entity %d skipped its brush model *%d; this client's world has %u "
                    "(it used to crash at 0xBFC0CF)\n", entnum, (int)((model - (int)base) / 60), count);
            return 0;
        }
    }
    return g_orig_mark_add(mark, model, ent, entnum);
}

/* ---- diagnostics: the map's .mapents asset (type 42) at collision load ----
 * sub_662E90 copies cm.cmodels (numSubModels x 72 bytes) into the asset's own table (+0x2C, count +0x28) and
 * switches cm to that table. A table smaller than the clip map's would leave brush models past its end. */
#define VA_FIND_HEADER  0x49D3B0u
#define VA_MAPENTS_SITE 0x662E93u
static void *(__cdecl *g_orig_find42)(int, const char *);

static void *__cdecl mapents_find_hook(int type, const char *name)
{
    void *a = g_orig_find42(type, name);
    unsigned have = *(unsigned *)VA_CM_NUMSUBMODELS;
    if (a)
        out(BRAND_LOG_PREFIX "collision load: %s (asset %p) has %u brush model(s) in its table, the clip map %u%s\n",
            name ? name : "?", a, *(unsigned *)((char *)a + 0x28), have,
            *(unsigned *)((char *)a + 0x28) && *(unsigned *)((char *)a + 0x28) < have ? " - TABLE TOO SMALL" : "");
    return a;
}

/* Voice state updates can run before the DMZ gear-score movie clip is bound.
 * Retail 3.19 sub_751B10 reads its position through sub_6E9030, which assumes
 * a live GFx object interface. Give sub_752BE0 its normal "no anchor" state
 * (both coordinates zero) until the movie binds the clip. */
#define VA_DMZ_VOICE_ANCHOR_CALL 0x751B4Eu
#define VA_DMZ_VOICE_ANCHOR_POSITION 0x6E9030u
#define VA_DMZ_GEAR_SCORE_OBJECT_INTERFACE 0xCA20398u
static int (__cdecl *g_dmz_voice_anchor_position)(int *x, int *y);

static int __cdecl dmz_voice_anchor_position(int *x, int *y)
{
    if (*(void *const *)A(VA_DMZ_GEAR_SCORE_OBJECT_INTERFACE))
        return g_dmz_voice_anchor_position(x, y);
    *x = 0;
    *y = 0;
    return 0;
}

/* -> call sites hooked (18 when all are recognised) */
int fxguard_install_319(void)
{
    void *orig = NULL;
    int i, n = 0, t = 0;
    for (i = 0; i < (int)(sizeof g_sites / sizeof g_sites[0]); i++)
        n += patch_call(g_sites[i], VA_FX_SPAWN_ORIENTED, (void *)spawn_guard, &orig) != 0;
    if (orig)
        g_orig_spawn = orig;
    orig = NULL;
    for (i = 0; i < (int)(sizeof g_trace_sites / sizeof g_trace_sites[0]); i++)
        t += patch_call(g_trace_sites[i], VA_CM_TRACE_ENTITY, (void *)trace_guard, &orig) != 0;
    if (orig)
        g_orig_trace = orig;
    if (t != 5)
        out(BRAND_LOG_PREFIX "brush model guard: %d of 5 trace calls recognised\n", t);
    if (!patch_call(VA_MARK_ADD_SITE, VA_MARK_ADD_MODEL, (void *)mark_add_hook, (void **)&g_orig_mark_add))
        out(BRAND_LOG_PREFIX "impact mark guard: call not recognised\n");
    if (!patch_call(VA_MAPENTS_SITE, VA_FIND_HEADER, (void *)mapents_find_hook, (void **)&g_orig_find42))
        out(BRAND_LOG_PREFIX "collision load diagnostics: call not recognised\n");
    if (!patch_call(VA_DMZ_VOICE_ANCHOR_CALL, VA_DMZ_VOICE_ANCHOR_POSITION,
                    (void *)dmz_voice_anchor_position, (void **)&g_dmz_voice_anchor_position))
        out(BRAND_LOG_PREFIX "DMZ voice anchor: call not recognised\n");
    return n;
}
