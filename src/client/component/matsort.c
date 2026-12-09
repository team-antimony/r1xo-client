/* ---- QA: the material sort's comparator no longer crashes on a technique set without a lit technique ----
 * sub_AC0990 (the draw-sort comparator, QA 3.3.3.3) compares two materials of the same sort key. When the first one's technique
 * set has technique 9 (the first lit technique, +52 in the set) and the second one's has not, it still dereferences the
 * second one's technique (mov edx, [ebp+10h] at 0xAC0A8B, null) unless the two materials' game flags differ (bit 2), which is
 * how the stock linker keeps those apart. A converted map (CoD4 materials with their own flags next to QA's own effect techsets
 * such as distortion_scale) breaks that. At both such spots (0xAC0A87 and 0xAC0B62, the same pattern for technique 5) a null
 * second technique now ends the comparison with "not less" (the material that has the technique sorts after).
 */
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"

#define VA_SORT_SITE_A   0xAC0A87u /* 8B 6C 24 2C  mov ebp,[esp+2Ch]; 8B 55 10  mov edx,[ebp+10h]; resumes at 0xAC0A8E */
#define VA_SORT_SITE_B   0xAC0B62u /* 8B 5C 24 1C  mov ebx,[esp+1Ch]; 8B 53 10  mov edx,[ebx+10h]; resumes at 0xAC0B69 */
#define VA_SORT_RETURN   0xAC0CAFu /* the comparator's epilogue (returns eax in al) */
/* 3.19: the same comparator is sub_BEEA70 with the same two sites (crash at 0xBEEB6B loading a converted CoD4 map) */
#define VA319_SORT_SITE_A 0xBEEB67u
#define VA319_SORT_SITE_B 0xBEEC42u
#define VA319_SORT_RETURN 0xBEED88u

static unsigned g_sort_return;

static int patch_site(unsigned va, const unsigned char *expect, unsigned char reg_test_rm, unsigned resume_va)
{
    unsigned char *p = (unsigned char *)A(va);
    unsigned char *cave;
    unsigned char code[7];
    DWORD old;
    size_t n = 0;
    if (memcmp(p, expect, 7) != 0)
        return 0;
    cave = (unsigned char *)VirtualAlloc(NULL, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!cave)
        return 0;
    memcpy(cave + n, p, 4);                 /* mov reg, [esp+disp8] */
    n += 4;
    cave[n++] = 0x85;                       /* test reg, reg */
    cave[n++] = reg_test_rm;
    cave[n++] = 0x75;                       /* jnz +7 (over: xor eax,eax; jmp rel32) */
    cave[n++] = 7;
    cave[n++] = 0x33;                       /* xor eax, eax */
    cave[n++] = 0xC0;
    cave[n++] = 0xE9;                       /* jmp the comparator's epilogue */
    *(int *)(cave + n) = (int)(A(g_sort_return) - ((uintptr_t)cave + n + 4));
    n += 4;
    memcpy(cave + n, p + 4, 3);             /* mov edx, [reg+10h] */
    n += 3;
    cave[n++] = 0xE9;                       /* jmp back */
    *(int *)(cave + n) = (int)(A(resume_va) - ((uintptr_t)cave + n + 4));
    n += 4;
    VirtualProtect(cave, n, PAGE_EXECUTE_READ, &old);
    FlushInstructionCache(GetCurrentProcess(), cave, n);
    code[0] = 0xE9;
    *(int *)(code + 1) = (int)((uintptr_t)cave - ((uintptr_t)p + 5));
    code[5] = code[6] = 0x90;
    if (!VirtualProtect(p, 7, PAGE_EXECUTE_READWRITE, &old)) {
        VirtualFree(cave, 0, MEM_RELEASE);
        return 0;
    }
    memcpy(p, code, 7);
    VirtualProtect(p, 7, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 7);
    return 1;
}

/* QA only; the number of sites patched (2 when recognised). Memory patches only: DllMain calls it. */
int matsort_install(void)
{
    static const unsigned char site_a[7] = {0x8B, 0x6C, 0x24, 0x2C, 0x8B, 0x55, 0x10};
    static const unsigned char site_b[7] = {0x8B, 0x5C, 0x24, 0x1C, 0x8B, 0x53, 0x10};
    g_sort_return = VA_SORT_RETURN;
    return patch_site(VA_SORT_SITE_A, site_a, 0xED, 0xAC0A8Eu) + /* test ebp, ebp */
           patch_site(VA_SORT_SITE_B, site_b, 0xDB, 0xAC0B69u);  /* test ebx, ebx */
}

/* 3.19: the same two sites in sub_BEEA70. Memory patches only: DllMain calls it. */
int matsort_install_319(void)
{
    static const unsigned char site_a[7] = {0x8B, 0x6C, 0x24, 0x2C, 0x8B, 0x55, 0x10};
    static const unsigned char site_b[7] = {0x8B, 0x5C, 0x24, 0x1C, 0x8B, 0x53, 0x10};
    g_sort_return = VA319_SORT_RETURN;
    return patch_site(VA319_SORT_SITE_A, site_a, 0xED, VA319_SORT_SITE_A + 7) +
           patch_site(VA319_SORT_SITE_B, site_b, 0xDB, VA319_SORT_SITE_B + 7);
}

