/* ---- r1xo AMD FidelityFX Super Resolution 1.0 (FSR 1.0) component (3.19.26.22) ----
 *
 * All addresses are IDA VAs for retail CoDOL 3.19.26.22 (build 1649370, base 0x400000),
 * rebased via A() and verified against expected call-site bytes via patch_call before patching.
 *
 * Verified retail 3.19 D3D9 pipeline (D:\r1xo-dev\.ida_work\cod319_decomp):
 *   1. Scene vs Display Resolution (sub_BE54E0 @ 0x00BE54E0, called at 0x00BE64C4):
 *      GfxWindowParms[6..7] = sceneWidth, sceneHeight; [8..9] = displayWidth, displayHeight.
 *      Stock 3.19 only lowers sceneWidth/sceneHeight when fullscreen==1 (borderless) and
 *      r_imageQualityMode != -2, using a fixed 5-aspect-ratio lookup table (sub_BE4F70).
 *      Hooking 0x00BE64C4 lets FSR 1 scale sceneWidth/sceneHeight cleanly for ALL display modes
 *      (fullscreen=0, borderless=1, windowed=2) and ALL aspect ratios (16:9, 16:10, 21:9, 32:9),
 *      while keeping R_RENDERTARGET_FRAME_BUFFER (slot 1), 2D HUD, Scaleform, and ImGui native.
 *   2. Sub-native 3D Scene Resample (sub_BDA320 @ 0x00BDA320, called at 0x00C12B1A in sub_C12670):
 *      Right after RB_ProcessPostEffects finishes 3D post-FX at scene resolution, resolves RT 2
 *      into R_RENDERTARGET_RESOLVED_POST_SUN (0x14C47D0, GfxImage* whose offset +0 is IDirect3DTexture9*),
 *      and binds R_RENDERTARGET_FRAME_BUFFER (0x14C4798, IDirect3DSurface9*), retail queues a
 *      bilinear fullscreen quad at 0x00C12B1A. Replacing that draw with AMD FSR 1.0 EASU (ps_3_0)
 *      + optional RCAS (ps_3_0) upscales only the 3D scene before 2D/HUD/Scaleform/ImGui.
 *   3. Native 1.0x RCAS Sharpen (sub_C12670 @ 0x00C12670, called at 0x00C1EF28 in sub_C1EFF0):
 *      When r1xo_fsr_mode == 5 (Native RCAS), runs RCAS directly on R_RENDERTARGET_FRAME_BUFFER
 *      after sub_C12670 completes and before sub_C1E840 (0x00C1EF30) draws 2D/HUD/Scaleform.
 *   4. Clean Device Reset / Shutdown Resource Release:
 *      - 0x00BE6C5F -> sub_BE6960 (D3D9 Reset / ResetEx)
 *      - 0x00BE03B1 & 0x00BE65B8 -> sub_BE6200 (R_ShutdownRenderTargets / device teardown)
 *      Releases all D3DPOOL_DEFAULT textures, state blocks, and pixel shaders before Reset/shutdown.
 *      Never swaps IDirect3DDevice9's vtable (which crashes retail CoDOL).
 */
#include "std_include.h"
#include <d3d9.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern "C" {
#include "component/components.h"
#include "game/game.h"
#include "utils/hook.h"
}
#include "component/r1xo_fsr1.h"
#include "component/r1xo_fsr1_shaders.h"

/* ---- Retail 3.19 VAs (IDA base 0x400000) ---- */
#define EA319_FSR_WINDOWPARMS_SITE   0x00BE64C4u
#define EA319_FSR_WINDOWPARMS_TARGET 0x00BE54E0u
#define EA319_FSR_RESAMPLE_SITE      0x00C12B1Au
#define EA319_FSR_RESAMPLE_TARGET    0x00BDA320u
#define EA319_FSR_POSTFX_SITE        0x00C1EF28u
#define EA319_FSR_POSTFX_TARGET      0x00C12670u
#define EA319_FSR_RESET_SITE         0x00BE6C5Fu
#define EA319_FSR_RESET_TARGET       0x00BE6960u
#define EA319_FSR_SHUTDOWN_SITE1     0x00BE03B1u
#define EA319_FSR_SHUTDOWN_SITE2     0x00BE65B8u
#define EA319_FSR_SHUTDOWN_TARGET    0x00BE6200u

#define EA319_VID_SCENE_W            0x010BA318u
#define EA319_VID_SCENE_H            0x010BA31Cu
#define EA319_VID_DISPLAY_W          0x010BA320u
#define EA319_VID_DISPLAY_H          0x010BA324u
#define EA319_RT_FRAMEBUFFER_SURF    0x014C4798u /* R_RENDERTARGET_FRAME_BUFFER color surface */
#define EA319_RT_RESOLVED_POST_SUN   0x014C47D0u /* R_RENDERTARGET_RESOLVED_POST_SUN GfxImage* */
#define EA319_DVAR_R_GAMMA           0x00E89880u
#define EA319_DVAR_R_FULLSCREEN      0x00E89BB0u
#define DVAR_OFF_CURRENT             0x0C

