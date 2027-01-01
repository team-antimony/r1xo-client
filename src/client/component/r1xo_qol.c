/* ---- r1xo 3.19 Quality-of-Life & Tencent-bloat removal component ----
 *
 * All addresses are IDA VAs for retail CoDOL 3.19.26.22 (build 1649370, base 0x400000),
 * rebased via A() and verified against expected prologue bytes before patching.
 *
 * Early patches (r1xo_qol_install_early_319, called from install_early_319):
 *   1. True Ultrawide / Arbitrary Aspect Ratio (ultrawide_fix=1, default 1):
 *      sub_BE52F0 (0x00BE52F0) computes r_aspectRatio. In case 0 ("auto"), retail truncates
 *      (int)(height * 16.0 / width), so 2560x1080 (6.75->6), 3440x1440 (6.697->6), and
 *      3840x1080/5120x1440 (4.5->4) all miss case 7 (21:9) and snap to 16:9 (1.7778f).
 *      Replaced with exact (double)width / (double)height in auto mode.
 *   2. Tencent Cross / VideoEditor process scanner (disable_tencent_cross=1, default 1):
 *      Stubs sm_Cross_Apps_VideoEditor_bin_RecordHelper_dll (0x00756EF0) and
 *      sm_TencentCrossInit (0x007560C0) so the client never enumerates processes for
 *      CrossProxy.exe or attempts LoadLibraryA("Cross\\Apps\\VideoEditor\\bin\\RecordHelper.dll").
 *   3. Startup splash.bmp window (skip_splash=1, default 1):
 *      Stubs sm_CoD_Splash_Screen (0x00780200) to return 0.
 *   4. TCLS /TCLS/config/LoginQ.dat disk I/O (disable_tcls_loginq=1, default 1):
 *      Stubs s_TCLS_config_LoginQ_dat (0x004FB1D0) and s_TCLS_config_LoginQ_dat_4FB3C0
 *      (0x004FB3C0). Does NOT touch TCLS_LOGON_FLAG (0x331C5C0) used by steam_bridge.c.
 *
 * Runtime keep-loop features (r1xo_qol_keep, called from keep_thread_319):
 *   5. Mute / Attenuate Audio When Unfocused (mute_unfocused=1, unfocused_volume=0.0):
 *      Watches focus state dword_81AA760 (set by sub_780500 on WM_ACTIVATE) and scales
 *      snd_volume (0x8272034) while unfocused, restoring the user's volume on focus return.
 *   6. IW4x (MW2 2009) style world + viewmodel FOV & ADS behavior (iw4_fov=1, default 1):
 *      - Unlocks cg_fovScale (0x1C24B10, "582") and cg_fovMin (0x1C1664C, "583") by clearing
 *        DVAR_CHEAT (0x04) and setting DVAR_ARCHIVE (0x01) at dvar_t+0x04.
 *      - Sets dvar "3101" (0x1C24C30, CoDOL's 75-deg viewmodel FOV clamp enable) to 0 so
 *        sub_544340 passes the full world FOV (cg_fov -> ADS fAdsZoomFov lerp -> * cg_fovScale)
 *        directly to sub_544250 (viewmodel FOV) and sub_5441C0 computes IW4 zoomSensitivity
 *        (tan(fov/2) / tan(65/2)) identically to MW2 2009 / IW4x.
 *      - Optional persisted fov= (65..120) and fov_scale= (0.2..2.0) in r1xo.ini.
 *   7. Optional Visual Clarity & Config QoL (unset = leave game default):
 *      - dof_enable=0|1 -> r_dof_enable (0xE89A58)
 *      - lod_bias_rigid=-1000..0 -> r_lodBiasRigid (0xE89A5C)
 *      - lod_bias_skinned=-1000..0 -> r_lodBiasSkinned (0xE8993C)
 *
 * NOTE: 30 FPS connecting/loading cap (sub_4FE220) is intentionally left untouched.
 */
#include "std_include.h"
#include <stdlib.h>
#include "game/game.h"
#include "component/components.h"
#include "component/listen.h"

