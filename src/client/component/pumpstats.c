/* ---- cx_pumpstats: where the 3.19 message pump spends its time ----
 * sub_BE01C0 (called from 0xBE0B3F once per frame) empties the window's message queue. For each message it takes the
 * game's UI lock stru_81A5648: a try-lock when the previous message came within 16 ms, else sub_5F1BC0, which blocks
 * (EnterCriticalSection) until whichever thread holds it lets go. For WM_KEYDOWN / WM_KEYUP it also hands the key to
 * the Scaleform movie (sub_5F15C0 -> dword_C77BB98 vtable +140) under that lock. Fast typing while the mouse moves
 * stalled the game hard (user report 2026-11-25); this measures the three pieces on the game thread:
 *   pump   the whole sub_BE01C0 call (all messages of one frame)
 *   lock   the blocking lock call at 0xBE0201
 *   ui key the Scaleform key event at 0xBE02DE
 * plus (overlay.cpp) the game's own window procedure per message class. Calls only, nothing is changed. */
#include "std_include.h"
#include "game/game.h"
#include "utils/hook.h"
#include "component/components.h"
#include "component/overlay.h"

struct pstat {
    volatile LONG n, over4, over16;
    volatile LONGLONG total, max;
};
static struct pstat g_pump, g_lock, g_key;
static void *g_orig_pump, *g_orig_lock, *g_orig_key;
static LONGLONG g_freq;
static volatile LONG g_pumpstats_on;

int pumpstats_enabled(void)
{
    return g_pumpstats_on != 0;
}

static void pstat_add(struct pstat *s, LONGLONG t)
{
    LONGLONG prev = s->max;
    InterlockedIncrement(&s->n);
    InterlockedExchangeAdd64(&s->total, t);
    if (t * 250 > g_freq)
        InterlockedIncrement(&s->over4);
    if (t * 1000 > g_freq * 16)
        InterlockedIncrement(&s->over16);
    while (t > prev) {
        LONGLONG seen = InterlockedCompareExchange64(&s->max, t, prev);
        if (seen == prev)
            break;
        prev = seen;
    }
}

static LONGLONG now(void)
{
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    return q.QuadPart;
}

static int __cdecl pump_hook(void)
{
    LONGLONG t0;
    int r;
    if (!g_pumpstats_on)
        return ((int(__cdecl *)(void))g_orig_pump)();
    t0 = now();
    r = ((int(__cdecl *)(void))g_orig_pump)();
    pstat_add(&g_pump, now() - t0);
    return r;
}

static int __cdecl lock_hook(void)
{
    LONGLONG t0;
    int r;
    if (!g_pumpstats_on)
        return ((int(__cdecl *)(void))g_orig_lock)();
    t0 = now();
    r = ((int(__cdecl *)(void))g_orig_lock)();
    pstat_add(&g_lock, now() - t0);
    return r;
}

static int __cdecl key_hook(int *ev)
{
    LONGLONG t0;
    int r;
    if (!g_pumpstats_on)
        return ((int(__cdecl *)(int *))g_orig_key)(ev);
    t0 = now();
    r = ((int(__cdecl *)(int *))g_orig_key)(ev);
    pstat_add(&g_key, now() - t0);
    return r;
}

/* ---- cx_pumpfix ----
 * The pump runs on the render backend's thread, and the game thread waits for that thread every frame ("wait gpu",
 * sub_BE5930 -> sub_BE58E0). Sampling a stutter (2026-11-26) put the backend thread in the pump's own system calls
 * during slow frames: GetMessage, PeekMessage, sent messages, and ShowOwnedPopups(ImmGetDefaultIMEWnd(hwnd), FALSE),
 * which the pump calls for every single message. With fast typing and mouse movement that is a lot of messages.
 *   fix 1: ShowOwnedPopups runs for IME messages as before, otherwise at most once per POPUP_MS; ImmGetDefaultIMEWnd is
 *          cached per window for POPUP_MS. (It hides the IME's own popups; the game draws its own IME text.)
 *   cap n: at most n messages per pump call, the rest wait for the next frame (0 = no cap).
 * cx_pumpfix [0|1] [cap <n>] switches them while the game runs; saved as pump_fix / pump_cap in r1-mod.ini. */
#define POPUP_MS 100
static volatile LONG g_fix = 1, g_cap;
static LPMSG volatile g_cur_msg;      /* the pump's MSG (its PeekMessage / GetMessage buffer) */
static unsigned g_this_pump, g_max_per_pump;
static volatile LONG g_capped_pumps, g_popup_real, g_popup_skipped;
static volatile LONG g_hist[5];        /* messages per pump: 0, 1-4, 5-16, 17-64, more */

/* overlay.cpp's window hook: answer WM_NCHITTEST / WM_SETCURSOR with DefWindowProc (3.19 only, cx_pumpfix on) */
int pumpfix_fast_cursor(void)
{
    return g_fix && g_engine && g_engine->build == BUILD_RETAIL_319;
}

