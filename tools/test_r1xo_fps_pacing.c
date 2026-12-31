/* Unit tests for r1xo_fps_pacing (hybrid CoD4 exact-ms + fractional QPC frame pacing).
 * Compiled standalone with cl.exe or gcc/clang via backend/tests/test_r1xo_fps_pacing.py. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "r1xo_fps_pacing.h"

static int g_failures = 0;

#define CHECK(cond, msg)                                                                           \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg));                      \
            g_failures++;                                                                          \
        }                                                                                          \
    } while (0)

/* Exact model of retail 3.19 sub_4FE220 3-frame smoother (shard_0007 L8476-8483). */
typedef struct {
    int ring[3];
    int idx;
} retail_smoother_t;

static int retail_smoother_step(retail_smoother_t *s, int raw_ms, int min_msec)
{
    int v2 = s->idx % 3;
    int v9, out;
    s->idx++;
    s->ring[0] += raw_ms;
    s->ring[1] += raw_ms;
    s->ring[2] += raw_ms;
    v9 = min_msec;
    if (s->ring[v2] >= min_msec)
        v9 = s->ring[v2];
    s->ring[v2] = 2 * (s->ring[0] + s->ring[1] + s->ring[2] - 2 * v9) / 6;
    out = (v2 + v9) / 3;
    if (out == 0)
        out = 1;
    return out;
}

static void test_exact_cod4_detection(void)
{
    CHECK(r1xo_fps_is_exact_cod4_ms(125) == 1, "125 should be exact CoD4 ms (8 ms)");
    CHECK(r1xo_fps_is_exact_cod4_ms(250) == 1, "250 should be exact CoD4 ms (4 ms)");
    CHECK(r1xo_fps_is_exact_cod4_ms(333) == 1, "333 should be exact CoD4 ms (3 ms)");
    CHECK(r1xo_fps_is_exact_cod4_ms(500) == 1, "500 should be exact CoD4 ms (2 ms)");
    CHECK(r1xo_fps_is_exact_cod4_ms(1000) == 1, "1000 should be exact CoD4 ms (1 ms)");
    CHECK(r1xo_fps_is_exact_cod4_ms(200) == 1, "200 should be exact CoD4 ms (5 ms)");
    CHECK(r1xo_fps_is_exact_cod4_ms(100) == 1, "100 should be exact CoD4 ms (10 ms)");

    CHECK(r1xo_fps_is_exact_cod4_ms(0) == 0, "0 (uncapped) is not exact ms");
    CHECK(r1xo_fps_is_exact_cod4_ms(60) == 0, "60 is fractional (16.667 ms)");
    CHECK(r1xo_fps_is_exact_cod4_ms(144) == 0, "144 is fractional (6.944 ms)");
    CHECK(r1xo_fps_is_exact_cod4_ms(165) == 0, "165 is fractional (6.061 ms)");
    CHECK(r1xo_fps_is_exact_cod4_ms(240) == 0, "240 is fractional (4.167 ms)");
    CHECK(r1xo_fps_is_exact_cod4_ms(300) == 0, "300 is fractional (3.333 ms)");
    CHECK(r1xo_fps_is_exact_cod4_ms(360) == 0, "360 is fractional (2.778 ms)");
}

static void test_effective_cap_and_divzero_guard(void)
{
    /* Active / menu states preserve cap */
    CHECK(r1xo_fps_effective_cap(250, 10, 1.0f) == 250, "connstate 10 keeps 250");
    CHECK(r1xo_fps_effective_cap(333, 0, 1.0f) == 333, "connstate 0 keeps 333");
    CHECK(r1xo_fps_effective_cap(0, 10, 1.0f) == 0, "connstate 10 keeps 0 (uncapped)");

    /* Connecting states clamp >= 30 to 30, preserve < 30 */
    CHECK(r1xo_fps_effective_cap(250, 5, 1.0f) == 30, "connecting clamps 250 -> 30");
    CHECK(r1xo_fps_effective_cap(20, 5, 1.0f) == 20, "connecting preserves 20");
    CHECK(r1xo_fps_effective_cap(0, 5, 1.0f) == 0, "connecting preserves 0 (retail behavior)");

    /* Timescale < 0.1 throttles cap to max(1, (int)(ts * 320)) */
    CHECK(r1xo_fps_effective_cap(250, 10, 0.05f) == 16, "timescale 0.05 clamps 250 -> 16");
    CHECK(r1xo_fps_effective_cap(0, 10, 0.05f) == 16, "timescale 0.05 clamps 0 -> 16");
    CHECK(r1xo_fps_effective_cap(10, 10, 0.05f) == 10, "timescale 0.05 keeps lower cap 10");
    CHECK(r1xo_fps_effective_cap(250, 10, 0.001f) == 1, "tiny timescale floors at 1");

    /* sub_4FE1F0 / sub_BE0AA0 divide-by-zero guard */
    CHECK(r1xo_fps_safe_nonzero_cap(0) == R1XO_FPS_LIMIT, "safe_nonzero_cap(0) returns R1XO_FPS_LIMIT");
    CHECK(r1xo_fps_safe_nonzero_cap(-5) == R1XO_FPS_LIMIT, "safe_nonzero_cap(-5) returns R1XO_FPS_LIMIT");
    CHECK(r1xo_fps_safe_nonzero_cap(250) == 250, "safe_nonzero_cap(250) returns 250");
}

