/* ---- unlock every item + full 3.19 menu visibility ----
 * Item ownership goes through sub_695BC0 (QA) / sub_5E3760 (3.19) (item info: out[4] = owned). An id the inventory
 * has no record for falls through to sub_695A10 / sub_5E3550 (esi = id): true for the onboarding character or for
 * ids in the 24-entry entitlement table (the free starter items). Making it true for every positive id marks the
 * whole item table as owned with unlimited quantity (`test esi,esi / setg al / ret`).
 *
 * On retail 3.19, two additional gates hide valid owned items from Create-a-Class / Armory / Store menus:
 *   - sub_5E66F0 (usercall al(ecx, edi=filterType, esi=itemId)): refuses items whose CSV `offer` flag is 0
 *     (*(item+32)&1 == 0), items with no cooked product table entry (sub_80CAD0 == 0, e.g. supply-drop / event
 *     exclusives), and ids on dword_C9113CC.
 *   - sm_isAvailableForSale_5E5D20 (__cdecl char(ProductObj*, itemId, listType)): refuses supply-drop / special
 *     product items (sub_8111F0) when no live SKU is active and hides bHideFromMarket / !isAvailableForSale items.
 * When unlock-all is active on 3.19, both gates allow every valid resolvable item in mp/coMarketplaceItems.csv
 * (still blocking sentinel ids 15400/20000 and the 7 unspawnable placeholder rows in UNRESOLVABLE_ITEMS).
 *
 * On by default; r1-mod_nounlock.txt next to the DLL starts with it off. */
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"

/* QA sub_695A10 and the 3.19 sub_5E3550 (item info 0x5E3760, called from 0x5E37B7) are the same function: usercall
 * esi = id, al = result, id == onboardCharacterID or an entitlement. The patch is the same on both builds. */
#define VA_ITEM_FREE      0x695A10u
#define VA319_ITEM_FREE   0x5E3550u
#define VA319_ITEM_LOOKUP 0x660C90u /* usercall eax(ax = item_id): pointer to 40-byte item entry or 0 */
#define VA319_ITEM_VIS    0x5E66F0u /* usercall al(ecx, edi = filterType, esi = itemId) */
#define VA319_ITEM_AVAIL  0x5E5D20u /* cdecl char(ProductObj*, itemId, listType) */

static const unsigned char g_free_orig_qa[6] = {0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8};
static const unsigned char g_free_orig_319[6] = {0x51, 0x6A, 0x00, 0x68, 0x84, 0x3B};
static const unsigned char g_free_patch[6] = {0x85, 0xF6, 0x0F, 0x9F, 0xC0, 0xC3};

static const unsigned char g_vis_orig_319[7] = {0x51, 0x8B, 0x0D, 0xD4, 0x13, 0x91, 0x0C};
static const unsigned char g_avail_orig_319[6] = {0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8};

static volatile LONG g_unlock_on;

/* Catalogue rows verified to have no spawnable WeaponDef / asset in retail 3.19 zones
 * (kept in sync with backend/local_auth/store319.py UNRESOLVABLE_ITEMS) plus engine sentinels. */
static int r1xo_is_blocked_item_319(int id)
{
    switch (id) {
    case 10068: /* spbcgunship_mp */
    case 10140: /* l86gunship_mp */
    case 10157: /* minigungunship_mp */
    case 15400: /* retail sentinel */
    case 20000: /* retail sentinel */
    case 60023: /* emo_UNUSED1 */
    case 60024: /* emo_UNUSED2 */
    case 60106: /* mortar_pro_mp */
    case 60115: /* dogs_pro_mp */
        return 1;
    default:
        return 0;
    }
}

static int r1xo_item_exists_319(int id)
{
    void *fn = (void *)A(VA319_ITEM_LOOKUP);
    int res = 0;
    if (id <= 0 || id > 0xFFFE || r1xo_is_blocked_item_319(id))
        return 0;
    __asm {
        mov eax, id
        call fn
        mov res, eax
    }
    return res != 0;
}