#define FSR_HOOK_WINDOWPARMS         (1 << 0)
#define FSR_HOOK_RESAMPLE            (1 << 1)
#define FSR_HOOK_POSTFX              (1 << 2)
#define FSR_HOOK_RESET               (1 << 3)
#define FSR_HOOK_SHUTDOWN            (1 << 4)

struct FsrVertex {
    float x, y, z, rhw;
    float u, v;
};

static const DWORD FSR_FVF = D3DFVF_XYZRHW | D3DFVF_TEX1;

/* ---- Persistent settings (atomic for lock-free render-thread reads) ---- */
static volatile LONG g_fsr_mode = R1XO_FSR_OFF;
static volatile LONG g_fsr_active_mode = R1XO_FSR_OFF;
static volatile LONG g_fsr_rcas = 1;
static volatile LONG g_fsr_sharpness_milli = 200; /* 0.200 stops (0..2000) */
static volatile LONG g_fsr_hooks = 0;

/* ---- Hook trampolines ---- */
static void *g_orig_windowparms = NULL;
static void *g_orig_resample_draw = NULL;
static void *g_orig_postfx = NULL;
static void *g_orig_reset = NULL;
static void *g_orig_shutdown1 = NULL;
static void *g_orig_shutdown2 = NULL;

/* ---- Render-thread D3D9 resources (protected by SRWLOCK for reset/shutdown safety) ---- */
static SRWLOCK g_fsr_lock = SRWLOCK_INIT;
static IDirect3DDevice9 *g_fsr_dev = NULL;
static IDirect3DPixelShader9 *g_ps_easu = NULL;
static IDirect3DPixelShader9 *g_ps_rcas = NULL;
static IDirect3DStateBlock9 *g_state_block = NULL;
static IDirect3DTexture9 *g_inter_tex = NULL;
static IDirect3DSurface9 *g_inter_surf = NULL;
static UINT g_inter_w = 0;
static UINT g_inter_h = 0;
static D3DFORMAT g_inter_fmt = D3DFMT_UNKNOWN;
static volatile LONG g_frames_easu = 0;
static volatile LONG g_frames_rcas = 0;
static volatile LONG g_last_disp_w = 0;
static volatile LONG g_last_disp_h = 0;
static volatile LONG g_last_scene_w = 0;
static volatile LONG g_last_scene_h = 0;

/* ---- Pure math & preset helpers ---- */

extern "C" float r1xo_fsr1_mode_scale(int mode)
{
    switch (mode) {
    case R1XO_FSR_ULTRA_QUALITY:
        return 1.0f / 1.3f;
    case R1XO_FSR_QUALITY:
        return 1.0f / 1.5f;
    case R1XO_FSR_BALANCED:
        return 1.0f / 1.7f;
    case R1XO_FSR_PERFORMANCE:
        return 0.5f;
    case R1XO_FSR_OFF:
    case R1XO_FSR_NATIVE_RCAS:
    default:
        return 1.0f;
    }
}

extern "C" const char *r1xo_fsr1_mode_name(int mode)
{
    switch (mode) {
    case R1XO_FSR_OFF:
        return "Off";
    case R1XO_FSR_ULTRA_QUALITY:
        return "Ultra Quality (77%)";
    case R1XO_FSR_QUALITY:
        return "Quality (67%)";
    case R1XO_FSR_BALANCED:
        return "Balanced (59%)";
    case R1XO_FSR_PERFORMANCE:
        return "Performance (50%)";
    case R1XO_FSR_NATIVE_RCAS:
        return "Native RCAS Sharpen (100%)";
    default:
        return "Off";
    }
}

extern "C" void r1xo_fsr1_calc_scene_size(int display_w, int display_h, int mode, int *out_w, int *out_h)
{
    int w = display_w > 0 ? display_w : 1280;
    int h = display_h > 0 ? display_h : 720;
    if (mode >= R1XO_FSR_ULTRA_QUALITY && mode <= R1XO_FSR_PERFORMANCE) {
        float scale = r1xo_fsr1_mode_scale(mode);
        int sw = (int)((float)w * scale + 0.5f) & ~1;
        int sh = (int)((float)h * scale + 0.5f) & ~1;
        if (sw < 320)
            sw = (w < 320) ? w : 320;
        if (sh < 240)
            sh = (h < 240) ? h : 240;
        if (sw > w)
            sw = w;
        if (sh > h)
            sh = h;
        w = sw;
        h = sh;
    }
    if (out_w)
        *out_w = w;
    if (out_h)
        *out_h = h;
}

