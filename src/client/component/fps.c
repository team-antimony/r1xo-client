/* ---- frame rate cap ----
 * The frame limiter (0x59D840) reads dvar "1848" (com_maxfps; pointer at 0x2E8CFE8, registered 0x59BA80 as an int,
 * default 85, range 0..100, 0 = no cap; value at +0x0C, latched +0x1C, range +0x3C/+0x40). While connecting
 * (connection state neither 0 nor 10) it holds the cap at 30 or below. cx_fps raises the range to FPS_LIMIT
 * and keeps the chosen value, rewriting the dvar when something else changes it; [r1-mod] max_fps= in
 * r1-mod.ini applies it at start (unset: the game's own value is left alone).
 *
 * 3.19.26.22: the dvar keeps its real name, com_maxfps (pointer 0x7658770, registered 0x4FC400: int, default 200,
 * range 0..200, same layout). The limiter 0x4FE220 has the same 30 fps hold while connecting and no other cap; it
 * waits a whole number of milliseconds (1000 / com_maxfps), so the caps it can really hold are 1000/n: 250 (4 ms),
 * 333, 500, 1000; anything from 251 to 333 runs at 333. */
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"
#include "component/overlay.h"

#define VA_MAXFPS_DVAR 0x2E8CFE8u
#define VA319_MAXFPS_DVAR 0x7658770u
#define VA_CONNSTATE 0x1A2E7ECu
#define VA319_CONNSTATE 0x76446B0u
#define FPS_LIMIT 1000
static volatile LONG g_fps = -1;

static int is_319(void)
{
    return g_engine && g_engine->build == BUILD_RETAIL_319;
}

static unsigned maxfps_va(void)
{
    return is_319() ? VA319_MAXFPS_DVAR : VA_MAXFPS_DVAR;
}

static const char *maxfps_name(void)
{
    return is_319() ? "com_maxfps" : "1848";
}

