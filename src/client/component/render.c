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
static char g_banner[200];
/* white, a little transparent */
static float g_banner_color[4] = {1.0f, 1.0f, 1.0f, 0.85f};
static float g_banner_shadow[4] = {0.0f, 0.0f, 0.0f, 0.55f};

static void __cdecl draw_banner(void)
{
    const struct render_build *b = rb();
    int font = *(int *)A(b->font);
    float *sc = (float *)A(b->scrplace);
    const char *sample;
    int connstate = *(const int *)A(b->overlay.connstate), show = hudinfo_version_on();
    console_frame(); /* one queued console line (r1-mod_in.txt, console window, overlay) */
    overlay_game_frame();
    if (g_engine->build == BUILD_RETAIL_319) {
        scaleform_frame_319();
        menu_scene_frame();
        scorebar_frame_319(connstate); /* menu HUD team bars: ui_scorelimit >= the leading score */
        card319_frame(connstate);      /* r1card: rank and playercard for other players' killcams */
        gamepad_frame();               /* cx_gpad: controller buttons, menu keys and cursor */
    }
    sample = textcolor_sample();
    /* r1_drawFps / r1_drawNet / r1_drawSpeed / r1_drawCamera; the banner's lines, for the bottom-left corner */
    hudinfo_draw(A(b->draw_text), font, sc, connstate, show ? (sample ? 2 : 1) : 0);
    if (g_engine->build == BUILD_RETAIL_319) {
        collision_frame(connstate);                      /* r1_drawCollision: this frame's camera for the overlay */
        devgui_frame(connstate);                         /* DevGui: queued dvar changes, the sun, the day cycle */
        cgaz_draw(A(b->draw_text), font, sc, connstate); /* r1_drawCgaz */
    }
    thirdperson_frame(connstate);  /* cx_thirdperson */
    entlog_frame();                /* cx_entlog: drawn vs snapshot position of one entity (3.19) */
    weappredict_frame(connstate);  /* cx_weappredict auto */
    if (!show || font == 0 || font == -1)
        return;
    /* one line in the layout of the old console builds' version string:
     * "<game> MP <version> build <n> <label> <time> <platform>", then the engine this runs on */
    if (g_engine->build == BUILD_RETAIL_319) /* its dvars have numbers for names: no player name to show */
        _snprintf(g_banner, sizeof g_banner - 1, BRAND_BANNER_PREFIX " %s build %s %s %s win-x86 | %s", R1_VERSION_LONG, R1_BUILD_NUM,
                  R1_BRANCH, R1_STAMP, engine_build_label());
    else
        _snprintf(g_banner, sizeof g_banner - 1, BRAND_BANNER_PREFIX " %s build %s %s %s win-x86 | %s | %s", R1_VERSION_LONG,
                  R1_BUILD_NUM, R1_BRANCH, R1_STAMP, engine_build_label(), name_dvar_value());
    g_banner[sizeof g_banner - 1] = 0;
    /* bottom-left, in pixels: sc[8], sc[9] are the screen width/height (1920 x 1080 here), sc[0],
     * sc[1] the pixel scale of the 853 x 480 virtual space; sc[14..17] are the safe-area margins
     * that the FPS graph anchors to, which put the first version at the top right */
    /* a dark copy one pixel down-right first: the drop shadow that keeps it readable over bright maps */
    ((DrawText_t)A(b->draw_text))(g_banner, 0x7FFFFFFF, font, sc[0] * 6.0f + 1.0f, sc[9] - sc[1] * 6.0f + 1.0f,
                                  sc[0] * 0.5f, sc[1] * 0.5f, 0.0f, (int)g_banner_shadow, 0);
    ((DrawText_t)A(b->draw_text))(g_banner, 0x7FFFFFFF, font, sc[0] * 6.0f, sc[9] - sc[1] * 6.0f,
                                  sc[0] * 0.5f, sc[1] * 0.5f, 0.0f, (int)g_banner_color, 0);
    /* cx_textcolors show: one line of every colour code above the banner */
    if (sample)
        hudinfo_draw_shadowed(A(b->draw_text), sample, font, sc[0] * 6.0f, sc[9] - sc[1] * 18.0f, sc[0] * 0.5f,
                              sc[1] * 0.5f, (const void *)A(b->color_white), sc);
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

/* 3.19's HUD voice bar (GVoiceChatBar: battery + speaker volume, bottom left). The per-frame HUD update 0x752D50 calls
 * 0x752BE0 at 0x752D8D, which shows it through the movie's cppShowGVoiceBar (hides it through cppHideGVoiceBar);
 * there is no voice chat here, so the call is replaced by one that does nothing and the bar stays at its start state,
 * hidden. show_voice_bar=1 in r1-mod.ini leaves it alone. */
static int __cdecl no_voice_bar(void)
{
    return 0;
}

int render_install_frame_hook(void)
{
    const struct render_build *b = rb();
    if (g_engine->build == BUILD_RETAIL_319) {
        char ini[MAX_PATH];
        _snprintf(ini, sizeof ini, "%sr1-mod.ini", g_dir);
        ini[MAX_PATH - 1] = 0;
        if (!GetPrivateProfileIntA("r1-mod", "show_voice_bar", 0, ini))
            patch_call(0x752D8Du, 0x752BE0u, (void *)no_voice_bar, NULL);
    }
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

/* cx_version [0|1]   show or hide the banner; no argument toggles it (= r1_drawVersion, saved as draw_version) */
static void __cdecl cmd_cx_version(void)
{
    hudinfo_set_version(Cmd_Argc() >= 2 ? atoi(Cmd_Argv(1)) != 0 : !hudinfo_version_on());
    out("version banner %s (r1_drawVersion, cx_version toggles)\n", hudinfo_version_on() ? "on" : "off");
}

static void __cdecl cmd_cx_browser_join(void)
{
    if (Cmd_Argc() < 2) {
        out("usage: cx_browser_join <ip:port>   (a server in the browser's list)\n");
        return;
    }
    overlay_browser_join(Cmd_Argv(1));
}

static void __cdecl cmd_cx_browser_refresh(void)
{
    overlay_browser_refresh();
    out("cx_browser_refresh: asking the master\n");
}

static void __cdecl cmd_cx_browser(void)
{
    overlay_toggle_browser();
}

/* cx_console [0|1]   open or close the overlay console (` does the same); no argument toggles */
static void __cdecl cmd_cx_console(void)
{
    overlay_set_console(Cmd_Argc() >= 2 ? atoi(Cmd_Argv(1)) != 0 : -1);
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

/* cx_dx    the Direct3D 9 device and Scaleform arena state (3.19 only, read-only) */
static void __cdecl cmd_cx_dx(void)
{
    unsigned char lost, extended, allocfail;
    unsigned present, gpudone, gpusubmit, low, upper, segs;
    uintptr_t dev;

    if (!g_engine || g_engine->build != BUILD_RETAIL_319) {
        out("cx_dx: 3.19 only\n");
        return;
    }
    __try {
        dev = *(const uintptr_t *)A(EA319_DX_DEVICE);
        lost = *(const unsigned char *)A(EA319_DX_LOST);
        extended = *(const unsigned char *)A(EA319_DX_EXTENDED);
        allocfail = *(const unsigned char *)A(EA319_DX_ALLOCFAIL);
        present = *(const unsigned *)A(EA319_DX_PRESENTCLK);
        gpudone = *(const unsigned *)A(EA319_DX_GPUDONE);
        gpusubmit = *(const unsigned *)A(EA319_DX_GPUSUBMIT);
        low = *(const unsigned *)A(EA319_ARENA_LOW);
        upper = *(const unsigned *)A(EA319_ARENA_UPPER);
        segs = *(const unsigned *)A(EA319_SF_SEGMENTS);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out("cx_dx: read faulted (0x%08X)\n", GetExceptionCode());
        return;
    }
    out("cx_dx: device=%08X lost=%u extended=%u allocfail=%u presentClock=%u gpuDone=%u gpuSubmitted=%u arena=%u/%u sfSegments=%u/64\n",
        (unsigned)dev, lost, extended, allocfail, present, gpudone, gpusubmit, low, upper, segs);
}

void render_register(void)
{
    command_add("cx_shot", cmd_cx_shot);
    command_add("cx_version", cmd_cx_version);
    command_add("cx_statspanel", cmd_cx_statspanel);
    command_add("cx_console", cmd_cx_console);
    /* the server browser runs on both builds (F6; render.c's 3.19 row turns it on) */
    command_add("cx_browser", cmd_cx_browser);
    command_add("cx_browser_join", cmd_cx_browser_join);
    command_add("cx_browser_refresh", cmd_cx_browser_refresh);
    command_add("cx_dx", cmd_cx_dx);
}
