/* ---- disable_cef=1: disable the 3.19 client's embedded Chromium Embedded Framework (CEF 3.2623) ----
 * CoDOL 3.19 (build 1649370) initializes CEF 3.2623.1401 (Chromium 49) unconditionally in WinMain (0x77F8B8 ->
 * sub_437A80), allocates a 1200x1024 A8R8G8B8 GfxImage ("web_view_texture", dword_84AD6F4), creates a persistent
 * off-screen CefBrowser (dword_84AD6C8) backed by cef_process.exe, and can also spawn cef_process.exe directly on
 * FAQ/exit popups (sub_438460).
 *
 * When [r1-mod] disable_cef=1 in r1-mod.ini (or R1MOD_DISABLE_CEF=1 in the environment), this component stubs
 * CEF init, web_view_texture creation, and external popup spawning before WinMain reaches 0x77F8B8, guards the six
 * callers that dereference dword_84AD6C8 without a NULL check, and fixes a NULL dereference in Scaleform's
 * "web_view_texture" lookup (sub_7327E0 @ 0x7328ED: cmp [esi], eax -> test esi, esi) so Scaleform falls back to the
 * default texture cleanly. All other CEF callers (frame pump sub_437E30, OpenWebPageCustom sub_438060, input
 * forwarding sub_438530/4386C0/438880/4389B0, shutdown sub_4395C0) already check dword_84AD6C8 != 0.
 *
 * Off by default (disable_cef=0 preserves stock behavior). Runs in install_early_319() (DllMain on unpacked images,
 * LdrRegisterDllNotification on the packed retail exe). */
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"

struct cef_patch {
    unsigned va;
    const char *name;
    unsigned char len;
    unsigned char orig[5];
    unsigned char patch[5];
};

/* All addresses are IDA VAs for 3.19 build 1649370 (base 0x400000), rebased via A(). */
static const struct cef_patch g_patches_319[] = {
    /* sub_437A80 (cdecl, 0 args): CEF_Init -> xor eax, eax; ret */
    {0x437A80u, "CEF_Init", 3, {0x55, 0x8B, 0xEC}, {0x31, 0xC0, 0xC3}},
    /* sub_437DB0 (cdecl, 0 args): CEF_InitWebImage -> xor eax, eax; ret */
    {0x437DB0u, "CEF_InitWebImage", 3, {0x53, 0x56, 0xFF}, {0x31, 0xC0, 0xC3}},
    /* sub_438460 (usercall esi + 2 cdecl stack args): CEF_LaunchExternalPopup -> xor eax, eax; ret */
    {0x438460u, "CEF_LaunchExternalPopup", 3, {0x55, 0x8B, 0xEC}, {0x31, 0xC0, 0xC3}},
    /* sub_439360 (cdecl, 0 args): CEF_ResetBrowser / CloseCurrentWebPage -> xor eax, eax; ret */
    {0x439360u, "CEF_ResetBrowser", 3, {0x55, 0x8B, 0xEC}, {0x31, 0xC0, 0xC3}},
    /* sub_438C10 (usercall eax, 0 stack args): CEF_ImeCommitText -> xor eax, eax; ret */
    {0x438C10u, "CEF_ImeCommitText", 3, {0x55, 0x8B, 0xEC}, {0x31, 0xC0, 0xC3}},
    /* sub_438D30 (usercall eax, 0 stack args): CEF_ImeSetComposition -> xor eax, eax; ret */
    {0x438D30u, "CEF_ImeSetComposition", 3, {0x55, 0x8B, 0xEC}, {0x31, 0xC0, 0xC3}},
    /* sub_4392D0 (cdecl, 0 args): CEF_Reload -> xor eax, eax; ret */
    {0x4392D0u, "CEF_Reload", 3, {0xFF, 0x15, 0x64}, {0x31, 0xC0, 0xC3}},
    /* sub_439300 (cdecl, 0 args): CEF_GoBack -> xor eax, eax; ret */
    {0x439300u, "CEF_GoBack", 3, {0xFF, 0x15, 0x64}, {0x31, 0xC0, 0xC3}},
    /* sub_439330 (cdecl, 0 args): CEF_GoForward -> xor eax, eax; ret */
    {0x439330u, "CEF_GoForward", 3, {0xFF, 0x15, 0x64}, {0x31, 0xC0, 0xC3}},
    /* sub_5CC640 (__stdcall, 1 arg): AS_PreviousWebPage -> xor eax, eax; ret 4 */
    {0x5CC640u, "AS_PreviousWebPage", 5, {0xFF, 0x15, 0x64, 0x81, 0xCA}, {0x31, 0xC0, 0xC2, 0x04, 0x00}},
    /* sub_5CC670 (__stdcall, 1 arg): AS_NextWebPage -> xor eax, eax; ret 4 */
    {0x5CC670u, "AS_NextWebPage", 5, {0xFF, 0x15, 0x64, 0x81, 0xCA}, {0x31, 0xC0, 0xC2, 0x04, 0x00}},
    /* sub_5CC6A0 (__stdcall, 1 arg): AS_ReloadWebPage -> xor eax, eax; ret 4 */
    {0x5CC6A0u, "AS_ReloadWebPage", 5, {0xFF, 0x15, 0x64, 0x81, 0xCA}, {0x31, 0xC0, 0xC2, 0x04, 0x00}},
    /* sub_7327E0 @ 0x7328ED: cmp [esi], eax (39 06) -> test esi, esi (85 F6) so NULL web_view_texture falls back */
    {0x7328EDu, "Scaleform_WebViewTextureNullGuard", 2, {0x39, 0x06}, {0x85, 0xF6}},
};

#define CEF_PATCH_COUNT ((int)(sizeof g_patches_319 / sizeof g_patches_319[0]))

static int cef_disable_requested(void)
{
    char env[8] = {0};
    char home[MAX_PATH], ini[MAX_PATH + 16];
    if (GetEnvironmentVariableA("R1MOD_DISABLE_CEF", env, sizeof env))
        return env[0] == '1';
    r1_home_dir(home, sizeof home);
    _snprintf(ini, sizeof ini - 1, "%sr1-mod.ini", home);
    ini[sizeof ini - 1] = 0;
    return GetPrivateProfileIntA("r1-mod", "disable_cef", 0, ini) != 0;
}

static int apply_patch(const struct cef_patch *pt)
{
    unsigned char *p = (unsigned char *)A(pt->va);
    DWORD old;
    if (memcmp(p, pt->patch, pt->len) == 0)
        return 1;
    if (memcmp(p, pt->orig, pt->len) != 0)
        return 0;
    if (!VirtualProtect(p, pt->len, PAGE_EXECUTE_READWRITE, &old))
        return 0;
    memcpy(p, pt->patch, pt->len);
    VirtualProtect(p, pt->len, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, pt->len);
    return 1;
}

/* Returns -1 if disable_cef is off, otherwise the number of sites patched (CEF_PATCH_COUNT when complete). */
int cef_install_319(void)
{
    int i, n = 0;
    if (!cef_disable_requested())
        return -1;
    for (i = 0; i < CEF_PATCH_COUNT; i++)
        n += apply_patch(&g_patches_319[i]);
    return n;
}

void cef_report(int patched)
{
    if (patched < 0)
        return;
    if (patched == CEF_PATCH_COUNT)
        out(BRAND_LOG_PREFIX "embedded CEF disabled (disable_cef=1, %d/%d sites patched)\n", patched, CEF_PATCH_COUNT);
    else
        out(BRAND_LOG_PREFIX "disable_cef: only %d/%d sites recognised, CEF may still initialise\n",
            patched, CEF_PATCH_COUNT);
}
