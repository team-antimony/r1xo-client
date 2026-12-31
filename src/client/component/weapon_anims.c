/* ---- weapon swap style: QA or IW4 (Xbox) quick drop/raise clips ----
 * bg_weaponSwapStyle (set by the server, sent like the movement dvars; back to 0 in the lobby):
 *   0  QA: every gun plays the clips its weapon definition names
 *   1  IW4: the quick drop and quick raise play the gun's own "_quick" clip when the client has one
 *
 * Why: a switch from a primary to a pistol is a quick drop (weapon session of 2026-11-04, live). The QA weapon
 * definitions fill the quick slots with the regular putaway and pullout (viewmodel_cheytac_putaway, the
 * over-the-shoulder flip). IW4 had separate quick clips (viewmodel_cheytac_putaway_quick ...) that put the gun away
 * below the hip. The QA zones do NOT carry them: the names exist in the client only as placeholders (0 frames, no
 * bones, made when something requests a name no zone has), and playing one leaves the arms unposed, which is the
 * vertex explosion seen 2026-11-10. So style 1 only uses a "_quick" clip with frames and bones: one built from
 * iw4_quick_xanims.bin (the 1.1.1.13 zones' quick clips, exported by r1-server's codol_xanim_export; looked for in
 * the client mod folder, then next to the DLL), else one a zone really loaded. Without the bundle it changes nothing.
 *
 * QA view-model clip slots (anim index -> timing field via dword_CDD6E0[slot], names from qa_weapon_times.tsv):
 * 15 raise (iRaiseTime 0x750), 16 first raise (0xD4C), 17 alt raise (0x760), 18 drop (iDropTime 0x74C), 21 alt
 * drop (0x754), 22 quick raise (quickRaiseTime 0x75C), 23 quick drop (quickDropTime 0x758). The anim dispatcher
 * sub_557390 plays them through sub_556760 (usercall: eax = view model, then weapon, slot, blend time), which
 * scales a clip to the weapon's time for the slot (rate = clip length / time), so a substituted clip keeps the
 * server's timing and prediction and server still agree.
 *
 * How: sub_556760 is detoured at its entry. For slot 22 or 23 with style 1, the view model's anim set (cg view
 * model info: encrypted table 0x1A19510[0x7817BB8] ^ 0x39641402, 24 bytes per view model, +4 -> -> XAnim_s; clip
 * pointer at +8 + 8 * slot) gets "<clip name>_quick" when the asset table holds a loaded clip of that name. With style 0
 * every replaced slot gets its own clip back on the next clip played. Replaced slots are forgotten in the lobby
 * (the anim sets are rebuilt per map). */
#include "std_include.h"
#include <ctype.h>
#include "game/game.h"
#include "component/components.h"

#define VA_PLAY_SLOT      0x556760u /* usercall (eax = view model, weapon, slot, float blend) */
#define VA_VM_TABLE       0x1A19510u
#define VA_VM_TABLE_KEY   0x7817BB8u
#define VM_XOR            0x39641402u
#define VA_DVAR_REG_INT   0x633AB0u
#define VA_CONNSTATE      0x1A2E7ECu
#define ASSET_XANIM       2
#define SLOT_QUICK_RAISE  22
#define SLOT_QUICK_DROP   23
#define DVAR_VALUE        0x0C
#define DVAR_LATCHED      0x1C
#define MAX_SWAPS         128
#define MAX_LOOKUPS       256

static const unsigned char g_prologue[6] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x18};

struct swap {
    void **entry;  /* clip pointer in an anim set */
    void *orig, *quick;
};

struct lookup {
    void *parts;   /* a clip */
    void *quick;   /* its _quick clip, NULL when the client has none */
};

static unsigned char *g_style;  /* dvar bg_weaponSwapStyle */
static uintptr_t g_resume;      /* VA_PLAY_SLOT + 6 */
static struct swap g_swaps[MAX_SWAPS];
static int g_swap_n;
static struct lookup g_lookups[MAX_LOOKUPS];
static int g_lookup_n;
static int g_installed;
static volatile LONG g_substituted;

/* The asset table, read without DB_FindAsset / DB_RequestAsset: a request for a name the zones lack makes a
 * placeholder (0 frames, no bones), and DB_FindAsset answers 1 exactly for such placeholders (entry byte +16 == 0),
 * 0 for loaded assets. Bucket = DB hash (sub_49E170: seed = type, h = tolower(c) + 31h, '\' hashed as '/', mod
 * 0x13880) into 0x1BC9F20; entries of 7 dwords at 0x1FC4E28: [0] type, [2] header, byte +16 loaded, [5] next. */
#define VA_DB_BUCKETS 0x1BC9F20u
#define DB_HASH_SIZE  0x13880u

static void *loaded_xanim(const char *name)
{
    const unsigned *buckets = (const unsigned *)A(VA_DB_BUCKETS);
    const unsigned *entries = db_entries();
    unsigned h = ASSET_XANIM, i, guard;
    const char *c;
    for (c = name; *c; c++)
        h = (*c == '\\' ? '/' : (unsigned)tolower((unsigned char)*c)) + 31u * h;
    for (i = buckets[h % DB_HASH_SIZE], guard = 0; i && guard < 4096; i = entries[7 * i + 5], guard++) {
        const unsigned *e = &entries[7 * i];
        const unsigned char *parts = (const unsigned char *)e[2];
        if (e[0] != ASSET_XANIM || !parts || _stricmp(*(const char *const *)parts, name))
            continue;
        if (!((const unsigned char *)e)[16])
            return NULL; /* a placeholder, not a clip from a zone */
        return (void *)parts;
    }
    return NULL;
}

/* a clip that can stand in for a view-model clip: frames and bones (XAnimParts: frames +14, bone counts +17..+26) */
static int usable_clip(const unsigned char *parts)
{
    int i, bones = 0;
    for (i = 0; i < 10; i++)
        bones += parts[17 + i];
    return *(const unsigned short *)(parts + 14) > 0 && bones > 0;
}

/* ---- IW4 quick clips from a bundle (r1-server tools: codol_xanim_export, R1XA v1) ----
 * QA's zones lack the quick clips; the 1.1.1.13 zones have them, with the same bone names as QA's own clips (QA's
 * viewmodel_cheytac_putaway is 1.1.1.13's with the sleeve bones stripped). The bundle holds each clip's serialized
 * zone bytes (the 88-byte XAnimParts header, then inline name, bone names, notifies, delta part, the six data streams
 * and the frame indices, in the order the zone loader reads them) and the bone and notify names as text. Each clip is
 * rebuilt here as a runtime XAnimParts: header copied, every inline array copied to 16-byte aligned memory and its
 * pointer set, names turned into this client's script strings (SL_GetStringOfSize 0x5F73A0, as the zone loader
 * sub_485710 does). A clip with a back-referenced array or a delta part is refused rather than guessed. */
#define VA_SL_GET_STRING_OF_SIZE 0x5F73A0u /* cdecl unsigned (const char *, int user, size_t size with NUL) */
#define VA_SL_GET_STRING_OF_SIZE_319 0x74BD10u /* 3.19.26.22: the same function (byte-identical start) */
#define MAX_BUNDLE_CLIPS 512
#define XA_INLINE 0xFFFFFFFFu

struct bundle_clip {
    char name[96];
    unsigned char *parts; /* runtime XAnimParts, 88 bytes */
    char **names;         /* bone names then notify names, kept to claim them again (weapon_anims_bundle_refresh) */
    unsigned nnames;
};

static struct bundle_clip g_bundle[MAX_BUNDLE_CLIPS];
static int g_bundle_n;

static unsigned rd16(const unsigned char *p) { return p[0] | (unsigned)p[1] << 8; }
static unsigned rd32(const unsigned char *p) { return rd16(p) | rd16(p + 2) << 16; }

static void *aligned_copy(const unsigned char *src, size_t n)
{
    void *p = _aligned_malloc(n ? n : 1, 16);
    if (p && n)
        memcpy(p, src, n);
    return p;
}

