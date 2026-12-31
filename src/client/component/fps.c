/* ---- frame rate cap & precise hybrid limiter ----
 * QA (3.3.3.3): the frame limiter (0x59D840) reads dvar "1848" (com_maxfps; pointer at 0x2E8CFE8, registered
 * 0x59BA80 as an int, default 85, range 0..100, 0 = no cap; value at +0x0C, latched +0x1C, range +0x3C/+0x40).
 * While connecting (connection state neither 0 nor 10) it holds the cap at 30 or below.
 *
 * 3.19.26.22: the dvar keeps its real name, com_maxfps (pointer 0x7658770, registered 0x4FC400: int, default 200,
 * range 0..200, same layout). Retail Com_Frame_Try_Block_Function (sub_4FE220, 0x4FE220) waits in a timeGetTime()
 * loop at 0x4FE312..0x4FE385 calling Sleep(1u) on every miss, which oversleeps 1.5-2.0 ms on Windows 10/11 and
 * breaks exact 125 (8 ms) / 250 (4 ms) / 333 (3 ms) CoD4 movement physics. In addition, sub_BE0AA0 (0xBE0ABA)
 * divides 1000 / sub_4FE1F0() with no zero guard, crashing when com_maxfps == 0.
 *
 * r1xo-client unlocks com_maxfps's range to 0..1000 unconditionally (so native com_maxfps works from console and
 * config_mp.cfg), hooks 0x4FE312 with a hybrid QPC + exact-ms limiter (r1xo_fps_pacing.c), and guards 0xBE0ABA
 * against divide-by-zero when com_maxfps == 0. */
#include "std_include.h"
#include "game/game.h"
#include "utils/hook.h"
#include "component/components.h"
#include "component/overlay.h"
#include "component/r1xo_fps_pacing.h"

#include <intrin.h>
#include <mmsystem.h>

#define VA_MAXFPS_DVAR 0x2E8CFE8u
#define VA319_MAXFPS_DVAR 0x7658770u
#define VA_CONNSTATE 0x1A2E7ECu
#define VA319_CONNSTATE 0x76446B0u

/* Retail 3.19.26.22 addresses inside Com_Frame_Try_Block_Function (sub_4FE220) and sub_BE0AA0 */
#define VA319_TIMESCALE_FLOAT 0x00E57564u  /* flt_E57564: timescale checked < 0.1f */
#define VA319_CBUF_EXECUTE    0x004F9240u  /* s_Cbuf_AddText_overflow_text_s_length_d_cmd_te */
#define VA319_SYS_TIME_INIT   0x0849B5CCu  /* dword_849B5CC: Sys_Milliseconds init flag */
#define VA319_SYS_TIME_BASE   0x081AA118u  /* dword_81AA118: Sys_Milliseconds base timeGetTime() */
#define VA319_SYS_QPC_BASE    0x081AA110u  /* qword_81AA110: Sys_Milliseconds base QPC */
#define VA319_LAST_FRAME_MS   0x0765877Cu  /* dword_765877C: previous Com_Frame Sys_Milliseconds */
#define VA319_SPIN_LOOP_SITE  0x004FE312u  /* start of retail while(1) spin loop in sub_4FE220 */
#define VA319_SPIN_LOOP_EXIT  0x004FE385u  /* post-loop exit (expects esi=now_ms, edi=elapsed_ms) */
#define VA319_FPS_CAP_HELPER  0x004FE1F0u  /* sub_4FE1F0: int __cdecl (void) */
#define VA319_DIV_CALL_SITE   0x00BE0ABAu  /* call sub_4FE1F0 before 1000 / eax in sub_BE0AA0 */

#define FPS_LIMIT R1XO_FPS_LIMIT

static volatile LONG g_fps = -1;
static volatile LONG g_pacing_mode = R1XO_FPS_PACING_HYBRID;
static int g_limiter_installed_319;
static int g_divzero_guarded_319;
static uintptr_t g_spin_exit_319;
static int (__cdecl *g_orig_fps_cap_319)(void);
static r1xo_fps_pacer_t g_pacer_319;
static int g_pacer_inited_319;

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

/* Unconditionally raise the com_maxfps dvar ceiling to FPS_LIMIT once registered so native
 * console `com_maxfps 250` / `333` / `240` / `0` and config_mp.cfg work even when cx_fps is off. */