/* ---- QA: a shader's material texture that the material does not have ----
 * sub_AD63F0 (QA 3.3.3.3, setting a pass's material texture argument) searches the material's texture table (material +92,
 * 12-byte entries, count byte at +80) for the argument's name hash with no end bound (0xAD6412..0xAD6425). A converted map's
 * material whose technique wants a texture it lacks walked off the table (crash at 0x49B336 reading the "image"). The search is
 * replaced by a bounded one; on a miss the material and hash are logged and a stand-in entry with the default image is used. */
#define VA_TEXSEARCH      0xAD6412u /* 8B 43 04 39 06 74 0E ...; resumes at 0xAD6427 with esi = the entry */
#define VA_TEXSEARCH_DONE 0xAD6427u
#define VA_DEFAULT_IMAGE  0xF31410u
/* 3.19: sub_C1D4C0, same 21 bytes, edi = the material too; texture count at material +81 (QA +80); stand-in = $white (0x10C020C) */
#define VA319_TEXSEARCH      0xC1D4E2u
#define VA319_TEXSEARCH_DONE 0xC1D4F7u
#define VA319_WHITE_IMAGE    0x10C020Cu

static unsigned g_default_image_va = VA_DEFAULT_IMAGE;
static unsigned g_tex_count_off = 80;

static __declspec(thread) unsigned char g_fake_tex[16];
static unsigned g_texsearch_resume;

