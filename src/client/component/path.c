/* ---- path trail: where the player went and how fast, 3.19 only, cheats only ----
 * The predicted player state's origin and velocity are recorded every frame on the main thread (from render.c's 2D
 * hook, through collision_frame) into a ring; collision.c draws them with the debug collision scene on the render
 * thread: a line through the past origins coloured by horizontal speed (blue slow, green, yellow, red at
 * r1_drawPathSpeed), and the current velocity as a line from the feet to where the player would be in a quarter of a
 * second. Like debug collision it shows only while the server allows cheats.
 *
 * Dvars (registered by `cx_path install`, queued at start; saved in r1-mod.ini):
 *   r1_drawPath       0 off, 1 trail, 2 velocity, 3 both
 *   r1_drawPathTime   seconds of trail kept, default 10
 *   r1_drawPathSpeed  speed (units/s) drawn red, default 400
 * cx_path            settings and the trail's length; cx_path clear forgets the trail
 *
 * playerState at the start of cg (cgaz.c): origin +48, velocity +60. */
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"
#include "component/overlay.h"
#include <math.h>

#define CONNSTATE_ACTIVE 10
#define CG_XOR           0xFBB2C97Au
#define A319_CG_TABLE    0x1C1D188u
#define A319_CG_KEY      0x82C3B58u
#define DVAR_VALUE       0x0C
#define PS_ORIGIN        48
#define PS_VELOCITY      60

typedef unsigned char *(__cdecl *reg_int_fn)(const char *, int, int, int, int, const char *);
typedef unsigned char *(__cdecl *reg_float_fn)(const char *, float, float, float, int, const char *);

static struct path_point g_ring[PATH_RING];
static volatile LONG g_count;   /* points written in all */
static volatile LONG g_cleared; /* the first point of the current trail */
static float g_vel[3], g_org[3]; /* this frame's, recorded or not */
static int g_mode, g_mode_saved;
static float g_time = 10.0f, g_time_saved = 10.0f, g_speed = 400.0f, g_speed_saved = 400.0f;
static unsigned char *g_dmode, *g_dtime, *g_dspeed;
static int g_installed, g_frames;
static DWORD g_last_point;

static int is_319(void)
{
    return g_engine && g_engine->build == BUILD_RETAIL_319;
}

static void ini_path(char *ini)
{
    _snprintf(ini, MAX_PATH, "%sr1-mod.ini", g_dir);
    ini[MAX_PATH - 1] = 0;
}