extern "C" void r1xo_fsr1_easu_constants(float src_w, float src_h, float dst_w, float dst_h,
                                         float con0[4], float con1[4], float con2[4], float con3[4])
{
    float sx = (dst_w > 0.0f) ? (src_w / dst_w) : 1.0f;
    float sy = (dst_h > 0.0f) ? (src_h / dst_h) : 1.0f;
    float rcp_x = (src_w > 0.0f) ? (1.0f / src_w) : 1.0f;
    float rcp_y = (src_h > 0.0f) ? (1.0f / src_h) : 1.0f;

    con0[0] = sx;
    con0[1] = sy;
    con0[2] = 0.5f * sx - 0.5f;
    con0[3] = 0.5f * sy - 0.5f;

    con1[0] = rcp_x;
    con1[1] = rcp_y;
    con1[2] = rcp_x;
    con1[3] = -rcp_y;

    con2[0] = -rcp_x;
    con2[1] = 2.0f * rcp_y;
    con2[2] = rcp_x;
    con2[3] = 2.0f * rcp_y;

    con3[0] = 0.0f;
    con3[1] = 4.0f * rcp_y;
    con3[2] = dst_w;
    con3[3] = dst_h;
}

extern "C" float r1xo_fsr1_rcas_sharpness(float stops)
{
    if (stops < 0.0f)
        stops = 0.0f;
    if (stops > 2.0f)
        stops = 2.0f;
    return powf(2.0f, -stops);
}

static int clamp_mode(int mode)
{
    if (mode < R1XO_FSR_OFF || mode >= R1XO_FSR_MODE_COUNT)
        return R1XO_FSR_OFF;
    return mode;
}

static float clamp_sharpness(float stops)
{
    if (stops < 0.0f)
        return 0.0f;
    if (stops > 2.0f)
        return 2.0f;
    return stops;
}

static void save_ini_key(const char *key, const char *val)
{
    ini_save(key, val);
}

/* ---- D3D9 Resource Management ---- */

static void release_resources_locked(void)
{
    if (g_inter_surf) {
        g_inter_surf->Release();
        g_inter_surf = NULL;
    }
    if (g_inter_tex) {
        g_inter_tex->Release();
        g_inter_tex = NULL;
    }
    if (g_state_block) {
        g_state_block->Release();
        g_state_block = NULL;
    }
    if (g_ps_easu) {
        g_ps_easu->Release();
        g_ps_easu = NULL;
    }
    if (g_ps_rcas) {
        g_ps_rcas->Release();
        g_ps_rcas = NULL;
    }
    g_fsr_dev = NULL;
    g_inter_w = 0;
    g_inter_h = 0;
    g_inter_fmt = D3DFMT_UNKNOWN;
}

extern "C" void r1xo_fsr1_release_resources(void)
{
    AcquireSRWLockExclusive(&g_fsr_lock);
    release_resources_locked();
    ReleaseSRWLockExclusive(&g_fsr_lock);
}

static bool ensure_device_objects_locked(IDirect3DDevice9 *dev, UINT dst_w, UINT dst_h, D3DFORMAT fmt, bool need_inter)
{
    if (!dev || dst_w == 0 || dst_h == 0)
        return false;
    if (g_fsr_dev != dev)
        release_resources_locked();
    g_fsr_dev = dev;

    if (!g_ps_easu) {
        if (FAILED(dev->CreatePixelShader((const DWORD *)g_r1xo_fsr1_easu_ps, &g_ps_easu)))
            return false;
    }
    if (!g_ps_rcas) {
        if (FAILED(dev->CreatePixelShader((const DWORD *)g_r1xo_fsr1_rcas_ps, &g_ps_rcas)))
            return false;
    }
    if (!g_state_block) {
        if (FAILED(dev->CreateStateBlock(D3DSBT_ALL, &g_state_block)))
            return false;
    }
    if (need_inter) {
        D3DFORMAT want_fmt = (fmt == D3DFMT_A8R8G8B8 || fmt == D3DFMT_X8R8G8B8) ? fmt : D3DFMT_X8R8G8B8;
        if (!g_inter_tex || g_inter_w != dst_w || g_inter_h != dst_h || g_inter_fmt != want_fmt) {
            if (g_inter_surf) {
                g_inter_surf->Release();
                g_inter_surf = NULL;
            }
            if (g_inter_tex) {
                g_inter_tex->Release();
                g_inter_tex = NULL;
            }
            if (FAILED(dev->CreateTexture(dst_w, dst_h, 1, D3DUSAGE_RENDERTARGET, want_fmt, D3DPOOL_DEFAULT,
                                          &g_inter_tex, NULL))) {
                return false;
            }
            if (FAILED(g_inter_tex->GetSurfaceLevel(0, &g_inter_surf))) {
                g_inter_tex->Release();
                g_inter_tex = NULL;
                return false;
            }
            g_inter_w = dst_w;
            g_inter_h = dst_h;
            g_inter_fmt = want_fmt;
        }
    } else if (g_inter_tex) {
        /* Free intermediate RT immediately when not needed (e.g. RCAS disabled) to save 32-bit VA/VRAM */
        if (g_inter_surf) {
            g_inter_surf->Release();
            g_inter_surf = NULL;
        }
        g_inter_tex->Release();
        g_inter_tex = NULL;
        g_inter_w = 0;
        g_inter_h = 0;
        g_inter_fmt = D3DFMT_UNKNOWN;
    }
    return true;
}