/* ---- 3.19 engine VAs (IDA base 0x400000) ---- */
#define EA319_ASPECT_RATIO_FN     0x00BE52F0u
#define EA319_CROSS_RECORD_FN     0x00756EF0u
#define EA319_CROSS_INIT_FN       0x007560C0u
#define EA319_SPLASH_SCREEN_FN    0x00780200u
#define EA319_TCLS_LOGINQ_READ    0x004FB1D0u
#define EA319_TCLS_LOGINQ_WRITE   0x004FB3C0u
#define EA319_REQ_LEAVE_INGAME_FN 0x005DA460u /* vfunc_AS_RequestLeaveInGame_1 (__stdcall, 1 arg) */
#define EA319_DISCONNECT_CMD_FN   0x005BFAD0u /* "disconnect" console command handler (sub_5BFAD0) */
#define EA319_CMD_NESTING_VAR     0x03306910u /* dword_3306910 read by sub_5BFAD0's first 6 bytes */
#define EA319_CLOSE_PAUSE_MENU_FN 0x0060C040u /* s_cppClosePauseMenu (cdecl, 1 arg) */
#define EA319_CLOSE_ALL_UI_FN     0x0060CF60u /* s_cppCloseAll_60CF60 (cdecl, 1 arg): closes all Scaleform popups/menus */
#define EA319_CLIENTINFO_SET_NAME 0x00413470u /* sub_413470 (__usercall: edi=ci, stack=name; caller-clean) */
#define EA319_SCOREBOARD_SYNC_FN  0x0060DC50u /* sub_60DC50 (cdecl, 0 args): copies clientInfo[].name into unk_7888F3C */
#define EA319_CONN_STATE_VAR      0x076446B0u /* dword_76446B0[0]: 10 = CA_ACTIVE */
#define EA319_CG_PTR_TABLE        0x01C1D188u /* dword_1C1D188[dword_82C3B58] ^ 0xFBB2C97A = cg_t* */
#define EA319_CG_PTR_INDEX        0x082C3B58u /* dword_82C3B58 */
#define EA319_CS_OFFSETS          0x0C86DD28u /* dword_C86DD28[cs_index] -> offset into byte_C87A48C */
#define EA319_CS_STRINGS          0x0C87A48Cu /* byte_C87A48C[] configstring pool */
#define EA319_CS_PLAYERNAME_BASE  2452u       /* CS[2452 + slot] = player name (sub_516A20) */
#define EA319_CLIENTINFO_OFFSET   0x180C50u   /* cg->clientInfo[0] (sub_516960) */
#define EA319_CLIENTINFO_STRIDE   1104u       /* sizeof(clientInfo_t) in 3.19 */

#define EA319_DVAR_ASPECT_RATIO   0x00E89B5Cu
#define EA319_WIN_FOCUSED         0x081AA760u
#define EA319_DVAR_SND_VOLUME     0x08272034u
#define EA319_DVAR_CG_FOV         0x01C24E24u
#define EA319_DVAR_CG_FOVSCALE    0x01C24B10u
#define EA319_DVAR_CG_FOVMIN      0x01C1664Cu
#define EA319_DVAR_VM_FOV_CLAMP   0x01C24C30u /* dvar "3101": 1 = clamp viewmodel FOV to "3102" */
#define EA319_DVAR_R_DOF_ENABLE   0x00E89A58u
#define EA319_DVAR_R_LOD_RIGID    0x00E89A5Cu
#define EA319_DVAR_R_LOD_SKINNED  0x00E8993Cu

#define DVAR_OFF_FLAGS    0x04
#define DVAR_OFF_MODIFIED 0x09
#define DVAR_OFF_CURRENT  0x0C
#define DVAR_OFF_LATCHED  0x1C

#define DVAR_FLAG_ARCHIVE 0x01u
#define DVAR_FLAG_CHEAT   0x04u

/* ---- Early patch state ---- */
static int g_ultrawide_patched;
static int g_cross_patched;
static int g_splash_patched;
static int g_loginq_patched;
static int g_leave_endgame_patched;
static int g_disconnect_guard_patched;
static volatile LONG g_listen_exit_endgame = 1;
static volatile ULONGLONG g_endgame_requested_ms = 0;
static volatile LONG g_close_leaving_ticks = 0;
static void *g_cmd_nesting_ptr;
static void *g_disconnect_resume;

/* ---- Runtime QoL config ---- */
static volatile LONG g_mute_unfocused = 1;
static float g_unfocused_vol = 0.0f;
static int g_audio_attenuated = 0;
static float g_saved_snd_vol = 0.8f;

static volatile LONG g_iw4_fov = 1;
static float g_cfg_fov = -1.0f;       /* < 0 = leave game's cg_fov alone */
static float g_cfg_fov_scale = -1.0f; /* < 0 = leave game's cg_fovScale alone */

static int g_cfg_dof = -1;               /* -1 = unset, 0/1 = apply */
static int g_cfg_lod_rigid_set = 0;
static float g_cfg_lod_rigid = 0.0f;
static int g_cfg_lod_skinned_set = 0;
static float g_cfg_lod_skinned = 0.0f;
static double g_custom_aspect = 0.0; /* > 0.0 overrides r1xo_aspect_ratio_319 */

/* ---- 1. True Ultrawide / Arbitrary Aspect Ratio (replaces sub_BE52F0) ---- */
static double __cdecl r1xo_aspect_ratio_319(int width, int height)
{
    int mode = 0;
    unsigned char *d;
    if (g_custom_aspect >= 0.5 && g_custom_aspect <= 6.0)
        return g_custom_aspect;
    d = *(unsigned char **)A(EA319_DVAR_ASPECT_RATIO);
    if (d) {
        __try {
            mode = *(int *)(d + DVAR_OFF_CURRENT);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            mode = 0;
        }
    }
    switch (mode) {
    case 0: /* auto: exact display aspect ratio (fixes 21:9, 32:9, 16:10, custom windowed) */
        if (width > 0 && height > 0)
            return (double)width / (double)height;
        return 1.3333334f;
    case 2:
        return 1.25;
    case 3:
        return 1.6f;
    case 4:
        return 1.7777778f;
    case 5:
        return 2.3333333f;
    default:
        return 1.3333334f;
    }
}