static unsigned sl_string(const char *s)
{
    unsigned va = g_engine && g_engine->build == BUILD_RETAIL_319 ? VA_SL_GET_STRING_OF_SIZE_319 : VA_SL_GET_STRING_OF_SIZE;
    return ((unsigned(__cdecl *)(const char *, int, size_t))A(va))(s, 4, strlen(s) + 1) & 0xFFFF;
}

/* one clip: d/n = serialized bytes, names = bone names then notify names. NULL when it cannot be rebuilt. */
static unsigned char *build_clip(const char *name, const unsigned char *d, size_t n, char **names, unsigned nnames)
{
    static const unsigned count_at[6] = {4, 6, 8, 32, 10, 12}, width[6] = {1, 2, 4, 2, 1, 4};
    unsigned char *h;
    size_t pos = 88, len;
    unsigned bones, notifies, frames, iw, i;
    if (n < 88)
        return NULL;
    bones = d[26];
    notifies = d[27];
    frames = rd16(d + 14);
    iw = frames < 256 ? 1 : 2;
    if (nnames != bones + notifies || rd32(d + 84) != 0)
        return NULL; /* names do not match, or a delta part */
    for (i = 48; i <= 80; i += 4)
        if (rd32(d + i) != 0 && rd32(d + i) != XA_INLINE)
            return NULL; /* back-referenced array */
    h = (unsigned char *)_aligned_malloc(88, 16);
    if (!h)
        return NULL;
    memcpy(h, d, 88);
    if (rd32(d) == XA_INLINE) { /* inline name */
        const unsigned char *z = (const unsigned char *)memchr(d + pos, 0, n - pos);
        if (!z)
            goto fail;
        pos = (size_t)(z - d) + 1;
    }
    *(char **)h = _strdup(name);
    if (rd32(d + 48)) {
        unsigned short *ids;
        if (pos + 2 * bones > n || !(ids = (unsigned short *)_aligned_malloc(2 * bones + 2, 16)))
            goto fail;
        for (i = 0; i < bones; i++)
            ids[i] = (unsigned short)sl_string(names[i]);
        *(void **)(h + 48) = ids;
        pos += 2 * bones;
    }
    if (rd32(d + 80)) {
        unsigned char *nt;
        if (pos + 8 * notifies > n || !(nt = (unsigned char *)aligned_copy(d + pos, 8 * notifies)))
            goto fail;
        for (i = 0; i < notifies; i++)
            *(unsigned short *)(nt + 8 * i) = (unsigned short)sl_string(names[bones + i]);
        *(void **)(h + 80) = nt;
        pos += 8 * notifies;
    }
    for (i = 0; i < 6; i++) {
        unsigned count = i == 3 ? rd32(d + count_at[i]) : rd16(d + count_at[i]);
        if (!rd32(d + 52 + 4 * i))
            continue;
        len = (size_t)count * width[i];
        if (pos + len > n)
            goto fail;
        *(void **)(h + 52 + 4 * i) = aligned_copy(d + pos, len);
        pos += len;
    }
    if (rd32(d + 76)) {
        len = (size_t)rd32(d + 36) * iw;
        if (pos + len > n)
            goto fail;
        *(void **)(h + 76) = aligned_copy(d + pos, len);
        pos += len;
    }
    if (pos != n)
        goto fail;
    *(void **)(h + 84) = NULL;
    h[29] = 0; /* isDefault */
    return h;
fail:
    out(BRAND_LOG_PREFIX "quick clip %s does not rebuild (at byte %u of %u)\n", name, (unsigned)pos, (unsigned)n);
    return NULL; /* allocations made so far are left: this only happens with a damaged bundle */
}

/* <client mod>\<file>, else <dll dir>\<file>, else <game exe dir>\<file>. Returns clips built. Bundles:
 * iw4_quick_xanims.bin (IW4 quick clips) and r1_xanims_319.bin (clips from your own 3.19.26.22 zones, such as
 * weapon inspects; made with a local export tool that is not part of r1-mod). */
static int load_bundle(const char *file)
{
    char path[MAX_PATH], magic[4];
    unsigned char hdr[8], *data = NULL;
    FILE *f = NULL;
    unsigned count, c, i;
    int before = g_bundle_n;
    if (fsmod_dir()) {
        _snprintf(path, sizeof path, "%s\\%s", fsmod_dir(), file);
        path[sizeof path - 1] = 0;
        f = fopen(path, "rb");
    }
    if (!f) {
        _snprintf(path, sizeof path, "%s%s", g_dir, file);
        path[sizeof path - 1] = 0;
        f = fopen(path, "rb");
    }
    if (!f) {
        char exe_dir[MAX_PATH];
        DWORD len = GetModuleFileNameA(NULL, exe_dir, sizeof exe_dir);
        if (len > 0 && len < sizeof exe_dir) {
            char *slash = strrchr(exe_dir, '\\');
            if (!slash)
                slash = strrchr(exe_dir, '/');
            if (slash) {
                slash[1] = 0;
                _snprintf(path, sizeof path, "%s%s", exe_dir, file);
                path[sizeof path - 1] = 0;
                f = fopen(path, "rb");
            }
        }
    }
    if (!f)
        return 0;
    if (fread(magic, 1, 4, f) != 4 || memcmp(magic, "R1XA", 4) || fread(hdr, 1, 8, f) != 8 || rd32(hdr) != 1) {
        out(BRAND_LOG_PREFIX "%s is not an R1XA v1 bundle\n", path);
        fclose(f);
        return 0;
    }
    count = rd32(hdr + 4);
    for (c = 0; c < count && g_bundle_n < MAX_BUNDLE_CLIPS; c++) {
        unsigned char b2[2], b4[4];
        char name[96], *names[512];
        unsigned nlen, size, nn;
        unsigned char *parts;
        if (fread(b2, 1, 2, f) != 2 || (nlen = rd16(b2)) >= sizeof name || fread(name, 1, nlen, f) != nlen)
            break;
        name[nlen] = 0;
        if (fread(b4, 1, 4, f) != 4 || (size = rd32(b4)) > (1u << 24) || !(data = (unsigned char *)malloc(size)) ||
            fread(data, 1, size, f) != size || fread(b2, 1, 2, f) != 2 || (nn = rd16(b2)) > 512)
            break;
        for (i = 0; i < nn; i++) {
            unsigned sl_len;
            names[i] = NULL;
            if (fread(b2, 1, 2, f) != 2)
                break;
            sl_len = rd16(b2);
            names[i] = (char *)malloc(sl_len + 1);
            if (!names[i] || fread(names[i], 1, sl_len, f) != sl_len) {
                free(names[i]);
                break;
            }
            names[i][sl_len] = 0;
        }
        parts = i == nn ? build_clip(name, data, size, names, nn) : NULL;
        free(data);
        data = NULL;
        if (parts && usable_clip(parts) && (g_bundle[g_bundle_n].names = (char **)malloc(sizeof(char *) * (nn ? nn : 1)))) {
            strcpy(g_bundle[g_bundle_n].name, name);
            g_bundle[g_bundle_n].parts = parts;
            memcpy(g_bundle[g_bundle_n].names, names, sizeof(char *) * nn);
            g_bundle[g_bundle_n].nnames = nn;
            g_bundle_n++;
        } else {
            while (i > 0)
                free(names[--i]);
        }
    }
    free(data);
    fclose(f);
    out(BRAND_LOG_PREFIX "%d clip(s) built from %s\n", g_bundle_n - before, path);
    return g_bundle_n - before;
}

static int install_inspect_key(void);
static int install_dispatch_hook(void);
static void inspect_watch(void);
static volatile LONG g_inspecting; /* 1 while cx_inspect's clip is the view model's clip */

static void *bundle_clip(const char *name)
{
    int i;
    for (i = 0; i < g_bundle_n; i++)
        if (!_stricmp(g_bundle[i].name, name))
            return g_bundle[i].parts;
    return NULL;
}

