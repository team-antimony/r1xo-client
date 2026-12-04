/* ---- on-screen info for players and mod developers: frame rate, network, speed, camera ----
 * Drawn from the per-frame 2D hook (render.c draw_banner) the way the version line is: the same dev font
 * ("fonts/smallDevFont"), white, half scale by default, style 0. Values are coloured with the game's own colour codes
 * (^2 good, ^3 fair, ^1 bad), so the labels look like any other text the game draws. The lines stack in one corner,
 * right-aligned on the right side with R_TextWidth (QA 0xAA3B70, 3.19 0xBE9080: cdecl int(text, maxChars, font),
 * colour codes skipped, font units).
 *
 * Dvars (registered on the game thread by `cx_hudinfo install`, queued once at start; flags 0):
 *   r1_drawFps     0 off, 1 fps, 2 + frame time, 3 + the worst frame of the last second, 4 IW4 verbose layout
 *                  (ranges, ms/frame) plus viewpos (position and pitch/yaw/roll):
 *                  "(lowest-highest, hitches) N FPS" over "(shortest-longest) X.XX cg ms/frame", over the last
 *                  second; a hitch is a frame longer than twice that second average
 *   r1_drawNet     0 off, 1 ping, 2 + jitter and packet loss, 3 + packets per second each way,
 *                  4 + bytes per second each way and the server, map and game type            (in a match)
 *   r1_drawSpeed   0 off, 1 horizontal speed (units/s), 2 + vertical speed and the peak of the last 2 s (in a match)
 *   r1_drawCamera  0 off, 1 camera position, angles and field of view, 2 + view axis, viewport and the fov dvars,
 *                  3 + the predicted player state (origin, view angles, velocity, view height)  (in a match)
 *   r1_hudInfoCorner  0 top right, 1 top left, 2 bottom right (default), 3 bottom left (above the version line),
 *                  4 top centre, 5 bottom centre (default). The 3.19 match HUD has its score panel and kill
 *                  feed top right, the minimap top left, the red broadcast notice top centre and the ammo / weapon
 *                  readout bottom right (it blended with the text there); the bottom centre, between the version
 *                  line and the ammo block, is free (2026-11-20).
 *   r1_hudInfoScale   text scale, 0.5 = the version line's
 *   r1_drawVersion    1 (default) the version line at the bottom left (3.19: the game's own UI, fed through dvar "version"; QA: drawn by render.c), 0 off; cx_version toggles
 * Saved in r1-mod.ini as draw_fps, draw_ping (the net mode, the old key), draw_speed, draw_camera, hud_corner,
 * hud_scale when they change; until the dvars exist the .ini values are used. cx_drawfps / cx_drawping set the first
 * two; cx_camera prints the camera and copies it to the clipboard; cx_hudinfo shows all of them.
 *
 * Sources (IDA, both builds checked 2026-11-18):
 *   ping: the client's own, as the snapshot parser stores it (cls.realtime minus the time the acknowledged command
 *         was sent): client state + 0x3B9C on 3.19 (CL_ParseSnapshot 0x471E90), + 0x3544 on QA (0x46D170), where the
 *         client state is the pointer at 0x76638F4 / 0x1A2E838 xor 0x6891D1C7. 999 until a command is acknowledged.
 *   network: every game packet passes the packet send/receive functions direct_connect.c hooks (Demonware and
 *         direct peers alike), which call hudinfo_packet_in/out. A packet whose first int is -1 is out of band;
 *         the rest start with the netchan sequence (bit 31 = fragment), so gaps in the server's sequence are lost
 *         packets (r1-server netchan.c). A sequence that jumps by 1000 or more is taken as a resync, not loss.
 *   camera: cg = table[*key] ^ 0xFBB2C97A (QA 0x1A19510[*0x7817BA8], 3.19 0x1C1D188[*0x82C3B58]); the refdef is at
 *         cg + 0xAE4E4 (QA) / + 0xB7E7C (3.19): x, y, width, height, tanHalfFovX, tanHalfFovY (+0x10, written by
 *         QA 0x51DE00 / 3.19 0x5441C0 from the fov 0x51DA50 / 0x543E50 returns), the view model's pair (+0x18),
 *         vieworg (+0x20), viewaxis[3][3] (+0x2C, forward / left / up; 0x445030 projects with it). Angles are
 *         taken from the axis, so they are the camera's (killcam, spectating, third person), not the player's.
 *         cg_fov / cg_fovScale: dvar pointers 0x1A2035C / 0x1A2008C (QA), 0x1C24E24 / 0x1C24B10 (3.19).
 *   player: the predicted playerState is at the start of cg: origin +28, velocity +40, viewangles +332, viewHeight
 *         +348 on QA; 3.19 has the fields from +0x1C on 20 bytes later (+48, +60, +352, +368). */
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"
#include <math.h>

#define CONNSTATE_ACTIVE 10
#define CLIENT_STATE_KEY 0x6891D1C7u
#define CG_XOR           0xFBB2C97Au
#define DVAR_VALUE       0x0C
#define DVAR_LATCHED     0x1C
#define DVAR_MODIFIED    0x09
#define MAX_LINES        16
#define LINE_LEN         160