static void read_gamma_params(float *out_inv_gamma, float *out_apply_gamma)
{
    float gamma = 1.0f;
    int fullscreen = 0;
    *out_inv_gamma = 1.0f;
    *out_apply_gamma = 0.0f;
    __try {
        unsigned char *dg = *(unsigned char **)A(EA319_DVAR_R_GAMMA);
        unsigned char *df = *(unsigned char **)A(EA319_DVAR_R_FULLSCREEN);
        if (dg)
            gamma = *(float *)(dg + DVAR_OFF_CURRENT);
        if (df)
            fullscreen = *(int *)(df + DVAR_OFF_CURRENT);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return;
    }
    if (fullscreen != 0 && gamma > 0.1f && fabsf(gamma - 1.0f) > 0.001f) {
        *out_inv_gamma = 1.0f / gamma;
        *out_apply_gamma = 1.0f;
    }
}

static void draw_fullscreen_pass(IDirect3DDevice9 *dev, IDirect3DTexture9 *src_tex, IDirect3DSurface9 *dst_surf,
                                 UINT dst_w, UINT dst_h, IDirect3DPixelShader9 *ps, DWORD filter_mode)
{
    D3DVIEWPORT9 vp;
    FsrVertex verts[4];
    float x0 = -0.5f;
    float y0 = -0.5f;
    float x1 = (float)dst_w - 0.5f;
    float y1 = (float)dst_h - 0.5f;

    verts[0] = {x0, y0, 0.0f, 1.0f, 0.0f, 0.0f};
    verts[1] = {x1, y0, 0.0f, 1.0f, 1.0f, 0.0f};
    verts[2] = {x0, y1, 0.0f, 1.0f, 0.0f, 1.0f};
    verts[3] = {x1, y1, 0.0f, 1.0f, 1.0f, 1.0f};

    vp.X = 0;
    vp.Y = 0;
    vp.Width = dst_w;
    vp.Height = dst_h;
    vp.MinZ = 0.0f;
    vp.MaxZ = 1.0f;

    dev->SetRenderTarget(0, dst_surf);
    dev->SetViewport(&vp);
    dev->SetVertexShader(NULL);
    dev->SetPixelShader(ps);
    dev->SetFVF(FSR_FVF);
    dev->SetTexture(0, src_tex);
    dev->SetSamplerState(0, D3DSAMP_MINFILTER, filter_mode);
    dev->SetSamplerState(0, D3DSAMP_MAGFILTER, filter_mode);
    dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);

    dev->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE,
                        D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN |
                        D3DCOLORWRITEENABLE_BLUE | D3DCOLORWRITEENABLE_ALPHA);

    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, verts, sizeof(FsrVertex));
    dev->SetTexture(0, NULL);
}

