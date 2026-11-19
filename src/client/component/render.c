/* ---- on-screen version string and the overlay's frame hooks ----
 * The per-frame 2D pass (QA 0x4700C0) ends by emitting a marker render command via 0x47010F ->
 * 0xAA7300. A call-site hook there runs on the main thread once per frame in every connection
 * state, so text queued with R_AddCmdDrawText (0xAA61A0) lands inside the 2D frame.
 *
 * 3.19.26.22 has the same code: the 2D pass 0x4754C0 ends with 0x47550C -> 0xBEC880 (the same marker
 * command, 0x4001F), R_AddCmdDrawText is 0xBEB720 (byte-identical up to its globals), the dev font is loaded
 * into 0x1C1F6C8 by the same "fonts/smallDevFont" call and the FPS graph reads the same placement struct
 * at 0x1C2B1A0. Every site is checked before it is patched (patch_call), so a different exe gets no hook. */
#include "std_include.h"
#include "game/game.h"
#include "utils/hook.h"
#include "component/components.h"
#include "component/overlay.h"

/* everything render.c and the overlay need from one build (IDA addresses) */
struct render_build {
    unsigned frame_site, frame_marker;  /* main thread, end of the 2D pass: call marker */
    unsigned endframe_site, endframe;   /* render thread, call right before the frame's EndScene */
    unsigned draw_text;                 /* R_AddCmdDrawText, cdecl(text, maxChars, font, x, y, xScale, yScale, rot,
                                           color*, style) */
    unsigned font;                      /* small dev font handle, set by the renderer init */
    unsigned scrplace;                  /* float[]: [0],[1] pixel scale, [8],[9] screen width, height */
    unsigned color_white;               /* float[4] 1,1,1,1 */
    struct overlay_engine overlay;
};

static const struct render_build g_qa = {
    0x47010Fu, 0xAA7300u, 0xA98795u, 0xAD3DA0u, 0xAA61A0u, 0x1A1AD98u, 0x1A32500u, 0xC51388u,
    {0x103208Cu, 0x3749AACu, 0x1A2E7E4u, 0x1A2E7ECu, 0, 0},
};

static const struct render_build g_319 = {
    EA319_FRAME_SITE, EA319_FRAME_MARKER, EA319_ENDFRAME_SITE, EA319_ENDFRAME, EA319_DRAW_TEXT, EA319_DEV_FONT,
    EA319_SCRPLACE, EA319_COLOR_WHITE,
    {EA319_DX_DEVICE, EA319_HWND, EA319_KEYCATCHERS, EA319_CONNSTATE, 0, 1}, /* browser on: it uses only these */
};

static const struct render_build *rb(void)
{
    return g_engine && g_engine->build == BUILD_RETAIL_319 ? &g_319 : &g_qa;
}

typedef const char *(__cdecl *DrawText_t)(const char *, int, int, float, float, float, float, float,
                                          int, int);
static void *g_orig_frame;
static volatile LONG g_show_version = 1;
static char g_banner[200];
static float g_banner_color[4] = {255 / 255.0f, 218 / 255.0f, 233 / 255.0f, 0.90f}; /* pink, rgb (255, 218, 233), alpha 0.9 */