/* ---- 1b. Listen-host Exit -> Trigger End Game (replaces vfunc_AS_RequestLeaveInGame_1 @ 0x005DA460) ----
 * Stock 0x005DA460 queues "wait; cmd leave\n" when the player clicks Leave Game in the pause menu.
 * codoingame.gfx ALSO shows a "Leaving..." popup and starts a 6-second fallback timer that runs
 * "disconnect" (sub_5BFAD0 @ 0x005BFAD0) if the client has not disconnected yet.
 * When hosting a custom game via our in-process listen server:
 *   1. Send "endgame\n" directly to r1-listen.dll so the match ends immediately (forceEnd).
 *   2. Dismiss the pause menu / Leaving overlay via s_cppClosePauseMenu(0) + closemenu all.
 *   3. Suppress the single 6-second fallback "disconnect" command (bare disconnect with no args)
 *      within 25 s so the client stays in-match to watch the end-of-game sequence.
 * A second Leave Game click within 8 s falls back to stock "wait; cmd leave\n". */
static void __stdcall r1xo_request_leave_ingame_319(int a1)
{
    static ULONGLONG last_endgame_ms = 0;
    ULONGLONG now = GetTickCount64();
    (void)a1;
    if (g_listen_exit_endgame && listen_is_running_match()) {
        if (last_endgame_ms == 0 || (now - last_endgame_ms) > 8000) {
            last_endgame_ms = now;
            g_endgame_requested_ms = now;
            log_info("qol", "listen host exit requested: triggering endgame instead of cmd leave\n");
            listen_exec("endgame\n");
            ((int(__cdecl *)(int))A(EA319_CLOSE_PAUSE_MENU_FN))(0);
            ((int(__cdecl *)(int))A(EA319_CLOSE_ALL_UI_FN))(0);
            /* Schedule deferred main-thread cppCloseAll calls (frames 2 and 12) in case
             * codoingame.gfx opens its "Leaving..." modal popup right after AS_RequestLeaveInGame returns. */
            InterlockedExchange(&g_close_leaving_ticks, 14);
            Cbuf_AddText("closemenu all\n");
            return;
        }
    }
    last_endgame_ms = 0;
    g_endgame_requested_ms = 0;
    Cbuf_AddText("wait; cmd leave\n");
}

static int __cdecl should_suppress_disconnect_319(void)
{
    ULONGLONG t = g_endgame_requested_ms;
    if (!g_listen_exit_endgame || !t)
        return 0;
    if ((GetTickCount64() - t) < 25000 && listen_is_running_match() && Cmd_Argc() <= 1) {
        g_endgame_requested_ms = 0; /* consume the single 6 s Scaleform fallback timer */
        log_info("qol", "suppressed codoingame 6s fallback disconnect while listen endgame finishes\n");
        return 1;
    }
    g_endgame_requested_ms = 0;
    return 0;
}

static __declspec(naked) void r1xo_disconnect_cmd_319(void)
{
    __asm {
        call should_suppress_disconnect_319
        test eax, eax
        jz passthrough
        xor eax, eax
        ret
    passthrough:
        mov eax, dword ptr [g_cmd_nesting_ptr]
        mov ecx, dword ptr [eax]
        jmp dword ptr [g_disconnect_resume]
    }
}

static int patch_bytes(unsigned va, const unsigned char *orig, const unsigned char *patch, size_t len)
{
    unsigned char *p = (unsigned char *)A(va);
    DWORD old;
    if (memcmp(p, patch, len) == 0)
        return 1;
    if (memcmp(p, orig, len) != 0)
        return 0;
    if (!VirtualProtect(p, len, PAGE_EXECUTE_READWRITE, &old))
        return 0;
    memcpy(p, patch, len);
    VirtualProtect(p, len, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, len);
    return 1;
}

static int patch_jmp_rel32(unsigned va, const unsigned char *orig, size_t orig_len, void *target)
{
    unsigned char *p = (unsigned char *)A(va);
    unsigned char buf[16];
    DWORD old;
    int rel;
    if (orig_len < 5 || orig_len > sizeof buf)
        return 0;
    rel = (int)((uintptr_t)target - ((uintptr_t)p + 5));
    buf[0] = 0xE9;
    memcpy(buf + 1, &rel, 4);
    if (orig_len > 5)
        memset(buf + 5, 0x90, orig_len - 5);
    if (memcmp(p, buf, orig_len) == 0)
        return 1;
    if (memcmp(p, orig, orig_len) != 0)
        return 0;
    if (!VirtualProtect(p, orig_len, PAGE_EXECUTE_READWRITE, &old))
        return 0;
    memcpy(p, buf, orig_len);
    VirtualProtect(p, orig_len, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, orig_len);
    return 1;
}