static void simulate_exact_cod4_cap(int fps, int expected_ms)
{
    const int64_t freq = 10000000LL; /* 10 MHz QPC */
    r1xo_fps_pacer_t pacer;
    retail_smoother_t smoother = {{0, 0, 0}, 0};
    int64_t now_qpc = 100000000LL;
    uint32_t last_ms = (uint32_t)(now_qpc / (freq / 1000));
    int frame;
    int sleep_used = 0;

    r1xo_fps_pacer_init(&pacer, freq);

    for (frame = 0; frame < 120; frame++) {
        /* Simulate 0.6 ms of game/render work */
        now_qpc += (freq * 6) / 10000;
        r1xo_fps_pacer_begin(&pacer, now_qpc, fps, R1XO_FPS_PACING_HYBRID);

        for (;;) {
            uint32_t now_ms = (uint32_t)(now_qpc / (freq / 1000));
            int action = r1xo_fps_pacer_poll(&pacer, now_qpc, now_ms, last_ms);
            if (action == R1XO_WAIT_DONE) {
                int elapsed_ms = (int)(now_ms - last_ms);
                int smoothed = retail_smoother_step(&smoother, elapsed_ms, expected_ms);
                last_ms = now_ms;
                if (frame >= 10) {
                    if (elapsed_ms != expected_ms) {
                        fprintf(stderr, "FAIL: fps=%d frame=%d raw_ms=%d expected=%d\n", fps, frame, elapsed_ms,
                                expected_ms);
                        g_failures++;
                        return;
                    }
                    if (smoothed != expected_ms) {
                        fprintf(stderr, "FAIL: fps=%d frame=%d smoothed=%d expected=%d\n", fps, frame, smoothed,
                                expected_ms);
                        g_failures++;
                        return;
                    }
                }
                break;
            } else if (action == R1XO_WAIT_SLEEP) {
                /* Simulate Windows 11 Sleep(1) oversleeping to 1.8 ms */
                sleep_used = 1;
                now_qpc += (freq * 18) / 10000;
            } else {
                /* Spin step: 10 us */
                now_qpc += freq / 100000;
            }
        }
    }

    if (expected_ms >= 4)
        CHECK(sleep_used == 1, "hybrid limiter should use Sleep(1) when remaining > 2 ms");
}

static void simulate_fractional_qpc_cap(int fps)
{
    const int64_t freq = 10000000LL; /* 10 MHz QPC */
    r1xo_fps_pacer_t pacer;
    int64_t start_qpc = 100000000LL;
    int64_t now_qpc = start_qpc;
    uint32_t last_ms = (uint32_t)(now_qpc / (freq / 1000));
    const int total_frames = 300;
    int frame;
    double elapsed_sec, actual_fps, rel_err;

    r1xo_fps_pacer_init(&pacer, freq);

    for (frame = 0; frame < total_frames; frame++) {
        /* Simulate 0.5 ms of game/render work */
        now_qpc += (freq * 5) / 10000;
        r1xo_fps_pacer_begin(&pacer, now_qpc, fps, R1XO_FPS_PACING_HYBRID);

        for (;;) {
            uint32_t now_ms = (uint32_t)(now_qpc / (freq / 1000));
            int action = r1xo_fps_pacer_poll(&pacer, now_qpc, now_ms, last_ms);
            if (action == R1XO_WAIT_DONE) {
                CHECK((int)(now_ms - last_ms) >= 1, "fractional cap must uphold >= 1 ms engine floor");
                last_ms = now_ms;
                break;
            } else if (action == R1XO_WAIT_SLEEP) {
                /* Simulate Windows 11 Sleep(1) oversleeping to 1.8 ms */
                now_qpc += (freq * 18) / 10000;
            } else {
                now_qpc += freq / 100000;
            }
        }
    }

    elapsed_sec = (double)(now_qpc - start_qpc) / (double)freq;
    actual_fps = (double)total_frames / elapsed_sec;
    rel_err = fabs(actual_fps - (double)fps) / (double)fps;
    if (rel_err > 0.005) {
        fprintf(stderr, "FAIL: fractional fps=%d measured=%.3f (rel_err=%.4f > 0.005)\n", fps, actual_fps, rel_err);
        g_failures++;
    }
}