/* A bundle clip's bone and notify names are script strings made when the bundle loads (in the menu). A map load hands
 * the strings of user 4 over and frees the ones the new zones do not ask for again (the IW engines' SL_TransferSystem /
 * SL_ShutdownSystem pair around a level load). Names only the MW2 clips use (sleeve bones, the third finger joints,
 * gun tags the 3.19 models lack) can lose their id that way, and a later string can get it: the clip then drives
 * whatever bone now has that name. Seen 2026-11-25 as the gun drawn at the top left of the screen on a double tap,
 * on some joins only. Asking for every name again once the client is in a map puts each clip's ids right; a name
 * still alive gets its own id back (one more reference), so this is safe to run on every map.
 * Returns the number of ids that had changed. */
int weapon_anims_bundle_refresh(int *names_checked)
{
    int c, changed = 0, checked = 0;
    unsigned i;
    for (c = 0; c < g_bundle_n; c++) {
        unsigned char *h = g_bundle[c].parts;
        unsigned bones = h[26], notifies = h[27];
        unsigned short *ids = *(unsigned short **)(h + 48);
        unsigned char *nt = *(unsigned char **)(h + 80);
        if (g_bundle[c].nnames != bones + notifies)
            continue;
        for (i = 0; ids && i < bones; i++) {
            unsigned short id = (unsigned short)sl_string(g_bundle[c].names[i]);
            checked++;
            if (ids[i] != id) {
                ids[i] = id;
                changed++;
            }
        }
        for (i = 0; nt && i < notifies; i++) {
            unsigned short id = (unsigned short)sl_string(g_bundle[c].names[bones + i]);
            checked++;
            if (*(unsigned short *)(nt + 8 * i) != id) {
                *(unsigned short *)(nt + 8 * i) = id;
                changed++;
            }
        }
    }
    if (names_checked)
        *names_checked = checked;
    return changed;
}

/* for legacy_anims.c (3.19): the same bundles and clips; the bundle's XAnimParts header is 3.19's too (88 bytes) */
int weapon_anims_load_bundle(const char *file)
{
    return load_bundle(file);
}

void *weapon_anims_bundle_clip(const char *name)
{
    return bundle_clip(name);
}

static void *quick_clip(void *parts)
{
    char name[160];
    const char *base;
    void *quick = NULL;
    size_t n;
    int i;
    for (i = 0; i < g_lookup_n; i++)
        if (g_lookups[i].parts == parts)
            return g_lookups[i].quick;
    base = *(const char *const *)parts; /* XAnimParts: name at +0 */
    n = base ? strlen(base) : 0;
    if (n && n + 7 < sizeof name && !strstr(base, "_quick")) {
        memcpy(name, base, n);
        memcpy(name + n, "_quick", 7);
        quick = bundle_clip(name);
        if (!quick)
            quick = loaded_xanim(name);
        if (quick && !usable_clip((const unsigned char *)quick))
            quick = NULL;
    }
    if (g_lookup_n < MAX_LOOKUPS) {
        g_lookups[g_lookup_n].parts = parts;
        g_lookups[g_lookup_n].quick = quick;
        g_lookup_n++;
    }
    return quick;
}