static void unlock_fps_range(void)
{
    unsigned char *d = *(unsigned char **)A(maxfps_va());
    if (!d)
        return;
    __try {
        if (*(int *)(d + 0x40) < FPS_LIMIT)
            *(int *)(d + 0x40) = FPS_LIMIT;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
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

/* ---- 3.19.26.22 precise frame limiter & div-by-zero hooks ---- */

static int __cdecl hook_fps_cap_safe_319(void)
{
    int cap = g_orig_fps_cap_319 ? g_orig_fps_cap_319() : FPS_LIMIT;
    return r1xo_fps_safe_nonzero_cap(cap);
}

static void __cdecl fps_wait_319(int *io_min_msec, unsigned *out_now_ms, int *out_elapsed_ms)
{
    LARGE_INTEGER qpc_now;
    int raw_fps = 0, connstate = 10, eff_fps, mode;
    float timescale = 1.0f;
    unsigned char *dvar = *(unsigned char **)A(VA319_MAXFPS_DVAR);
    void (__cdecl *cbuf_exec)(void) = (void (__cdecl *)(void))A(VA319_CBUF_EXECUTE);

    if (!g_pacer_inited_319) {
        LARGE_INTEGER freq;
        QueryPerformanceFrequency(&freq);
        r1xo_fps_pacer_init(&g_pacer_319, freq.QuadPart);
        g_pacer_inited_319 = 1;
    }

    if (dvar)
        raw_fps = *(int *)(dvar + 0x0C);
    connstate = *(volatile int *)A(VA319_CONNSTATE);
    timescale = *(volatile float *)A(VA319_TIMESCALE_FLOAT);
    eff_fps = r1xo_fps_effective_cap(raw_fps, connstate, timescale);
    mode = (int)g_pacing_mode;

    /* Mirror retail 0x4FE317..0x4FE34C lazy Sys_Milliseconds initialization. */
    if (*(volatile int *)A(VA319_SYS_TIME_INIT) == 0) {
        LARGE_INTEGER pc;
        *(DWORD *)A(VA319_SYS_TIME_BASE) = timeGetTime();
        QueryPerformanceCounter(&pc);
        *(LONGLONG *)A(VA319_SYS_QPC_BASE) = pc.QuadPart;
        *(volatile int *)A(VA319_SYS_TIME_INIT) = 1;
    }

    QueryPerformanceCounter(&qpc_now);
    r1xo_fps_pacer_begin(&g_pacer_319, qpc_now.QuadPart, eff_fps, mode);

    for (;;) {
        unsigned now_ms, last_ms;
        int action;

        cbuf_exec();

        now_ms = (unsigned)(timeGetTime() - *(DWORD *)A(VA319_SYS_TIME_BASE));
        last_ms = *(unsigned *)A(VA319_LAST_FRAME_MS);
        if ((int)(now_ms - last_ms) < 0) {
            last_ms = now_ms;
            *(unsigned *)A(VA319_LAST_FRAME_MS) = now_ms;
        }

        QueryPerformanceCounter(&qpc_now);
        action = r1xo_fps_pacer_poll(&g_pacer_319, qpc_now.QuadPart, now_ms, last_ms);
        if (action == R1XO_WAIT_DONE) {
            *out_now_ms = now_ms;
            *out_elapsed_ms = (int)(now_ms - last_ms);
            if (io_min_msec)
                *io_min_msec = r1xo_fps_min_msec(eff_fps);
            return;
        }
        if (action == R1XO_WAIT_SLEEP) {
            Sleep(1);
        } else {
            SwitchToThread();
            _mm_pause();
        }
    }
}

/* Replaces retail spin loop 0x4FE312..0x4FE384 in sub_4FE220.
 * Preserves ebx (v2 = frame % 3), ebp, esp; returns esi = now_ms, edi = elapsed_ms at 0x4FE385. */
static __declspec(naked) void fps_spin_stub_319(void)
{
    __asm {
        sub esp, 8
        lea eax, [esp + 4]
        push eax
        lea eax, [esp + 4]
        push eax
        lea eax, [ebp - 0x0C]
        push eax
        call fps_wait_319
        add esp, 12
        mov esi, [esp]
        mov edi, [esp + 4]
        add esp, 8
        jmp dword ptr [g_spin_exit_319]
    }
}

static int patch_spin_loop_319(void)
{
    /* Expected bytes at 0x4FE312: call 0x4F9240 (e8 29 af ff ff) + cmp [0x849b5cc], 0 (83 3d cc b5 49 08 00). */
    static const unsigned char expect_spin[12] = {
        0xE8, 0x29, 0xAF, 0xFF, 0xFF, 0x83, 0x3D, 0xCC, 0xB5, 0x49, 0x08, 0x00,
    };
    /* Expected bytes at 0x4FE385: push 0xdc9f64 (68 64 9f dc 00) + push 0 (6a 00). */
    static const unsigned char expect_exit[6] = {
        0x68, 0x64, 0x9F, 0xDC, 0x00, 0x6A,
    };
    unsigned char *site = (unsigned char *)A(VA319_SPIN_LOOP_SITE);
    unsigned char *exit_site = (unsigned char *)A(VA319_SPIN_LOOP_EXIT);
    unsigned char jmp_code[5];
    DWORD old;
    int rel;

    if (memcmp(site, expect_spin, sizeof expect_spin) != 0 ||
        memcmp(exit_site, expect_exit, sizeof expect_exit) != 0)
        return 0;

    g_spin_exit_319 = (uintptr_t)exit_site;
    jmp_code[0] = 0xE9;
    rel = (int)((uintptr_t)fps_spin_stub_319 - ((uintptr_t)site + 5));
    memcpy(jmp_code + 1, &rel, 4);

    if (!VirtualProtect(site, sizeof jmp_code, PAGE_EXECUTE_READWRITE, &old))
        return 0;
    memcpy(site, jmp_code, sizeof jmp_code);
    VirtualProtect(site, sizeof jmp_code, old, &old);
    FlushInstructionCache(GetCurrentProcess(), site, sizeof jmp_code);
    return 1;
}

int fps_install_319(void)
{
    if (!is_319())
        return 0;
    if (!g_divzero_guarded_319) {
        g_divzero_guarded_319 =
            patch_call(VA319_DIV_CALL_SITE, VA319_FPS_CAP_HELPER, hook_fps_cap_safe_319, (void **)&g_orig_fps_cap_319);
    }
    if (!g_limiter_installed_319) {
        g_limiter_installed_319 = patch_spin_loop_319();
    }
    if (g_limiter_installed_319 && g_divzero_guarded_319) {
        out(BRAND_LOG_PREFIX "3.19 precise FPS limiter installed (mode=%s; exact CoD4 ms for 125/250/333/500/1000, "
                             "fractional QPC for arbitrary caps, com_maxfps 0 div-by-zero guarded)\n",
            r1xo_fps_mode_name((int)g_pacing_mode));
        return 1;
    }
    out(BRAND_LOG_PREFIX "3.19 FPS limiter partial/skipped (limiter=%d divzero_guard=%d)\n", g_limiter_installed_319,
        g_divzero_guarded_319);
    return 0;
}

/* ---- client packet rate ----
 * cl_maxpackets caps how many packets a second the client sends (int, default 30, range 15..100; 3.19 registers it
 * under the number "969", pointer 0x3402898; QA's pointer 0x1A2E7CC; same dvar layout as the frame rate cap). At 30
 * an input waits up to 33 ms for the next packet and reaches the server in a lump of commands. Measured 2026-11-27
 * on a 30 fps codoMP_319 with a 280 fps client: 29 packets/s and a server ping of 16 ms at 30, 90 packets/s and
 * 6 ms at 100, the server's packet handling time halved, no client cost.
 * r1-mod keeps it at [r1xo] max_packets= in r1xo.ini (unset: PACKETS_DEFAULT; 0: the game's own value);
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
    r1cfg_ini_path(ini, sizeof ini);
    if (Cmd_Argc() >= 2) {
        const char *arg = Cmd_Argv(1);
        int packets = !_stricmp(arg, "off") ? 0 : clamp_packets(atoi(arg));
        g_packets = packets;
        if (packets)
            apply_packets(packets);
        _snprintf(text, sizeof text, "%d", packets);
        r1cfg_set(ini, "max_packets", text);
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
    unlock_fps_range();
    if (g_fps >= 0)
        apply_fps(g_fps);
    if (g_packets)
        apply_packets(g_packets);
}

void fps_load_config(void)
{
    char ini[MAX_PATH], mode_str[32];
    int packets;
    r1cfg_ini_path(ini, sizeof ini);
    unlock_fps_range();
    g_fps = r1cfg_int(ini, "max_fps", -1);
    if (g_fps > FPS_LIMIT)
        g_fps = FPS_LIMIT;
    if (g_fps >= 0)
        out(BRAND_LOG_PREFIX "max fps %ld from r1xo.ini\n", (long)g_fps);
    mode_str[0] = 0;
    r1cfg_get(ini, "fps_pacing", "", mode_str, sizeof mode_str);
    if (mode_str[0]) {
        if (!_stricmp(mode_str, "cod4") || !strcmp(mode_str, "1"))
            g_pacing_mode = R1XO_FPS_PACING_COD4_INT;
        else if (!_stricmp(mode_str, "qpc") || !strcmp(mode_str, "2"))
            g_pacing_mode = R1XO_FPS_PACING_QPC_EXACT;
        else
            g_pacing_mode = R1XO_FPS_PACING_HYBRID;
    }
    packets = r1cfg_int(ini, "max_packets", PACKETS_DEFAULT);
    g_packets = packets <= 0 ? 0 : clamp_packets(packets);
    if (g_packets)
        out(BRAND_LOG_PREFIX "packet rate %ld a second (max_packets in r1xo.ini, 0 = the game's 30)\n", (long)g_packets);
}

/* cx_fps [n|off|hybrid|cod4|qpc]   show or set the frame rate cap (0 = none, up to FPS_LIMIT) or pacing mode */
static void __cdecl cmd_cx_fps(void)
{
    char ini[MAX_PATH], text[16];
    int value, max;
    r1cfg_ini_path(ini, sizeof ini);
    if (Cmd_Argc() >= 2) {
        const char *arg = Cmd_Argv(1);
        if (!_stricmp(arg, "off")) {
            g_fps = -1;
            r1cfg_set(ini, "max_fps", NULL);
        } else if (!_stricmp(arg, "hybrid")) {
            g_pacing_mode = R1XO_FPS_PACING_HYBRID;
            r1cfg_set(ini, "fps_pacing", "hybrid");
        } else if (!_stricmp(arg, "cod4")) {
            g_pacing_mode = R1XO_FPS_PACING_COD4_INT;
            r1cfg_set(ini, "fps_pacing", "cod4");
        } else if (!_stricmp(arg, "qpc")) {
            g_pacing_mode = R1XO_FPS_PACING_QPC_EXACT;
            r1cfg_set(ini, "fps_pacing", "qpc");
        } else {
            int fps = atoi(arg);
            if (fps < 0)
                fps = 0;
            if (fps > FPS_LIMIT)
                fps = FPS_LIMIT;
            g_fps = fps;
            apply_fps(fps);
            _snprintf(text, sizeof text, "%d", fps);
            r1cfg_set(ini, "max_fps", text);
        }
    }
    if (read_fps(&value, &max)) {
        out("max fps %d%s (dvar %s, range 0..%d)%s\n", value, value == 0 ? " (no cap)" : "", maxfps_name(), max,
            g_fps >= 0 ? ", kept by " BRAND_NAME " and saved to r1xo.ini" : ", the game's own setting");
        if (is_319() && g_limiter_installed_319) {
            int mode = (int)g_pacing_mode;
            int exact_ms = (mode == R1XO_FPS_PACING_COD4_INT) ||
                           (mode == R1XO_FPS_PACING_HYBRID && r1xo_fps_is_exact_cod4_ms(value));
            if (value == 0) {
                out("limiter: active (mode=%s, uncapped spin to 1 ms / 1000 fps engine floor)\n",
                    r1xo_fps_mode_name(mode));
            } else if (exact_ms) {
                int ms = r1xo_fps_min_msec(value);
                out("limiter: active (mode=%s, CoD4 exact integer-ms cadence: %d ms = %d fps)\n",
                    r1xo_fps_mode_name(mode), ms, 1000 / ms);
            } else {
                out("limiter: active (mode=%s, fractional QPC target: %.3f ms = %d fps)\n",
                    r1xo_fps_mode_name(mode), 1000.0 / (double)value, value);
            }
        } else if (value > 0 && !r1xo_fps_is_exact_cod4_ms(value)) {
            out("the game waits whole milliseconds per frame, so %d runs as %d fps (exact caps: 1000/n, e.g. 125, "
                "250, 333, 500)\n",
                value, 1000 / (1000 / value));
        }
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