/* Called from install_early_319() (DllMain / LdrRegisterDllNotification, before Com_Init). */
void r1xo_qol_install_early_319(void)
{
    char ini[MAX_PATH];
    r1cfg_ini_path(ini, sizeof ini);
    ini[sizeof ini - 1] = 0;

    /* 1. True Ultrawide / Arbitrary Aspect Ratio (sub_BE52F0) */
    if (r1cfg_int(ini, "ultrawide_fix", 1) != 0) {
        static const unsigned char orig_aspect[8] = {0xA1, 0x5C, 0x9B, 0xE8, 0x00, 0x8B, 0x40, 0x0C};
        g_ultrawide_patched = patch_jmp_rel32(EA319_ASPECT_RATIO_FN, orig_aspect, sizeof orig_aspect,
                                              (void *)r1xo_aspect_ratio_319);
    }

    /* 2. Disable Tencent Cross / VideoEditor process scanner (CrossProxy.exe / RecordHelper.dll) */
    if (r1cfg_int(ini, "disable_tencent_cross", 1) != 0) {
        static const unsigned char orig_rec[6] = {0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8};
        static const unsigned char orig_init[6] = {0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x10};
        static const unsigned char stub_ret0[6] = {0x31, 0xC0, 0xC3, 0x90, 0x90, 0x90};
        static const unsigned char stub_ret[6] = {0xC3, 0x90, 0x90, 0x90, 0x90, 0x90};
        int a = patch_bytes(EA319_CROSS_RECORD_FN, orig_rec, stub_ret0, 6);
        int b = patch_bytes(EA319_CROSS_INIT_FN, orig_init, stub_ret, 6);
        g_cross_patched = a + b;
    }

    /* 3. Skip startup splash.bmp window */
    if (r1cfg_int(ini, "skip_splash", 1) != 0) {
        static const unsigned char orig_splash[6] = {0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8};
        static const unsigned char stub_ret0[6] = {0x31, 0xC0, 0xC3, 0x90, 0x90, 0x90};
        g_splash_patched = patch_bytes(EA319_SPLASH_SCREEN_FN, orig_splash, stub_ret0, 6);
    }

    /* 4. Disable TCLS /TCLS/config/LoginQ.dat disk I/O (does not touch Steam TCLS_LOGON_FLAG 0x331C5C0) */
    if (r1cfg_int(ini, "disable_tcls_loginq", 1) != 0) {
        static const unsigned char orig_rd[6] = {0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x14};
        static const unsigned char orig_wr[6] = {0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x24};
        static const unsigned char stub_ret0[6] = {0x31, 0xC0, 0xC3, 0x90, 0x90, 0x90};
        int a = patch_bytes(EA319_TCLS_LOGINQ_READ, orig_rd, stub_ret0, 6);
        int b = patch_bytes(EA319_TCLS_LOGINQ_WRITE, orig_wr, stub_ret0, 6);
        g_loginq_patched = a + b;
    }

    /* 5. Listen-host pause menu Leave Game -> trigger endgame (vfunc_AS_RequestLeaveInGame_1 + disconnect guard) */
    g_listen_exit_endgame = r1cfg_int(ini, "listen_exit_endgame", 1) != 0;
    if (g_listen_exit_endgame) {
        static const unsigned char orig_leave[8] = {0x55, 0x8B, 0xEC, 0xB8, 0x04, 0x20, 0x00, 0x00};
        static const unsigned char orig_disc[6] = {0x8B, 0x0D, 0x10, 0x69, 0x30, 0x03};
        g_leave_endgame_patched = patch_jmp_rel32(EA319_REQ_LEAVE_INGAME_FN, orig_leave, sizeof orig_leave,
                                                  (void *)r1xo_request_leave_ingame_319);
        g_cmd_nesting_ptr = (void *)A(EA319_CMD_NESTING_VAR);
        g_disconnect_resume = (void *)A(EA319_DISCONNECT_CMD_FN + 6u);
        g_disconnect_guard_patched = patch_jmp_rel32(EA319_DISCONNECT_CMD_FN, orig_disc, sizeof orig_disc,
                                                     (void *)r1xo_disconnect_cmd_319);
    }
}

void r1xo_qol_report_early(void)
{
    out(BRAND_LOG_PREFIX "r1xo_qol: ultrawide=%d cross_stub=%d/2 splash_skip=%d loginq_stub=%d/2 listen_endgame=%d/%d\n",
        g_ultrawide_patched, g_cross_patched, g_splash_patched, g_loginq_patched,
        g_leave_endgame_patched, g_disconnect_guard_patched);
}