static int read_fps(int *value, int *max)
{
    unsigned char *d = *(unsigned char **)A(maxfps_va());
    if (!d)
        return 0;
    __try {
        *value = *(int *)(d + 0x0C);
        *max = *(int *)(d + 0x40);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

static void apply_fps(int fps)
{
    unsigned char *d = *(unsigned char **)A(maxfps_va());
    if (!d)
        return;
    __try {
        if (*(int *)(d + 0x40) < FPS_LIMIT)
            *(int *)(d + 0x40) = FPS_LIMIT;
        if (*(int *)(d + 0x0C) != fps) {
            *(int *)(d + 0x0C) = fps;
            *(int *)(d + 0x1C) = fps;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

/* ---- client packet rate ----
 * cl_maxpackets caps how many packets a second the client sends (int, default 30, range 15..100; 3.19 registers it
 * under the number "969", pointer 0x3402898; QA's pointer 0x1A2E7CC; same dvar layout as the frame rate cap). At 30
 * an input waits up to 33 ms for the next packet and reaches the server in a lump of commands. Measured 2026-11-27
 * on a 30 fps codoMP_319 with a 280 fps client: 29 packets/s and a server ping of 16 ms at 30, 90 packets/s and
 * 6 ms at 100, the server's packet handling time halved, no client cost.
 * r1-mod keeps it at [r1-mod] max_packets= in r1-mod.ini (unset: PACKETS_DEFAULT; 0: the game's own value);
 * cx_packets [n|off] shows or sets it. The dvar is only written while it holds the game's own 15..100 range, so a
 * wrong address on some other build changes nothing. */
#define VA_MAXPACKETS_DVAR 0x1A2E7CCu
#define VA319_MAXPACKETS_DVAR 0x3402898u
#define PACKETS_MIN 15
#define PACKETS_MAX 100
#define PACKETS_DEFAULT 100
static volatile LONG g_packets = PACKETS_DEFAULT; /* 0 = leave the game's value alone */

/* the dvar when it is registered and looks like cl_maxpackets, else NULL */
static unsigned char *packets_dvar(void)
{
    unsigned char *d = *(unsigned char **)A(is_319() ? VA319_MAXPACKETS_DVAR : VA_MAXPACKETS_DVAR);
    if (!d)
        return NULL;
    __try {
        if (*(int *)(d + 0x3C) != PACKETS_MIN || *(int *)(d + 0x40) != PACKETS_MAX)
            return NULL;
        if (*(int *)(d + 0x0C) < PACKETS_MIN || *(int *)(d + 0x0C) > PACKETS_MAX)
            return NULL;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return NULL;
    }
    return d;
}

static void apply_packets(int packets)
{
    unsigned char *d = packets_dvar();
    if (!d)
        return;
    __try {
        if (*(int *)(d + 0x0C) != packets) {
            *(int *)(d + 0x0C) = packets;
            *(int *)(d + 0x1C) = packets;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

static int clamp_packets(int packets)
{
    return packets < PACKETS_MIN ? PACKETS_MIN : packets > PACKETS_MAX ? PACKETS_MAX : packets;
}

/* cx_packets [n|off]   show or set the packets the client sends a second (15..100); off hands it back to the game */
static void __cdecl cmd_cx_packets(void)
{
    char ini[MAX_PATH], text[16];
    unsigned char *d;
    _snprintf(ini, sizeof ini, "%sr1-mod.ini", g_dir);
    if (Cmd_Argc() >= 2) {
        const char *arg = Cmd_Argv(1);
        int packets = !_stricmp(arg, "off") ? 0 : clamp_packets(atoi(arg));
        g_packets = packets;
        if (packets)
            apply_packets(packets);
        _snprintf(text, sizeof text, "%d", packets);
        WritePrivateProfileStringA("r1-mod", "max_packets", text, ini);
    }
    d = packets_dvar();
    if (d)
        out("packet rate cap %d a second (dvar cl_maxpackets, range %d..%d)%s\n", *(int *)(d + 0x0C), PACKETS_MIN,
            PACKETS_MAX, g_packets ? ", kept by " BRAND_NAME : ", the game's own setting (cx_packets 100 to raise it)");
    else
        out("packet rate dvar cl_maxpackets is not registered yet or not where this build expects it\n");
}

/* called by the timescale guard every 50 ms */
void fps_keep(void)
{
    if (g_fps >= 0)
        apply_fps(g_fps);
    if (g_packets)
        apply_packets(g_packets);
}

void fps_load_config(void)
{
    char ini[MAX_PATH];
    int packets;
    _snprintf(ini, sizeof ini, "%sr1-mod.ini", g_dir);
    g_fps = GetPrivateProfileIntA("r1-mod", "max_fps", -1, ini);
    if (g_fps > FPS_LIMIT)
        g_fps = FPS_LIMIT;
    if (g_fps >= 0)
        out(BRAND_LOG_PREFIX "max fps %ld from r1-mod.ini\n", (long)g_fps);
    packets = GetPrivateProfileIntA("r1-mod", "max_packets", PACKETS_DEFAULT, ini);
    g_packets = packets <= 0 ? 0 : clamp_packets(packets);
    if (g_packets)
        out(BRAND_LOG_PREFIX "packet rate %ld a second (max_packets in r1-mod.ini, 0 = the game's 30)\n", (long)g_packets);
}

/* cx_fps [n|off]   show or set the frame rate cap (0 = none, up to FPS_LIMIT); off hands it back to the game */
static void __cdecl cmd_cx_fps(void)
{
    char ini[MAX_PATH], text[16];
    int value, max;
    _snprintf(ini, sizeof ini, "%sr1-mod.ini", g_dir);
    if (Cmd_Argc() >= 2) {
        const char *arg = Cmd_Argv(1);
        if (!_stricmp(arg, "off")) {
            g_fps = -1;
            WritePrivateProfileStringA("r1-mod", "max_fps", NULL, ini);
        } else {
            int fps = atoi(arg);
            if (fps < 0)
                fps = 0;
            if (fps > FPS_LIMIT)
                fps = FPS_LIMIT;
            g_fps = fps;
            apply_fps(fps);
            _snprintf(text, sizeof text, "%d", fps);
            WritePrivateProfileStringA("r1-mod", "max_fps", text, ini);
        }
    }
    if (read_fps(&value, &max)) {
        out("max fps %d%s (dvar %s, range 0..%d)%s\n", value, value == 0 ? " (no cap)" : "", maxfps_name(), max,
            g_fps >= 0 ? ", kept by " BRAND_NAME " and saved to r1-mod.ini" : ", the game's own setting");
        if (value > 0 && 1000 / (1000 / value) != value)
            out("the game waits whole milliseconds per frame, so %d runs as %d fps (exact caps: 1000/n, e.g. 250, "
                "333, 500)\n", value, 1000 / (1000 / value));
    } else {
        out("max fps dvar %s is not registered yet\n", maxfps_name());
    }
}

static int cmp_float(const void *a, const void *b)
{
    float x = *(const float *)a, y = *(const float *)b;
    return x < y ? -1 : x > y;
}

/* cx_frametime [reset | dump <file>]   drawn-frame times over the last FT_RING (65536) frames or since reset:
 * average, median, 99th and 99.9th percentile, worst, frames over 2x the median (hitches), the frame rate, the
 * connection state (10 in a match) and how long the window procedure waited before an input message could go on
 * (the overlay's lock). dump writes every sample, oldest first, one per line in ms, for the benchmark scripts.
 * Measured where the overlay draws (once per frame, before EndScene), so it is the whole frame, game and render. */
#define FT_MAX 65536
static float g_ft_copy[FT_MAX];

static void frametime_dump(const char *path)
{
    int n = overlay_frame_times(g_ft_copy, FT_MAX), i;
    FILE *f = fopen(path, "w");
    if (!f) {
        out("cx_frametime dump: cannot write %s\n", path);
        return;
    }
    for (i = 0; i < n; i++)
        fprintf(f, "%.4f\n", g_ft_copy[i]);
    fclose(f);
    out("cx_frametime dump: %d frames written to %s\n", n, path);
}

static void __cdecl cmd_cx_frametime(void)
{
    float *ms = g_ft_copy;
    double sum = 0, in_max = 0;
    int n, i, hitches = 0, state = -1;
    long in_n = 0, in_slow = 0;
    if (Cmd_Argc() >= 2 && !_stricmp(Cmd_Argv(1), "reset")) {
        overlay_frame_times_reset();
        out("cx_frametime: samples cleared\n");
        return;
    }
    if (Cmd_Argc() >= 3 && !_stricmp(Cmd_Argv(1), "dump")) {
        frametime_dump(Cmd_Argv(2));
        return;
    }
    n = overlay_frame_times(ms, FT_MAX);
    if (n < 10) {
        out("cx_frametime: %d frames so far\n", n);
        return;
    }
    for (i = 0; i < n; i++)
        sum += ms[i];
    qsort(ms, (size_t)n, sizeof ms[0], cmp_float);
    for (i = 0; i < n; i++)
        if (ms[i] > 2.0f * ms[n / 2])
            hitches++;
    __try {
        state = *(volatile int *)A(is_319() ? VA319_CONNSTATE : VA_CONNSTATE);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    overlay_input_stats(&in_max, &in_n, &in_slow);
    out("cx_frametime: %d frames (connection state %d): avg %.2f ms (%.0f fps), median %.2f, p99 %.2f, p99.9 %.2f, "
        "worst %.2f, %d over 2x median; input wait max %.3f ms over %ld messages, %ld over 1 ms\n",
        n, state, sum / n, 1000.0 * n / sum, ms[n / 2], ms[(n * 99) / 100], ms[(int)(n * 0.999)], ms[n - 1],
        hitches, in_max, in_n, in_slow);
}

void fps_register(void)
{
    command_add("cx_fps", cmd_cx_fps);
    command_add("cx_packets", cmd_cx_packets);
    command_add("cx_frametime", cmd_cx_frametime);
}