static bool run_fsr1_upscale_319(void)
{
    int mode = (int)g_fsr_mode;
    if (mode < R1XO_FSR_ULTRA_QUALITY || mode > R1XO_FSR_PERFORMANCE)
        return false;

    IDirect3DDevice9 *dev = NULL;
    IDirect3DTexture9 *src_tex = NULL;
    IDirect3DSurface9 *dst_surf = NULL;
    __try {
        dev = *(IDirect3DDevice9 **)A(EA319_DX_DEVICE);
        uintptr_t img_ptr = *(uintptr_t *)A(EA319_RT_RESOLVED_POST_SUN);
        if (img_ptr)
            src_tex = *(IDirect3DTexture9 **)img_ptr;
        dst_surf = *(IDirect3DSurface9 **)A(EA319_RT_FRAMEBUFFER_SURF);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    if (!dev || !src_tex || !dst_surf)
        return false;
    if (dev->TestCooperativeLevel() != D3D_OK) {
        r1xo_fsr1_release_resources();
        return false;
    }

    D3DSURFACE_DESC src_desc, dst_desc;
    if (FAILED(src_tex->GetLevelDesc(0, &src_desc)) || FAILED(dst_surf->GetDesc(&dst_desc)))
        return false;
    if (src_desc.Width == 0 || src_desc.Height == 0 || dst_desc.Width == 0 || dst_desc.Height == 0)
        return false;

    InterlockedExchange(&g_last_scene_w, (LONG)src_desc.Width);
    InterlockedExchange(&g_last_scene_h, (LONG)src_desc.Height);
    InterlockedExchange(&g_last_disp_w, (LONG)dst_desc.Width);
    InterlockedExchange(&g_last_disp_h, (LONG)dst_desc.Height);

    bool do_rcas = g_fsr_rcas != 0;
    float inv_gamma = 1.0f, apply_gamma = 0.0f;
    read_gamma_params(&inv_gamma, &apply_gamma);

    AcquireSRWLockExclusive(&g_fsr_lock);
    if (!ensure_device_objects_locked(dev, dst_desc.Width, dst_desc.Height, dst_desc.Format, do_rcas)) {
        ReleaseSRWLockExclusive(&g_fsr_lock);
        return false;
    }

    if (FAILED(g_state_block->Capture())) {
        ReleaseSRWLockExclusive(&g_fsr_lock);
        return false;
    }

    float con0[4], con1[4], con2[4], con3[4];
    r1xo_fsr1_easu_constants((float)src_desc.Width, (float)src_desc.Height,
                             (float)dst_desc.Width, (float)dst_desc.Height,
                             con0, con1, con2, con3);
    float easu_gamma[4] = {inv_gamma, do_rcas ? 0.0f : apply_gamma, 0.0f, 0.0f};

    dev->SetPixelShaderConstantF(0, con0, 1);
    dev->SetPixelShaderConstantF(1, con1, 1);
    dev->SetPixelShaderConstantF(2, con2, 1);
    dev->SetPixelShaderConstantF(3, con3, 1);
    dev->SetPixelShaderConstantF(4, easu_gamma, 1);

    draw_fullscreen_pass(dev, src_tex, do_rcas ? g_inter_surf : dst_surf,
                         dst_desc.Width, dst_desc.Height, g_ps_easu, D3DTEXF_LINEAR);
    InterlockedIncrement(&g_frames_easu);

    if (do_rcas) {
        float stops = (float)g_fsr_sharpness_milli * 0.001f;
        float rcas_con[4] = {
            r1xo_fsr1_rcas_sharpness(stops),
            1.0f / (float)dst_desc.Width,
            1.0f / (float)dst_desc.Height,
            inv_gamma,
        };
        float rcas_flags[4] = {apply_gamma, 0.0f, 0.0f, 0.0f};
        dev->SetPixelShaderConstantF(0, rcas_con, 1);
        dev->SetPixelShaderConstantF(1, rcas_flags, 1);
        draw_fullscreen_pass(dev, g_inter_tex, dst_surf,
                             dst_desc.Width, dst_desc.Height, g_ps_rcas, D3DTEXF_POINT);
        InterlockedIncrement(&g_frames_rcas);
    }

    g_state_block->Apply();
    ReleaseSRWLockExclusive(&g_fsr_lock);
    return true;
}

static void run_fsr1_native_rcas_319(void)
{
    if (g_fsr_mode != R1XO_FSR_NATIVE_RCAS || !g_fsr_rcas)
        return;

    IDirect3DDevice9 *dev = NULL;
    IDirect3DSurface9 *dst_surf = NULL;
    int sw = 0, sh = 0, dw = 0, dh = 0;
    __try {
        dev = *(IDirect3DDevice9 **)A(EA319_DX_DEVICE);
        dst_surf = *(IDirect3DSurface9 **)A(EA319_RT_FRAMEBUFFER_SURF);
        sw = *(int *)A(EA319_VID_SCENE_W);
        sh = *(int *)A(EA319_VID_SCENE_H);
        dw = *(int *)A(EA319_VID_DISPLAY_W);
        dh = *(int *)A(EA319_VID_DISPLAY_H);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return;
    }
    if (!dev || !dst_surf || sw != dw || sh != dh)
        return;
    if (dev->TestCooperativeLevel() != D3D_OK) {
        r1xo_fsr1_release_resources();
        return;
    }

    D3DSURFACE_DESC dst_desc;
    if (FAILED(dst_surf->GetDesc(&dst_desc)) || dst_desc.Width == 0 || dst_desc.Height == 0)
        return;

    InterlockedExchange(&g_last_scene_w, (LONG)dst_desc.Width);
    InterlockedExchange(&g_last_scene_h, (LONG)dst_desc.Height);
    InterlockedExchange(&g_last_disp_w, (LONG)dst_desc.Width);
    InterlockedExchange(&g_last_disp_h, (LONG)dst_desc.Height);

    AcquireSRWLockExclusive(&g_fsr_lock);
    if (!ensure_device_objects_locked(dev, dst_desc.Width, dst_desc.Height, dst_desc.Format, true)) {
        ReleaseSRWLockExclusive(&g_fsr_lock);
        return;
    }

    if (SUCCEEDED(dev->StretchRect(dst_surf, NULL, g_inter_surf, NULL, D3DTEXF_NONE))) {
        if (SUCCEEDED(g_state_block->Capture())) {
            float stops = (float)g_fsr_sharpness_milli * 0.001f;
            float rcas_con[4] = {
                r1xo_fsr1_rcas_sharpness(stops),
                1.0f / (float)dst_desc.Width,
                1.0f / (float)dst_desc.Height,
                1.0f,
            };
            float rcas_flags[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            dev->SetPixelShaderConstantF(0, rcas_con, 1);
            dev->SetPixelShaderConstantF(1, rcas_flags, 1);
            draw_fullscreen_pass(dev, g_inter_tex, dst_surf,
                                 dst_desc.Width, dst_desc.Height, g_ps_rcas, D3DTEXF_POINT);
            g_state_block->Apply();
            InterlockedIncrement(&g_frames_rcas);
        }
    }
    ReleaseSRWLockExclusive(&g_fsr_lock);
}

/* ---- Retail 3.19 Hook Trampolines ---- */

static void __cdecl apply_windowparms_scale(int *wp)
{
    int mode = clamp_mode((int)g_fsr_mode);
    int disp_w = wp[8];
    int disp_h = wp[9];
    int scene_w = wp[6];
    int scene_h = wp[7];

    if (mode >= R1XO_FSR_ULTRA_QUALITY && mode <= R1XO_FSR_PERFORMANCE) {
        r1xo_fsr1_calc_scene_size(disp_w, disp_h, mode, &scene_w, &scene_h);
        wp[6] = scene_w;
        wp[7] = scene_h;
    } else if (mode == R1XO_FSR_NATIVE_RCAS) {
        wp[6] = disp_w;
        wp[7] = disp_h;
        scene_w = disp_w;
        scene_h = disp_h;
    }
    InterlockedExchange(&g_fsr_active_mode, mode);
    InterlockedExchange(&g_last_disp_w, disp_w);
    InterlockedExchange(&g_last_disp_h, disp_h);
    InterlockedExchange(&g_last_scene_w, scene_w);
    InterlockedExchange(&g_last_scene_h, scene_h);
}

/* __thiscall wrapper for sub_BE54E0(ecx = int *windowParms) */
static __declspec(naked) void hook_windowparms_319(void)
{
    __asm {
        push ecx
        call dword ptr [g_orig_windowparms]
        pop ecx
        push eax
        push ecx
        call apply_windowparms_scale
        add esp, 4
        pop eax
        ret
    }
}

/* __cdecl wrapper for sub_BDA320 at 0x00C12B1A inside sub_C12670 */
typedef int(__cdecl *draw_quad_fn)(int, float, float, float, float, float, float, float, float, int);
static int __cdecl hook_resample_draw_319(int mat, float x, float y, float w, float h,
                                          float s0, float t0, float s1, float t1, int color)
{
    if (run_fsr1_upscale_319())
        return 0;
    return ((draw_quad_fn)g_orig_resample_draw)(mat, x, y, w, h, s0, t0, s1, t1, color);
}

/* __cdecl wrapper for sub_C12670 at 0x00C1EF28 inside sub_C1EFF0 */
typedef int(__cdecl *postfx_fn)(int);
static int __cdecl hook_postfx_319(int view_info)
{
    int r = ((postfx_fn)g_orig_postfx)(view_info);
    if (g_fsr_mode == R1XO_FSR_OFF && g_fsr_dev != NULL)
        r1xo_fsr1_release_resources();
    else
        run_fsr1_native_rcas_319();
    return r;
}

/* __cdecl wrapper for sub_BE6960 (D3D9 Reset / ResetEx) at 0x00BE6C5F */
typedef char(__cdecl *reset_fn)(void);
static char __cdecl hook_reset_319(void)
{
    r1xo_fsr1_release_resources();
    return ((reset_fn)g_orig_reset)();
}

/* Naked wrappers for __usercall sub_BE6200(edi, esi) at 0x00BE03B1 and 0x00BE65B8 */
static __declspec(naked) void hook_shutdown1_319(void)
{
    __asm {
        pushfd
        pushad
        call r1xo_fsr1_release_resources
        popad
        popfd
        jmp dword ptr [g_orig_shutdown1]
    }
}

static __declspec(naked) void hook_shutdown2_319(void)
{
    __asm {
        pushfd
        pushad
        call r1xo_fsr1_release_resources
        popad
        popfd
        jmp dword ptr [g_orig_shutdown2]
    }
}

/* ---- Configuration, Commands & Status ---- */

static void load_ini_config(void)
{
    char ini[MAX_PATH], buf[64];
    r1cfg_ini_path(ini, sizeof ini);
    ini[sizeof ini - 1] = 0;

    int mode = r1cfg_int(ini, "r1xo_fsr_mode", R1XO_FSR_OFF);
    int rcas = r1cfg_int(ini, "r1xo_fsr_rcas", 1) != 0 ? 1 : 0;
    float stops = 0.2f;
    buf[0] = 0;
    r1cfg_get(ini, "r1xo_fsr_sharpness", "", buf, sizeof buf);
    if (buf[0]) {
        char *end = NULL;
        double v = strtod(buf, &end);
        if (end != buf)
            stops = clamp_sharpness((float)v);
    }

    InterlockedExchange(&g_fsr_mode, clamp_mode(mode));
    InterlockedExchange(&g_fsr_rcas, rcas);
    InterlockedExchange(&g_fsr_sharpness_milli, (LONG)(stops * 1000.0f + 0.5f));
}

extern "C" void r1xo_fsr1_install_early_319(void)
{
    LONG mask = 0;
    load_ini_config();

    if (patch_call(EA319_FSR_WINDOWPARMS_SITE, EA319_FSR_WINDOWPARMS_TARGET,
                   (void *)hook_windowparms_319, &g_orig_windowparms))
        mask |= FSR_HOOK_WINDOWPARMS;

    if (patch_call(EA319_FSR_RESAMPLE_SITE, EA319_FSR_RESAMPLE_TARGET,
                   (void *)hook_resample_draw_319, &g_orig_resample_draw))
        mask |= FSR_HOOK_RESAMPLE;

    if (patch_call(EA319_FSR_POSTFX_SITE, EA319_FSR_POSTFX_TARGET,
                   (void *)hook_postfx_319, &g_orig_postfx))
        mask |= FSR_HOOK_POSTFX;

    if (patch_call(EA319_FSR_RESET_SITE, EA319_FSR_RESET_TARGET,
                   (void *)hook_reset_319, &g_orig_reset))
        mask |= FSR_HOOK_RESET;

    if (patch_call(EA319_FSR_SHUTDOWN_SITE1, EA319_FSR_SHUTDOWN_TARGET,
                   (void *)hook_shutdown1_319, &g_orig_shutdown1) &&
        patch_call(EA319_FSR_SHUTDOWN_SITE2, EA319_FSR_SHUTDOWN_TARGET,
                   (void *)hook_shutdown2_319, &g_orig_shutdown2))
        mask |= FSR_HOOK_SHUTDOWN;

    InterlockedExchange(&g_fsr_hooks, mask);
}

extern "C" void r1xo_fsr1_report_early(void)
{
    LONG m = g_fsr_hooks;
    int mode = (int)g_fsr_mode;
    float stops = (float)g_fsr_sharpness_milli * 0.001f;
    out(BRAND_LOG_PREFIX "fsr1: hooks=0x%02lx (win=%d resample=%d postfx=%d reset=%d shutdown=%d) "
                         "mode=%d (%s) rcas=%d sharpness=%.2f\n",
        (unsigned long)m,
        (m & FSR_HOOK_WINDOWPARMS) ? 1 : 0,
        (m & FSR_HOOK_RESAMPLE) ? 1 : 0,
        (m & FSR_HOOK_POSTFX) ? 1 : 0,
        (m & FSR_HOOK_RESET) ? 1 : 0,
        (m & FSR_HOOK_SHUTDOWN) ? 1 : 0,
        mode, r1xo_fsr1_mode_name(mode), (int)g_fsr_rcas, (double)stops);
}

extern "C" void r1xo_fsr1_load_config(void)
{
    load_ini_config();
}

extern "C" void r1xo_fsr1_set_mode(int mode, int save_ini)
{
    char buf[16];
    mode = clamp_mode(mode);
    InterlockedExchange(&g_fsr_mode, mode);
    if (save_ini) {
        _snprintf(buf, sizeof buf, "%d", mode);
        buf[sizeof buf - 1] = 0;
        save_ini_key("r1xo_fsr_mode", buf);
    }
}

extern "C" void r1xo_fsr1_set_sharpness(float stops, int save_ini)
{
    char buf[32];
    stops = clamp_sharpness(stops);
    InterlockedExchange(&g_fsr_sharpness_milli, (LONG)(stops * 1000.0f + 0.5f));
    if (save_ini) {
        _snprintf(buf, sizeof buf, "%.2f", (double)stops);
        buf[sizeof buf - 1] = 0;
        save_ini_key("r1xo_fsr_sharpness", buf);
    }
}

extern "C" void r1xo_fsr1_set_rcas(int enabled, int save_ini)
{
    int on = enabled ? 1 : 0;
    InterlockedExchange(&g_fsr_rcas, on);
    if (save_ini)
        save_ini_key("r1xo_fsr_rcas", on ? "1" : "0");
}

extern "C" void r1xo_fsr1_request_apply(void)
{
    Cbuf_AddText("vid_restart\n");
}

extern "C" void r1xo_fsr1_get_status(struct r1xo_fsr1_status *st)
{
    int dw = (int)g_last_disp_w, dh = (int)g_last_disp_h;
    int sw = (int)g_last_scene_w, sh = (int)g_last_scene_h;
    int want_w = dw, want_h = dh;

    if (!st)
        return;
    memset(st, 0, sizeof *st);
    if (g_engine && g_engine->build == BUILD_RETAIL_319) {
        __try {
            int vd_w = *(int *)A(EA319_VID_DISPLAY_W);
            int vd_h = *(int *)A(EA319_VID_DISPLAY_H);
            int vs_w = *(int *)A(EA319_VID_SCENE_W);
            int vs_h = *(int *)A(EA319_VID_SCENE_H);
            if (vd_w > 0 && vd_h > 0) {
                dw = vd_w;
                dh = vd_h;
            }
            if (vs_w > 0 && vs_h > 0) {
                sw = vs_w;
                sh = vs_h;
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }

    st->mode = (int)g_fsr_mode;
    st->active_mode = (int)g_fsr_active_mode;
    st->rcas_enabled = (int)g_fsr_rcas;
    st->sharpness = (float)g_fsr_sharpness_milli * 0.001f;
    st->display_w = dw;
    st->display_h = dh;
    st->scene_w = sw;
    st->scene_h = sh;
    if (dw > 0 && dh > 0 && sw > 0 && sh > 0) {
        r1xo_fsr1_calc_scene_size(dw, dh, st->mode, &want_w, &want_h);
        st->needs_vid_restart = (want_w != sw || want_h != sh) ? 1 : 0;
    }
    st->hooks_installed = (int)g_fsr_hooks;
    st->easu_ready = g_ps_easu != NULL ? 1 : 0;
    st->rcas_ready = g_ps_rcas != NULL ? 1 : 0;
    st->frames_easu = (unsigned)g_frames_easu;
    st->frames_rcas = (unsigned)g_frames_rcas;
}

static int parse_mode_arg(const char *arg)
{
    if (!_stricmp(arg, "off") || !strcmp(arg, "0"))
        return R1XO_FSR_OFF;
    if (!_stricmp(arg, "ultra") || !_stricmp(arg, "ultraquality") || !strcmp(arg, "1"))
        return R1XO_FSR_ULTRA_QUALITY;
    if (!_stricmp(arg, "quality") || !strcmp(arg, "2"))
        return R1XO_FSR_QUALITY;
    if (!_stricmp(arg, "balanced") || !strcmp(arg, "3"))
        return R1XO_FSR_BALANCED;
    if (!_stricmp(arg, "performance") || !_stricmp(arg, "perf") || !strcmp(arg, "4"))
        return R1XO_FSR_PERFORMANCE;
    if (!_stricmp(arg, "native") || !_stricmp(arg, "rcas") || !strcmp(arg, "5"))
        return R1XO_FSR_NATIVE_RCAS;
    return -1;
}

static void print_fsr_status(void)
{
    struct r1xo_fsr1_status st;
    r1xo_fsr1_get_status(&st);
    out("r1xo_fsr: mode=%d (%s) rcas=%d sharpness=%.2f stops\n"
        "  display=%dx%d  scene=%dx%d  hooks=0x%02x  easuFrames=%u  rcasFrames=%u%s\n",
        st.mode, r1xo_fsr1_mode_name(st.mode), st.rcas_enabled, (double)st.sharpness,
        st.display_w, st.display_h, st.scene_w, st.scene_h,
        st.hooks_installed, st.frames_easu, st.frames_rcas,
        st.needs_vid_restart ? "  (run 'r1xo_fsr apply' or 'vid_restart' to apply scene resolution)" : "");
}

static void __cdecl cmd_r1xo_fsr(void)
{
    if (Cmd_Argc() >= 2) {
        const char *a1 = Cmd_Argv(1);
        int m = parse_mode_arg(a1);
        if (m >= 0) {
            r1xo_fsr1_set_mode(m, 1);
        } else if (!_stricmp(a1, "sharpness") && Cmd_Argc() >= 3) {
            r1xo_fsr1_set_sharpness((float)atof(Cmd_Argv(2)), 1);
        } else if (!_stricmp(a1, "rcas") && Cmd_Argc() >= 3) {
            r1xo_fsr1_set_rcas(atoi(Cmd_Argv(2)) != 0, 1);
        } else if (!_stricmp(a1, "apply")) {
            r1xo_fsr1_request_apply();
            out("r1xo_fsr: queued vid_restart to apply scene resolution\n");
            return;
        } else if (_stricmp(a1, "status") != 0) {
            out("usage: r1xo_fsr [status|off|ultra|quality|balanced|performance|native|"
                "sharpness <0..2>|rcas <0|1>|apply]\n");
            return;
        }
    }
    print_fsr_status();
}

static void __cdecl cmd_r1xo_fsr_mode(void)
{
    if (Cmd_Argc() >= 2) {
        int m = parse_mode_arg(Cmd_Argv(1));
        if (m >= 0)
            r1xo_fsr1_set_mode(m, 1);
    }
    print_fsr_status();
}

static void __cdecl cmd_r1xo_fsr_sharpness(void)
{
    if (Cmd_Argc() >= 2)
        r1xo_fsr1_set_sharpness((float)atof(Cmd_Argv(1)), 1);
    print_fsr_status();
}

static void __cdecl cmd_r1xo_fsr_rcas(void)
{
    if (Cmd_Argc() >= 2)
        r1xo_fsr1_set_rcas(atoi(Cmd_Argv(1)) != 0, 1);
    print_fsr_status();
}

extern "C" void r1xo_fsr1_register(void)
{
    command_add("r1xo_fsr", cmd_r1xo_fsr);
    command_add("r1xo_fsr_mode", cmd_r1xo_fsr_mode);
    command_add("r1xo_fsr_sharpness", cmd_r1xo_fsr_sharpness);
    command_add("r1xo_fsr_rcas", cmd_r1xo_fsr_rcas);
}