/* ---- Runtime dvar helpers ---- */
static void unlock_cheat_dvar(unsigned ptr_va)
{
    unsigned char *d = *(unsigned char **)A(ptr_va);
    if (!d)
        return;
    __try {
        unsigned flags = *(unsigned *)(d + DVAR_OFF_FLAGS);
        if ((flags & DVAR_FLAG_CHEAT) || !(flags & DVAR_FLAG_ARCHIVE)) {
            *(unsigned *)(d + DVAR_OFF_FLAGS) = (flags & ~DVAR_FLAG_CHEAT) | DVAR_FLAG_ARCHIVE;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

static void set_dvar_bool_direct(unsigned ptr_va, int val)
{
    unsigned char *d = *(unsigned char **)A(ptr_va);
    int b = val ? 1 : 0;
    if (!d)
        return;
    __try {
        if (*(int *)(d + DVAR_OFF_CURRENT) != b) {
            *(int *)(d + DVAR_OFF_CURRENT) = b;
            *(int *)(d + DVAR_OFF_LATCHED) = b;
            d[DVAR_OFF_MODIFIED] = 1;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

static void set_dvar_float_direct(unsigned ptr_va, float val)
{
    unsigned char *d = *(unsigned char **)A(ptr_va);
    if (!d)
        return;
    __try {
        if (*(float *)(d + DVAR_OFF_CURRENT) != val) {
            *(float *)(d + DVAR_OFF_CURRENT) = val;
            *(float *)(d + DVAR_OFF_LATCHED) = val;
            d[DVAR_OFF_MODIFIED] = 1;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

/* ---- 5. Mute / Attenuate Audio When Unfocused ---- */
static void update_unfocused_audio(void)
{
    unsigned char *d = *(unsigned char **)A(EA319_DVAR_SND_VOLUME);
    int focused;
    if (!d)
        return;
    __try {
        focused = *(volatile int *)A(EA319_WIN_FOCUSED);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return;
    }

    if (!g_mute_unfocused) {
        if (g_audio_attenuated) {
            set_dvar_float_direct(EA319_DVAR_SND_VOLUME, g_saved_snd_vol);
            g_audio_attenuated = 0;
        }
        return;
    }

    if (!focused) {
        if (!g_audio_attenuated) {
            float cur = 0.8f;
            __try {
                cur = *(float *)(d + DVAR_OFF_CURRENT);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return;
            }
            if (cur >= 0.0f && cur <= 1.0f)
                g_saved_snd_vol = cur;
            g_audio_attenuated = 1;
        }
        set_dvar_float_direct(EA319_DVAR_SND_VOLUME, g_saved_snd_vol * g_unfocused_vol);
    } else if (g_audio_attenuated) {
        set_dvar_float_direct(EA319_DVAR_SND_VOLUME, g_saved_snd_vol);
        g_audio_attenuated = 0;
    }
}

/* ---- 6. IW4x (MW2 2009) FOV + Viewmodel + ADS + Visual Clarity ---- */
static void update_iw4_fov_and_clarity(void)
{
    /* Unlock cg_fovScale and cg_fovMin (clear DVAR_CHEAT, set DVAR_ARCHIVE) */
    unlock_cheat_dvar(EA319_DVAR_CG_FOVSCALE);
    unlock_cheat_dvar(EA319_DVAR_CG_FOVMIN);

    /* IW4x / MW2 2009 unified world + viewmodel FOV & ADS behavior:
     * dvar "3101" = 0 disables CoDOL's 75-deg viewmodel FOV clamp in sub_544340/sub_544170 */
    if (g_iw4_fov)
        set_dvar_bool_direct(EA319_DVAR_VM_FOV_CLAMP, 0);

    if (g_cfg_fov >= 65.0f && g_cfg_fov <= 120.0f)
        set_dvar_float_direct(EA319_DVAR_CG_FOV, g_cfg_fov);
    if (g_cfg_fov_scale >= 0.2f && g_cfg_fov_scale <= 2.0f)
        set_dvar_float_direct(EA319_DVAR_CG_FOVSCALE, g_cfg_fov_scale);

    /* Optional visual clarity settings (only applied when explicitly set in r1xo.ini) */
    if (g_cfg_dof == 0 || g_cfg_dof == 1)
        set_dvar_bool_direct(EA319_DVAR_R_DOF_ENABLE, g_cfg_dof);
    if (g_cfg_lod_rigid_set)
        set_dvar_float_direct(EA319_DVAR_R_LOD_RIGID, g_cfg_lod_rigid);
    if (g_cfg_lod_skinned_set)
        set_dvar_float_direct(EA319_DVAR_R_LOD_SKINNED, g_cfg_lod_skinned);
}

void r1xo_qol_keep(void)
{
    if (!g_engine || g_engine->build != BUILD_RETAIL_319)
        return;
    update_unfocused_audio();
    update_iw4_fov_and_clarity();
}

/* Load all 3 arguments into registers BEFORE touching esp (MSVC Release /Oy
 * uses esp-relative locals, so pushing edi first shifted local reads). */
static __declspec(noinline) void call_set_clientinfo_name_319(
    unsigned int ci, const char *name, void *fn)
{
    __asm {
        mov eax, fn
        mov ecx, name
        mov edx, ci
        push edi
        mov edi, edx
        push ecx
        call eax
        add esp, 4
        pop edi
    }
}

/* Repair empty clientInfo[slot].name from CS[2452+slot] on the main thread.
 * 3.19 sub_54B3F0 latches clientInfo[slot].name once when a client first enters
 * a snapshot, leaving bots/late-named slots with nameLen==0 forever (breaking
 * killfeed, TAB scoreboard, AAR, FFA podium, and killcam playercard). */
static void sync_clientinfo_names_319(void)
{
    static char last_synced[20][64];
    int conn_state = 0;
    unsigned int cg_idx = 0, cg_base = 0;
    unsigned int slot;
    int any_repaired = 0;

    __try {
        conn_state = *(const int *)A(EA319_CONN_STATE_VAR);
        if (conn_state != 10) /* CA_ACTIVE */
            return;
        cg_idx = *(const unsigned int *)A(EA319_CG_PTR_INDEX);
        if (cg_idx >= 16u)
            return;
        cg_base = ((const unsigned int *)A(EA319_CG_PTR_TABLE))[cg_idx] ^ 0xFBB2C97Au;
        if (!cg_base)
            return;
        for (slot = 0; slot < 20u; ++slot) {
            unsigned int ci = cg_base + EA319_CLIENTINFO_OFFSET + EA319_CLIENTINFO_STRIDE * slot;
            int info_valid = *(const int *)(uintptr_t)ci;
            int name_len = *(const int *)(uintptr_t)(ci + 112u);
            unsigned int cs_off;
            const char *cs_name;
            if (!info_valid || name_len > 0)
                continue;
            cs_off = ((const unsigned int *)A(EA319_CS_OFFSETS))[EA319_CS_PLAYERNAME_BASE + slot];
            if (!cs_off || cs_off >= 0x20000u)
                continue;
            cs_name = (const char *)A(EA319_CS_STRINGS) + cs_off;
            if (!cs_name[0])
                continue;
            call_set_clientinfo_name_319(ci, cs_name, (void *)A(EA319_CLIENTINFO_SET_NAME));
            any_repaired = 1;
            if (strncmp(last_synced[slot], cs_name, sizeof(last_synced[slot]) - 1) != 0) {
                _snprintf(last_synced[slot], sizeof(last_synced[slot]), "%s", cs_name);
                log_info("qol", "synced clientInfo[%u].name = '%s' from CS[%u]\n",
                         slot, cs_name, EA319_CS_PLAYERNAME_BASE + slot);
            }
        }
        if (any_repaired) {
            ((void(__cdecl *)(void))A(EA319_SCOREBOARD_SYNC_FN))();
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

/* Called on the main thread every frame from render.c::draw_banner(). */
void r1xo_qol_frame_319(void)
{
    LONG t;
    sync_clientinfo_names_319();
    t = InterlockedCompareExchange(&g_close_leaving_ticks, 0, 0);
    if (t <= 0)
        return;
    t = InterlockedDecrement(&g_close_leaving_ticks);
    if (t == 11 || t == 1) {
        ((int(__cdecl *)(int))A(EA319_CLOSE_ALL_UI_FN))(0);
    }
}

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

void r1xo_qol_load_config(void)
{
    char ini[MAX_PATH], buf[64], *end;
    double dv;
    r1cfg_ini_path(ini, sizeof ini);
    ini[sizeof ini - 1] = 0;

    g_mute_unfocused = r1cfg_int(ini, "mute_unfocused", 1) != 0;
    r1cfg_get(ini, "unfocused_volume", "0", buf, sizeof buf);
    dv = strtod(buf, &end);
    if (end != buf)
        g_unfocused_vol = clampf((float)dv, 0.0f, 1.0f);

    g_iw4_fov = r1cfg_int(ini, "iw4_fov", 1) != 0;

    r1cfg_get(ini, "fov", "", buf, sizeof buf);
    if (buf[0]) {
        dv = strtod(buf, &end);
        if (end != buf && *end == 0)
            g_cfg_fov = clampf((float)dv, 65.0f, 120.0f);
    }

    r1cfg_get(ini, "fov_scale", "", buf, sizeof buf);
    if (buf[0]) {
        dv = strtod(buf, &end);
        if (end != buf && *end == 0)
            g_cfg_fov_scale = clampf((float)dv, 0.2f, 2.0f);
    }

    r1cfg_get(ini, "dof_enable", "", buf, sizeof buf);
    if (buf[0])
        g_cfg_dof = atoi(buf) != 0 ? 1 : 0;

    r1cfg_get(ini, "lod_bias_rigid", "", buf, sizeof buf);
    if (buf[0]) {
        dv = strtod(buf, &end);
        if (end != buf && *end == 0) {
            g_cfg_lod_rigid = clampf((float)dv, -1000.0f, 0.0f);
            g_cfg_lod_rigid_set = 1;
        }
    }

    r1cfg_get(ini, "lod_bias_skinned", "", buf, sizeof buf);
    if (buf[0]) {
        dv = strtod(buf, &end);
        if (end != buf && *end == 0) {
            g_cfg_lod_skinned = clampf((float)dv, -1000.0f, 0.0f);
            g_cfg_lod_skinned_set = 1;
        }
    }

    r1cfg_get(ini, "custom_aspect", "", buf, sizeof buf);
    if (buf[0]) {
        dv = strtod(buf, &end);
        if (end != buf && *end == 0 && dv >= 0.5 && dv <= 6.0)
            g_custom_aspect = dv;
    }

    out(BRAND_LOG_PREFIX "r1xo_qol: mute_unfocused=%d (vol=%.2f), iw4_fov=%d, custom_aspect=%g\n",
        (int)g_mute_unfocused, (double)g_unfocused_vol, (int)g_iw4_fov, g_custom_aspect);
}

/* ---- Console commands ---- */
static void __cdecl cmd_cx_mute_unfocused(void)
{
    char text[32];
    if (Cmd_Argc() >= 2) {
        const char *arg = Cmd_Argv(1);
        char *end = NULL;
        double v = strtod(arg, &end);
        if (!_stricmp(arg, "off") || !_stricmp(arg, "0")) {
            g_mute_unfocused = 0;
            ini_save("mute_unfocused", "0");
        } else if (!_stricmp(arg, "on") || !_stricmp(arg, "1")) {
            g_mute_unfocused = 1;
            g_unfocused_vol = 0.0f;
            ini_save("mute_unfocused", "1");
            ini_save("unfocused_volume", "0");
        } else if (end != arg && v >= 0.0 && v <= 1.0) {
            g_mute_unfocused = 1;
            g_unfocused_vol = (float)v;
            _snprintf(text, sizeof text, "%.2f", v);
            ini_save("mute_unfocused", "1");
            ini_save("unfocused_volume", text);
        }
    }
    out("mute_unfocused: %s (unfocused_volume=%.2f)\n", g_mute_unfocused ? "on" : "off", (double)g_unfocused_vol);
}

static void __cdecl cmd_cx_iw4fov(void)
{
    if (Cmd_Argc() >= 2) {
        int on = atoi(Cmd_Argv(1)) != 0;
        g_iw4_fov = on;
        ini_save("iw4_fov", on ? "1" : "0");
        if (!on)
            set_dvar_bool_direct(EA319_DVAR_VM_FOV_CLAMP, 1);
    }
    out("iw4_fov (MW2 2009 unified world+viewmodel FOV & ADS scaling): %s\n", g_iw4_fov ? "on" : "off");
}

static void __cdecl cmd_cx_fov(void)
{
    char text[32];
    if (Cmd_Argc() >= 2) {
        const char *arg = Cmd_Argv(1);
        if (!_stricmp(arg, "off")) {
            g_cfg_fov = -1.0f;
            ini_save("fov", "");
        } else {
            float v = clampf((float)atof(arg), 65.0f, 120.0f);
            g_cfg_fov = v;
            set_dvar_float_direct(EA319_DVAR_CG_FOV, v);
            _snprintf(text, sizeof text, "%g", (double)v);
            ini_save("fov", text);
        }
    }
    {
        unsigned char *d = *(unsigned char **)A(EA319_DVAR_CG_FOV);
        float cur = d ? *(float *)(d + DVAR_OFF_CURRENT) : 0.0f;
        out("cg_fov = %g (range 65..120)%s\n", (double)cur, g_cfg_fov > 0 ? ", kept in r1xo.ini" : "");
    }
}

static void __cdecl cmd_cx_fovscale(void)
{
    char text[32];
    if (Cmd_Argc() >= 2) {
        const char *arg = Cmd_Argv(1);
        if (!_stricmp(arg, "off")) {
            g_cfg_fov_scale = -1.0f;
            ini_save("fov_scale", "");
        } else {
            float v = clampf((float)atof(arg), 0.2f, 2.0f);
            g_cfg_fov_scale = v;
            set_dvar_float_direct(EA319_DVAR_CG_FOVSCALE, v);
            _snprintf(text, sizeof text, "%g", (double)v);
            ini_save("fov_scale", text);
        }
    }
    {
        unsigned char *d = *(unsigned char **)A(EA319_DVAR_CG_FOVSCALE);
        float cur = d ? *(float *)(d + DVAR_OFF_CURRENT) : 0.0f;
        out("cg_fovScale = %g (range 0.2..2.0, unlocked)%s\n", (double)cur,
            g_cfg_fov_scale > 0 ? ", kept in r1xo.ini" : "");
    }
}

static void __cdecl cmd_cx_qol(void)
{
    out("r1xo_qol status:\n"
        "  ultrawide_fix=%d  cross_stub=%d/2  splash_skip=%d  loginq_stub=%d/2  listen_endgame=%d\n"
        "  mute_unfocused=%d (unfocused_volume=%.2f)  iw4_fov=%d\n"
        "  fov=%g  fov_scale=%g  dof_enable=%d  lod_bias_rigid=%s%g  lod_bias_skinned=%s%g\n",
        g_ultrawide_patched, g_cross_patched, g_splash_patched, g_loginq_patched, g_leave_endgame_patched,
        (int)g_mute_unfocused, (double)g_unfocused_vol, (int)g_iw4_fov,
        (double)g_cfg_fov, (double)g_cfg_fov_scale, g_cfg_dof,
        g_cfg_lod_rigid_set ? "" : "(unset) ", (double)g_cfg_lod_rigid,
        g_cfg_lod_skinned_set ? "" : "(unset) ", (double)g_cfg_lod_skinned);
}

static int parse_aspect_arg(const char *arg, double *out_val)
{
    const char *colon;
    char *end = NULL;
    double v;
    if (!arg || !arg[0] || !out_val)
        return 0;
    colon = strchr(arg, ':');
    if (colon) {
        double w = strtod(arg, &end);
        double h = (end == colon) ? strtod(colon + 1, &end) : 0.0;
        if (w > 0.0 && h > 0.0 && end && *end == 0) {
            v = w / h;
            if (v >= 0.5 && v <= 6.0) {
                *out_val = v;
                return 1;
            }
        }
        return 0;
    }
    v = strtod(arg, &end);
    if (end != arg && *end == 0 && v >= 0.5 && v <= 6.0) {
        *out_val = v;
        return 1;
    }
    return 0;
}

static void __cdecl cmd_r1xo_aspect(void)
{
    char text[32];
    if (Cmd_Argc() >= 2) {
        const char *arg = Cmd_Argv(1);
        double v = 0.0;
        if (!_stricmp(arg, "auto") || !_stricmp(arg, "off") || !_stricmp(arg, "0")) {
            g_custom_aspect = 0.0;
            ini_save("custom_aspect", "");
            Cbuf_AddText("r_aspectRatio auto; vid_restart\n");
            out("r1xo_aspect: auto (exact display width/height), applying vid_restart\n");
            return;
        }
        if (parse_aspect_arg(arg, &v)) {
            g_custom_aspect = v;
            _snprintf(text, sizeof text, "%.6f", v);
            ini_save("custom_aspect", text);
            Cbuf_AddText("r_aspectRatio auto; vid_restart\n");
            out("r1xo_aspect: %.4f (saved to r1xo.ini), applying vid_restart\n", v);
            return;
        }
        out("usage: r1xo_aspect <ratio|W:H|auto>  (e.g. r1xo_aspect 21:9, 32:9, 2.3888, auto)\n");
        return;
    }
    if (g_custom_aspect > 0.0)
        out("r1xo_aspect = %.4f (override active; use 'r1xo_aspect auto' to restore)\n", g_custom_aspect);
    else
        out("r1xo_aspect = auto (exact display width/height)\n");
}

static void __cdecl cmd_r1xo_res(void)
{
    int w, h;
    char cmd[192], text[32];
    if (Cmd_Argc() < 3) {
        out("usage: r1xo_res <width> <height> [aspect]  (e.g. r1xo_res 2560 1080 or r1xo_res 1920 800 21:9)\n");
        return;
    }
    w = atoi(Cmd_Argv(1));
    h = atoi(Cmd_Argv(2));
    if (w < 320 || w > 7680 || h < 240 || h > 4320) {
        out("r1xo_res: invalid resolution %dx%d (valid: 320..7680 x 240..4320)\n", w, h);
        return;
    }
    if (Cmd_Argc() >= 4) {
        double v = 0.0;
        if (parse_aspect_arg(Cmd_Argv(3), &v)) {
            g_custom_aspect = v;
            _snprintf(text, sizeof text, "%.6f", v);
            ini_save("custom_aspect", text);
        }
    } else {
        g_custom_aspect = 0.0;
        ini_save("custom_aspect", "");
    }
    _snprintf(cmd, sizeof cmd,
              "r_fullscreen 0; r_aspectRatio auto; r_customMode \"%dx%d\"; r_mode \"%dx%d\"; vid_restart\n",
              w, h, w, h);
    Cbuf_AddText(cmd);
    out("r1xo_res: applying %dx%d (aspect=%.4f)\n", w, h,
        g_custom_aspect > 0.0 ? g_custom_aspect : (double)w / (double)h);
}

void r1xo_qol_register(void)
{
    command_add("cx_mute_unfocused", cmd_cx_mute_unfocused);
    command_add("cx_iw4fov", cmd_cx_iw4fov);
    command_add("cx_fov", cmd_cx_fov);
    command_add("cx_fovscale", cmd_cx_fovscale);
    command_add("cx_qol", cmd_cx_qol);
    command_add("r1xo_aspect", cmd_r1xo_aspect);
    command_add("r1xo_res", cmd_r1xo_res);
}
