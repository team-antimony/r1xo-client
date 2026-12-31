#include "r1xo_fps_pacing.h"

int r1xo_fps_is_exact_cod4_ms(int fps)
{
    int ms;
    if (fps <= 0 || fps > R1XO_FPS_LIMIT)
        return 0;
    ms = 1000 / fps;
    if (ms <= 0)
        return 0;
    return (1000 / ms) == fps;
}

int r1xo_fps_effective_cap(int dvar_fps, int connstate, float timescale)
{
    int cap = dvar_fps;
    if (cap < 0)
        cap = 0;
    if (connstate != 0 && connstate != 10 && cap >= 30)
        cap = 30;
    if ((double)timescale < 0.10000000149011612) {
        int ts_cap = (int)((double)timescale * 320.0);
        if (ts_cap < 1)
            ts_cap = 1;
        if (cap == 0 || cap > ts_cap)
            cap = ts_cap;
    }
    return cap;
}

int r1xo_fps_safe_nonzero_cap(int raw_cap)
{
    return raw_cap > 0 ? raw_cap : R1XO_FPS_LIMIT;
}

int r1xo_fps_min_msec(int effective_fps)
{
    int ms;
    if (effective_fps <= 0)
        return 1;
    ms = 1000 / effective_fps;
    return ms > 0 ? ms : 1;
}

const char *r1xo_fps_mode_name(int mode)
{
    switch (mode) {
    case R1XO_FPS_PACING_COD4_INT:
        return "cod4";
    case R1XO_FPS_PACING_QPC_EXACT:
        return "qpc";
    case R1XO_FPS_PACING_HYBRID:
    default:
        return "hybrid";
    }
}

void r1xo_fps_pacer_init(r1xo_fps_pacer_t *p, int64_t qpc_freq)
{
    if (!p)
        return;
    p->qpc_freq = qpc_freq > 0 ? qpc_freq : 10000000LL;
    /* 2.5 ms safety margin so Windows Sleep(1) oversleep (~1.5-2.0 ms) never passes the deadline. */
    p->sleep_margin_ticks = (p->qpc_freq * 25LL) / 10000LL;
    r1xo_fps_pacer_reset(p);
}

void r1xo_fps_pacer_reset(r1xo_fps_pacer_t *p)
{
    if (!p)
        return;
    p->deadline_qpc = 0;
    p->rem_acc = 0;
    p->last_fps = -1;
    p->last_mode = -1;
    p->active_fps = 0;
    p->active_mode = R1XO_FPS_PACING_HYBRID;
    p->use_exact_ms = 0;
    p->target_ms = 1;
    p->qpc_active = 0;
}

void r1xo_fps_pacer_begin(r1xo_fps_pacer_t *p, int64_t now_qpc, int effective_fps, int mode)
{
    int use_exact_ms;
    if (!p)
        return;
    if (mode < R1XO_FPS_PACING_HYBRID || mode > R1XO_FPS_PACING_QPC_EXACT)
        mode = R1XO_FPS_PACING_HYBRID;

    p->active_fps = effective_fps;
    p->active_mode = mode;

    if (effective_fps <= 0) {
        /* Uncapped: no sleep, only enforce the engine's 1 ms usercmd.serverTime floor. */
        p->use_exact_ms = 1;
        p->target_ms = 1;
        p->qpc_active = 0;
        p->last_fps = 0;
        p->last_mode = mode;
        return;
    }

    if (mode == R1XO_FPS_PACING_COD4_INT)
        use_exact_ms = 1;
    else if (mode == R1XO_FPS_PACING_QPC_EXACT)
        use_exact_ms = 0;
    else
        use_exact_ms = r1xo_fps_is_exact_cod4_ms(effective_fps);

    p->use_exact_ms = use_exact_ms;
    p->target_ms = r1xo_fps_min_msec(effective_fps);

    if (use_exact_ms) {
        p->qpc_active = 0;
        p->last_fps = effective_fps;
        p->last_mode = mode;
        return;
    }

    {
        int64_t step_ticks = p->qpc_freq / (int64_t)effective_fps;
        int64_t step_rem = p->qpc_freq % (int64_t)effective_fps;
        if (step_ticks < 1)
            step_ticks = 1;

        if (!p->qpc_active || p->last_fps != effective_fps || p->last_mode != mode) {
            p->deadline_qpc = now_qpc + step_ticks;
            p->rem_acc = step_rem;
            if (p->rem_acc >= effective_fps) {
                p->deadline_qpc += 1;
                p->rem_acc -= effective_fps;
            }
            p->qpc_active = 1;
        } else {
            p->deadline_qpc += step_ticks;
            p->rem_acc += step_rem;
            if (p->rem_acc >= effective_fps) {
                p->deadline_qpc += 1;
                p->rem_acc -= effective_fps;
            }
            /* Hitch / stall recovery: never burst catch-up frames after a stall > 1 frame behind. */
            if (now_qpc > p->deadline_qpc + step_ticks) {
                p->deadline_qpc = now_qpc + step_ticks;
                p->rem_acc = 0;
            }
        }
        p->last_fps = effective_fps;
        p->last_mode = mode;
    }
}

int r1xo_fps_pacer_poll(const r1xo_fps_pacer_t *p, int64_t now_qpc, uint32_t now_ms, uint32_t last_ms)
{
    int elapsed_ms = (int)(now_ms - last_ms);
    if (!p)
        return R1XO_WAIT_DONE;

    if (p->active_fps <= 0) {
        /* Uncapped: never Sleep(1); spin only until >= 1 ms elapsed for usercmd.serverTime. */
        return elapsed_ms >= 1 ? R1XO_WAIT_DONE : R1XO_WAIT_SPIN;
    }

    if (p->use_exact_ms) {
        int remaining_ms = p->target_ms - elapsed_ms;
        if (remaining_ms <= 0)
            return R1XO_WAIT_DONE;
        /* Only Sleep(1) when > 3 integer ms remain (>= 3.0 ms true wall time), eliminating Win10/11
         * Sleep(1) oversleep past exact 3 ms (333), 4 ms (250), or 8 ms (125) boundaries. */
        return remaining_ms > 3 ? R1XO_WAIT_SLEEP : R1XO_WAIT_SPIN;
    }

    {
        int64_t rem_ticks = p->deadline_qpc - now_qpc;
        if (rem_ticks > p->sleep_margin_ticks)
            return R1XO_WAIT_SLEEP;
        if (rem_ticks > 0)
            return R1XO_WAIT_SPIN;
        /* Deadline reached: still uphold the engine's 1 ms integer serverTime floor. */
        return elapsed_ms >= 1 ? R1XO_WAIT_DONE : R1XO_WAIT_SPIN;
    }
}
