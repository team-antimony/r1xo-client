/* ---- strafe HUD (CGaz) and a centre speed meter, 3.19 only ----
 * A bar across the screen under the crosshair that shows, for the keys being held, which way to point the view
 * to gain speed while strafing. The crosshair is the current wish direction (view yaw turned by the forward /
 * right keys); the coloured spans are where the wish direction would have to point:
 *   grey    no gain: the wish direction is too close to the velocity (v·d >= wishspeed)
 *   dark green  some gain: the speed added is capped by wishspeed - v·d
 *   green   full gain: the whole acceleration step lands; the yellow tick at its inner edge is the optimum
 *   red     loss: the step points so far back that the speed drops
 * The idea is the classic Quake "CGaz" HUD; the code is r1-mod's own, from the 3.19 movement code below.
 * Cheats servers only (sv_cheats 1, e.g. after cx_devmap): the bar is a movement aid. The compass is not gated.
 * With no movement key held the bar assumes forward. On the ground friction runs before the acceleration, so the
 * zones there compare the speed after friction plus the step with the speed before friction (a step gains only
 * if it makes up what friction took). Hidden while spectating another player (otherFlags POF_FOLLOW).
 *
 * Dvars (registered on the game thread by `cx_cgaz install`, queued at start; saved in r1-mod.ini):
 *   r1_drawCgaz      0 off, 1 in the air (default when on), 2 on the ground too (ground accel and friction)
 *   r1_drawCgazSpeed 0 off, 1 horizontal speed under the bar, green while gaining, red while losing
 *   r1_cgazY         bar centre, 0..480 virtual units (240 = screen centre)
 *   r1_cgazHeight    bar height, virtual units
 *   r1_cgazAlpha     bar opacity
 *   r1_cgazMinSpeed  no bar below this horizontal speed (units/s)
 *   r1_drawCompass   1: a compass strip turning with the view yaw, the four map quadrants (yaw 0-90 yellow,
 *                    90-180 green, 180-270 blue, 270-360 red), long ticks on the axes, short ones at 45 degrees
 *   r1_compassY / r1_compassHeight  its centre and height, virtual units (opacity: r1_cgazAlpha)
 * cx_cgaz [0-2] sets r1_drawCgaz and prints what the HUD reads this frame.
 *
 * Movement (3.19 IDA, 2026-11-18):
 *   PM_Accelerate 0x414AD0: add = wishspeed - v·dir; step = accel * frametime * max(wishspeed, 100), at most add.
 *   PM_WalkMove 0x415B70: accel by stance index 0x414120 (viewHeightTarget ps+364 against 40 / 11 * ps+172, 22):
 *     9 standing, 19 prone, 12 crouched, x0.25 while pm_flags 0x80 (just landed). Air move 0x415840: accel 1.0.
 *   PM_CmdScale 0x415080: max(|f| (x0.7 backwards), |r| x0.8) * ps->speed (ps+0xB0) / (127 * |f,r|), x0.4 ADS
 *     (pm_flags 0x40) or leaning (ps+168), x1.5 sprinting (pm_flags 0x4000), x stance (0.15 prone, 0.65 crouched,
 *     0.2 at 22), x the weapon's moveSpeedScale (def+2312) or adsMoveSpeedScale (def+2316), x ps+680.
 *     Weapon defs: dword[0x1988B50 + 4 * ps->weapon (ps+1016)].
 *   PM_Friction 0x414820 (walking, no knockback pm_flags 0x100): control = max(speed, 100), x0.3 just landed
 *     (pm_flags 0x80), else x the jump slowdown 0x40C3C0 while jumping (pm_flags 0x2000): 1 past pm_time (ps+8)
 *     1800, else 0x40C4A0: 1 with jump_slowdownEnable (dvar pointer 0x1974558) off, 2.5 from 1700, else
 *     1 + pm_time * 1.5 / 1700; speed -= control * 5.5 * frametime.
 *   otherFlags: the 20 bytes at ps+0x10 are stored encoded; cgame decodes them with
 *     fn = (ps+0x20) ^ *(ps+0x24) ^ dword[0xE60B78], fn(ps+0x10, out) (0x59CA75), otherFlags = out[1];
 *     0x800 POF_FOLLOW, 0x1000 POF_PLAYER (r1-server q_shared.h).
 *   playerState (start of cg): pm_type +4, pm_time +8, pm_flags +12, origin +48, velocity +60, groundEntityNum +0xC0
 *     (2047 in the air, the stores in 0x40C57F / 0x417206), viewangles +352.
 *   Commands: client state (0x76638F4 ^ 0x6891D1C7): cmdNumber +0x68D0, cmds[256] of 44 bytes at +0x3CD0
 *     (CL_CreateNewCommands 0x5B2B00); serverTime +0, buttons +4, forwardmove +26, rightmove +27 (CL_KeyMove 0x5B1280).
 *     The frame time is the serverTime step between the last two commands, as the client's prediction uses it.
 *   Drawing: R_AddCmdDrawStretchPic 0xBEB080 cdecl(x, y, w, h, s0, t0, s1, t1, color*, material), pixels;
 *     the "white" material is cached at 0x1C1DBB8 (CG_RegisterGraphics 0x4547D7). */
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"
#include <math.h>