static int __cdecl r1xo_item_visible_319(int filter_type, int item_id)
{
    if ((unsigned)filter_type > 3u)
        return 0;
    return r1xo_item_exists_319(item_id);
}

static char __cdecl r1xo_item_avail_319(void *product_obj, int item_id, int list_type)
{
    (void)product_obj;
    (void)list_type;
    return (char)r1xo_item_exists_319(item_id);
}

static __declspec(naked) void r1xo_item_visible_319_tramp(void)
{
    __asm {
        push ecx
        push edx
        push esi
        push edi
        call r1xo_item_visible_319
        add esp, 8
        pop edx
        pop ecx
        ret
    }
}

static int patch_jmp_or_restore(unsigned va, const unsigned char *orig, size_t len, void *target, int on)
{
    unsigned char *p = (unsigned char *)A(va);
    unsigned char jmp[8];
    DWORD old;
    if (len < 5 || len > sizeof jmp)
        return 0;
    if (memcmp(p, orig, len) != 0 && p[0] != 0xE9)
        return 0;
    if (!VirtualProtect(p, len, PAGE_EXECUTE_READWRITE, &old))
        return 0;
    if (on) {
        memset(jmp, 0x90, len);
        jmp[0] = 0xE9;
        *(int *)(jmp + 1) = (int)((uintptr_t)target - ((uintptr_t)p + 5));
        memcpy(p, jmp, len);
    } else {
        memcpy(p, orig, len);
    }
    VirtualProtect(p, len, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, len);
    return 1;
}

static int set_unlock(int on)
{
    int is319 = g_engine && g_engine->build == BUILD_RETAIL_319;
    unsigned char *p = (unsigned char *)A(is319 ? VA319_ITEM_FREE : VA_ITEM_FREE);
    const unsigned char *orig = is319 ? g_free_orig_319 : g_free_orig_qa;
    const unsigned char *want = on ? g_free_patch : orig;
    const unsigned char *have = on ? orig : g_free_patch;
    DWORD old;
    if (memcmp(p, have, 6) != 0 && memcmp(p, want, 6) != 0)
        return 0; /* unknown code at this address: wrong build */
    if (!VirtualProtect(p, 6, PAGE_EXECUTE_READWRITE, &old))
        return 0;
    memcpy(p, want, 6);
    VirtualProtect(p, 6, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 6);
    if (is319) {
        int vis_ok = patch_jmp_or_restore(VA319_ITEM_VIS, g_vis_orig_319, sizeof g_vis_orig_319,
                                          (void *)r1xo_item_visible_319_tramp, on);
        int avail_ok = patch_jmp_or_restore(VA319_ITEM_AVAIL, g_avail_orig_319, sizeof g_avail_orig_319,
                                            (void *)r1xo_item_avail_319, on);
        if (!vis_ok || !avail_ok)
            out(BRAND_LOG_PREFIX "unlock-all 3.19 menu visibility hooks partial (vis=%d, avail=%d)\n",
                vis_ok, avail_ok);
    }
    g_unlock_on = on;
    return 1;
}

void unlock_startup(void)
{
    char noun[MAX_PATH];
    _snprintf(noun, sizeof noun, "%sr1-mod_nounlock.txt", g_dir);
    if (GetFileAttributesA(noun) == INVALID_FILE_ATTRIBUTES && !set_unlock(1))
        out(BRAND_LOG_PREFIX "ownership check not recognised, unlock-all not applied\n");
}

/* cx_unlock [0|1]   all items owned & visible in menus (default on) */
static void __cdecl cmd_cx_unlock(void)
{
    if (Cmd_Argc() >= 2 && !set_unlock(atoi(Cmd_Argv(1)) != 0))
        out("cx_unlock: unexpected code at the ownership check, not changed\n");
    out("unlock all items: %s\n", g_unlock_on ? "on" : "off");
}

void unlock_register(void)
{
    command_add("cx_unlock", cmd_cx_unlock);
}