/* Cold path only: called when the bounded inline-asm texture scan misses. */
static unsigned char *__cdecl on_missing_texture(unsigned char *table, const unsigned *arg, const unsigned char *material)
{
    static int logged;
    unsigned hash = arg ? arg[1] : 0;
    unsigned count = 0;
    __try {
        count = material ? material[g_tex_count_off] : 0;
        if (logged < 64) {
            const char *name = material ? *(const char *const *)material : NULL;
            logged++;
            out(BRAND_LOG_PREFIX "material '%s' has no texture with hash 0x%08x for its technique (%u textures); default image used\n",
                name ? name : "?", hash, count);
        }
        *(unsigned *)g_fake_tex = hash;
        g_fake_tex[4] = 0;
        g_fake_tex[5] = 0;
        g_fake_tex[6] = (count && table) ? table[6] : 0; /* sampler state of the first texture */
        g_fake_tex[7] = 0;                               /* semantic: 2D */
        *(unsigned *)(g_fake_tex + 8) = *(unsigned *)A(g_default_image_va);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return g_fake_tex;
}

static __declspec(naked) void texsearch_cave(void)
{
    __asm {
        push ecx
        push esi
        test edi, edi
        jz miss
        test esi, esi
        jz miss
        mov eax, g_tex_count_off
        movzx ecx, byte ptr [edi + eax]
        test ecx, ecx
        jz miss
        mov eax, [ebx + 4]
    scan_loop:
        cmp [esi], eax
        je hit
        add esi, 12
        dec ecx
        jnz scan_loop
    miss:
        pop esi
        pop ecx
        pushad
        push edi /* the material */
        push ebx /* the shader argument */
        push esi /* the texture table */
        call on_missing_texture
        add esp, 12
        mov [esp + 4], eax /* pushad's esi */
        popad
        jmp dword ptr [g_texsearch_resume]
    hit:
        add esp, 4 /* discard saved table base */
        pop ecx
        jmp dword ptr [g_texsearch_resume]
    }
}

static int texsearch_patch(unsigned va, unsigned done_va);

int texsearch_install(void)
{
    return texsearch_patch(VA_TEXSEARCH, VA_TEXSEARCH_DONE);
}

int texsearch_install_319(void)
{
    g_default_image_va = VA319_WHITE_IMAGE;
    g_tex_count_off = 81;
    return texsearch_patch(VA319_TEXSEARCH, VA319_TEXSEARCH_DONE);
}

static int texsearch_patch(unsigned va, unsigned done_va)
{
    static const unsigned char expect[21] = {0x8B, 0x43, 0x04, 0x39, 0x06, 0x74, 0x0E, 0x8D, 0xA4, 0x24, 0x00, 0x00, 0x00, 0x00,
                                             0x83, 0xC6, 0x0C, 0x39, 0x06, 0x75, 0xF9};
    unsigned char *p = (unsigned char *)A(va);
    unsigned char code[21];
    DWORD old;
    if (memcmp(p, expect, sizeof expect) != 0)
        return 0;
    g_texsearch_resume = (unsigned)A(done_va);
    memset(code, 0x90, sizeof code);
    code[0] = 0xE9;
    *(int *)(code + 1) = (int)((uintptr_t)texsearch_cave - ((uintptr_t)p + 5));
    if (!VirtualProtect(p, sizeof code, PAGE_EXECUTE_READWRITE, &old))
        return 0;
    memcpy(p, code, sizeof code);
    VirtualProtect(p, sizeof code, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, sizeof code);
    return 1;
}

/* ---- QA diagnostic: every reference the asset loader cannot resolve ----
 * sub_49E570 (usercall: eax = asset type, [esp+4] = the asset's name) hands out the default asset of a type when an asset a
 * zone refers to is in no loaded zone, and ends the game with WIN_LOAD_ASSET_ERROR ("unable to load default resources") when
 * even the default is missing. The first five bytes are detoured to write the type and name to r1xo.log. */
#define VA_DEFAULT_ASSET 0x49E570u
#define VA319_DEFAULT_ASSET 0x49CC70u /* same usercall and prologue on 3.19 */

static unsigned char *g_default_tramp;

/* Each (type, name) is logged once, and at most DEFAULT_LOG_MAX different ones: the loader can ask for the same missing
 * asset many times during play (a converted map's missing images, 3.19 guns without models), and a line per lookup
 * filled the log. Past the cap one summary line says so; the rest are only counted. Any thread may call this. */
#define DEFAULT_LOG_MAX 256
#define DEFAULT_SEEN_SLOTS 1024 /* > DEFAULT_LOG_MAX, a power of two */
static unsigned long long g_default_seen[DEFAULT_SEEN_SLOTS];
static unsigned g_default_logged;
static volatile LONG g_default_repeats, g_default_unlogged;
static SRWLOCK g_default_lock = SRWLOCK_INIT;

/* 1 when (type, name) is new and may be logged */
static int default_asset_first(int type, const char *name)
{
    unsigned long long h = 1469598103934665603ull ^ (unsigned)type;
    unsigned i;
    int fresh = 0;
    for (; *name; name++)
        h = (h ^ (unsigned char)*name) * 1099511628211ull;
    if (!h)
        h = 1;
    AcquireSRWLockExclusive(&g_default_lock);
    for (i = (unsigned)h & (DEFAULT_SEEN_SLOTS - 1);; i = (i + 1) & (DEFAULT_SEEN_SLOTS - 1)) {
        if (g_default_seen[i] == h)
            break;
        if (!g_default_seen[i]) {
            if (g_default_logged < DEFAULT_LOG_MAX) {
                g_default_seen[i] = h;
                g_default_logged++;
                fresh = 1;
            } else {
                fresh = -1;
            }
            break;
        }
    }
    ReleaseSRWLockExclusive(&g_default_lock);
    if (!fresh)
        InterlockedIncrement(&g_default_repeats);
    return fresh;
}

static void __cdecl on_default_asset(int type, const char *name)
{
    char buf[160];
    int i = 0, first;
    if (!name || !log_is_verbose())
        return;
    __try {
        for (; i < (int)sizeof buf - 1 && name[i]; i++)
            buf[i] = name[i];
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    buf[i] = 0;
    first = default_asset_first(type, buf);
    if (first > 0)
        log_debug("assets", "asset not found in any loaded zone: type %d '%s' (default used)\n", type, buf);
    else if (first < 0 && InterlockedIncrement(&g_default_unlogged) == 1)
        log_debug("assets", "%d different missing assets logged; further ones are not logged (repeats so far: %ld)\n",
                  DEFAULT_LOG_MAX, (long)g_default_repeats);
}

static __declspec(naked) void default_asset_detour(void)
{
    __asm {
        pushad
        pushfd
        push dword ptr [esp + 40]
        push eax
        call on_default_asset
        add esp, 8
        popfd
        popad
        jmp dword ptr [g_default_tramp]
    }
}

static int default_asset_patch(unsigned va);

int default_asset_log_install(void)
{
    return default_asset_patch(VA_DEFAULT_ASSET);
}

int default_asset_log_install_319(void)
{
    return default_asset_patch(VA319_DEFAULT_ASSET);
}

static int default_asset_patch(unsigned va)
{
    static const unsigned char prologue[5] = {0x55, 0x8B, 0xEC, 0x53, 0x56};
    unsigned char *p = (unsigned char *)A(va);
    unsigned char code[5];
    DWORD old;
    if (memcmp(p, prologue, sizeof prologue) != 0)
        return 0;
    g_default_tramp = (unsigned char *)VirtualAlloc(NULL, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!g_default_tramp)
        return 0;
    memcpy(g_default_tramp, p, 5);
    g_default_tramp[5] = 0xE9;
    *(int *)(g_default_tramp + 6) = (int)((uintptr_t)(p + 5) - ((uintptr_t)g_default_tramp + 10));
    VirtualProtect(g_default_tramp, 32, PAGE_EXECUTE_READ, &old);
    FlushInstructionCache(GetCurrentProcess(), g_default_tramp, 10);
    code[0] = 0xE9;
    *(int *)(code + 1) = (int)((uintptr_t)default_asset_detour - ((uintptr_t)p + 5));
    if (!VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old)) {
        VirtualFree(g_default_tramp, 0, MEM_RELEASE);
        g_default_tramp = NULL;
        return 0;
    }
    memcpy(p, code, 5);
    VirtualProtect(p, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 5);
    return 1;
}