#define CONNSTATE_ACTIVE 10
#define CLIENT_STATE_KEY 0x6891D1C7u
#define CG_XOR           0xFBB2C97Au
#define DVAR_VALUE       0x0C
#define ENTITYNUM_NONE   2047
#define DEG              57.29577951308232f

#define A319_CLIENT_STATE 0x76638F4u
#define A319_CG_TABLE     0x1C1D188u
#define A319_CG_KEY       0x82C3B58u
#define A319_REFDEF       0xB7E7Cu
#define A319_STRETCH_PIC  0xBEB080u
#define A319_WHITE        0x1C1DBB8u
#define A319_WEAPON_DEFS  0x1988B50u
#define A319_TEXT_WIDTH   0xBE9080u
#define A319_PS_DECODE    0xE60B78u
#define A319_JUMP_SLOWDOWN_DVAR 0x1974558u
#define POF_FOLLOW        0x800
#define CS_CMD_NUMBER     0x68D0u
#define CS_CMDS           0x3CD0u
#define CMD_SIZE          44

typedef void(__cdecl *stretch_pic_fn)(float, float, float, float, float, float, float, float, const float *, int);
typedef const char *(__cdecl *draw_text_fn)(const char *, int, int, float, float, float, float, float, int, int);
typedef int(__cdecl *text_width_fn)(const char *, int, int);
typedef unsigned char *(__cdecl *reg_int_fn)(const char *, int, int, int, int, const char *);
typedef unsigned char *(__cdecl *reg_float_fn)(const char *, float, float, float, int, const char *);

/* ---- settings ---- */
enum { C_DRAW, C_SPEED, C_MIN_SPEED, C_COMPASS, C_INT_COUNT };
enum { F_Y, F_HEIGHT, F_ALPHA, F_COMPASS_Y, F_COMPASS_HEIGHT, C_FLOAT_COUNT };
static const struct {
    const char *dvar, *ini;
    int def, max;
    const char *desc;
} g_ints[C_INT_COUNT] = {
    {"r1_drawCgaz", "cgaz", 0, 2, "Strafe HUD under the crosshair: 0 off, 1 in the air, 2 on the ground too"},
    {"r1_drawCgazSpeed", "cgaz_speed", 1, 1, "With r1_drawCgaz: horizontal speed under the bar, green gaining, red losing"},
    {"r1_cgazMinSpeed", "cgaz_min_speed", 1, 1000, "Strafe HUD: no bar below this horizontal speed (units/s)"},
    {"r1_drawCompass", "compass", 0, 1, "World compass strip: the four map quadrants and ticks every 45 degrees"},
};
static const struct {
    const char *dvar, *ini;
    float def, min, max;
    const char *desc;
} g_floats[C_FLOAT_COUNT] = {
    {"r1_cgazY", "cgaz_y", 260.0f, 0.0f, 480.0f, "Strafe HUD bar centre, virtual units (240 = screen centre)"},
    {"r1_cgazHeight", "cgaz_height", 8.0f, 1.0f, 48.0f, "Strafe HUD bar height, virtual units"},
    {"r1_cgazAlpha", "cgaz_alpha", 0.6f, 0.05f, 1.0f, "Strafe HUD and compass opacity"},
    {"r1_compassY", "compass_y", 292.0f, 0.0f, 480.0f, "Compass strip centre, virtual units (240 = screen centre)"},
    {"r1_compassHeight", "compass_height", 6.0f, 1.0f, 48.0f, "Compass strip height, virtual units"},
};
static int g_ival[C_INT_COUNT], g_isaved[C_INT_COUNT];
static float g_fval[C_FLOAT_COUNT], g_fsaved[C_FLOAT_COUNT];
static unsigned char *g_idvar[C_INT_COUNT], *g_fdvar[C_FLOAT_COUNT];
static int g_installed, g_frames;

