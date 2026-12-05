/* ---- unlock every item ----
 * Item ownership goes through sub_695BC0 (item info: out[4] = owned). An id the inventory has no record for falls
 * through to sub_695A10(esi = id): true for the onboarding character or for ids in the 24-entry entitlement table
 * (the free starter items). Making it true for every positive id marks the whole item table as owned with unlimited
 * quantity; ids on the hidden list (0xC8031D0) are still refused first. Replaced by `test esi,esi / setg al / ret`.
 * On by default; r1-mod_nounlock.txt next to the DLL starts with it off. */
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"

/* QA sub_695A10 and the 3.19 sub_5E3550 (item info 0x5E3760, called from 0x5E37B7) are the same function: usercall
 * esi = id, al = result, id == onboardCharacterID or an entitlement. The patch is the same on both builds. */
#define VA_ITEM_FREE      0x695A10u
#define VA319_ITEM_FREE   0x5E3550u
static const unsigned char g_free_orig_qa[6] = {0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8};
static const unsigned char g_free_orig_319[6] = {0x51, 0x6A, 0x00, 0x68, 0x84, 0x3B};
static const unsigned char g_free_patch[6] = {0x85, 0xF6, 0x0F, 0x9F, 0xC0, 0xC3};
static volatile LONG g_unlock_on;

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

/* cx_unlock [0|1]   all items owned (default on) */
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