static void __cdecl draw_banner(void)
{
    const struct render_build *b = rb();
    int font = *(int *)A(b->font);
    float *sc = (float *)A(b->scrplace);
    const char *sample;
    int connstate = *(const int *)A(b->overlay.connstate), top;
    overlay_game_frame();
    if (g_engine->build == BUILD_RETAIL_319)
        menu_scene_frame();
    sample = textcolor_sample();
    /* 3.19 in a match: the bottom left is the health / score bars, so the banner moves to the top centre */
    top = g_show_version && g_engine->build == BUILD_RETAIL_319 && connstate == 10;
    /* r1_drawFps / r1_drawNet / r1_drawSpeed / r1_drawCamera; the banner's lines, for the bottom-left corner */
    hudinfo_draw(A(b->draw_text), font, sc, connstate, !g_show_version ? 0 : (sample ? 1 : 0) + !top,
                 top);
    thirdperson_frame(*(const int *)A(b->overlay.connstate));                       /* cx_thirdperson */
    weappredict_frame(*(const int *)A(b->overlay.connstate));                       /* cx_weappredict auto */
    if (!g_show_version || font == 0 || font == -1)
        return;
    if (g_engine->build == BUILD_RETAIL_319) /* its dvars have numbers for names: no player name to show */
        _snprintf(g_banner, sizeof g_banner - 1, "r1-mod MP %s build %s %s %s win-x86 | %s", R1_VERSION_LONG, R1_BUILD_NUM,
                  R1_BRANCH, R1_STAMP, engine_build_label());
    else
        _snprintf(g_banner, sizeof g_banner - 1, "r1-mod MP %s build %s %s %s win-x86 | %s | %s", R1_VERSION_LONG,
                  R1_BUILD_NUM, R1_BRANCH, R1_STAMP, engine_build_label(), name_dvar_value());
    g_banner[sizeof g_banner - 1] = 0;
    /* bottom-left, in pixels: sc[8], sc[9] are the screen width/height (1920 x 1080 here), sc[0],
     * sc[1] the pixel scale of the 853 x 480 virtual space; sc[14..17] are the safe-area margins
     * that the FPS graph anchors to, which put the first version at the top right */
    if (top) /* first line at the top, centred: margin 6 + one 12-unit line, as hudinfo.c lays out its lines */
        ((DrawText_t)A(b->draw_text))(g_banner, 0x7FFFFFFF, font,
                                      (sc[8] - hudinfo_text_width(g_banner, font) * sc[0] * 0.5f) * 0.5f,
                                      sc[1] * 18.0f, sc[0] * 0.5f, sc[1] * 0.5f, 0.0f, (int)g_banner_color, 0);
    else
        ((DrawText_t)A(b->draw_text))(g_banner, 0x7FFFFFFF, font, sc[0] * 6.0f, sc[9] - sc[1] * 6.0f,
                                      sc[0] * 0.5f, sc[1] * 0.5f, 0.0f, (int)g_banner_color, 0);
    /* cx_textcolors show: one line of every colour code above the banner (at the bottom left either way) */
    if (sample)
        ((DrawText_t)A(b->draw_text))(sample, 0x7FFFFFFF, font, sc[0] * 6.0f, sc[9] - sc[1] * (top ? 6.0f : 18.0f),
                                      sc[0] * 0.5f, sc[1] * 0.5f, 0.0f, (int)A(b->color_white), 0);
}

static __declspec(naked) void frame_hook(void)
{
    __asm {
        pushfd
        pushad
        call draw_banner
        popad
        popfd
        jmp dword ptr [g_orig_frame]
    }
}

int render_install_frame_hook(void)
{
    const struct render_build *b = rb();
    return patch_call(b->frame_site, b->frame_marker, (void *)frame_hook, &g_orig_frame);
}

/* The renderer's end of frame (QA 0xA986B0, called by the backend 0xA99FE0 or the single-threaded
 * path 0xAA5690; 3.19 0xBE07F0, called from 0xBE221B and 0xBEAC6F) calls QA 0xAD3DA0 / 3.19 0xC1AE70
 * right before its EndScene; the overlay draws after that call, while the scene is still open
 * (overlay.cpp). cdecl, one argument, result unused. */
static void *g_orig_endframe;

static void __cdecl endframe_hook(void *arg)
{
    ((void(__cdecl *)(void *))g_orig_endframe)(arg);
    overlay_render_scene();
}

int render_install_endframe_hook(void)
{
    const struct render_build *b = rb();
    return patch_call(b->endframe_site, b->endframe, (void *)endframe_hook, &g_orig_endframe);
}

/* the overlay's engine globals for the running build; call before the hooks go in */
void render_start_overlay(void)
{
    overlay_start(&rb()->overlay);
}

/* cx_version [0|1]   show or hide the banner */
static void __cdecl cmd_cx_version(void)
{
    if (Cmd_Argc() >= 2)
        g_show_version = atoi(Cmd_Argv(1)) != 0;
    out("version banner %s\n", g_show_version ? "on" : "off");
}

static void __cdecl cmd_cx_browser(void)
{
    overlay_toggle_browser();
}

static void __cdecl cmd_cx_statspanel(void)
{
    overlay_toggle_stats();
}

/* cx_shot <file.bmp>   the next frame, as the game drew it, written to a 32-bit BMP */
static void __cdecl cmd_cx_shot(void)
{
    if (Cmd_Argc() < 2) {
        out("cx_shot <file.bmp>\n");
        return;
    }
    overlay_shot(Cmd_Argv(1));
}

void render_register(void)
{
    command_add("cx_shot", cmd_cx_shot);
    command_add("cx_version", cmd_cx_version);
    command_add("cx_statspanel", cmd_cx_statspanel);
    if (g_engine->build == BUILD_RETAIL_319)
        return; /* the server browser is QA-only */
    command_add("cx_browser", cmd_cx_browser);
}