static void ini_path(char *ini)
{
    _snprintf(ini, MAX_PATH, "%sr1-mod.ini", g_dir);
    ini[MAX_PATH - 1] = 0;
}

static int clampi(int v, int max)
{
    return v < 0 ? 0 : v > max ? max : v;
}

static float clampf(float v, float lo, float hi)
{
    return v != v ? lo : v < lo ? lo : v > hi ? hi : v;
}

static void sync_settings(void)
{
    char ini[MAX_PATH], text[32];
    int i;
    __try {
        for (i = 0; i < C_INT_COUNT; i++)
            if (g_idvar[i])
                g_ival[i] = clampi(*(const int *)(g_idvar[i] + DVAR_VALUE), g_ints[i].max);
        for (i = 0; i < C_FLOAT_COUNT; i++)
            if (g_fdvar[i])
                g_fval[i] = clampf(*(const float *)(g_fdvar[i] + DVAR_VALUE), g_floats[i].min, g_floats[i].max);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    ini_path(ini);
    for (i = 0; i < C_INT_COUNT; i++)
        if (g_ival[i] != g_isaved[i]) {
            g_isaved[i] = g_ival[i];
            _snprintf(text, sizeof text, "%d", g_ival[i]);
            ini_save(g_ints[i].ini, text);
        }
    for (i = 0; i < C_FLOAT_COUNT; i++)
        if (g_fval[i] != g_fsaved[i]) {
            g_fsaved[i] = g_fval[i];
            _snprintf(text, sizeof text, "%g", (double)g_fval[i]);
            ini_save(g_floats[i].ini, text);
        }
}

/* ---- what the HUD reads ---- */
struct strafe {
    float vel[2], speed, view_yaw, wish_yaw, wishspeed, accel, frametime, step, fov_tan;
    float speed_after_friction; /* = speed in the air */
    int fmove, rmove, assumed_forward, on_ground, pm_type, pm_flags, pm_time, other_flags;
    float view_x, view_w; /* refdef, pixels */
};

static int is_319(void)
{
    return g_engine && g_engine->build == BUILD_RETAIL_319;
}

static unsigned char *cg_ptr(void)
{
    unsigned key = *(volatile unsigned *)A(A319_CG_KEY);
    if (key > 64)
        return NULL;
    return (unsigned char *)(((volatile unsigned *)A(A319_CG_TABLE))[key] ^ CG_XOR);
}

/* PM_CmdScale 0x415080 without the shell-shock and perk terms */
static float wish_speed(const unsigned char *ps, int f, int r)
{
    float fs = f < 0 ? f * 0.7f : (float)f, rs = r * 0.8f, biggest, total, scale, stance = 1.0f;
    int flags = *(const int *)(ps + 12), vh = *(const int *)(ps + 364), weapon = *(const int *)(ps + 1016);
    float vh_scale = *(const float *)(ps + 172);
    int ads = (flags & 0x40) != 0;
    biggest = fabsf(fs) > fabsf(rs) ? fabsf(fs) : fabsf(rs);
    total = sqrtf((float)(f * f + r * r));
    if (total <= 0.0f)
        return 0.0f;
    scale = biggest * (float)*(const int *)(ps + 0xB0) / (127.0f * total);
    if (ads || *(const float *)(ps + 168) != 0.0f)
        scale *= 0.4f;
    if (flags & 0x4000)
        scale *= 1.5f;
    if (vh == 22)
        stance = 0.2f;
    else if (vh == (int)(vh_scale * 40.0f))
        stance = 0.65f;
    else if (vh == (int)(vh_scale * 11.0f))
        stance = 0.15f;
    scale *= stance;
    if (weapon > 0 && weapon < 4096) {
        const unsigned char *def = ((unsigned char *const *)A(A319_WEAPON_DEFS))[weapon];
        if (def) {
            float ms = *(const float *)(def + 2312), adsms = *(const float *)(def + 2316);
            if (!ads && ms > 0.0f)
                scale *= ms;
            else if (adsms > 0.0f)
                scale *= adsms;
        }
    }
    return scale * *(const float *)(ps + 680);
}

static float g_frametime = 0.008f;

/* otherFlags, decoded the way cgame does (0x59CA75); -1 when it cannot be read */
static int other_flags(const unsigned char *ps)
{
    typedef void(__cdecl * decode_fn)(const void *, int *);
    int out[8] = {0};
    unsigned fn = (unsigned)(uintptr_t)(ps + 0x20) ^ *(const unsigned *)(ps + 0x24) ^
                  *(const unsigned *)A(A319_PS_DECODE);
    if (fn < 0x401000u || fn >= 0x2000000u) /* only into the exe image */
        return -1;
    ((decode_fn)(uintptr_t)fn)(ps + 0x10, out);
    return out[1];
}

/* PM_Friction 0x414820's factor on the control speed while walking */
static float friction_scale(const struct strafe *s)
{
    const unsigned char *dvar;
    if (s->pm_flags & 0x80)
        return 0.3f;
    if (!(s->pm_flags & 0x2000) || s->pm_time > 1800)
        return 1.0f;
    dvar = *(const unsigned char *const *)A(A319_JUMP_SLOWDOWN_DVAR);
    if (dvar && !dvar[DVAR_VALUE])
        return 1.0f;
    return s->pm_time >= 1700 ? 2.5f : s->pm_time * 1.5f / 1700.0f + 1.0f;
}

static int read_strafe(struct strafe *s)
{
    __try {
        const unsigned char *cg = cg_ptr(), *ps, *rd, *cmd, *prev;
        uintptr_t cs = *(const uintptr_t *)A(A319_CLIENT_STATE) ^ CLIENT_STATE_KEY;
        int n, dt, vh, idx;
        float vh_scale;
        if (!cg || (uintptr_t)cg < 0x10000 || cs < 0x10000)
            return 0;
        ps = cg;
        rd = cg + A319_REFDEF;
        n = *(const int *)(cs + CS_CMD_NUMBER);
        cmd = (const unsigned char *)cs + CS_CMDS + CMD_SIZE * (n & 255);
        prev = (const unsigned char *)cs + CS_CMDS + CMD_SIZE * ((n - 1) & 255);
        dt = *(const int *)cmd - *(const int *)prev;
        if (dt > 0 && dt <= 100) /* smoothed: one command per client frame */
            g_frametime += (dt / 1000.0f - g_frametime) * 0.2f;
        s->frametime = g_frametime;
        s->fmove = *(const signed char *)(cmd + 26);
        s->rmove = *(const signed char *)(cmd + 27);
        s->assumed_forward = !s->fmove && !s->rmove;
        if (s->assumed_forward) /* coasting: show the bar for forward */
            s->fmove = 127;
        s->pm_type = *(const int *)(ps + 4);
        s->pm_time = *(const int *)(ps + 8);
        s->pm_flags = *(const int *)(ps + 12);
        s->other_flags = other_flags(ps);
        s->vel[0] = *(const float *)(ps + 60);
        s->vel[1] = *(const float *)(ps + 64);
        s->view_yaw = *(const float *)(ps + 356);
        s->on_ground = *(const int *)(ps + 0xC0) != ENTITYNUM_NONE;
        s->wishspeed = wish_speed(ps, s->fmove, s->rmove);
        s->view_x = (float)*(const int *)(rd + 0x00);
        s->view_w = (float)*(const int *)(rd + 0x08);
        s->fov_tan = *(const float *)(rd + 0x10);
        vh = *(const int *)(ps + 364);
        vh_scale = *(const float *)(ps + 172);
        idx = vh == 22 ? 3 : vh == (int)(vh_scale * 40.0f) ? 2 : vh == (int)(vh_scale * 11.0f) ? 1 : 0;
        if (!s->on_ground || (s->pm_flags & 0x100)) /* air, or knockback on the ground: air rules */
            s->accel = 1.0f;
        else
            s->accel = idx == 2 ? 12.0f : idx ? 19.0f : 9.0f;
        if (s->on_ground && (s->pm_flags & 0x80))
            s->accel *= 0.25f;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    s->speed = sqrtf(s->vel[0] * s->vel[0] + s->vel[1] * s->vel[1]);
    s->wish_yaw = s->view_yaw + atan2f((float)-s->rmove, (float)s->fmove) * DEG;
    s->step = s->accel * s->frametime * (s->wishspeed < 100.0f ? 100.0f : s->wishspeed);
    s->speed_after_friction = s->speed;
    if (s->on_ground && !(s->pm_flags & 0x100)) {
        float control = (s->speed < 100.0f ? 100.0f : s->speed) * friction_scale(s);
        s->speed_after_friction = s->speed - control * 5.5f * s->frametime;
        if (s->speed_after_friction < 0.0f)
            s->speed_after_friction = 0.0f;
    }
    return s->fov_tan > 0.0f && s->view_w > 0.0f;
}

/* ---- drawing ---- */
static float norm180(float a)
{
    a = fmodf(a, 360.0f);
    if (a >= 180.0f)
        a -= 360.0f;
    else if (a < -180.0f)
        a += 360.0f;
    return a;
}

static float acos_deg(float c)
{
    return acosf(clampf(c, -1.0f, 1.0f)) * DEG;
}

static void rect(float x, float y, float w, float h, const float *color)
{
    int white = *(const int *)A(A319_WHITE);
    if (w <= 0.0f || h <= 0.0f || !white)
        return;
    ((stretch_pic_fn)A(A319_STRETCH_PIC))(x, y, w, h, 0.0f, 0.0f, 1.0f, 1.0f, color, white);
}

/* screen x, in pixels, of a yaw this many degrees left of the crosshair */
static float yaw_x(const struct strafe *s, float a)
{
    return s->view_x + s->view_w * 0.5f * (1.0f - tanf(a / DEG) / s->fov_tan);
}

/* one span of relative yaw lo..hi (degrees, hi - lo <= 360) clipped to the visible half field */
static void span(const struct strafe *s, float lo, float hi, float y, float h, const float *color)
{
    float half = atanf(s->fov_tan) * DEG, len = hi - lo;
    int k;
    if (len <= 0.0f)
        return;
    lo = norm180(lo); /* -180..180; with len <= 360 the span ends below 360, so one more pass 360 lower covers it */
    for (k = 0; k < 2; k++) {
        float a = lo - 360.0f * k, b = a + len, x0, x1;
        if (a < -half)
            a = -half;
        if (b > half)
            b = half;
        if (b <= a)
            continue;
        x0 = yaw_x(s, b); /* larger yaw is further left */
        x1 = yaw_x(s, a);
        rect(x0, y, x1 - x0, h, color);
    }
}

static float g_last_speed, g_gain;

static void draw_bars(const struct strafe *s, const float *sc, float alpha)
{
    const float grey[4] = {0.25f, 0.25f, 0.25f, 0.5f * alpha}, slow[4] = {0.0f, 0.5f, 0.25f, alpha},
                fast[4] = {0.0f, 1.0f, 0.25f, alpha}, loss[4] = {0.9f, 0.15f, 0.1f, 0.4f * alpha},
                opt[4] = {1.0f, 0.9f, 0.1f, alpha}, tick[4] = {1.0f, 1.0f, 1.0f, alpha};
    float y = sc[1] * (g_fval[F_Y] - g_fval[F_HEIGHT] * 0.5f), h = sc[1] * g_fval[F_HEIGHT];
    float v = s->speed, vf = s->speed_after_friction, W = s->wishspeed, A = s->step, t_min, t_opt, t_max, c, r, k;
    int side;
    if (v < 1.0f || vf < 1.0f || W <= 0.0f || v < (float)g_ival[C_MIN_SPEED])
        return;
    /* With the wish direction theta from the velocity, after friction (speed vf) the step is min(A, W - vf cos):
     *   capped (W - A < vf cos < W):  new^2 = W^2 + vf^2 sin^2        grows with theta
     *   full   (vf cos <= W - A):     new^2 = vf^2 + 2 vf A cos + A^2  shrinks with theta
     * so the best theta is where they meet, cos = (W - A) / vf. A step gains when new > v (v = vf in the air):
     *   capped: cos < sqrt(W^2 - v^2 + vf^2) / vf;  full: cos > (v^2 - vf^2 - A^2) / (2 vf A).
     * When friction takes more than any step gives back, the zones are shown against vf instead. */
    t_opt = vf > W - A ? acos_deg((W - A) / vf) : 0.0f;
    {
        float co = vf > W - A ? (W - A) / vf : 1.0f, add = W - vf * co, step = add < A ? add : A, best;
        best = add > 0.0f ? vf * vf + 2.0f * vf * step * co + step * step : vf * vf;
        if (best <= v * v)
            v = vf;
    }
    r = W * W - v * v + vf * vf;
    t_min = r <= 0.0f ? t_opt : sqrtf(r) >= vf ? 0.0f : acos_deg(sqrtf(r) / vf);
    k = (v * v - vf * vf - A * A) / (2.0f * vf * A);
    t_max = k >= 1.0f ? 0.0f : k <= -1.0f ? 180.0f : acos_deg(k);
    if (t_min > t_opt)
        t_min = t_opt;
    if (t_max < t_opt)
        t_max = t_opt;
    /* relative yaw of the velocity from the wish direction: a wish direction that many degrees left of the
     * velocity is at (vel - wish) + theta from the crosshair */
    c = norm180(atan2f(s->vel[1], s->vel[0]) * DEG - s->wish_yaw);
    for (side = -1; side <= 1; side += 2) {
        /* theta 0..t_min no gain, t_min..t_opt capped gain, t_opt..t_max full gain, t_max..180 loss */
        float a0 = c + side * t_min, a1 = c + side * t_opt, a2 = c + side * t_max, a3 = c + side * 180.0f;
        if (side > 0) {
            span(s, c, a0, y, h, grey);
            span(s, a0, a1, y, h, slow);
            span(s, a1, a2, y, h, fast);
            span(s, a2, a3, y, h, loss);
        } else {
            span(s, a0, c, y, h, grey);
            span(s, a1, a0, y, h, slow);
            span(s, a2, a1, y, h, fast);
            span(s, a3, a2, y, h, loss);
        }
        span(s, a1 - 0.25f, a1 + 0.25f, y - sc[1] * 2.0f, h + sc[1] * 4.0f, opt);
    }
    /* the crosshair's place on the bar */
    rect(s->view_x + s->view_w * 0.5f - sc[0] * 0.5f, y - sc[1] * 3.0f, sc[0], h + sc[1] * 6.0f, tick);
}

static void draw_speed(const struct strafe *s, uintptr_t draw_text, int font, const float *sc)
{
    char text[32];
    char col = g_gain > 2.0f ? '2' : g_gain < -2.0f ? '1' : '7';
    float scale = 0.5f, w = 0.0f, x, y;
    _snprintf(text, sizeof text, "^%c%.0f", col, s->speed);
    text[sizeof text - 1] = 0;
    __try {
        w = (float)((text_width_fn)A(A319_TEXT_WIDTH))(text, 0x7FFFFFFF, font);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        w = 0.0f;
    }
    x = s->view_x + s->view_w * 0.5f - w * sc[0] * scale * 0.5f;
    y = sc[1] * (g_fval[F_Y] + g_fval[F_HEIGHT] * 0.5f + 16.0f);
    hudinfo_draw_shadowed(draw_text, text, font, x, y, sc[0] * scale, sc[1] * scale, (const void *)A(EA319_COLOR_WHITE), sc);
}

/* a 1-pixel tick at world yaw `yaw` when it is in view */
static void tick_at(const struct strafe *s, float yaw, float y, float h, const float *sc, const float *color)
{
    float a = norm180(yaw - s->view_yaw), half = atanf(s->fov_tan) * DEG;
    if (a <= -half || a >= half)
        return;
    rect(yaw_x(s, a) - sc[0] * 0.5f, y, sc[0], h, color);
}

/* The world's axes as seen from the view: four quadrants of map yaw (0 = +x, counter-clockwise), long ticks on
 * the axes and short ones half way. Follows the player's view yaw, so it turns with the mouse. */
static void draw_compass(const struct strafe *s, const float *sc, float alpha)
{
    const float quad[4][4] = {{0.95f, 0.85f, 0.2f, 0.3f * alpha}, {0.2f, 0.85f, 0.35f, 0.3f * alpha},
                              {0.25f, 0.55f, 1.0f, 0.3f * alpha}, {0.95f, 0.3f, 0.25f, 0.3f * alpha}},
                tick[4] = {1.0f, 1.0f, 1.0f, alpha};
    float h = sc[1] * g_fval[F_COMPASS_HEIGHT], y = sc[1] * g_fval[F_COMPASS_Y] - h * 0.5f;
    int q;
    for (q = 0; q < 4; q++) {
        float lo = q * 90.0f - s->view_yaw;
        span(s, lo, lo + 90.0f, y, h, quad[q]);
        tick_at(s, q * 90.0f, y - h * 0.5f, h * 1.5f, sc, tick);
        tick_at(s, q * 90.0f + 45.0f, y + h * 0.5f, h * 0.5f, sc, tick);
    }
}

/* main thread, every frame, from render.c's 2D hook */
void cgaz_draw(uintptr_t draw_text, int font, const float *sc, int connstate)
{
    struct strafe s;
    float alpha;
    if (++g_frames % 10 == 0)
        sync_settings();
    if ((!g_ival[C_DRAW] && !g_ival[C_COMPASS]) || !is_319() || connstate != CONNSTATE_ACTIVE || !read_strafe(&s))
        return;
    if (s.pm_type != 0 && s.pm_type != 1) /* normal or linked only: not dead, spectating or noclip */
        return;
    if (s.other_flags != -1 && (s.other_flags & POF_FOLLOW)) /* watching another player */
        return;
    /* speed change per second, smoothed, for the meter's colour */
    if (s.frametime > 0.0f)
        g_gain += ((s.speed - g_last_speed) / s.frametime - g_gain) * 0.1f;
    g_last_speed = s.speed;
    alpha = g_fval[F_ALPHA];
    __try {
        if (g_ival[C_COMPASS])
            draw_compass(&s, sc, alpha);
        /* the strafe bar tells you how to gain speed: an edge in play, so cheats servers only (the compass is not) */
        if (!g_ival[C_DRAW] || !game_cheats_allowed())
            return;
        if (!s.on_ground || g_ival[C_DRAW] >= 2)
            draw_bars(&s, sc, alpha);
        if (g_ival[C_SPEED] && font && font != -1)
            draw_speed(&s, draw_text, font, sc);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

/* ---- commands ---- */
static void set_draw(int v)
{
    v = clampi(v, g_ints[C_DRAW].max);
    g_ival[C_DRAW] = v;
    if (g_idvar[C_DRAW]) {
        __try {
            *(int *)(g_idvar[C_DRAW] + DVAR_VALUE) = v;
            *(int *)(g_idvar[C_DRAW] + 0x1C) = v;
            g_idvar[C_DRAW][9] = 1;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
}

/* cx_cgaz [0-2]       set r1_drawCgaz and show what the HUD reads now
 * cx_cgaz install     register the dvars (queued once at start, on the game thread) */
static void __cdecl cmd_cx_cgaz(void)
{
    struct strafe s;
    int i;
    if (Cmd_Argc() >= 2 && !strcmp(Cmd_Argv(1), "install")) {
        reg_int_fn reg_int = (reg_int_fn)A(EA319_DVAR_REGISTER_INT);
        reg_float_fn reg_float = (reg_float_fn)A(EA319_DVAR_REGISTER_FLOAT);
        if (g_installed || !is_319())
            return;
        for (i = 0; i < C_INT_COUNT; i++)
            g_idvar[i] = reg_int(g_ints[i].dvar, g_ival[i], 0, g_ints[i].max, 0, g_ints[i].desc);
        for (i = 0; i < C_FLOAT_COUNT; i++)
            g_fdvar[i] = reg_float(g_floats[i].dvar, g_fval[i], g_floats[i].min, g_floats[i].max, 0, g_floats[i].desc);
        g_installed = g_idvar[0] ? 1 : -1;
        return;
    }
    if (!is_319()) {
        out("cx_cgaz: the strafe HUD reads 3.19 addresses; this build is not 3.19\n");
        return;
    }
    if (Cmd_Argc() >= 2)
        set_draw(atoi(Cmd_Argv(1)));
    out("r1_drawCgaz %d (0 off, 1 in the air, 2 on the ground too), r1_drawCgazSpeed %d, min speed %d, y %g, "
        "height %g, alpha %g; r1_drawCompass %d, y %g, height %g\n", g_ival[C_DRAW], g_ival[C_SPEED],
        g_ival[C_MIN_SPEED], (double)g_fval[F_Y], (double)g_fval[F_HEIGHT], (double)g_fval[F_ALPHA],
        g_ival[C_COMPASS], (double)g_fval[F_COMPASS_Y], (double)g_fval[F_COMPASS_HEIGHT]);
    out("the strafe bar draws only while the server allows cheats (sv_cheats 1, e.g. cx_devmap): %s\n",
        game_cheats_allowed() ? "cheats are on" : "cheats are OFF, so no bar now (the compass still draws)");
    if (read_strafe(&s))
        out("now: speed %.1f (%.1f after friction), wishspeed %.1f, accel %g, frame %.1f ms, step %.2f, keys f %d r %d%s, "
            "%s, pm_type %d, flags 0x%X, otherFlags 0x%X%s\n", s.speed, s.speed_after_friction, s.wishspeed,
            (double)s.accel, s.frametime * 1000.0f, s.step, s.fmove, s.rmove,
            s.assumed_forward ? " (none held: forward)" : "", s.on_ground ? "ground" : "air", s.pm_type, s.pm_flags,
            s.other_flags, s.other_flags != -1 && (s.other_flags & POF_FOLLOW) ? " (following: hidden)" : "");
    else
        out("now: no player state (in a match only)\n");
}

void cgaz_register(void)
{
    char ini[MAX_PATH], text[32];
    int i;
    ini_path(ini);
    for (i = 0; i < C_INT_COUNT; i++)
        g_ival[i] = g_isaved[i] = clampi(GetPrivateProfileIntA("r1-mod", g_ints[i].ini, g_ints[i].def, ini), g_ints[i].max);
    for (i = 0; i < C_FLOAT_COUNT; i++) {
        GetPrivateProfileStringA("r1-mod", g_floats[i].ini, "", text, sizeof text, ini);
        g_fval[i] = text[0] ? clampf((float)atof(text), g_floats[i].min, g_floats[i].max) : g_floats[i].def;
        g_fsaved[i] = g_fval[i];
    }
    command_add("cx_cgaz", cmd_cx_cgaz);
}

void cgaz_start(void)
{
    if (is_319())
        Cbuf_AddText("cx_cgaz install\n");
}
