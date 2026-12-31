/* Portable frame-pacing math for r1xo-client (CoDOL 3.19.26.22).
 *
 * Hybrid mode (default):
 *   - Exact CoD4 1000/n physics caps (125 -> 8 ms, 250 -> 4 ms, 333 -> 3 ms, 500 -> 2 ms, 1000 -> 1 ms)
 *     lock to exact integer-ms timeGetTime() boundaries with hybrid Sleep(1) + spin so the engine's
 *     3-frame smoother and PmoveSingle Sys_SnapVector receive pure 8/4/3/2/1 ms usercmd steps.
 *   - Arbitrary non-divisor caps (60, 144, 165, 240, 300, 360, ...) use drift-compensated QPC
 *     deadlines with rational remainder accumulation so delivered FPS matches the requested cap.
 *   - Uncapped (0) never calls Sleep(1) and only spins across the engine's 1 ms usercmd floor.
 */
#ifndef R1XO_FPS_PACING_H
#define R1XO_FPS_PACING_H

#include <stdint.h>

#define R1XO_FPS_LIMIT 1000

enum r1xo_fps_pacing_mode {
    R1XO_FPS_PACING_HYBRID = 0,   /* exact integer-ms for CoD4 1000/n caps, fractional QPC for arbitrary caps */
    R1XO_FPS_PACING_COD4_INT = 1, /* strict CoD4 1000/n integer-ms for all caps (with jitter-free hybrid wait) */
    R1XO_FPS_PACING_QPC_EXACT = 2 /* fractional QPC deadlines for all caps */
};

enum r1xo_fps_wait_action {
    R1XO_WAIT_DONE = 0,
    R1XO_WAIT_SLEEP = 1,
    R1XO_WAIT_SPIN = 2
};

typedef struct r1xo_fps_pacer {
    int64_t qpc_freq;
    int64_t sleep_margin_ticks; /* 2.5 ms in QPC ticks */
    int64_t deadline_qpc;
    int64_t rem_acc;
    int last_fps;
    int last_mode;
    int active_fps;
    int active_mode;
    int use_exact_ms;
    int target_ms;
    int qpc_active;
} r1xo_fps_pacer_t;

/* Non-zero iff fps is an exact CoD4 integer-ms cap (1000 / (1000 / fps) == fps):
 * includes 1000 (1 ms), 500 (2 ms), 333 (3 ms), 250 (4 ms), 200 (5 ms), 125 (8 ms), 100 (10 ms), etc. */
int r1xo_fps_is_exact_cod4_ms(int fps);

/* Mirror retail 3.19 sub_4FE220 effective cap logic:
 *   - connstate not in {0, 10} clamps cap >= 30 down to 30
 *   - timescale < 0.1f throttles cap to max(1, (int)(timescale * 320.0)) */
int r1xo_fps_effective_cap(int dvar_fps, int connstate, float timescale);

/* Guard against integer divide-by-zero in retail sub_BE0AA0 (1000 / sub_4FE1F0()). */
int r1xo_fps_safe_nonzero_cap(int raw_cap);

/* Retail minMsec (v17) corresponding to effective_fps (>= 1). */
int r1xo_fps_min_msec(int effective_fps);

/* Human-readable mode label. */
const char *r1xo_fps_mode_name(int mode);

void r1xo_fps_pacer_init(r1xo_fps_pacer_t *p, int64_t qpc_freq);
void r1xo_fps_pacer_reset(r1xo_fps_pacer_t *p);
void r1xo_fps_pacer_begin(r1xo_fps_pacer_t *p, int64_t now_qpc, int effective_fps, int mode);
int r1xo_fps_pacer_poll(const r1xo_fps_pacer_t *p, int64_t now_qpc, uint32_t now_ms, uint32_t last_ms);

#endif
