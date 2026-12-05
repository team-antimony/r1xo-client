/* ---- 3.19: a vest's animated piece (the dog on the backpack) on players in a match too ----
 *
 * mp/animated_clothing_items.csv pairs some vest items with a second model: ves_safetyholster -> ves_shiba_ss_f_00,
 * ves_husky -> ves_husky_ss_s_00 (at J_Spine4_ATTACH), ves_qqbackpack -> its penguin, ... 3.19 reads that table only
 * in the menu / lobby character renderer (0x61A920, reached from 0x618A00); the in-match player model is built by
 * 0x40AB30 from the client record's part list (name at ci+32+4i, tag at ci+72+4i, ten slots) and never adds it,
 * so the backpack shows without its dog in a match (2026-11-25). The models are in common_mp.
 *
 * Both calls of 0x40AB30 (0x4ECA1B, 0x53DFF5) go through a wrapper that, for a vest part with an animated entry,
 * writes that model (and its tag) into the first empty slot before the build. The idle / death animations of the
 * table are not played: the piece shows in its bind pose. cx_animclothing [0|1] (default 1).
 * The record is rebuilt from the player's configstring whenever it changes, so nothing has to be undone. */
#include "std_include.h"
#include "game/game.h"
#include "utils/hook.h"
#include "component/components.h"

#define VA_BUILD_MODELS 0x40AB30u /* usercall ecx, edx, stack: a3, es, clientInfo; the caller pops the stack */
#define VA_BUILD_SITE1 0x4ECA1Bu
#define VA_BUILD_SITE2 0x53DFF5u
#define VA_FIND_TABLE 0x49CF30u  /* cdecl (asset type 37, name, 0): string table or NULL */
#define VA_DB_UNLOCK 0x5F1C80u   /* as 0x61A920 does around the lookup */
#define VA_DB_RELOCK 0x5F1BC0u
#define PART_SLOTS 10
#define PART_NAME_MAX 64

static void *g_orig_build;
static volatile LONG g_animclothing = 1;
static LONG g_reported;

/* string table: +4 columns, +8 rows, +12 cells of {char *, hash} */
static const unsigned *ac_find_table(const char *name)
{
    int(__cdecl * unlock)(void) = (int(__cdecl *)(void))A(VA_DB_UNLOCK);
    int(__cdecl * relock)(void) = (int(__cdecl *)(void))A(VA_DB_RELOCK);
    const unsigned *(__cdecl * find)(int, const char *, int) =
        (const unsigned *(__cdecl *)(int, const char *, int))A(VA_FIND_TABLE);
    int locked = unlock();
    const unsigned *t = find(37, name, 0);
    if (locked)
        relock();
    return t;
}

static const char *cell(const unsigned *t, int row, int col)
{
    int cols, rows;
    if (!t)
        return NULL;
    cols = (int)t[1];
    rows = (int)t[2];
    if (row < 0 || row >= rows || col < 0 || col >= cols || !t[3])
        return NULL;
    return *(const char *const *)(uintptr_t)(t[3] + 8u * (unsigned)(col + row * cols));
}

static int row_of(const unsigned *t, int col, const char *value)
{
    int r, rows = t ? (int)t[2] : 0;
    for (r = 0; r < rows; r++) {
        const char *s = cell(t, r, col);
        if (s && *s && !_stricmp(s, value))
            return r;
    }
    return -1;
}

static void __cdecl add_animated_piece(unsigned char *ci)
{
    __try {
        const char *vest = NULL, *item, *model, *tag;
        const unsigned *items, *anim;
        int empty = -1, i, r;
        if (!g_animclothing || !ci)
            return;
        for (i = 0; i < PART_SLOTS; i++) {
            const char *n = *(const char *const *)(ci + 32 + 4 * i);
            if (!n)
                continue;
            if (!n[0]) {
                if (empty < 0)
                    empty = i;
                continue;
            }
            if (!_strnicmp(n, "ves_", 4))
                vest = n;
        }
        if (!vest || empty < 0)
            return;
        items = ac_find_table("mp/cocharitems/ves.csv");
        anim = ac_find_table("mp/animated_clothing_items.csv");
        if (!items || !anim)
            return;
        r = row_of(items, 3, vest); /* rows: item, "model", variant, model name, , operators */
        item = cell(items, r, 0);
        if (!item || !*item)
            return;
        r = row_of(anim, 0, item);
        model = cell(anim, r, 1);
        tag = cell(anim, r, 2);
        if (!model || !*model)
            return;
        for (i = 0; i < PART_SLOTS; i++) {
            const char *n = *(const char *const *)(ci + 32 + 4 * i);
            if (n && !_stricmp(n, model))
                return; /* already there */
        }
        {
            char *dst = *(char **)(ci + 32 + 4 * empty), *tdst = *(char **)(ci + 72 + 4 * empty);
            if (!dst)
                return;
            lstrcpynA(dst, model, PART_NAME_MAX);
            if (tdst)
                lstrcpynA(tdst, tag ? tag : "", PART_NAME_MAX);
        }
        if (InterlockedIncrement(&g_reported) <= 3)
            out(BRAND_LOG_PREFIX "animated clothing: %s (%s) adds %s%s%s\n", vest, item, model, tag && *tag ? " at " : "",
                tag && *tag ? tag : "");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

static __declspec(naked) void build_models_hook(void)
{
    __asm {
        pushad
        mov eax, [esp + 32 + 12] /* the client record, third stack argument */
        push eax
        call add_animated_piece
        add esp, 4
        popad
        jmp dword ptr [g_orig_build]
    }
}

static void __cdecl cmd_cx_animclothing(void)
{
    if (Cmd_Argc() >= 2)
        InterlockedExchange(&g_animclothing, atoi(Cmd_Argv(1)) != 0);
    out("cx_animclothing: %s (the dog / pet of a vest in a match; 3.19 itself shows it only in the menus)\n",
        g_animclothing ? "on" : "off");
}

void animclothing_install_319(void)
{
    void *orig = NULL;
    int a, b;
    g_orig_build = (void *)A(VA_BUILD_MODELS);
    a = patch_call(VA_BUILD_SITE1, VA_BUILD_MODELS, (void *)build_models_hook, &orig);
    b = patch_call(VA_BUILD_SITE2, VA_BUILD_MODELS, (void *)build_models_hook, &orig);
    if (!a || !b)
        out(BRAND_LOG_PREFIX "animated clothing: model build calls not recognised (%d/%d)\n", a, b);
}

void animclothing_register(void)
{
    command_add("cx_animclothing", cmd_cx_animclothing);
}