static void test_hitch_recovery_and_uncapped(void)
{
    const int64_t freq = 10000000LL;
    r1xo_fps_pacer_t pacer;
    int64_t now_qpc = 100000000LL;
    uint32_t last_ms = (uint32_t)(now_qpc / (freq / 1000));
    int64_t after_hitch_start;
    int frame;

    r1xo_fps_pacer_init(&pacer, freq);

    /* Run 10 normal frames at 240 FPS */
    for (frame = 0; frame < 10; frame++) {
        now_qpc += freq / 2000;
        r1xo_fps_pacer_begin(&pacer, now_qpc, 240, R1XO_FPS_PACING_HYBRID);
        while (r1xo_fps_pacer_poll(&pacer, now_qpc, (uint32_t)(now_qpc / (freq / 1000)), last_ms) != R1XO_WAIT_DONE)
            now_qpc += freq / 100000;
        last_ms = (uint32_t)(now_qpc / (freq / 1000));
    }

    /* Inject a 150 ms hitch (e.g. map load / alt-tab) */
    now_qpc += (freq * 150) / 1000;
    last_ms = (uint32_t)(now_qpc / (freq / 1000));
    after_hitch_start = now_qpc;

    /* Next frame should NOT burst immediately to catch up 36 frames; it should pace normally (~4.17 ms) */
    now_qpc += freq / 2000;
    r1xo_fps_pacer_begin(&pacer, now_qpc, 240, R1XO_FPS_PACING_HYBRID);
    while (r1xo_fps_pacer_poll(&pacer, now_qpc, (uint32_t)(now_qpc / (freq / 1000)), last_ms) != R1XO_WAIT_DONE)
        now_qpc += freq / 100000;
    CHECK((double)(now_qpc - after_hitch_start) / (double)freq >= 0.0038,
          "hitch recovery must reset deadline instead of bursting");

    /* Uncapped (fps == 0): must never request Sleep(1), only spin until >= 1 ms elapsed */
    now_qpc += freq / 5000; /* 0.2 ms */
    last_ms = (uint32_t)(now_qpc / (freq / 1000));
    r1xo_fps_pacer_begin(&pacer, now_qpc, 0, R1XO_FPS_PACING_HYBRID);
    {
        int action = r1xo_fps_pacer_poll(&pacer, now_qpc, last_ms, last_ms);
        CHECK(action == R1XO_WAIT_SPIN, "uncapped (<1ms) must SPIN, never SLEEP");
    }
    now_qpc += freq / 1000; /* +1.0 ms */
    {
        int action = r1xo_fps_pacer_poll(&pacer, now_qpc, (uint32_t)(now_qpc / (freq / 1000)), last_ms);
        CHECK(action == R1XO_WAIT_DONE, "uncapped (>=1ms) must return DONE");
    }
}

int main(void)
{
    test_exact_cod4_detection();
    test_effective_cap_and_divzero_guard();

    simulate_exact_cod4_cap(125, 8);
    simulate_exact_cod4_cap(250, 4);
    simulate_exact_cod4_cap(333, 3);
    simulate_exact_cod4_cap(500, 2);
    simulate_exact_cod4_cap(1000, 1);

    simulate_fractional_qpc_cap(60);
    simulate_fractional_qpc_cap(144);
    simulate_fractional_qpc_cap(165);
    simulate_fractional_qpc_cap(240);
    simulate_fractional_qpc_cap(300);
    simulate_fractional_qpc_cap(360);

    test_hitch_recovery_and_uncapped();

    if (g_failures == 0) {
        printf("PASS: all r1xo_fps_pacing tests passed\n");
        return 0;
    }
    fprintf(stderr, "FAIL: %d r1xo_fps_pacing check(s) failed\n", g_failures);
    return 1;
}