struct hud_build {
    unsigned client_state, ping_offset;
    unsigned cg_table, cg_key;
    unsigned refdef;
    unsigned ps_origin, ps_velocity, ps_viewangles, ps_viewheight;
    unsigned dvar_fov, dvar_fov_scale;
    unsigned text_width;
    unsigned reg_int, reg_float;
    unsigned color_white; /* float[4] 1,1,1,1 */
};
static const struct hud_build g_qa = {
    0x1A2E838u, 0x3544u, 0x1A19510u, 0x7817BA8u, 0xAE4E4u, 28, 40, 332, 348, 0x1A2035Cu, 0x1A2008Cu, 0xAA3B70u,
    EA_DVAR_REGISTER_INT, EA_DVAR_REGISTER_FLOAT, 0xC51388u,
};
static const struct hud_build g_319 = {
    0x76638F4u, 0x3B9Cu, 0x1C1D188u, 0x82C3B58u, 0xB7E7Cu, 48, 60, 352, 368, 0x1C24E24u, 0x1C24B10u, 0xBE9080u,
    EA319_DVAR_REGISTER_INT, EA319_DVAR_REGISTER_FLOAT, EA319_COLOR_WHITE,
};
static const struct hud_build *hb(void)
{
    return g_engine && g_engine->build == BUILD_RETAIL_319 ? &g_319 : &g_qa;
}

typedef const char *(__cdecl *draw_text_fn)(const char *, int, int, float, float, float, float, float, int, int);
typedef int(__cdecl *text_width_fn)(const char *, int, int);
typedef unsigned char *(__cdecl *reg_int_fn)(const char *, int, int, int, int, const char *);
typedef unsigned char *(__cdecl *reg_float_fn)(const char *, float, float, float, int, const char *);

/* ---- settings: the dvars once registered, else the .ini values ---- */
enum { S_FPS, S_NET, S_SPEED, S_CAMERA, S_CORNER, S_VERSION, S_SCORES, S_COUNT };
static const struct {
    const char *dvar, *ini;
    int max;
    const char *desc;
} g_set[S_COUNT] = {
    {"r1_drawFps", "draw_fps", 4, "Draw the frame rate: 0 off, 1 fps, 2 + frame time, 3 + worst frame of the last second, 4 IW4 style (ranges, ms/frame) + viewpos (position, angles)"},
    {"r1_drawNet", "draw_ping", 4,
     "Draw network info in a match: 0 off, 1 ping, 2 + jitter and loss, 3 + packets/s, 4 + bytes/s and server"},
    {"r1_drawSpeed", "draw_speed", 2, "Draw the player's speed in a match: 0 off, 1 horizontal, 2 + vertical and peak"},
    {"r1_drawCamera", "draw_camera", 3,
     "Draw camera debug info in a match: 0 off, 1 position/angles/fov, 2 + axis/viewport/fov dvars, 3 + player state"},
    {"r1_hudInfoCorner", "hud_corner", 5,
     "Place of the r1_draw* text: 0 top right, 1 top left, 2 bottom right, 3 bottom left, 4 top centre, 5 bottom centre"},
    {"r1_drawVersion", "draw_version", 1, "Show the " BRAND_NAME " version line at the bottom left: 0 off, 1 on (cx_version toggles)"},
    {"r1_hudInfoOnScores", "hud_on_scores", 1,
     "In a match, draw the r1_draw* text only while the scoreboard key is held: 0 always, 1 scoreboard only"},
};
static volatile LONG g_val[S_COUNT];
static LONG g_saved[S_COUNT];
static unsigned char *g_dvar[S_COUNT], *g_scale_dvar;
static float g_scale = 0.5f, g_saved_scale = 0.5f;
static int g_installed;

static void ini_path(char *ini)
{
    _snprintf(ini, MAX_PATH, "%sr1-mod.ini", g_dir);
    ini[MAX_PATH - 1] = 0;
}

static void save_int(const char *key, LONG value)
{
    char ini[MAX_PATH], text[16];
    ini_path(ini);
    _snprintf(text, sizeof text, "%ld", value);
    ini_save(key, text);
}

static void save_float(const char *key, float value)
{
    char ini[MAX_PATH], text[32];
    ini_path(ini);
    _snprintf(text, sizeof text, "%g", (double)value);
    ini_save(key, text);
}

static LONG clamp(LONG v, LONG max)
{
    return v < 0 ? 0 : v > max ? max : v;
}