static void sync_settings(void)
{
    char text[32];
    __try {
        if (g_dmode) {
            int v = *(const int *)(g_dmode + DVAR_VALUE);
            g_mode = v < 0 ? 0 : v > 3 ? 3 : v;
        }
        if (g_dtime) {
            float v = *(const float *)(g_dtime + DVAR_VALUE);
            g_time = v != v || v < 1.0f ? 1.0f : v > 120.0f ? 120.0f : v;
        }
        if (g_dspeed) {
            float v = *(const float *)(g_dspeed + DVAR_VALUE);
            g_speed = v != v || v < 50.0f ? 50.0f : v > 5000.0f ? 5000.0f : v;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    if (g_mode != g_mode_saved) {
        g_mode_saved = g_mode;
        _snprintf(text, sizeof text, "%d", g_mode);
        ini_save("path", text);
    }
    if (g_time != g_time_saved) {
        g_time_saved = g_time;
        _snprintf(text, sizeof text, "%g", (double)g_time);
        ini_save("path_time", text);
    }
    if (g_speed != g_speed_saved) {
        g_speed_saved = g_speed;
        _snprintf(text, sizeof text, "%g", (double)g_speed);
        ini_save("path_speed", text);
    }
}

int path_mode(void)
{
    return g_mode;
}

float path_time(void)
{
    return g_time;
}

float path_speed(void)
{
    return g_speed;
}

LONG path_first(void)
{
    return g_cleared;
}

LONG path_count(void)
{
    return g_count;
}

const struct path_point *path_point_at(LONG n)
{
    return &g_ring[(unsigned long)n % PATH_RING];
}

void path_velocity(float *vel)
{
    memcpy(vel, g_vel, sizeof g_vel);
}

void path_origin(float *org)
{
    memcpy(org, g_org, sizeof g_org);
}

void path_clear(void)
{
    g_cleared = g_count;
}

/* main thread, every frame (collision_frame) */
void path_frame(int connstate)
{
    unsigned key;
    const unsigned char *ps;
    float org[3], vel[3];
    DWORD now;
    struct path_point *p;
    if (++g_frames % 10 == 0)
        sync_settings();
    if (!g_mode || !is_319())
        return;
    if (connstate != CONNSTATE_ACTIVE || !game_cheats_allowed()) {
        if (g_count != g_cleared)
            path_clear(); /* a new match starts a new trail */
        return;
    }
    __try {
        key = *(volatile unsigned *)A(A319_CG_KEY);
        if (key > 64)
            return;
        ps = (const unsigned char *)(((volatile unsigned *)A(A319_CG_TABLE))[key] ^ CG_XOR);
        if ((uintptr_t)ps < 0x10000)
            return;
        memcpy(org, ps + PS_ORIGIN, sizeof org);
        memcpy(vel, ps + PS_VELOCITY, sizeof vel);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return;
    }
    if (org[0] != org[0] || vel[0] != vel[0])
        return;
    memcpy(g_vel, vel, sizeof g_vel);
    memcpy(g_org, org, sizeof g_org);
    now = GetTickCount();
    if (g_count != g_cleared) {
        const struct path_point *last = path_point_at(g_count - 1);
        float d[3] = {org[0] - last->org[0], org[1] - last->org[1], org[2] - last->org[2]};
        float moved2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
        if (moved2 > 512.0f * 512.0f) /* a spawn or a teleport: a new trail */
            path_clear();
        else if (moved2 < 1.0f || now - g_last_point < 15)
            return;
    }
    g_last_point = now;
    p = &g_ring[(unsigned long)g_count % PATH_RING];
    memcpy(p->org, org, sizeof org);
    p->speed = sqrtf(vel[0] * vel[0] + vel[1] * vel[1]);
    p->time = now;
    MemoryBarrier();
    InterlockedIncrement(&g_count);
    if (g_count - g_cleared > PATH_RING - 64)
        g_cleared = g_count - (PATH_RING - 64);
}

static void __cdecl cmd_cx_path(void)
{
    const char *a = Cmd_Argc() >= 2 ? Cmd_Argv(1) : "";
    if (!strcmp(a, "install")) {
        if (g_installed || !is_319())
            return;
        g_dmode = ((reg_int_fn)A(EA319_DVAR_REGISTER_INT))("r1_drawPath", g_mode, 0, 3, 0,
                                                            "Path trail (cheats only): 0 off, 1 trail, 2 velocity, 3 both");
        g_dtime = ((reg_float_fn)A(EA319_DVAR_REGISTER_FLOAT))("r1_drawPathTime", g_time, 1.0f, 120.0f, 0,
                                                                "Path trail: seconds kept");
        g_dspeed = ((reg_float_fn)A(EA319_DVAR_REGISTER_FLOAT))("r1_drawPathSpeed", g_speed, 50.0f, 5000.0f, 0,
                                                                 "Path trail: horizontal speed drawn red (units/s)");
        g_installed = g_dmode ? 1 : -1;
        return;
    }
    if (!is_319()) {
        out("cx_path: 3.19 only\n");
        return;
    }
    if (!strcmp(a, "clear")) {
        path_clear();
        out("cx_path: trail cleared\n");
        return;
    }
    out("r1_drawPath %d (0 off, 1 trail, 2 velocity, 3 both), %g s kept, red at %g units/s; %ld points in the trail; "
        "%s\n", g_mode, (double)g_time, (double)g_speed, (long)(g_count - g_cleared),
        game_cheats_allowed() ? "cheats are on" : "cheats are OFF, so nothing is drawn or recorded now");
}

void path_register(void)
{
    char ini[MAX_PATH], text[32];
    ini_path(ini);
    g_mode = g_mode_saved = GetPrivateProfileIntA("r1-mod", "path", 0, ini) & 3;
    GetPrivateProfileStringA("r1-mod", "path_time", "10", text, sizeof text, ini);
    g_time = g_time_saved = (float)atof(text);
    if (g_time < 1.0f || g_time > 120.0f)
        g_time = g_time_saved = 10.0f;
    GetPrivateProfileStringA("r1-mod", "path_speed", "400", text, sizeof text, ini);
    g_speed = g_speed_saved = (float)atof(text);
    if (g_speed < 50.0f || g_speed > 5000.0f)
        g_speed = g_speed_saved = 400.0f;
    command_add("cx_path", cmd_cx_path);
}

void path_start(void)
{
    if (is_319())
        Cbuf_AddText("cx_path install\n");
}