static void count_pump(unsigned n)
{
    if (!g_pumpstats_on)
        return;
    InterlockedIncrement(&g_hist[n == 0 ? 0 : n <= 4 ? 1 : n <= 16 ? 2 : n <= 64 ? 3 : 4]);
    if (n > g_max_per_pump)
        g_max_per_pump = n;
}

/* in place of the loop's first PeekMessageA (0xBE01D4): a new pump call */
static BOOL WINAPI peek_first(LPMSG m, HWND h, UINT lo, UINT hi, UINT rm)
{
    BOOL r = PeekMessageA(m, h, lo, hi, rm);
    g_cur_msg = m;
    g_this_pump = r ? 1 : 0;
    if (!r)
        count_pump(0);
    return r;
}

/* in place of the loop's next PeekMessageA (0xBE0306): one more message, unless the cap is reached */
static BOOL WINAPI peek_next(LPMSG m, HWND h, UINT lo, UINT hi, UINT rm)
{
    BOOL r;
    LONG cap = g_cap;
    if (g_fix && cap > 0 && g_this_pump >= (unsigned)cap) {
        InterlockedIncrement(&g_capped_pumps);
        count_pump(g_this_pump);
        return FALSE; /* the rest stays queued for the next frame */
    }
    r = PeekMessageA(m, h, lo, hi, rm);
    if (r)
        g_this_pump++;
    else
        count_pump(g_this_pump);
    return r;
}

static int ime_message(UINT m)
{
    return (m >= 0x10D && m <= 0x10F) || (m >= 0x281 && m <= 0x291) || m == WM_INPUTLANGCHANGE ||
           m == WM_INPUTLANGCHANGEREQUEST;
}

typedef HWND(WINAPI *ImmGetDefaultIMEWnd_t)(HWND);
static ImmGetDefaultIMEWnd_t g_imm_default; /* imm32, resolved at start (not linked) */
static HWND g_ime_for, g_ime_wnd;
static DWORD g_ime_tick, g_popup_tick;

static HWND WINAPI ime_wnd_hook(HWND h)
{
    DWORD now_ms = GetTickCount();
    if (!g_fix || h != g_ime_for || now_ms - g_ime_tick >= POPUP_MS) {
        g_ime_wnd = g_imm_default ? g_imm_default(h) : NULL;
        g_ime_for = h;
        g_ime_tick = now_ms;
    }
    return g_ime_wnd;
}