/* the dvars' values into g_val / g_scale, saved to the .ini when they changed; main thread, a few times a second */
static void sync_settings(void)
{
    int i;
    __try {
        for (i = 0; i < S_COUNT; i++)
            if (g_dvar[i])
                InterlockedExchange(&g_val[i], clamp(*(const int *)(g_dvar[i] + DVAR_VALUE), g_set[i].max));
        if (g_scale_dvar)
            g_scale = *(const float *)(g_scale_dvar + DVAR_VALUE);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    if (g_scale < 0.2f || g_scale > 2.0f)
        g_scale = 0.5f;
    for (i = 0; i < S_COUNT; i++)
        if (g_val[i] != g_saved[i]) {
            g_saved[i] = g_val[i];
            save_int(g_set[i].ini, g_val[i]);
        }
    if (g_scale != g_saved_scale) {
        g_saved_scale = g_scale;
        save_float("hud_scale", g_scale);
    }
}

/* a setting from a cx_ command: into the dvar when there is one */
static void set_setting(int which, LONG v)
{
    v = clamp(v, g_set[which].max);
    InterlockedExchange(&g_val[which], v);
    if (g_dvar[which]) {
        __try {
            *(int *)(g_dvar[which] + DVAR_VALUE) = v;
            *(int *)(g_dvar[which] + DVAR_LATCHED) = v;
            g_dvar[which][DVAR_MODIFIED] = 1;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
    g_saved[which] = v;
    save_int(g_set[which].ini, v);
}

/* ---- frame rate ---- */
static LARGE_INTEGER g_freq, g_window_start, g_last_frame, g_worst_start;
static int g_window_frames;
static float g_fps, g_frame_ms, g_worst_ms, g_worst_cur;
/* the last full second, for r1_drawFps 4: shortest / longest / average frame and hitches; and the second being counted */
static float g_sec_min, g_sec_max, g_sec_avg, g_cur_min = 1e9f, g_cur_max, g_cur_sum;
static int g_sec_hitches, g_cur_frames;
static float g_cur_dt[1024];

static void count_frame(void)
{
    LARGE_INTEGER now;
    double elapsed, dt;
    QueryPerformanceCounter(&now);
    if (!g_freq.QuadPart) {
        QueryPerformanceFrequency(&g_freq);
        g_window_start = g_last_frame = g_worst_start = now;
        return;
    }
    dt = (double)(now.QuadPart - g_last_frame.QuadPart) * 1000.0 / (double)g_freq.QuadPart;
    g_last_frame = now;
    if ((float)dt > g_worst_cur)
        g_worst_cur = (float)dt;
    if ((float)dt < g_cur_min)
        g_cur_min = (float)dt;
    if ((float)dt > g_cur_max)
        g_cur_max = (float)dt;
    g_cur_sum += (float)dt;
    if (g_cur_frames < (int)(sizeof g_cur_dt / sizeof g_cur_dt[0]))
        g_cur_dt[g_cur_frames] = (float)dt;
    g_cur_frames++;
    g_window_frames++;
    elapsed = (double)(now.QuadPart - g_window_start.QuadPart) / (double)g_freq.QuadPart;
    if (elapsed >= 0.25) {
        g_fps = (float)(g_window_frames / elapsed);
        g_frame_ms = (float)(elapsed * 1000.0 / g_window_frames);
        g_window_frames = 0;
        g_window_start = now;
    }
    if ((double)(now.QuadPart - g_worst_start.QuadPart) >= (double)g_freq.QuadPart) {
        int i, kept = g_cur_frames < (int)(sizeof g_cur_dt / sizeof g_cur_dt[0]) ? g_cur_frames
                                                                                  : (int)(sizeof g_cur_dt / sizeof g_cur_dt[0]);
        g_worst_ms = g_worst_cur;
        g_worst_cur = 0.0f;
        g_worst_start = now;
        if (g_cur_frames) {
            g_sec_min = g_cur_min;
            g_sec_max = g_cur_max;
            g_sec_avg = g_cur_sum / (float)g_cur_frames;
            g_sec_hitches = 0;
            for (i = 0; i < kept; i++)
                if (g_cur_dt[i] > 2.0f * g_sec_avg)
                    g_sec_hitches++;
        }
        g_cur_min = 1e9f;
        g_cur_max = g_cur_sum = 0.0f;
        g_cur_frames = 0;
    }
}

static unsigned now_ms(void)
{
    return GetTickCount();
}

/* ---- network: counted in the packet hooks (direct_connect.c), sampled once a second here ---- */
static volatile LONG g_in_pkts, g_in_bytes, g_out_pkts, g_out_bytes, g_lost, g_seq_ok, g_resyncs;
static unsigned g_peer[3];   /* netadr of the server: type, ip, port */
static int g_have_peer, g_have_seq;
static unsigned g_last_seq;

void hudinfo_packet_in(const unsigned *from, const void *data, int size)
{
    unsigned seq;
    if (size < 4 || !data)
        return;
    seq = *(const unsigned *)data;
    if (seq == 0xFFFFFFFFu)
        return; /* out of band */
    if (from && (!g_have_peer || memcmp(g_peer, from, sizeof g_peer))) {
        memcpy(g_peer, from, sizeof g_peer);
        g_have_peer = 1;
        g_have_seq = 0;
    }
    InterlockedIncrement(&g_in_pkts);
    InterlockedExchangeAdd(&g_in_bytes, size);
    seq &= 0x7FFFFFFFu;
    if (!g_have_seq) {
        g_last_seq = seq;
        g_have_seq = 1;
        return;
    }
    if (seq == g_last_seq)
        return; /* another fragment of the same message */
    if (seq > g_last_seq && seq - g_last_seq < 1000) {
        InterlockedExchangeAdd(&g_lost, (LONG)(seq - g_last_seq - 1));
        InterlockedIncrement(&g_seq_ok);
        g_last_seq = seq;
    } else if (seq < g_last_seq && g_last_seq - seq < 1000) {
        /* late or duplicated: already counted as lost when it was skipped */
    } else {
        g_last_seq = seq;
        InterlockedIncrement(&g_resyncs);
    }
}

void hudinfo_packet_out(const void *data, int size)
{
    if (size < 4 || !data || *(const unsigned *)data == 0xFFFFFFFFu)
        return;
    InterlockedIncrement(&g_out_pkts);
    InterlockedExchangeAdd(&g_out_bytes, size);
}

#define NET_HISTORY 5
static struct {
    unsigned at;
    LONG in_pkts, in_bytes, out_pkts, out_bytes, lost, seq_ok, resyncs;
} g_net_last;
static LONG g_hist_lost[NET_HISTORY], g_hist_ok[NET_HISTORY], g_hist_resync[NET_HISTORY];
static int g_hist_pos, g_hist_n;
static float g_in_rate, g_out_rate, g_in_kbs, g_out_kbs, g_loss_pct = -1.0f;
static float g_jitter;
static int g_jitter_prev = -1;
static unsigned g_jitter_at;

static void sample_net(void)
{
    unsigned t = now_ms(), dt = t - g_net_last.at;
    LONG v[7];
    float sec;
    int i;
    LONG lost = 0, ok = 0, resync = 0;
    if (g_net_last.at && dt < 1000)
        return;
    v[0] = g_in_pkts, v[1] = g_in_bytes, v[2] = g_out_pkts, v[3] = g_out_bytes, v[4] = g_lost, v[5] = g_seq_ok,
    v[6] = g_resyncs;
    if (g_net_last.at && dt < 5000) {
        sec = dt / 1000.0f;
        g_in_rate = (v[0] - g_net_last.in_pkts) / sec;
        g_in_kbs = (v[1] - g_net_last.in_bytes) / sec / 1024.0f;
        g_out_rate = (v[2] - g_net_last.out_pkts) / sec;
        g_out_kbs = (v[3] - g_net_last.out_bytes) / sec / 1024.0f;
        g_hist_lost[g_hist_pos] = v[4] - g_net_last.lost;
        g_hist_ok[g_hist_pos] = v[5] - g_net_last.seq_ok;
        g_hist_resync[g_hist_pos] = v[6] - g_net_last.resyncs;
        g_hist_pos = (g_hist_pos + 1) % NET_HISTORY;
        if (g_hist_n < NET_HISTORY)
            g_hist_n++;
        for (i = 0; i < g_hist_n; i++) {
            lost += g_hist_lost[i];
            ok += g_hist_ok[i];
            resync += g_hist_resync[i];
        }
        /* sequences that keep resyncing are not a plain netchan: no loss figure then */
        g_loss_pct = ok + lost > 0 && resync * 4 <= ok ? 100.0f * lost / (float)(ok + lost) : -1.0f;
    }
    g_net_last.at = t;
    g_net_last.in_pkts = v[0], g_net_last.in_bytes = v[1], g_net_last.out_pkts = v[2], g_net_last.out_bytes = v[3];
    g_net_last.lost = v[4], g_net_last.seq_ok = v[5], g_net_last.resyncs = v[6];
}

/* the client's ping, -1 when it cannot be read */
static int read_ping(void)
{
    const struct hud_build *b = hb();
    int ping = -1;
    __try {
        uintptr_t cs = *(const uintptr_t *)A(b->client_state) ^ CLIENT_STATE_KEY;
        if (cs > 0x10000)
            ping = *(const int *)(cs + b->ping_offset);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ping = -1;
    }
    return ping;
}

static void sample_jitter(int ping)
{
    unsigned t = now_ms();
    if (t - g_jitter_at < 50)
        return;
    g_jitter_at = t;
    if (ping < 0 || ping >= 999) {
        g_jitter_prev = -1;
        return;
    }
    if (g_jitter_prev >= 0)
        g_jitter += ((float)abs(ping - g_jitter_prev) - g_jitter) / 16.0f;
    g_jitter_prev = ping;
}

/* ---- camera and player ---- */
struct camera {
    float org[3], axis[3][3], ang[3], tan_x, tan_y, fov_x, fov_y;
    int x, y, w, h;
};
struct player {
    float org[3], vel[3], ang[3], view_height;
};

static unsigned char *cg_ptr(void)
{
    const struct hud_build *b = hb();
    unsigned key = *(volatile unsigned *)A(b->cg_key);
    if (key > 64)
        return NULL;
    return (unsigned char *)(((volatile unsigned *)A(b->cg_table))[key] ^ CG_XOR);
}

#define RAD2DEG 57.29577951308232f
static void axis_to_angles(const float axis[3][3], float ang[3])
{
    const float *f = axis[0], *l = axis[1], *u = axis[2];
    float hyp = sqrtf(f[0] * f[0] + f[1] * f[1]);
    ang[0] = atan2f(-f[2], hyp) * RAD2DEG; /* pitch, positive looking down */
    ang[1] = atan2f(f[1], f[0]) * RAD2DEG; /* yaw */
    ang[2] = atan2f(l[2], u[2]) * RAD2DEG; /* roll */
    if (ang[1] < 0.0f)
        ang[1] += 360.0f;
}

static int read_camera(struct camera *c)
{
    const struct hud_build *b = hb();
    __try {
        const unsigned char *cg = cg_ptr(), *rd;
        if (!cg || (uintptr_t)cg < 0x10000)
            return 0;
        rd = cg + b->refdef;
        c->x = *(const int *)(rd + 0x00);
        c->y = *(const int *)(rd + 0x04);
        c->w = *(const int *)(rd + 0x08);
        c->h = *(const int *)(rd + 0x0C);
        c->tan_x = *(const float *)(rd + 0x10);
        c->tan_y = *(const float *)(rd + 0x14);
        memcpy(c->org, rd + 0x20, sizeof c->org);
        memcpy(c->axis, rd + 0x2C, sizeof c->axis);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    if (c->tan_x <= 0.0f || c->tan_y <= 0.0f)
        return 0;
    c->fov_x = 2.0f * atanf(c->tan_x) * RAD2DEG;
    c->fov_y = 2.0f * atanf(c->tan_y) * RAD2DEG;
    axis_to_angles((const float(*)[3])c->axis, c->ang);
    return 1;
}

static int read_player(struct player *p)
{
    const struct hud_build *b = hb();
    __try {
        const unsigned char *cg = cg_ptr();
        if (!cg || (uintptr_t)cg < 0x10000)
            return 0;
        memcpy(p->org, cg + b->ps_origin, sizeof p->org);
        memcpy(p->vel, cg + b->ps_velocity, sizeof p->vel);
        memcpy(p->ang, cg + b->ps_viewangles, sizeof p->ang);
        p->view_height = *(const float *)(cg + b->ps_viewheight);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    return 1;
}

static float dvar_float(unsigned pointer_va, float fallback)
{
    float v = fallback;
    __try {
        const unsigned char *d = *(unsigned char *const *)A(pointer_va);
        if (d)
            v = *(const float *)(d + DVAR_VALUE);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return v;
}

static const char *dvar_text(const char *name)
{
    const char *s = NULL;
    __try {
        unsigned char *d = Dvar_FindVar(name);
        if (d && d[8] == 7)
            s = *(const char **)(d + DVAR_VALUE);
        if (s && IsBadStringPtrA(s, 64))
            s = NULL;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        s = NULL;
    }
    return s ? s : "?";
}

/* ---- the text ---- */
static char g_lines[MAX_LINES][LINE_LEN];
static int g_nlines;

static void line(const char *fmt, ...)
{
    va_list ap;
    if (g_nlines >= MAX_LINES)
        return;
    va_start(ap, fmt);
    _vsnprintf(g_lines[g_nlines], LINE_LEN - 1, fmt, ap);
    va_end(ap);
    g_lines[g_nlines][LINE_LEN - 1] = 0;
    g_nlines++;
}

static char grade(float v, float good, float fair, int higher_better)
{
    if (higher_better)
        return v >= good ? '2' : v >= fair ? '3' : '1';
    return v < good ? '2' : v < fair ? '3' : '1';
}

static void build_fps(int mode)
{
    if (mode <= 0)
        return;
    if (mode == 1)
        line("^%c%.0f^7 fps", grade(g_fps, 60, 30, 1), g_fps);
    else if (mode == 2)
        line("^%c%.0f^7 fps  %.1f ms", grade(g_fps, 60, 30, 1), g_fps, g_frame_ms);
    else if (mode == 3)
        line("^%c%.0f^7 fps  %.1f ms  worst ^%c%.1f^7 ms", grade(g_fps, 60, 30, 1), g_fps, g_frame_ms,
             grade(g_worst_ms, 17.0f, 34.0f, 0), g_worst_ms);
    else { /* IW4's verbose cg_drawFPS layout, over the last full second; "Verbose+Viewpos" adds the viewpos */
        int lo = g_sec_max > 0.0f ? (int)(1000.0f / g_sec_max) : 0, hi = g_sec_min > 0.0f ? (int)(1000.0f / g_sec_min) : 0;
        struct camera c;
        line("(%d-%d, %d) ^%c%.0f^7 FPS", lo, hi, g_sec_hitches, grade(g_fps, 60, 30, 1), g_fps);
        line("(%d-%d) %.2f cg ms/frame", (int)g_sec_min, (int)(g_sec_max + 0.5f),
             g_sec_avg > 0.0f ? g_sec_avg : g_frame_ms);
        if (read_camera(&c)) {
            line("x %.1f  y %.1f  z %.1f", c.org[0], c.org[1], c.org[2]);
            line("pitch %.1f  yaw %.1f  roll %.1f", c.ang[0], c.ang[1], c.ang[2]);
        }
    }
}

static void build_net(int mode)
{
    int ping = read_ping();
    char loss[32];
    if (mode <= 0)
        return;
    if (ping < 0 || ping >= 999)
        line("--- ping");
    else if (mode == 1)
        line("^%c%d^7 ping", grade((float)ping, 80, 150, 0), ping);
    else {
        if (g_loss_pct < 0.0f)
            _snprintf(loss, sizeof loss, "loss n/a");
        else
            _snprintf(loss, sizeof loss, "loss ^%c%.1f%%^7", grade(g_loss_pct, 0.5f, 3.0f, 0), g_loss_pct);
        loss[sizeof loss - 1] = 0;
        line("^%c%d^7 ping  jitter ^%c%.0f^7  %s", grade((float)ping, 80, 150, 0), ping,
             grade(g_jitter, 5, 15, 0), g_jitter, loss);
    }
    if (mode >= 3) {
        if (g_in_pkts == 0 && g_out_pkts == 0)
            line("packets n/a");
        else if (mode == 3)
            line("in %.0f/s  out %.0f/s", g_in_rate, g_out_rate);
        else
            line("in %.0f/s %.1f KB/s  out %.0f/s %.1f KB/s", g_in_rate, g_in_kbs, g_out_rate, g_out_kbs);
    }
    if (mode >= 4) {
        char server[48];
        if (g_have_peer && g_peer[0] == 4) {
            const unsigned char *ip = (const unsigned char *)&g_peer[1];
            _snprintf(server, sizeof server, "%u.%u.%u.%u:%u", ip[0], ip[1], ip[2], ip[3],
                      (unsigned)ntohs(*(const unsigned short *)&g_peer[2]));
        } else
            _snprintf(server, sizeof server, g_have_peer ? "Demonware peer" : "?");
        server[sizeof server - 1] = 0;
        line("%s  %s  %s", server, dvar_text("mapname"), dvar_text("g_gametype"));
    }
}

static float g_peak, g_peak_hold;
static unsigned g_peak_at;

static void build_speed(int mode)
{
    struct player p;
    float h;
    if (mode <= 0 || !read_player(&p))
        return;
    h = sqrtf(p.vel[0] * p.vel[0] + p.vel[1] * p.vel[1]);
    if (h >= g_peak_hold || now_ms() - g_peak_at > 2000) {
        g_peak_hold = h;
        g_peak_at = now_ms();
    }
    g_peak = g_peak_hold;
    if (mode == 1)
        line("%.0f ups", h);
    else
        line("%.0f ups  z %.0f  peak %.0f", h, p.vel[2], g_peak);
}

static void build_camera(int mode)
{
    const struct hud_build *b = hb();
    struct camera c;
    if (mode <= 0)
        return;
    if (!read_camera(&c)) {
        line("camera n/a");
        return;
    }
    line("cam %.1f %.1f %.1f", c.org[0], c.org[1], c.org[2]);
    line("ang %.1f %.1f %.1f", c.ang[0], c.ang[1], c.ang[2]);
    line("fov %.1f x %.1f", c.fov_x, c.fov_y);
    if (mode >= 2) {
        line("fwd %.3f %.3f %.3f", c.axis[0][0], c.axis[0][1], c.axis[0][2]);
        line("view %dx%d at %d,%d", c.w, c.h, c.x, c.y);
        line("cg_fov %g  cg_fovScale %g", (double)dvar_float(b->dvar_fov, 0.0f),
             (double)dvar_float(b->dvar_fov_scale, 0.0f));
    }
    if (mode >= 3) {
        struct player p;
        if (read_player(&p)) {
            line("ps origin %.1f %.1f %.1f", p.org[0], p.org[1], p.org[2]);
            line("ps angles %.1f %.1f %.1f", p.ang[0], p.ang[1], p.ang[2]);
            line("ps vel %.0f %.0f %.0f  height %.1f", p.vel[0], p.vel[1], p.vel[2], p.view_height);
        }
    }
}

static int g_sync_frames;

static float text_width(const char *text, int font)
{
    float w = 0.0f;
    __try {
        w = (float)((text_width_fn)A(hb()->text_width))(text, 0x7FFFFFFF, font);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        w = 0.0f;
    }
    return w;
}

int hudinfo_version_on(void)
{
    return g_val[S_VERSION] != 0;
}

void hudinfo_set_version(int on)
{
    set_setting(S_VERSION, on != 0);
}

/* Text with a drop shadow: a copy without colour codes in black, one pixel down and right (a little more on a
 * large screen), then the text itself. The game's colour codes would colour the copy too, so they are stripped
 * first ("^" and the code character that follows). color points at the text's float[4] colour. */
void hudinfo_draw_shadowed(uintptr_t draw_text, const char *text, int font, float x, float y, float xs, float ys,
                           const void *color, const float *sc)
{
    static const float shadow[4] = {0.0f, 0.0f, 0.0f, 0.75f};
    char plain[256];
    size_t i = 0, n = 0;
    float off = sc[0] * 0.75f < 1.0f ? 1.0f : sc[0] * 0.75f;
    while (text[i] && n < sizeof plain - 1) {
        if (text[i] == '^' && text[i + 1] && text[i + 1] != '^') {
            i += 2;
            continue;
        }
        plain[n++] = text[i++];
    }
    plain[n] = 0;
    ((draw_text_fn)draw_text)(plain, 0x7FFFFFFF, font, x + off, y + off, xs, ys, 0.0f, (int)shadow, 0);
    ((draw_text_fn)draw_text)(text, 0x7FFFFFFF, font, x, y, xs, ys, 0.0f, (int)color, 0);
}

/* called every frame on the main thread (render.c); draw_text/font/sc are the version line's, banner_lines how many lines
 * the version line takes at the bottom left */
void hudinfo_draw(uintptr_t draw_text, int font, const float *sc, int connstate, int banner_lines)
{
    float scale, line_h, margin, x, y, w;
    int i, corner, in_match = connstate == CONNSTATE_ACTIVE;
    count_frame();
    sample_net();
    if (++g_sync_frames % 10 == 0)
        sync_settings();
    if (in_match && g_val[S_NET] >= 2)
        sample_jitter(read_ping());
    if (font == 0 || font == -1)
        return;
    if (in_match && g_val[S_SCORES] && !binds_scores_held())
        return; /* like CS:GO: the numbers come with the scoreboard */
    g_nlines = 0;
    build_fps(g_val[S_FPS]);
    if (in_match) {
        build_net(g_val[S_NET]);
        build_speed(g_val[S_SPEED]);
        build_camera(g_val[S_CAMERA]);
    }
    if (!g_nlines)
        return;
    scale = g_scale;
    line_h = 24.0f * scale; /* virtual units: the version line's 12 at 0.5 */
    margin = 6.0f;
    corner = g_val[S_CORNER];
    for (i = 0; i < g_nlines; i++) {
        const char *t = g_lines[i];
        if (corner == 0 || corner == 1)
            y = sc[1] * (margin + line_h * (i + 1));
        else if (corner == 4)
            y = sc[1] * (margin + line_h * (i + 1));
        else
            y = sc[9] - sc[1] * (margin + line_h * (g_nlines - 1 - i + (corner == 3 ? banner_lines : 0)));
        if (corner == 1 || corner == 3)
            x = sc[0] * margin;
        else {
            w = text_width(t, font);
            if (corner == 4 || corner == 5)
                x = (sc[8] - w * sc[0] * scale) * 0.5f;
            else
                x = sc[8] - sc[0] * margin - w * sc[0] * scale;
        }
        hudinfo_draw_shadowed(draw_text, t, font, x, y, sc[0] * scale, sc[1] * scale, (const void *)A(hb()->color_white), sc);
    }
}

/* ---- commands ---- */
/* cx_drawfps [0-4] */
static void __cdecl cmd_cx_drawfps(void)
{
    if (Cmd_Argc() >= 2)
        set_setting(S_FPS, atoi(Cmd_Argv(1)));
    out("r1_drawFps %ld (0 off, 1 fps, 2 + frame time, 3 + worst frame, 4 IW4 style + viewpos), now %.0f fps / %.1f ms, worst "
        "%.1f ms; last second %.1f-%.1f ms, average %.2f, %d hitches\n", g_val[S_FPS], g_fps, g_frame_ms, g_worst_ms,
        (double)g_sec_min, (double)g_sec_max, (double)g_sec_avg, g_sec_hitches);
}

/* cx_drawping [0-4] */
static void __cdecl cmd_cx_drawping(void)
{
    if (Cmd_Argc() >= 2)
        set_setting(S_NET, atoi(Cmd_Argv(1)));
    out("r1_drawNet %ld (0 off, 1 ping, 2 + jitter/loss, 3 + packets/s, 4 + bytes/s and server; in a match), "
        "now %d ms\n", g_val[S_NET], read_ping());
}

/* cx_camera: the camera now, printed and copied to the clipboard */
static void __cdecl cmd_cx_camera(void)
{
    struct camera c;
    char text[256];
    if (!read_camera(&c)) {
        out("cx_camera: no camera (in a match only)\n");
        return;
    }
    _snprintf(text, sizeof text, "%.2f %.2f %.2f %.2f %.2f %.2f %.2f", c.org[0], c.org[1], c.org[2], c.ang[0],
              c.ang[1], c.ang[2], c.fov_x);
    text[sizeof text - 1] = 0;
    out("camera: origin %.2f %.2f %.2f  angles %.2f %.2f %.2f  fov %.2f x %.2f  view %dx%d\n", c.org[0], c.org[1],
        c.org[2], c.ang[0], c.ang[1], c.ang[2], c.fov_x, c.fov_y, c.w, c.h);
    if (OpenClipboard(NULL)) {
        size_t n = strlen(text) + 1;
        HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, n);
        if (mem) {
            memcpy(GlobalLock(mem), text, n);
            GlobalUnlock(mem);
            EmptyClipboard();
            if (!SetClipboardData(CF_TEXT, mem))
                GlobalFree(mem);
            else
                out("copied: %s (x y z pitch yaw roll fov)\n", text);
        }
        CloseClipboard();
    }
}

/* cx_hudinfo              every setting
 * cx_hudinfo install      register the dvars (queued once at start, on the game thread: Dvar_Register* keeps state in
 *                         the caller's TLS) */
static void __cdecl cmd_cx_hudinfo(void)
{
    int i;
    if (Cmd_Argc() >= 2 && !strcmp(Cmd_Argv(1), "install")) {
        reg_int_fn reg_int = (reg_int_fn)A(hb()->reg_int);
        reg_float_fn reg_float = (reg_float_fn)A(hb()->reg_float);
        if (g_installed)
            return;
        for (i = 0; i < S_COUNT; i++)
            g_dvar[i] = reg_int(g_set[i].dvar, g_val[i], 0, g_set[i].max, 0, g_set[i].desc);
        g_scale_dvar = reg_float("r1_hudInfoScale", g_scale, 0.2f, 2.0f, 0,
                                 "Scale of the r1_draw* text (0.5 = the version line's)");
        g_installed = g_dvar[0] && g_scale_dvar ? 1 : -1;
        /* 3.19's Zombie Siege HUD (sub_466450, the cyborg energy bar) divides by (battery_multiplier * 1000) and the
         * client never registers that dvar: a zm match crashed it with 0xC0000094 (divide by zero at 0x4665EC) on
         * the first HUD frame (2026-11-18, codoMP_319 zm). The retail server must supply it; ours does not, so
         * register it here: 1 = 1000 energy units per bar block. The minimum keeps it above 0. A server value
         * replaces this one. */
        reg_float("battery_multiplier", 1.0f, 0.01f, 1000.0f, 0,
                  "Zombie Siege energy bar: 1000 * this energy units per block (" BRAND_NAME ": the retail server sets it)");
        if (g_installed < 0)
            out(BRAND_LOG_PREFIX "the r1_draw* dvars could not be registered; cx_drawfps / cx_drawping still work\n");
        return;
    }
    out("HUD info (%s):\n", g_installed > 0 ? "dvars" : "r1-mod.ini only, dvars not registered");
    for (i = 0; i < S_COUNT; i++)
        out("  %-17s %ld  (%s) - %s\n", g_set[i].dvar, g_val[i], g_set[i].ini, g_set[i].desc);
    out("  %-17s %g  (hud_scale)\n", "r1_hudInfoScale", (double)g_scale);
    out("network: %ld packets in, %ld out, %ld lost, %ld resyncs since start\n", g_in_pkts, g_out_pkts, g_lost,
        g_resyncs);
}

/* cx_crosshair: the gates of 3.19's hip crosshair draw (in sub_5722B0 from 0x5892C3, read-only), to find why no
 * reticle shows. It is skipped when: aiming down sights, sub_42E7C0 (cg byte +0x180C1C == 2), cg_drawCrosshair 0,
 * sub_51F530 (ui_drawCrosshair 0, cl_buttonFocus != 0 or cl_shoutcastHideAllHud), weapon state (ps +0x2CC) 1..5,
 * 8 or 13..15 under extra conditions, or sub_4569B0 (host as spectator in camera mode 1). */
static void __cdecl cmd_cx_crosshair(void)
{
    static const struct { const char *name; unsigned ptr; } d[] = {
        {"cg_drawCrosshair", 0x1C1D130u}, {"ui_drawCrosshair", 0x333AC70u}, {"cl_buttonFocus", 0x340289Cu},
        {"cg_drawGun", 0x1C1DB5Cu}, {"cl_ishostasspectator", 0x765EA60u}, {"cl_SpectatorCameraMode", 0x333A108u}};
    int i;
    __try {
        unsigned key = *(const unsigned *)A(0x82C3B58u);
        const unsigned char *cg = key <= 7 ? (const unsigned char *)(((const unsigned *)A(0x1C1D188u))[key] ^ 0xFBB2C97Au) : NULL;
        out("cx_crosshair: connstate %d", *(const int *)A(0x76446B0u));
        if (cg && !IsBadReadPtr(cg, 0x180C20))
            out(", weapon state %d (1..5 hide it), weapon %d, cg +0x180C1C = %d (2 hides it)", *(const int *)(cg + 0x2CC),
                *(const int *)(cg + 0x3F8), cg[0x180C1C]);
        out("\n");
        for (i = 0; i < (int)(sizeof d / sizeof d[0]); i++) {
            const unsigned char *v = *(const unsigned char *const *)A(d[i].ptr);
            if (v)
                out("  %-22s %d\n", d[i].name, *(const int *)(v + 0x0C));
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out("cx_crosshair: a read faulted\n");
    }
}

void hudinfo_register(void)
{
    char ini[MAX_PATH], text[32];
    int i;
    ini_path(ini);
    for (i = 0; i < S_COUNT; i++)
        g_val[i] = g_saved[i] =
            clamp(GetPrivateProfileIntA("r1-mod", g_set[i].ini, i == S_CORNER ? 5 : i == S_VERSION ? 1 : 0, ini), g_set[i].max);
    GetPrivateProfileStringA("r1-mod", "hud_scale", "", text, sizeof text, ini);
    if (text[0])
        g_scale = (float)atof(text);
    if (g_scale < 0.2f || g_scale > 2.0f)
        g_scale = 0.5f;
    g_saved_scale = g_scale;
    command_add("cx_drawfps", cmd_cx_drawfps);
    command_add("cx_drawping", cmd_cx_drawping);
    command_add("cx_camera", cmd_cx_camera);
    command_add("cx_hudinfo", cmd_cx_hudinfo);
    if (g_engine && g_engine->build == BUILD_RETAIL_319)
        command_add("cx_crosshair", cmd_cx_crosshair);
}

void hudinfo_start(void)
{
    Cbuf_AddText("cx_hudinfo install\n");
}