/* style 0: every replaced slot gets its own clip back at once */
static void restore_all(void)
{
    while (g_swap_n > 0) {
        struct swap *s = &g_swaps[--g_swap_n];
        __try {
            if (*s->entry == s->quick)
                *s->entry = s->orig;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
}

static struct swap *swap_find(void **entry)
{
    int i;
    for (i = 0; i < g_swap_n; i++)
        if (g_swaps[i].entry == entry)
            return &g_swaps[i];
    return NULL;
}

/* ---- bg_weaponAnimFix: one clip family per staged reload ----
 * A part can swap a gun's clips for its own versions (the vertical grip: viewmodel_m1014_grip_*), but QA ships some
 * of those sets incomplete: the gripped M1014 has grip_reload_loop and no grip intro or outro, so a reload goes base
 * intro (hand on the pump) -> grip loop (hand on the grip) -> base outro and the hand jumps between stages (seen
 * 2026-11-04). With bg_weaponAnimFix 1 (default; 0 = stock QA) a staged reload keeps the family of its start clip:
 * when the clip of slot 9/10/11/12 (reload, the next three reload stages) and the start clip (slot 13, else the end
 * clip 14) name different families ("viewmodel_m1014_grip_" vs "viewmodel_m1014_" before "reload"), the slot gets the
 * start family's clip of the same stage when the asset table has it loaded. Timing is unchanged (clips are scaled to
 * the weapon's time for the slot). Replaced slots are kept in g_fixes and put back when the dvar goes to 0. */
#define SLOT_RELOAD_START 13
#define SLOT_RELOAD_END   14
#define MAX_FIXES         128

static unsigned char *g_fix;    /* dvar bg_weaponAnimFix */
static struct swap g_fixes[MAX_FIXES];
static int g_fix_n;
static volatile LONG g_fixed;

static const char *clip_name(void *parts)
{
    return parts ? *(const char *const *)parts : NULL;
}

/* "viewmodel_m1014_grip_reload_loop" -> length of "viewmodel_m1014_grip_" (the text before "reload"), -1 without */
static int family_len(const char *name)
{
    const char *r = name ? strstr(name, "reload") : NULL;
    return r ? (int)(r - name) : -1;
}

static void restore_fixes(void)
{
    while (g_fix_n > 0) {
        struct swap *s = &g_fixes[--g_fix_n];
        __try {
            if (*s->entry == s->quick)
                *s->entry = s->orig;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
}

static void fix_reload_family(unsigned char *anims, int slot)
{
    void **entry = (void **)(anims + 8 + 8 * slot), *parts = *entry, *start, *fixed;
    const char *have, *want;
    char name[160];
    int hl, wl, i;
    if (!parts)
        return;
    for (i = 0; i < g_fix_n; i++)
        if (g_fixes[i].entry == entry && parts == g_fixes[i].quick)
            return; /* already fixed */
    start = *(void **)(anims + 8 + 8 * SLOT_RELOAD_START);
    if (!start)
        start = *(void **)(anims + 8 + 8 * SLOT_RELOAD_END);
    have = clip_name(parts);
    want = clip_name(start);
    hl = family_len(have);
    wl = family_len(want);
    if (hl < 0 || wl < 0 || (hl == wl && !strncmp(have, want, (size_t)hl)))
        return; /* not a staged reload, or already one family */
    if ((size_t)wl + strlen(have + hl) + 1 > sizeof name)
        return;
    memcpy(name, want, (size_t)wl);
    strcpy(name + wl, have + hl); /* start family + this stage ("reload_loop") */
    fixed = loaded_xanim(name);
    if (!fixed || !usable_clip((const unsigned char *)fixed) || g_fix_n == MAX_FIXES)
        return;
    g_fixes[g_fix_n].entry = entry;
    g_fixes[g_fix_n].orig = parts;
    g_fixes[g_fix_n].quick = fixed;
    g_fix_n++;
    *entry = fixed;
    InterlockedIncrement(&g_fixed);
}

/* cx_swapstyle reloads: for every view model of this map, the staged-reload stages whose family differs from the
 * start clip's and the clip bg_weaponAnimFix would put in (or why not). Reads only; nothing is replaced. */
static void reload_report(void)
{
    unsigned key, base;
    int vm, slot, mixed = 0, fixable = 0, models = 0;
    __try {
        key = *(volatile unsigned *)A(VA_VM_TABLE_KEY);
        base = ((volatile unsigned *)A(VA_VM_TABLE))[key] ^ VM_XOR;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out("cx_swapstyle reloads: no view-model table\n");
        return;
    }
    for (vm = 0; vm < 2048; vm++) {
        __try {
            unsigned char **pp = *(unsigned char ***)(base + 24u * (unsigned)vm + 4);
            unsigned char *anims;
            void *start;
            const char *want;
            int wl;
            if (!pp || !(anims = *pp))
                continue;
            models++;
            start = *(void **)(anims + 8 + 8 * SLOT_RELOAD_START);
            if (!start)
                start = *(void **)(anims + 8 + 8 * SLOT_RELOAD_END);
            want = clip_name(start);
            if ((wl = family_len(want)) < 0)
                continue;
            for (slot = 9; slot <= 12; slot++) {
                void *parts = *(void **)(anims + 8 + 8 * slot);
                const char *have = clip_name(parts);
                char name[160];
                void *fixed;
                int hl = family_len(have), k, done = 0;
                if (hl < 0)
                    continue;
                for (k = 0; k < g_fix_n; k++)
                    if (g_fixes[k].entry == (void **)(anims + 8 + 8 * slot) && g_fixes[k].quick == parts)
                        done = 1;
                if (!done && hl == wl && !strncmp(have, want, (size_t)hl))
                    continue;
                mixed++;
                if (done) {
                    fixable++;
                    out("  vm %d slot %d: %s (already fixed, start %s)\n", vm, slot, have, want);
                    continue;
                }
                if ((size_t)wl + strlen(have + hl) + 1 > sizeof name)
                    continue;
                memcpy(name, want, (size_t)wl);
                strcpy(name + wl, have + hl);
                fixed = loaded_xanim(name);
                if (fixed && usable_clip((const unsigned char *)fixed)) {
                    fixable++;
                    out("  vm %d slot %d: %s -> %s (start %s)\n", vm, slot, have, name, want);
                } else {
                    out("  vm %d slot %d: %s, start %s: %s not loaded, left as is\n", vm, slot, have, want, name);
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
    out("cx_swapstyle reloads: %d view models, %d mixed reload stages, %d fixable\n", models, mixed, fixable);
}

/* ---- an attachment's clip set the zones lack plays the gun's own clips ----
 * A gun with an attachment plays that attachment's set (viewmodel_<gun>_grip_idle for a vertical grip). Where no zone
 * has it, the name resolves to the engine's empty placeholder: no frames, no bones, the arms stand in their bind pose
 * and the stretched hands fill the screen (a grip on a gun that never had one, 2026-11-14). Such a slot takes the clip
 * whose name lacks one of the middle words (viewmodel_<gun>_idle), when that one is loaded and has frames. */
#define REPAIR_SLOTS 56
#define MAX_REPAIRED 256
static volatile LONG g_repaired;
static const void *g_repaired_clips[MAX_REPAIRED];
static volatile DWORD g_replay_at;
static int g_replaying;
static int readable(const void *p, size_t n);

static int is_repaired(const void *parts)
{
    int i, n = g_repaired > MAX_REPAIRED ? MAX_REPAIRED : (int)g_repaired;
    for (i = 0; parts && i < n; i++)
        if (g_repaired_clips[i] == parts)
            return 1;
    return 0;
}

/* 1 when the idle (slot 1) was among the repaired */
static int repair_set(unsigned char *anims)
{
    int slot, idle = 0;
    for (slot = 1; slot < REPAIR_SLOTS; slot++) { /* slot 0 holds no clip */
        void **entry = (void **)(anims + 8 + 8 * slot), *parts = *entry, *fixed = NULL;
        const char *have, *p;
        char name[160];
        int marks[16], n = 0, k;
        if (!parts)
            continue;
        if (!readable(parts, 0x58) || !readable(*(const char *const *)parts, 1))
            break; /* not a clip (an XAnimParts starts with its name): past the set's clips */
        __try {
            have = clip_name(parts);
            if (usable_clip((const unsigned char *)parts) || !have || strlen(have) >= sizeof name)
                continue;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            break; /* past the set's clips */
        }
        for (p = have; *p && n < 16; p++)
            if (*p == '_')
                marks[n++] = (int)(p - have);
        /* drop the word between marks[k] and marks[k + 1], the last-but-one word first; never the first or last */
        for (k = n - 2; k >= 1 && !fixed; k--) {
            memcpy(name, have, (size_t)marks[k]);
            strcpy(name + marks[k], have + marks[k + 1]);
            fixed = loaded_xanim(name);
            if (fixed && !usable_clip((const unsigned char *)fixed))
                fixed = NULL;
        }
        /* the placeholder is the engine's empty clip copied under the missing name: it takes the found clip's header
         * (88 bytes, the name kept), so every set the game fills by that name later plays it too */
        if (fixed && fixed != parts && _stricmp(have, "void")) {
            __try {
                memcpy((unsigned char *)parts + 4, (const unsigned char *)fixed + 4, 0x58 - 4);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                *entry = fixed;
            }
            {
                LONG at = InterlockedIncrement(&g_repaired);
                if (at <= MAX_REPAIRED)
                    g_repaired_clips[at - 1] = parts;
                if (at <= 32)
                    out(BRAND_LOG_PREFIX "%s missing, plays %s\n", have, clip_name(fixed));
            }
            idle |= slot == 1;
        }
    }
    return idle;
}

/* runs on the game thread before sub_556760 plays a slot */
/* the view model and weapon the clip player was last called with (the local player's: only its view model has an
 * anim set), for cx_inspect */
static volatile int g_last_vm = -1, g_last_weapon;

static void __cdecl before_play(int view_model, int weapon, int slot)
{
    struct swap *s;
    void **entry, *parts, *quick;
    int style;
    g_last_vm = view_model;
    g_last_weapon = weapon;
    g_inspecting = 0; /* the game (or cx_inspect itself, which sets it again after) plays another clip */
    __try {
        unsigned key = *(volatile unsigned *)A(VA_VM_TABLE_KEY);
        uintptr_t info = (((volatile unsigned *)A(VA_VM_TABLE))[key] ^ VM_XOR) + 24u * (unsigned)view_model;
        unsigned char **pp = *(unsigned char ***)(info + 4);
        if (pp && *pp) {
            repair_set(*pp);
            /* an idle that was a placeholder: the arms keep the empty pose until a clip restarts them (a shot did);
             * the frame hook plays the idle again, unblended, a moment later */
            if (slot == 1 && !g_replaying && is_repaired(*(void **)(*pp + 8 + 8 * 1)))
                g_replay_at = GetTickCount() + 300;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    if (!g_style)
        return;
    if (g_fix) {
        if (*(int *)(g_fix + DVAR_VALUE) == 0) {
            if (g_fix_n)
                restore_fixes();
        } else if (slot >= 9 && slot <= 12) {
            __try {
                unsigned key = *(volatile unsigned *)A(VA_VM_TABLE_KEY);
                uintptr_t info = (((volatile unsigned *)A(VA_VM_TABLE))[key] ^ VM_XOR) + 24u * (unsigned)view_model;
                fix_reload_family(**(unsigned char ***)(info + 4), slot);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
            }
        }
    }
    style = *(int *)(g_style + DVAR_VALUE);
    if (style != 1) {
        if (g_swap_n)
            restore_all();
        return;
    }
    if (slot != SLOT_QUICK_RAISE && slot != SLOT_QUICK_DROP)
        return;
    __try {
        unsigned key = *(volatile unsigned *)A(VA_VM_TABLE_KEY);
        uintptr_t info = (((volatile unsigned *)A(VA_VM_TABLE))[key] ^ VM_XOR) + 24u * (unsigned)view_model;
        unsigned char *anims = **(unsigned char ***)(info + 4);
        entry = (void **)(anims + 8 + 8 * slot);
        parts = *entry;
        if (!parts)
            return;
        s = swap_find(entry);
        if (s && parts == s->quick)
            return; /* already the quick clip */
        quick = quick_clip(parts);
        if (!quick || g_swap_n == MAX_SWAPS)
            return;
        if (!s)
            s = &g_swaps[g_swap_n++];
        s->entry = entry;
        s->orig = parts;
        s->quick = quick;
        *entry = quick;
        InterlockedIncrement(&g_substituted);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

static __declspec(naked) void play_slot_detour(void)
{
    __asm {
        pushad
        pushfd
        push dword ptr [esp + 44]  /* slot   (36 saved + return address + weapon) */
        push dword ptr [esp + 44]  /* weapon */
        push eax                   /* view model */
        call before_play
        add esp, 12
        popfd
        popad
        push ebp
        mov ebp, esp
        sub esp, 18h
        jmp dword ptr [g_resume]
    }
}

static int install_detour(void)
{
    unsigned char *p = (unsigned char *)A(VA_PLAY_SLOT);
    unsigned char code[6];
    DWORD old;
    if (memcmp(p, g_prologue, sizeof g_prologue) != 0)
        return 0;
    g_resume = A(VA_PLAY_SLOT) + sizeof g_prologue;
    code[0] = 0xE9;
    *(int *)(code + 1) = (int)((uintptr_t)play_slot_detour - ((uintptr_t)p + 5));
    code[5] = 0x90;
    if (!VirtualProtect(p, sizeof code, PAGE_EXECUTE_READWRITE, &old))
        return 0;
    memcpy(p, code, sizeof code);
    VirtualProtect(p, sizeof code, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, sizeof code);
    return 1;
}

/* every placeholder clip of the asset database that a clip with one middle word less can stand for (repair_set, for
 * the clips no anim set holds yet): a view model built while its idle was still the placeholder kept the empty pose
 * until its first shot. Run on the game thread (a console command), after zones load. Returns how many. */
int weapon_anims_repair_db(void)
{
    const unsigned *buckets = (const unsigned *)A(VA_DB_BUCKETS);
    const unsigned *entries = db_entries();
    unsigned b, i, guard;
    int fixed = 0;
    static unsigned char set[8 + 8 * REPAIR_SLOTS]; /* only slot 1 is ever filled */
    for (b = 0; b < DB_HASH_SIZE; b++)
        for (i = buckets[b], guard = 0; i && guard < 4096; i = entries[7 * i + 5], guard++) {
            const unsigned *e = &entries[7 * i];
            const unsigned char *parts = (const unsigned char *)e[2];
            if (e[0] != ASSET_XANIM || !parts)
                continue;
            __try {
                if (usable_clip(parts))
                    continue;
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                continue;
            }
            /* repair_set takes a set: a one-clip set in slot 1 */
            *(const void **)(set + 8 + 8) = parts;
            __try {
                if (repair_set(set) || usable_clip(parts))
                    fixed++;
            } __except (EXCEPTION_EXECUTE_HANDLER) {
            }
        }
    return fixed;
}

/* timescale guard (50 ms): back in the lobby, style 0 and forget the anim sets of the last map */
void weapon_anims_keep(void)
{
    static int was_connected;
    int state;
    if (g_installed <= 0)
        return;
    __try {
        state = *(volatile int *)A(VA_CONNSTATE);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return;
    }
    if (state > 0) {
        was_connected = 1;
        inspect_watch();
    } else if (was_connected) {
        was_connected = 0;
        *(int *)(g_style + DVAR_VALUE) = *(int *)(g_style + DVAR_LATCHED) = 0;
        if (g_fix)
            *(int *)(g_fix + DVAR_VALUE) = *(int *)(g_fix + DVAR_LATCHED) = 1;
        g_swap_n = 0;
        g_fix_n = 0;
        g_lookup_n = 0;
    }
}

/* cx_swapstyle            show the style and the clips replaced
 * cx_swapstyle install    register bg_weaponSwapStyle and hook the clip player (queued once at start, so that it
 *                         runs on the game thread: Dvar_Register* keeps state in the caller's TLS) */
static void __cdecl cmd_cx_swapstyle(void)
{
    int i;
    if (Cmd_Argc() >= 2 && !strcmp(Cmd_Argv(1), "install")) {
        typedef unsigned char *(__cdecl *reg_int_t)(const char *, int, int, int, int, const char *);
        if (g_installed)
            return;
        g_style = ((reg_int_t)A(VA_DVAR_REG_INT))("bg_weaponSwapStyle", 0, 0, 1, 0,
                                                  "Weapon swap clips: 0 QA, 1 IW4 quick drop/raise (set by the server)");
        g_fix = ((reg_int_t)A(VA_DVAR_REG_INT))("bg_weaponAnimFix", 1, 0, 1, 0,
                                                "Staged reloads keep one clip family: 1 on, 0 stock QA (set by the server)");
        if (!g_style || !install_detour()) {
            g_installed = -1;
            out(BRAND_LOG_PREFIX "weapon swap style not installed (dvar or clip player not recognised)\n");
            return;
        }
        g_installed = 1;
        load_bundle("iw4_quick_xanims.bin");
        if (load_bundle("r1_xanims_319.bin")) {
            if (!install_dispatch_hook())
                out(BRAND_LOG_PREFIX "inspect off (view-weapon anim dispatcher not recognised)\n");
            else if (!install_inspect_key())
                out(BRAND_LOG_PREFIX "inspect key not hooked (bind handler not recognised); use cx_inspect\n");
        }
        out(BRAND_LOG_PREFIX "weapon swap style ready (bg_weaponSwapStyle)\n");
        return;
    }
    if (g_installed <= 0) {
        out("cx_swapstyle: not installed\n");
        return;
    }
    if (Cmd_Argc() >= 2 && !strcmp(Cmd_Argv(1), "reloads")) {
        reload_report();
        return;
    }
    out("bg_weaponSwapStyle %d (0 QA, 1 IW4 quick drop/raise); %ld quick clips put in, %d slots replaced now\n",
        *(int *)(g_style + DVAR_VALUE), g_substituted, g_swap_n);
    out("bg_weaponAnimFix %d; %ld reload clips made one family, %d slots replaced now\n",
        g_fix ? *(int *)(g_fix + DVAR_VALUE) : -1, g_fixed, g_fix_n);
    for (i = 0; i < g_fix_n; i++)
        __try {
            out("  %s -> %s\n", *(const char *const *)g_fixes[i].orig, *(const char *const *)g_fixes[i].quick);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    for (i = 0; i < g_swap_n; i++)
        __try {
            out("  %s -> %s\n", *(const char *const *)g_swaps[i].orig, *(const char *const *)g_swaps[i].quick);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
}

/* ---- cx_inspect: play the held gun's inspect clip (test) ----
 * QA ships no inspect clips for its guns (one unused viewmodel_m4a1tech_inspect); 3.19.26.22 has them per gun
 * (viewmodel_cheytac_inspect ...). r1_xanims_319.bin brings them in as built clips. cx_inspect takes the held gun's
 * idle clip name, "viewmodel_<gun>_idle" -> "viewmodel_<gun>_inspect", puts that clip (bundle first, else a zone's
 * loaded clip) into view-model slot 50 and plays it. Slot 50 is weapon anim 0x29 in the dispatcher 0x557390 and has no
 * timing field (dword_CDD6E0[50] = -1), so the clip plays at its own rate. Client side only: other players do not see
 * it.
 *
 * Rules, as Modern Warfare Remastered plays an inspect: it starts only with the gun ready (weapon state 0, which also
 * rules out firing, reloading, raising, dropping and sprinting) and not aimed (fWeaponPosFrac 0); a press while one
 * plays does nothing; aiming down the sights ends it at once (the game draws no clip for ADS, so without this the
 * inspect kept playing in the scope); any clip the game plays itself (fire, reload, sprint, switch) ends it too.
 * Predicted player state = cg (0x1A19510[*0x7817BA8] ^ 0xFBB2C97A): weapState[0] at +620 (weapAnim +620, state
 * +636), weapCommon.fWeaponPosFrac +844 (the QA netfield table, tools\net\qa_netfields_aligned.json). */
#define SLOT_INSPECT 50
#define SLOT_IDLE 1
#define VA_CG_TABLE 0x1A19510u
#define VA_CG_KEY 0x7817BA8u
#define CG_XOR 0xFBB2C97Au
#define PS_WEAPON_STATE 636
#define PS_WEAPON_STATE_1 664   /* weapState[1].weaponState: the second hand of a dual-wielded gun */
#define PS_AKIMBO 864           /* 1 while dual wielding (sub_423B10) */
#define PS_WEAPON_POS_FRAC 844

static volatile DWORD g_inspect_until;  /* GetTickCount when it ends by itself */

/* The clip player 0x556760 may only run inside the cgame frame: it reads the viewed entity's client info through a
 * base pointer (0x7817B80) that is set only while cgame draws a frame, and from a console command it was null
 * ("EXCEPTION at 0x5569E1, fault addr 0x979F0" = 952 * client + 618016 from base 0, 2026-11-11). So cx_inspect only
 * asks; the view-weapon anim dispatcher 0x557390 (cdecl, called each frame from 0x55C5F0) is detoured at its entry
 * and plays or stops the inspect there, and checks the ADS / weapon-state rules every frame.
 *
 * Akimbo: a dual-wielded gun is two view models, the right gun's (clips viewmodel_deserteagle_idle_r ...) and the
 * left gun's (..._idle_l), each with its own anim set (seen live 2026-11-12, Desert Eagle Gold akimbo: vm 0 and
 * vm 1). 3.19 inspects them with a clip per hand, viewmodel_<gun>_akimbo_inspect_r / _l; both are put in slot 50 of
 * their own view model and played together. A hand without its clip (the G18 has only _r) keeps its idle. */
#define VA_ANIM_DISPATCH 0x557390u
static const unsigned char g_dispatch_prologue[6] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x2C};
static uintptr_t g_dispatch_resume;     /* VA_ANIM_DISPATCH + 6 */
#define INSPECT_HANDS 2
static struct {
    volatile LONG play, stop;
    int weapon, forced, hands;
    int vm[INSPECT_HANDS];
    unsigned char *anims[INSPECT_HANDS];
    void *clip[INSPECT_HANDS];
    char name[INSPECT_HANDS][160];
} g_req;
static int g_inspect_vm[INSPECT_HANDS] = {-1, -1}, g_inspect_hands;

/* 1 and the values when the predicted player state can be read; state is the busier hand's when akimbo */
static int weapon_ready(int *state, float *ads)
{
    __try {
        uintptr_t cg = ((volatile unsigned *)A(VA_CG_TABLE))[*(volatile unsigned *)A(VA_CG_KEY)] ^ CG_XOR;
        *state = *(volatile int *)(cg + PS_WEAPON_STATE);
        if (*(volatile int *)(cg + PS_AKIMBO) == 1 && *state == 0)
            *state = *(volatile int *)(cg + PS_WEAPON_STATE_1);
        *ads = *(volatile float *)(cg + PS_WEAPON_POS_FRAC);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

static int inspect_playing(void)
{
    return g_inspecting && (LONG)(g_inspect_until - GetTickCount()) > 0;
}

/* called from weapon_anims_keep (50 ms); the frame hook below does the checking now */
static void inspect_watch(void)
{
}

static void play_slot(int view_model, int weapon, int slot, float blend)
{
    uintptr_t fn = A(VA_PLAY_SLOT);
    __asm {
        push blend
        push slot
        push weapon
        mov eax, view_model
        call fn
        add esp, 12
    }
}

static unsigned char *vm_anims(int vm)
{
    __try {
        unsigned key = *(volatile unsigned *)A(VA_VM_TABLE_KEY);
        uintptr_t info = (((volatile unsigned *)A(VA_VM_TABLE))[key] ^ VM_XOR) + 24u * (unsigned)vm;
        unsigned char **pp = *(unsigned char ***)(info + 4);
        return pp ? *pp : NULL;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return NULL;
    }
}

static const char *vm_idle(int vm)
{
    unsigned char *anims = vm >= 0 ? vm_anims(vm) : NULL;
    __try {
        return anims ? clip_name(*(void **)(anims + 8 + 8 * SLOT_IDLE)) : NULL;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return NULL;
    }
}

/* The hand an idle clip belongs to: 'r' or 'l' for "..._idle_r", "..._idle_l", "..._R_idle", "..._l_idle" (QA's
 * akimbo sets name it both ways), 0 for a one-handed "..._idle", -1 for no idle. base gets the name without the
 * idle part. */
static int idle_hand(const char *idle, char *base, size_t n)
{
    size_t len = idle ? strlen(idle) : 0;
    int hand = 0;
    if (len > 7 && !_strnicmp(idle + len - 7, "_idle_", 6) && strchr("lLrR", idle[len - 1])) {
        hand = tolower((unsigned char)idle[len - 1]);
        len -= 7;
    } else if (len > 7 && !_stricmp(idle + len - 5, "_idle") && idle[len - 7] == '_' &&
               strchr("lLrR", idle[len - 6])) {
        hand = tolower((unsigned char)idle[len - 6]);
        len -= 7;
    } else if (len > 5 && !_stricmp(idle + len - 5, "_idle")) {
        len -= 5;
    } else {
        return -1;
    }
    if (len >= n)
        return -1;
    memcpy(base, idle, len);
    base[len] = 0;
    return hand;
}

/* a loaded or bundled clip with frames and bones, else NULL */
static void *usable_named_clip(const char *name)
{
    void *clip = bundle_clip(name);
    if (!clip)
        clip = loaded_xanim(name);
    return clip && usable_clip((const unsigned char *)clip) ? clip : NULL;
}

/* The inspect clip for one view model's idle, NULL when the client has none. "viewmodel_cheytac_idle" ->
 * viewmodel_cheytac_inspect; "viewmodel_deserteagle_idle_r" -> viewmodel_deserteagle_akimbo_inspect_r, else
 * ..._inspect_r ("viewmodel_g18_akimbo_idle_r" -> viewmodel_g18_akimbo_inspect_r). */
static void *inspect_clip_for(const char *idle, char *name, size_t n)
{
    char base[160];
    int hand = idle_hand(idle, base, sizeof base);
    void *clip;
    if (hand < 0)
        return NULL;
    if (!hand) {
        _snprintf(name, n, "%s_inspect", base);
        name[n - 1] = 0;
        return usable_named_clip(name);
    }
    if (!strstr(base, "akimbo")) {
        _snprintf(name, n, "%s_akimbo_inspect_%c", base, hand);
        name[n - 1] = 0;
        if ((clip = usable_named_clip(name)))
            return clip;
    }
    _snprintf(name, n, "%s_inspect_%c", base, hand);
    name[n - 1] = 0;
    if ((clip = usable_named_clip(name)))
        return clip;
    {
        /* Akimbo guns 3.19 has no akimbo inspect for may borrow a close relative's (same hand rig, bones by
         * name): the sport pistol the 1911's. Not the .44 Magnum: the Desert Eagle's clip moves a bone the
         * revolver's cylinder hangs on, and the cylinder flew out of the frame (seen 2026-11-12). */
        static const char *const borrow[][2] = {{"viewmodel_sportpistol", "viewmodel_fa1911ncm"}};
        size_t i;
        for (i = 0; i < sizeof borrow / sizeof borrow[0]; i++)
            if (!_stricmp(base, borrow[i][0])) {
                _snprintf(name, n, "%s_akimbo_inspect_%c", borrow[i][1], hand);
                name[n - 1] = 0;
                return usable_named_clip(name);
            }
    }
    return NULL;
}

/* cx_inspect          inspect the held gun (MWR rules above), both guns when akimbo; quiet when a rule says no
 * cx_inspect <clip>   play that clip in the inspect slot of the last view model, rules ignored (testing)
 * cx_inspect stop     end the inspect now
 * cx_inspect state    the weapon state and ADS fraction the rules read */
static void __cdecl cmd_cx_inspect(void)
{
    char name[160];
    const char *idle;
    int vm = g_last_vm, weapon = g_last_weapon, state = -1, forced = 0, h, other = -1;
    float ads = -1.0f;
    if (Cmd_Argc() >= 2 && !strcmp(Cmd_Argv(1), "state")) {
        weapon_ready(&state, &ads);
        out("cx_inspect: weapon state %d, ADS %.2f, inspecting %d (%ld ms left), view models %d %d\n", state, ads,
            inspect_playing(), inspect_playing() ? (long)(g_inspect_until - GetTickCount()) : 0L, g_inspect_vm[0],
            g_inspect_vm[1]);
        return;
    }
    if (Cmd_Argc() >= 2 && !strcmp(Cmd_Argv(1), "stop")) {
        if (inspect_playing())
            g_req.stop = 1;
        return;
    }
    if (g_installed <= 0 || vm < 0) {
        out("cx_inspect: no weapon clip played yet (join a match and raise a gun)\n");
        return;
    }
    forced = Cmd_Argc() >= 2;
    if (g_req.play)
        return; /* one already asked for, played on the next frame */
    if (!forced) {
        if (inspect_playing())
            return; /* one at a time: a press while it plays does nothing */
        if (!weapon_ready(&state, &ads) || state != 0 || ads > 0.0f)
            return; /* not ready, or aimed */
    }
    memset(g_req.clip, 0, sizeof g_req.clip);
    g_req.hands = 0;
    if (forced) {
        _snprintf(name, sizeof name - 1, "%s", Cmd_Argv(1));
        name[sizeof name - 1] = 0;
        if (!(g_req.clip[0] = usable_named_clip(name))) {
            out("cx_inspect: %s is not loaded (add it to r1_xanims_319.bin)\n", name);
            return;
        }
        g_req.vm[0] = vm;
        g_req.anims[0] = vm_anims(vm);
        strcpy(g_req.name[0], name);
        g_req.hands = g_req.anims[0] ? 1 : 0;
    } else {
        char base[160];
        int hand;
        /* the clip player's last view model and, for an akimbo gun, its partner (the other hand's set) */
        idle = vm_idle(vm);
        if (!idle) {
            out("cx_inspect: no anim set for view model %d\n", vm);
            return;
        }
        hand = idle_hand(idle, base, sizeof base);
        if (hand > 0) {
            int cand[2], c;
            cand[0] = vm ^ 1;
            cand[1] = vm + 1;
            for (c = 0; c < 2 && other < 0; c++) {
                char obase[160];
                const char *oidle = cand[c] >= 0 && cand[c] != vm ? vm_idle(cand[c]) : NULL;
                int ohand = oidle ? idle_hand(oidle, obase, sizeof obase) : -1;
                if (ohand > 0 && ohand != hand && !_stricmp(obase, base))
                    other = cand[c];
            }
        }
        for (h = 0; h < INSPECT_HANDS; h++) {
            int v = h ? other : vm;
            void *clip;
            if (v < 0 || !(idle = vm_idle(v)))
                continue;
            if (!(clip = inspect_clip_for(idle, name, sizeof name)))
                continue;
            g_req.vm[g_req.hands] = v;
            g_req.anims[g_req.hands] = vm_anims(v);
            g_req.clip[g_req.hands] = clip;
            strcpy(g_req.name[g_req.hands], name);
            if (g_req.anims[g_req.hands])
                g_req.hands++;
        }
        if (!g_req.hands) {
            static char last_missing[160];
            idle = vm_idle(vm);
            if (strcmp(last_missing, idle ? idle : "")) /* once per gun, not once per press */
                out("cx_inspect: no inspect clip for %s (add it to r1_xanims_319.bin)\n", idle ? idle : "none");
            _snprintf(last_missing, sizeof last_missing - 1, "%s", idle ? idle : "");
            return;
        }
    }
    g_req.weapon = weapon;
    g_req.forced = forced;
    g_req.stop = 0;
    g_req.play = 1; /* played by the frame hook */
}

static void stop_inspect(void)
{
    int h;
    g_inspecting = 0;
    for (h = 0; h < g_inspect_hands; h++)
        __try {
            if (g_inspect_vm[h] >= 0)
                play_slot(g_inspect_vm[h], g_last_weapon, SLOT_IDLE, 0.1f);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
}

/* every view model's clip set, repaired once (repair_set) the first frame it is there: a spawned gun's idle starts
 * before any clip goes through the clip player, and it stayed the placeholder until the first fire or reload */
#define REPAIR_VMS 2048
static const void *g_repair_pp[REPAIR_VMS], *g_repair_seen[REPAIR_VMS];
static unsigned char g_repair_pp_ok[REPAIR_VMS];

/* committed, readable memory: the table's unused entries hold leftovers that are not pointers, and each fault would
 * be logged; a pointer is checked once, when it changes */
static int readable(const void *p, size_t n)
{
    MEMORY_BASIC_INFORMATION mbi;
    if ((uintptr_t)p < 0x10000u || !VirtualQuery(p, &mbi, sizeof mbi) || mbi.State != MEM_COMMIT ||
        (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) || !mbi.Protect)
        return 0;
    return (uintptr_t)p + n <= (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
}

static void repair_new_sets(void)
{
    uintptr_t base;
    int vm;
    __try {
        base = ((volatile unsigned *)A(VA_VM_TABLE))[*(volatile unsigned *)A(VA_VM_TABLE_KEY)] ^ VM_XOR;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return;
    }
    if (!readable((const void *)base, 24u * REPAIR_VMS))
        return;
    for (vm = 0; vm < REPAIR_VMS; vm++) {
        unsigned char **pp = *(unsigned char ***)(base + 24u * (unsigned)vm + 4), *anims;
        if (pp != g_repair_pp[vm]) {
            g_repair_pp[vm] = pp;
            g_repair_pp_ok[vm] = (unsigned char)readable(pp, sizeof *pp);
            g_repair_seen[vm] = NULL;
        }
        if (!g_repair_pp_ok[vm])
            continue;
        /* the memory behind a pointer seen readable can be freed while the pointer stays (a map change): the game
         * died here on such a read (2026-11-14); a faulting slot is skipped until its pointer changes. Such a fault is
         * expected (it came up during inspects in the 607-gun sweep) and is kept out of the crash log. */
        g_fault_expected_tid = GetCurrentThreadId();
        __try {
            anims = *pp;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            anims = NULL;
            g_repair_pp_ok[vm] = 0;
        }
        g_fault_expected_tid = 0;
        if (!g_repair_pp_ok[vm])
            continue;
        if (anims == g_repair_seen[vm])
            continue;
        g_repair_seen[vm] = anims;
        if (readable(anims, 8 + 8 * REPAIR_SLOTS))
            __try {
                repair_set(anims);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
            }
    }
}

/* inside the cgame frame, before the view weapon's anims are dispatched */
static void __cdecl on_dispatch(void)
{
    int state, ok, h;
    float ads;
    {
        LONG before = g_repaired;
        repair_new_sets();
        if (g_repaired != before && !g_replay_at)
            g_replay_at = GetTickCount() + 300;
    }
    /* a view model built on placeholder clips keeps their empty pose until a clip restarts it (a shot did): its raise
     * is played again once the gun is idle (tried for 3 s) */
    if (g_replay_at && (LONG)(GetTickCount() - g_replay_at) >= 0) {
        static int tries;
        int ready = weapon_ready(&state, &ads);
        if (g_last_vm >= 0 && ready && state == 0 && !inspect_playing()) {
            g_replay_at = 0;
            tries = 0;
            g_replaying = 1;
            __try {
                play_slot(g_last_vm, g_last_weapon, 16, 0.0f); /* the raise, which ends in the idle */
            } __except (EXCEPTION_EXECUTE_HANDLER) {
            }
            g_replaying = 0;
        } else if (++tries < 10) {
            g_replay_at = GetTickCount() + 300;
        } else {
            g_replay_at = 0;
            tries = 0;
        }
    }
    if (g_req.play) {
        DWORD longest = 0;
        g_req.play = 0;
        ok = weapon_ready(&state, &ads);
        if (!g_req.forced && (!ok || state != 0 || ads > 0.0f))
            return; /* the gun changed between the press and this frame */
        g_inspect_hands = 0;
        for (h = 0; h < g_req.hands; h++) {
            const unsigned char *parts = (const unsigned char *)g_req.clip[h];
            float rate = *(const float *)(parts + 40); /* XAnimParts framerate */
            DWORD ms = rate > 1.0f ? (DWORD)(1000.0f * (float)(*(const unsigned short *)(parts + 14)) / rate) : 3000;
            __try {
                *(void **)(g_req.anims[h] + 8 + 8 * SLOT_INSPECT) = g_req.clip[h];
                play_slot(g_req.vm[h], g_req.weapon, SLOT_INSPECT, 0.2f);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                out("cx_inspect: playing %s failed\n", g_req.name[h]);
                continue;
            }
            g_inspect_vm[g_inspect_hands++] = g_req.vm[h];
            if (ms > longest)
                longest = ms;
            if (g_req.forced || g_req.hands > 1)
                out("cx_inspect: %s (%u frames) on view model %d, weapon %d\n", g_req.name[h],
                    *(const unsigned short *)(parts + 14), g_req.vm[h], g_req.weapon);
        }
        if (!g_inspect_hands)
            return;
        /* after the plays: the clip player's detour clears g_inspecting for every clip, ours included */
        g_inspect_until = GetTickCount() + longest;
        g_inspecting = 1;
        return;
    }
    if (!inspect_playing())
        return;
    if (g_req.stop || (weapon_ready(&state, &ads) && (ads > 0.0f || state != 0))) {
        g_req.stop = 0;
        stop_inspect();
    }
}

static __declspec(naked) void dispatch_detour(void)
{
    __asm {
        pushad
        pushfd
        call on_dispatch
        popfd
        popad
        push ebp
        mov ebp, esp
        sub esp, 2Ch
        jmp dword ptr [g_dispatch_resume]
    }
}

static int install_dispatch_hook(void)
{
    unsigned char *p = (unsigned char *)A(VA_ANIM_DISPATCH);
    unsigned char code[6];
    DWORD old;
    if (memcmp(p, g_dispatch_prologue, sizeof g_dispatch_prologue) != 0)
        return 0;
    g_dispatch_resume = A(VA_ANIM_DISPATCH) + sizeof g_dispatch_prologue;
    code[0] = 0xE9;
    *(int *)(code + 1) = (int)((uintptr_t)dispatch_detour - ((uintptr_t)p + 5));
    code[5] = 0x90;
    if (!VirtualProtect(p, sizeof code, PAGE_EXECUTE_READWRITE, &old))
        return 0;
    memcpy(p, code, sizeof code);
    VirtualProtect(p, sizeof code, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, sizeof code);
    return 1;
}

/* ---- QA's own inspect key ----
 * A key bound to +inspectWeapon (bind table 0xCE1CC0, index 73 down / 74 up) goes to the bind-action handler 0x460870
 * (cdecl: action, key; ecx = local client), which only presses a key button (case 73: 0x45E890). QA has nothing behind
 * that button for its guns, so a press showed nothing. The handler's entry is detoured: a 73 queues cx_inspect. The
 * first 11 bytes (push ebp; mov ebp, esp; push ecx; cmp byte ptr [connected flag], 0) run in a trampoline that jumps
 * back to +11; the cmp is last there because the handler's jz after it uses its flags. */
#define VA_BIND_ACTION 0x460870u
#define BIND_INSPECT_DOWN 73

static const unsigned char g_bind_prologue[5] = {0x55, 0x8B, 0xEC, 0x51, 0x80};
static unsigned char *g_bind_tramp;
static volatile LONG g_inspect_presses;

/* 1 = the action is ours and the game's handler is skipped. The inspect key's own button (kbutton at
 * 0x1A27250 + 680 * client + 640) becomes usercmd button 0x1000000 (CL_CmdButtons 0x45F660), which the QA client's
 * prediction and r1-server (C1 game logic, where the bit means something else) both acted on: a press from the key
 * misbehaved where cx_inspect from the console did not (2026-11-11). So the key's press and release never reach the
 * game; only cx_inspect runs. */
static int __cdecl on_bind_action(int action)
{
    if (action == BIND_INSPECT_DOWN) {
        InterlockedIncrement(&g_inspect_presses);
        Cbuf_AddText("cx_inspect\n");
        return 1;
    }
    return action == BIND_INSPECT_DOWN + 1;
}

static __declspec(naked) void bind_action_detour(void)
{
    __asm {
        pushad
        pushfd
        push dword ptr [esp + 40]  /* action (36 saved + return address) */
        call on_bind_action
        add esp, 4
        test eax, eax
        jnz swallow
        popfd
        popad
        jmp dword ptr [g_bind_tramp]
    swallow:
        popfd
        popad
        xor eax, eax
        ret                        /* cdecl: the caller removes its arguments */
    }
}

static int install_inspect_key(void)
{
    unsigned char *p = (unsigned char *)A(VA_BIND_ACTION);
    unsigned char code[11];
    DWORD old;
    int i;
    if (memcmp(p, g_bind_prologue, sizeof g_bind_prologue) != 0 || p[5] != 0x3D || p[10] != 0x00)
        return 0;
    g_bind_tramp = (unsigned char *)VirtualAlloc(NULL, 32, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!g_bind_tramp)
        return 0;
    memcpy(g_bind_tramp, p, 11);                              /* the cmp keeps its (already relocated) address */
    g_bind_tramp[11] = 0xE9;
    *(int *)(g_bind_tramp + 12) = (int)((uintptr_t)(p + 11) - ((uintptr_t)g_bind_tramp + 16));
    if (!VirtualProtect(g_bind_tramp, 32, PAGE_EXECUTE_READ, &old))
        return 0;
    FlushInstructionCache(GetCurrentProcess(), g_bind_tramp, 16);
    code[0] = 0xE9;
    *(int *)(code + 1) = (int)((uintptr_t)bind_action_detour - ((uintptr_t)p + 5));
    for (i = 5; i < 11; i++)
        code[i] = 0x90;
    if (!VirtualProtect(p, sizeof code, PAGE_EXECUTE_READWRITE, &old))
        return 0;
    memcpy(p, code, sizeof code);
    VirtualProtect(p, sizeof code, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, sizeof code);
    return 1;
}

/* cx_action <name|index>   run one bind action as a key would (weapnext, weapprev, weapalt, toggleads, ...)
 * Most of QA's key actions are not console commands: a key's binding is an index into the name table 0xCE1CC0
 * (99 entries) that the handler 0x460870 (cdecl action, key; ecx = local client) switches on, so "weapnext" typed
 * in the console does nothing. This calls the handler with the action, key 0, local client 0: the tests use it to
 * switch weapons without a keyboard. "+" actions press their button and "-" ones release it. */
#define VA_BIND_NAMES 0xCE1CC0u
#define BIND_NAME_COUNT 99

static void __cdecl cmd_cx_action(void)
{
    const char *want = Cmd_Argc() >= 2 ? Cmd_Argv(1) : "";
    uintptr_t fn = A(VA_BIND_ACTION);
    int action = -1, i;
    if (*want >= '0' && *want <= '9') {
        action = atoi(want);
    } else {
        __try {
            for (i = 1; i < BIND_NAME_COUNT && action < 0; i++) {
                const char *n = ((const char *const *)A(VA_BIND_NAMES))[i];
                if (n && !_stricmp(n, want))
                    action = i;
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
    if (action <= 0 || action >= BIND_NAME_COUNT) {
        out("cx_action <name|index>: a key action (weapnext, weapprev, weapalt, toggleads, +reload, ...)\n");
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
        out("cx_action: action %d faulted\n", action);
    }
}

void weapon_anims_register(void)
{
    command_add("cx_swapstyle", cmd_cx_swapstyle);
    command_add("cx_inspect", cmd_cx_inspect);
    command_add("cx_action", cmd_cx_action);
}

void weapon_anims_start(void)
{
    Cbuf_AddText("cx_swapstyle install\n");
}