static BOOL WINAPI popups_hook(HWND h, BOOL show)
{
    DWORD now_ms = GetTickCount();
    LPMSG m = g_cur_msg;
    UINT msg = 0;
    __try {
        msg = m ? m->message : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    if (!g_fix || ime_message(msg) || now_ms - g_popup_tick >= POPUP_MS) {
        g_popup_tick = now_ms;
        InterlockedIncrement(&g_popup_real);
        return ShowOwnedPopups(h, show);
    }
    InterlockedIncrement(&g_popup_skipped);
    return TRUE;
}

/* a `call dword ptr [iat]` (FF 15, 6 bytes) at site becomes `call stub; nop` */
static int patch_iat_call(unsigned site, unsigned iat, void *stub)
{
    unsigned char *p = (unsigned char *)A(site), code[6];
    DWORD old;
    if (p[0] != 0xFF || p[1] != 0x15 || *(uintptr_t *)(p + 2) != A(iat))
        return 0;
    code[0] = 0xE8;
    *(int *)(code + 1) = (int)((uintptr_t)stub - ((uintptr_t)p + 5));
    code[5] = 0x90;
    if (!VirtualProtect(p, 6, PAGE_EXECUTE_READWRITE, &old))
        return 0;
    memcpy(p, code, 6);
    VirtualProtect(p, 6, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 6);
    return 1;
}

static void pumpfix_save(void)
{
    char v[16];
    ini_save("pump_fix", g_fix ? "1" : "0");
    _snprintf(v, sizeof v, "%ld", (long)g_cap);
    v[sizeof v - 1] = 0;
    ini_save("pump_cap", v);
}

static void __cdecl cmd_cx_pumpfix(void)
{
    int i;
    for (i = 1; i < Cmd_Argc(); i++) {
        const char *a = Cmd_Argv(i);
        if (!_stricmp(a, "cap") && i + 1 < Cmd_Argc()) {
            int n = atoi(Cmd_Argv(++i));
            InterlockedExchange(&g_cap, n < 0 ? 0 : n);
        } else {
            InterlockedExchange(&g_fix, atoi(a) != 0);
        }
    }
    if (Cmd_Argc() > 1)
        pumpfix_save();
    out("cx_pumpfix %ld (ShowOwnedPopups throttle + IME window cache %s), cap %ld message(s) per pump call%s; "
        "ShowOwnedPopups real %ld, skipped %ld; capped pump calls %ld\n",
        (long)g_fix, g_fix ? "on" : "off", (long)g_cap, g_cap ? "" : " (none)", (long)g_popup_real,
        (long)g_popup_skipped, (long)g_capped_pumps);
}

static void print_stat(const char *name, const struct pstat *s)
{
    double f = (double)g_freq;
    out("  %-8s %7ld calls, total %8.1f ms, avg %.3f ms, max %7.2f ms, %ld over 4 ms, %ld over 16 ms\n", name,
        (long)s->n, (double)s->total * 1000.0 / f, s->n ? (double)s->total * 1000.0 / f / s->n : 0.0,
        (double)s->max * 1000.0 / f, (long)s->over4, (long)s->over16);
}

static void __cdecl cmd_cx_pumpstats(void)
{
    if (Cmd_Argc() >= 2) {
        const char *a = Cmd_Argv(1);
        if (!_stricmp(a, "on") || !strcmp(a, "1")) {
            InterlockedExchange(&g_pumpstats_on, 1);
            out("cx_pumpstats: telemetry ON\n");
            return;
        }
        if (!_stricmp(a, "off") || !strcmp(a, "0")) {
            InterlockedExchange(&g_pumpstats_on, 0);
            out("cx_pumpstats: telemetry OFF\n");
            return;
        }
        if (!_stricmp(a, "reset")) {
            memset((void *)&g_pump, 0, sizeof g_pump);
            memset((void *)&g_lock, 0, sizeof g_lock);
            memset((void *)&g_key, 0, sizeof g_key);
            overlay_msg_stats_reset();
            memset((void *)g_hist, 0, sizeof g_hist);
            g_max_per_pump = 0;
            g_capped_pumps = g_popup_real = g_popup_skipped = 0;
            out("cx_pumpstats: cleared\n");
            return;
        }
    }
    out("cx_pumpstats (%s; `cx_pumpstats on|off|reset`): messages per pump call: none %ld, 1-4 %ld, 5-16 %ld, 17-64 %ld, more %ld (most %u); "
        "cx_pumpfix %ld cap %ld: ShowOwnedPopups real %ld skipped %ld, capped calls %ld\n",
        g_pumpstats_on ? "ON" : "OFF", (long)g_hist[0], (long)g_hist[1], (long)g_hist[2], (long)g_hist[3], (long)g_hist[4],
        g_max_per_pump, (long)g_fix, (long)g_cap, (long)g_popup_real, (long)g_popup_skipped, (long)g_capped_pumps);
    out("cx_pumpstats (game thread; pump = all messages of a frame, lock = blocking UI lock, ui key = Scaleform key "
        "event):\n");
    print_stat("pump", &g_pump);
    print_stat("lock", &g_lock);
    print_stat("ui key", &g_key);
    overlay_msg_stats_print();
}

void pumpstats_register_319(void)
{
    LARGE_INTEGER f;
    int n = 0;
    if (!g_engine || g_engine->build != BUILD_RETAIL_319)
        return;
    QueryPerformanceFrequency(&f);
    g_freq = f.QuadPart;
    n += patch_call(0xBE0B3Fu, 0xBE01C0u, (void *)pump_hook, &g_orig_pump);
    n += patch_call(0xBE0201u, 0x5F1BC0u, (void *)lock_hook, &g_orig_lock);
    n += patch_call(0xBE02DEu, 0x5F15C0u, (void *)key_hook, &g_orig_key);
    {
        char ini[MAX_PATH];
        void *unused = NULL;
        _snprintf(ini, sizeof ini, "%sr1-mod.ini", g_dir);
        ini[sizeof ini - 1] = 0;
        g_fix = GetPrivateProfileIntA("r1-mod", "pump_fix", 1, ini) != 0;
        g_cap = GetPrivateProfileIntA("r1-mod", "pump_cap", 0, ini);
        g_imm_default = (ImmGetDefaultIMEWnd_t)GetProcAddress(LoadLibraryA("imm32.dll"), "ImmGetDefaultIMEWnd");
        n += patch_iat_call(0xBE01D4u, 0xCA8464u, (void *)peek_first);
        n += patch_iat_call(0xBE0306u, 0xCA8464u, (void *)peek_next);
        n += patch_iat_call(0xBE026Bu, 0xCA83D4u, (void *)popups_hook);
        if (g_imm_default)
            n += patch_call(0xBE0265u, 0xC5ED5Au, (void *)ime_wnd_hook, &unused);
    }
    command_add("cx_pumpstats", cmd_cx_pumpstats);
    command_add("cx_pumpfix", cmd_cx_pumpfix);
    if (n != 7)
        out(BRAND_LOG_PREFIX "cx_pumpstats / cx_pumpfix: %d of 7 message-pump sites recognised\n", n);
}
