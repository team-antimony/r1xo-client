/* ---- console ----
 * Output goes to r1xo.log, the console window and the overlay console. Lines come from the console window
 * (stdin), from r1-mod_in.txt next to the DLL (only lines appended while the game runs) and from the overlay. */
#include "std_include.h"
#include <intrin.h>
#include <limits.h>
#include "brand_palette.h"
#include "game/game.h"
#include "utils/hook.h"
#include "utils/memory.h"
#include "component/components.h"
#include "component/overlay.h"

#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004u
#endif

static FILE *g_log;
/* set once console_open_log has opened r1xo.log and started the writer. Lines from before that (DllMain-time
 * installers such as fsmod_install_319's usermaps scan) wait in the queue: the queue's lock is an SRWLOCK, which needs no
 * initialisation, so out() is safe at any time. */
static volatile LONG g_out_ready;

/* ---- the log queue ----
 * out() formats the line, hands it to the overlay console (memory only) and copies it into a byte ring; it never
 * touches a file or the console window. The writer thread takes what is queued every LOG_TICK_MS and writes it to
 * r1xo.log and the console window, one fflush per batch. Writing in the caller used to cost every thread that logs a
 * file flush plus a console write (milliseconds when conhost is busy), on the game thread too.
 * When the ring is full a line is dropped and counted (cx_logstats); the writer notes how many when it catches up.
 * log_flush() writes everything queued on the calling thread at once: Com_Error, Sys_Error, __invoke_watson and the
 * crash filter call it, so a crash still leaves the last lines in the file. */
#define LOGQ_SIZE (1u << 20) /* bytes, a power of two */
#define LOG_TICK_MS 100
static char g_q[LOGQ_SIZE];
static unsigned g_q_head, g_q_tail; /* byte counters; used = head - tail */
static SRWLOCK g_q_lock = SRWLOCK_INIT;
static CRITICAL_SECTION g_io; /* one writer at a time (writer thread or log_flush); never taken by out() */
static volatile LONG g_io_ready, g_writer_paused;
static volatile LONG g_log_verbose, g_vt_enabled;
static char g_io_buf[64 * 1024];
static char g_vt_line[2048];
static size_t g_vt_len;

/* cx_logstats */
static volatile LONG g_log_lines, g_log_written, g_log_dropped, g_log_drop_noted;
static volatile LONGLONG g_log_max_ticks, g_write_max_ticks;

static void note_max(volatile LONGLONG *slot, LONGLONG ticks)
{
    LONGLONG prev = *slot;
    while (ticks > prev) {
        LONGLONG seen = InterlockedCompareExchange64(slot, ticks, prev);
        if (seen == prev)
            break;
        prev = seen;
    }
}

static double ticks_ms(LONGLONG t)
{
    static LONGLONG f;
    if (!f) {
        LARGE_INTEGER q;
        QueryPerformanceFrequency(&q);
        f = q.QuadPart;
    }
    return (double)t * 1000.0 / (double)f;
}

static void enqueue(const char *s, size_t n)
{
    unsigned head, off, first;
    AcquireSRWLockExclusive(&g_q_lock);
    if (n > LOGQ_SIZE - (g_q_head - g_q_tail)) {
        ReleaseSRWLockExclusive(&g_q_lock);
        InterlockedIncrement(&g_log_dropped);
        return;
    }
    head = g_q_head;
    off = head & (LOGQ_SIZE - 1);
    first = (unsigned)n < LOGQ_SIZE - off ? (unsigned)n : LOGQ_SIZE - off;
    memcpy(g_q + off, s, first);
    memcpy(g_q, s + first, n - first);
    g_q_head = head + (unsigned)n;
    ReleaseSRWLockExclusive(&g_q_lock);
    InterlockedIncrement(&g_log_lines);
}

/* ---- ANSI/VT rich-text rendering for the Windows console window (writer thread only) ----
 * r1xo.log always receives clean plain text; stdout gets 24-bit TrueColor styling from brand_palette.h
 * when ENABLE_VIRTUAL_TERMINAL_PROCESSING is active. */
#define RGB_R(c) ((unsigned)(((c) >> 16) & 0xFFu))
#define RGB_G(c) ((unsigned)(((c) >> 8) & 0xFFu))
#define RGB_B(c) ((unsigned)((c) & 0xFFu))

/* One fwrite per console line: stdout is locked per call, and a structured line was
 * previously written in 7 small pieces (timestamp, level, tag, body, resets, newline). */
#define VT_LINE_CAP 4096
static size_t vt_put(char *dst, size_t n, const char *s, size_t len)
{
    if (n < VT_LINE_CAP) {
        size_t room = VT_LINE_CAP - n;
        if (len > room)
            len = room;
        memcpy(dst + n, s, len);
        n += len;
    }
    return n;
}

static size_t vt_rgb(char *dst, size_t n, uint32_t rgb, int bold)
{
    char seq[32];
    int len = _snprintf(seq, sizeof seq - 1, bold ? "\x1b[1;38;2;%u;%u;%um" : "\x1b[38;2;%u;%u;%um",
                        RGB_R(rgb), RGB_G(rgb), RGB_B(rgb));
    if (len > 0)
        n = vt_put(dst, n, seq, (size_t)len);
    return n;
}

static size_t vt_reset(char *dst, size_t n)
{
    return vt_put(dst, n, "\x1b[0m", 4);
}

static void vt_write_line(char *dst, size_t n)
{
    if (n)
        fwrite(dst, 1, n, stdout);
}

static int is_digit_ch(char c)
{
    return c >= '0' && c <= '9';
}

/* [HH:MM:SS.mmm] [LEVEL] ... */
static int match_structured_prefix(const char *line, size_t len)
{
    return len >= 23 && line[0] == '[' && is_digit_ch(line[1]) && is_digit_ch(line[2]) &&
           line[3] == ':' && is_digit_ch(line[4]) && is_digit_ch(line[5]) &&
           line[6] == ':' && is_digit_ch(line[7]) && is_digit_ch(line[8]) &&
           line[9] == '.' && is_digit_ch(line[10]) && is_digit_ch(line[11]) && is_digit_ch(line[12]) &&
           line[13] == ']' && line[14] == ' ' && line[15] == '[' && line[21] == ']';
}

static void write_console_line_vt(const char *line, size_t len)
{
    char buf[VT_LINE_CAP];
    size_t n = 0;

    if (len >= 4 && line[0] == '=' && line[1] == '=' && line[2] == '=') {
        n = vt_rgb(buf, n, R1_RGB_BLUE_HI, 1);
        n = vt_put(buf, n, line, len);
        n = vt_reset(buf, n);
        n = vt_put(buf, n, "\n", 1);
        vt_write_line(buf, n);
        return;
    }
    if (len >= 5 && !strncmp(line, BRAND_NAME " ", strlen(BRAND_NAME) + 1) && strstr(line, "compat ")) {
        n = vt_rgb(buf, n, R1_RGB_TEXT_STRONG, 1);
        n = vt_put(buf, n, line, len);
        n = vt_reset(buf, n);
        n = vt_put(buf, n, "\n", 1);
        vt_write_line(buf, n);
        return;
    }
    if (len > 11 && line[9] == ':' && line[10] == ' ' && line[0] != '[') {
        n = vt_rgb(buf, n, R1_RGB_TEXT_DIM, 0);
        n = vt_put(buf, n, line, 10);
        n = vt_rgb(buf, n, R1_RGB_TEXT_BODY, 0);
        n = vt_put(buf, n, line + 10, len - 10);
        n = vt_reset(buf, n);
        n = vt_put(buf, n, "\n", 1);
        vt_write_line(buf, n);
        return;
    }
    if (match_structured_prefix(line, len)) {
        uint32_t lvl_rgb = R1_RGB_BLUE_HI;
        uint32_t body_rgb = R1_RGB_TEXT_BODY;
        uint32_t tag_rgb = R1_RGB_BLUE_HI;
        int lvl_bold = 0;
        size_t pos = 22;

        if (!memcmp(line + 16, "DEBUG", 5)) {
            lvl_rgb = R1_RGB_TEXT_DIM;
            tag_rgb = R1_RGB_TEXT_DIM;
            body_rgb = R1_RGB_TEXT_DIM;
        } else if (!memcmp(line + 16, "OK   ", 5)) {
            lvl_rgb = R1_RGB_EMERALD;
            lvl_bold = 1;
        } else if (!memcmp(line + 16, "WARN ", 5)) {
            lvl_rgb = R1_RGB_AMBER;
            lvl_bold = 1;
            body_rgb = R1_RGB_AMBER;
        } else if (!memcmp(line + 16, "ERROR", 5)) {
            lvl_rgb = R1_RGB_RED_HI;
            lvl_bold = 1;
            body_rgb = R1_RGB_RED_HI;
        } else if (!memcmp(line + 16, "CMD  ", 5)) {
            lvl_rgb = R1_RGB_AMBER;
            body_rgb = R1_RGB_TEXT_STRONG;
        } else if (!memcmp(line + 16, "     ", 5)) {
            lvl_rgb = R1_RGB_TEXT_MUTED;
            body_rgb = R1_RGB_TEXT_DIM;
        }

        /* timestamp */
        n = vt_rgb(buf, n, R1_RGB_TEXT_MUTED, 0);
        n = vt_put(buf, n, line, 14);
        n = vt_put(buf, n, " ", 1);

        /* level badge */
        n = vt_rgb(buf, n, lvl_rgb, lvl_bold);
        n = vt_put(buf, n, line + 15, 7);

        /* optional [tag] */
        if (pos < len && line[pos] == ' ') {
            n = vt_put(buf, n, " ", 1);
            pos++;
        }
        if (pos < len && line[pos] == '[') {
            const char *rb = (const char *)memchr(line + pos, ']', len - pos);
            if (rb && (size_t)(rb - (line + pos)) <= 20) {
                size_t tlen = (size_t)(rb - (line + pos)) + 1;
                n = vt_rgb(buf, n, tag_rgb, 0);
                n = vt_put(buf, n, line + pos, tlen);
                pos += tlen;
            }
        }

        /* message body */
        if (pos < len) {
            n = vt_rgb(buf, n, body_rgb, 0);
            n = vt_put(buf, n, line + pos, len - pos);
        }
        n = vt_reset(buf, n);
        n = vt_put(buf, n, "\n", 1);
        vt_write_line(buf, n);
        return;
    }

    n = vt_rgb(buf, n, R1_RGB_TEXT_BODY, 0);
    n = vt_put(buf, n, line, len);
    n = vt_reset(buf, n);
    n = vt_put(buf, n, "\n", 1);
    vt_write_line(buf, n);
}

static void write_stdout_chunk(const char *data, size_t n)
{
    size_t i;
    if (!g_vt_enabled) {
        fwrite(data, 1, n, stdout);
        return;
    }
    for (i = 0; i < n; i++) {
        char c = data[i];
        if (c == '\r')
            continue;
        if (c == '\n') {
            write_console_line_vt(g_vt_line, g_vt_len);
            g_vt_len = 0;
        } else if (g_vt_len < sizeof g_vt_line - 1) {
            g_vt_line[g_vt_len++] = c;
        }
    }
}

/* everything queued to r1xo.log and the console window; the caller holds g_io */
static void drain_locked(int nonblock)
{
    int wrote = 0;
    LONG dropped;
    for (;;) {
        unsigned tail, used, off, n, first, i;
        LARGE_INTEGER t0, t1;
        if (nonblock) {
            if (!TryAcquireSRWLockExclusive(&g_q_lock))
                break;
        } else {
            AcquireSRWLockExclusive(&g_q_lock);
        }
        tail = g_q_tail;
        used = g_q_head - tail;
        n = used < sizeof g_io_buf ? used : (unsigned)sizeof g_io_buf;
        off = tail & (LOGQ_SIZE - 1);
        first = n < LOGQ_SIZE - off ? n : LOGQ_SIZE - off;
        memcpy(g_io_buf, g_q + off, first);
        memcpy(g_io_buf + first, g_q, n - first);
        g_q_tail = tail + n;
        ReleaseSRWLockExclusive(&g_q_lock);
        if (!n)
            break;
        QueryPerformanceCounter(&t0);
        if (g_log)
            fwrite(g_io_buf, 1, n, g_log);
        write_stdout_chunk(g_io_buf, n);
        QueryPerformanceCounter(&t1);
        note_max(&g_write_max_ticks, t1.QuadPart - t0.QuadPart);
        for (i = 0; i < n; i++)
            if (g_io_buf[i] == '\n')
                InterlockedIncrement(&g_log_written);
        wrote = 1;
    }
    dropped = g_log_dropped;
    if (dropped != g_log_drop_noted) {
        char note[128];
        SYSTEMTIME st;
        int len;
        GetLocalTime(&st);
        len = _snprintf(note, sizeof note - 1,
                        "[%02u:%02u:%02u.%03u] [WARN ] [log] %ld log line(s) dropped (the log queue was full)\n",
                        st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, (long)(dropped - g_log_drop_noted));
        g_log_drop_noted = dropped;
        if (len > 0) {
            if (g_log)
                fwrite(note, 1, (size_t)len, g_log);
            write_stdout_chunk(note, (size_t)len);
            wrote = 1;
        }
    }
    if (wrote) {
        LARGE_INTEGER t0, t1;
        QueryPerformanceCounter(&t0);
        if (g_log)
            fflush(g_log);
        fflush(stdout);
        QueryPerformanceCounter(&t1);
        note_max(&g_write_max_ticks, t1.QuadPart - t0.QuadPart);
    }
}

/* Writes what is queued now, on this thread. Waits at most ~1 s for the writer thread: a crash while the writer is
 * stuck (a console in selection mode) must not hang the crash path. */
void log_flush(void)
{
    int i;
    if (!g_io_ready)
        return;
    for (i = 0; i < 1000; i++) {
        if (TryEnterCriticalSection(&g_io)) {
            drain_locked(0);
            LeaveCriticalSection(&g_io);
            return;
        }
        Sleep(1);
    }
}

static DWORD WINAPI log_writer_thread(LPVOID unused)
{
    (void)unused;
    for (;;) {
        Sleep(LOG_TICK_MS);
        if (g_writer_paused)
            continue;
        EnterCriticalSection(&g_io);
        drain_locked(0);
        LeaveCriticalSection(&g_io);
    }
}

static void log_at_exit(void)
{
    if (!g_io_ready)
        return;
    /* Non-blocking: ExitProcess kills worker threads before DLL_PROCESS_DETACH atexit runs */
    if (TryEnterCriticalSection(&g_io)) {
        drain_locked(1);
        LeaveCriticalSection(&g_io);
    }
}

static const char *level_label(int level)
{
    switch (level) {
    case R1_LOG_DEBUG: return "DEBUG";
    case R1_LOG_INFO:  return "INFO ";
    case R1_LOG_OK:    return "OK   ";
    case R1_LOG_WARN:  return "WARN ";
    case R1_LOG_ERROR: return "ERROR";
    default:           return "     ";
    }
}

static int is_tag_char(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
}

static void extract_tag_and_body(const char *in, char *tag_out, size_t tag_cap, const char **body_out)
{
    const char *p = in;
    size_t blen = strlen(BRAND_LOG_PREFIX);
    size_t i = 0;

    if (!strncmp(p, BRAND_LOG_PREFIX, blen))
        p += blen;
    else if (!strncmp(p, "r1-mod: ", 8))
        p += 8;

    /* Extract an optional component tag: "<ident>: " (2..16 chars, excluding "usage:" / URLs) */
    if ((p[0] >= 'a' && p[0] <= 'z') || (p[0] >= 'A' && p[0] <= 'Z')) {
        while (i < 16 && is_tag_char(p[i]))
            i++;
        if (i >= 2 && p[i] == ':' && p[i + 1] == ' ' &&
            _strnicmp(p, "usage", 5) != 0 && _strnicmp(p, "http", 4) != 0 && _strnicmp(p, "https", 5) != 0) {
            size_t copy = i < tag_cap - 1 ? i : tag_cap - 1;
            size_t k;
            for (k = 0; k < copy; k++)
                tag_out[k] = (char)((p[k] >= 'A' && p[k] <= 'Z') ? (p[k] + ('a' - 'A')) : p[k]);
            tag_out[copy] = 0;
            *body_out = p + i + 2;
            return;
        }
    }

    _snprintf(tag_out, tag_cap - 1, "%s", BRAND_NAME);
    tag_out[tag_cap - 1] = 0;
    *body_out = p;
}

/* Lowercase the body once and let strstr walk it, instead of running ~25
 * case-insensitive substring scans over the same line. */
static int infer_level(const char *raw, const char *body)
{
    char low[1900];
    size_t i, n;
    if (!strncmp(raw, "> ", 2) || !strncmp(raw, "  ", 2) || !strncmp(raw, "usage:", 6) || !strncmp(raw, "dvar '", 6))
        return R1_LOG_RAW;
    n = strlen(body);
    if (n >= sizeof low)
        n = sizeof low - 1;
    for (i = 0; i < n; i++) {
        char c = body[i];
        low[i] = (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
    }
    low[n] = 0;
    if (!strncmp(body, "EXCEPTION ", 10) || !strncmp(body, "Com_Error", 9) || !strncmp(body, "Sys_Error", 9) ||
        !strncmp(body, "crash ", 6) || strstr(low, "refusing to hook") || strstr(low, "access fault") ||
        strstr(low, "failed"))
        return R1_LOG_ERROR;
    if (strstr(low, "not recognised") || strstr(low, "not recognized") || strstr(low, "not found") ||
        strstr(low, "not patched") || strstr(low, "dropped (") || strstr(low, "not readable") ||
        strstr(low, "not accepted") || strstr(low, "not recovering") || strstr(low, "mismatch") ||
        strstr(low, "unavailable") || strstr(low, "warning"))
        return R1_LOG_WARN;
    if (strstr(low, "ready on ") || strstr(low, "ready: ") || strstr(low, "connected (") ||
        strstr(low, "protection check skipped") || strstr(low, "stats applied (") ||
        strstr(low, "onboarding skipped"))
        return R1_LOG_OK;
    return R1_LOG_INFO;
}

static void emit_formatted_text(int level, const char *tag, const char *text, int auto_classify)
{
    SYSTEMTIME st;
    const char *p = text;
    if (level == R1_LOG_DEBUG && !g_log_verbose)
        return;
    GetLocalTime(&st);
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        char line[1900], formatted[2048], inferred_tag[24];
        const char *use_tag = tag;
        const char *body;
        int use_level = level;
        int fn;

        while (len > 0 && p[len - 1] == '\r')
            len--;
        if (len >= sizeof line)
            len = sizeof line - 1;
        memcpy(line, p, len);
        line[len] = 0;

        if (len > 0) {
            if (auto_classify) {
                extract_tag_and_body(line, inferred_tag, sizeof inferred_tag, &body);
                use_level = infer_level(line, body);
                use_tag = inferred_tag;
            } else {
                body = line;
                if (!use_tag || !use_tag[0])
                    use_tag = BRAND_NAME;
            }

            if (use_level == R1_LOG_RAW) {
                if (!strncmp(line, "> ", 2))
                    fn = _snprintf(formatted, sizeof formatted - 1, "[%02u:%02u:%02u.%03u] [CMD  ] %s\n",
                                   st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, line);
                else
                    fn = _snprintf(formatted, sizeof formatted - 1, "[%02u:%02u:%02u.%03u] [     ] %s\n",
                                   st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, line);
            } else {
                fn = _snprintf(formatted, sizeof formatted - 1, "[%02u:%02u:%02u.%03u] [%s] [%s] %s\n",
                               st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
                               level_label(use_level), use_tag, body);
            }
            formatted[sizeof formatted - 1] = 0;
            if (fn < 0 || fn > (int)sizeof formatted - 1)
                fn = (int)strlen(formatted);
            if (g_out_ready)
                overlay_print(formatted);
            enqueue(formatted, (size_t)fn);
        }

        if (!nl)
            break;
        p = nl + 1;
    }
}

static void log_vmsg(int level, const char *tag, const char *fmt, va_list ap, int auto_classify)
{
    char buf[2048];
    LARGE_INTEGER t0, t1;
    if (level == R1_LOG_DEBUG && !g_log_verbose)
        return;
    QueryPerformanceCounter(&t0);
    _vsnprintf(buf, sizeof buf - 1, fmt, ap);
    buf[sizeof buf - 1] = 0;
    emit_formatted_text(level, tag, buf, auto_classify);
    QueryPerformanceCounter(&t1);
    note_max(&g_log_max_ticks, t1.QuadPart - t0.QuadPart);
}

int log_is_verbose(void)
{
    return g_log_verbose != 0;
}

void log_msg(int level, const char *tag, const char *fmt, ...)
{
    va_list ap;
    if (level == R1_LOG_DEBUG && !g_log_verbose)
        return;
    va_start(ap, fmt);
    log_vmsg(level, tag, fmt, ap, 0);
    va_end(ap);
}

void log_debug(const char *tag, const char *fmt, ...)
{
    va_list ap;
    if (!g_log_verbose)
        return;
    va_start(ap, fmt);
    log_vmsg(R1_LOG_DEBUG, tag, fmt, ap, 0);
    va_end(ap);
}

void log_info(const char *tag, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    log_vmsg(R1_LOG_INFO, tag, fmt, ap, 0);
    va_end(ap);
}

void log_ok(const char *tag, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    log_vmsg(R1_LOG_OK, tag, fmt, ap, 0);
    va_end(ap);
}

void log_warn(const char *tag, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    log_vmsg(R1_LOG_WARN, tag, fmt, ap, 0);
    va_end(ap);
}

void log_error(const char *tag, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    log_vmsg(R1_LOG_ERROR, tag, fmt, ap, 0);
    va_end(ap);
}

void out(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    log_vmsg(R1_LOG_INFO, NULL, fmt, ap, 1);
    va_end(ap);
}

static void __cdecl cmd_cx_logverbose(void)
{
    if (Cmd_Argc() >= 2) {
        int on = atoi(Cmd_Argv(1)) != 0;
        InterlockedExchange(&g_log_verbose, on ? 1 : 0);
    }
    log_info("log", "verbose debug logging is %s (set debug_log_verbose=%d in " R1CFG_FILE " to persist)\n",
             g_log_verbose ? "on" : "off", g_log_verbose ? 1 : 0);
}

static void __cdecl cmd_cx_logflush(void)
{
    log_flush();
    out("cx_logflush: done\n");
    log_flush();
}

/* cx_logstats [reset]: lines given to out(), the longest a caller spent in out(), the longest single file/console write
 * of the writer, lines waiting, lines dropped */
static void __cdecl cmd_cx_logstats(void)
{
    LONG lines = g_log_lines, written = g_log_written;
    out("cx_logstats: %ld lines, caller longest %.3f ms, write longest %.3f ms, queued %ld, dropped %ld "
        "(written %ld, writer every %d ms%s)\n",
        (long)lines, ticks_ms(g_log_max_ticks), ticks_ms(g_write_max_ticks), (long)(lines > written ? lines - written : 0),
        (long)g_log_dropped, (long)written, LOG_TICK_MS, g_writer_paused ? ", PAUSED" : "");
    if (Cmd_Argc() >= 2 && !_stricmp(Cmd_Argv(1), "reset")) {
        InterlockedExchange64(&g_log_max_ticks, 0);
        InterlockedExchange64(&g_write_max_ticks, 0);
    }
}

/* cx_logtest <lines> [error]: <lines> numbered lines; with "error" the writer thread is paused first and Com_Error
 * (ERR_DROP) follows, whose hook flushes the log and then ends the process at once (TerminateProcess): r1xo.log must
 * still end with every numbered line. A test of the error-path flush for the benchmark scripts. */
static volatile LONG g_logtest_kill;

int log_error_test_armed(void)
{
    return g_logtest_kill != 0;
}

static void __cdecl cmd_cx_logtest(void)
{
    int n = Cmd_Argc() >= 2 ? atoi(Cmd_Argv(1)) : 100, i, err = Cmd_Argc() >= 3 && !_stricmp(Cmd_Argv(2), "error");
    if (n < 1)
        n = 1;
    if (n > 100000)
        n = 100000;
    if (err) {
        if (g_engine->build != BUILD_RETAIL_319) {
            out("cx_logtest error: 3.19 only (the Com_Error hook)\n");
            return;
        }
        log_flush();
        InterlockedExchange(&g_writer_paused, 1);
    }
    for (i = 1; i <= n; i++)
        out("cx_logtest line %d/%d\n", i, n);
    if (err) {
        out("cx_logtest: calling Com_Error; the process ends right after its log flush\n");
        InterlockedExchange(&g_logtest_kill, 1);
        ((void(__cdecl *)(int, const char *, ...))A(EA319_COM_ERROR))(2, "cx_logtest");
    }
}

void r1_home_dir(char *out, size_t size)
{
    char *slash;
    DWORD n = GetEnvironmentVariableA("R1MOD_HOME", out, (DWORD)size);
    if (n > 0 && n < size - 1) {
        if (out[n - 1] != '\\')
            strcat(out, "\\");
        return;
    }
    GetModuleFileNameA(g_self, out, (DWORD)size);
    slash = strrchr(out, '\\');
    if (slash)
        slash[1] = 0;
}

/* ---- bug-report session header ---- */
typedef LONG(WINAPI *r1_rtl_get_ver_fn)(OSVERSIONINFOEXW *);
typedef const char *(CDECL *r1_wine_ver_fn)(void);

static char g_session_header[1152];
static size_t g_session_header_len;
static char g_log_dir[MAX_PATH];

static void resolve_log_dir(char *out_dir, size_t size)
{
    DWORD n = GetEnvironmentVariableA("R1MOD_LOG_DIR", out_dir, (DWORD)size);
    if (n > 0 && n < size - 2) {
        if (out_dir[n - 1] != '\\' && out_dir[n - 1] != '/')
            strcat(out_dir, "\\");
        CreateDirectoryA(out_dir, NULL);
        return;
    }
    _snprintf(out_dir, size - 1, "%s", g_dir);
    out_dir[size - 1] = 0;
}

static void build_session_header(void)
{
    SYSTEMTIME st;
    SYSTEM_INFO si;
    MEMORYSTATUSEX ms;
    BOOL wow64 = FALSE;
    char exe[MAX_PATH] = "?", os_line[160], hw_line[128], logs_line[MAX_PATH + 32] = "";
    const char *wine = NULL;
    HMODULE ntdll = GetModuleHandleA("ntdll.dll");
    int n;

    GetLocalTime(&st);
    GetModuleFileNameA(NULL, exe, sizeof exe);
    GetSystemInfo(&si);
    IsWow64Process(GetCurrentProcess(), &wow64);

    if (ntdll) {
        r1_wine_ver_fn wfn = (r1_wine_ver_fn)GetProcAddress(ntdll, "wine_get_version");
        if (wfn)
            wine = wfn();
    }

    _snprintf(os_line, sizeof os_line - 1, "Windows (%s host)%s%s%s", wow64 ? "x64" : "x86",
              wine ? " [Wine " : "", wine ? wine : "", wine ? "]" : "");
    if (ntdll) {
        r1_rtl_get_ver_fn vfn = (r1_rtl_get_ver_fn)GetProcAddress(ntdll, "RtlGetVersion");
        if (vfn) {
            OSVERSIONINFOEXW vi;
            memset(&vi, 0, sizeof vi);
            vi.dwOSVersionInfoSize = sizeof vi;
            if (vfn(&vi) == 0)
                _snprintf(os_line, sizeof os_line - 1, "Windows %lu.%lu.%lu (%s host)%s%s%s",
                          (unsigned long)vi.dwMajorVersion, (unsigned long)vi.dwMinorVersion,
                          (unsigned long)vi.dwBuildNumber, wow64 ? "x64" : "x86",
                          wine ? " [Wine " : "", wine ? wine : "", wine ? "]" : "");
        }
    }
    os_line[sizeof os_line - 1] = 0;

    memset(&ms, 0, sizeof ms);
    ms.dwLength = sizeof ms;
    if (GlobalMemoryStatusEx(&ms))
        _snprintf(hw_line, sizeof hw_line - 1, "%lu logical cores, %llu MB RAM",
                  (unsigned long)si.dwNumberOfProcessors,
                  (unsigned long long)(ms.ullTotalPhys / (1024ull * 1024ull)));
    else
        _snprintf(hw_line, sizeof hw_line - 1, "%lu logical cores", (unsigned long)si.dwNumberOfProcessors);
    hw_line[sizeof hw_line - 1] = 0;

    if (g_log_dir[0] && _stricmp(g_log_dir, g_dir) != 0) {
        _snprintf(logs_line, sizeof logs_line - 1, "logs     : %s\n", g_log_dir);
        logs_line[sizeof logs_line - 1] = 0;
    }

    n = _snprintf(g_session_header, sizeof g_session_header - 1,
                  "========================================================================\n"
                  BRAND_NAME " " R1_VERSION_LONG " (compat %d, channel " R1_BUILD_CHANNEL ")\n"
                  "session  : %04u-%02u-%02u %02u:%02u:%02u (pid %lu)\n"
                  "os       : %s\n"
                  "hardware : %s\n"
                  "exe      : %s\n"
                  "home     : %s\n"
                  "%s"
                  "========================================================================\n",
                  R1_COMPAT, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
                  (unsigned long)GetCurrentProcessId(), os_line, hw_line, exe, g_dir, logs_line);
    g_session_header[sizeof g_session_header - 1] = 0;
    g_session_header_len = (n > 0 && n < (int)sizeof g_session_header) ? (size_t)n : strlen(g_session_header);
}

static void write_session_header_to_log(void)
{
    build_session_header();
    if (g_log && g_session_header_len) {
        fwrite(g_session_header, 1, g_session_header_len, g_log);
        fflush(g_log);
    }
    if (g_out_ready && g_session_header_len)
        overlay_print(g_session_header);
}

void console_log_environment(void)
{
    char ini[MAX_PATH], master[128], env_master[128] = "", lang[32], ru[8] = "", env_cef[8] = "";
    int max_fps, max_pkts, raw_in, gamepad, no_cef, dumps, rec;
    r1cfg_ini_path(ini, sizeof ini);
    r1cfg_get(ini, "master", R1_DEFAULT_MASTER, master, sizeof master);
    if (GetEnvironmentVariableA("R1MOD_MASTER", env_master, sizeof env_master) > 0 && env_master[0]) {
        _snprintf(master, sizeof master - 1, "%s", env_master);
        master[sizeof master - 1] = 0;
    }
    r1cfg_get(ini, "lang", "en", lang, sizeof lang);
    max_fps = r1cfg_int(ini, "max_fps", 250);
    max_pkts = r1cfg_int(ini, "max_packets", 100);
    raw_in = r1cfg_int(ini, "raw_input", 1) != 0;
    gamepad = r1cfg_int(ini, "gamepad", 1) != 0;
    GetEnvironmentVariableA("R1MOD_DISABLE_CEF", env_cef, sizeof env_cef);
    no_cef = (r1cfg_int(ini, "disable_cef", 0) != 0) || env_cef[0] == '1';
    dumps = r1cfg_int(ini, "crash_dumps", 1) != 0;
    rec = r1cfg_int(ini, "crash_recovery", 1) != 0;
    GetEnvironmentVariableA("R1MOD_RUNTIME_UNPACK_319", ru, sizeof ru);

    log_info("env", "build=%s base=0x%08x delta=0x%x unpack=%s\n",
             engine_build_label(), (unsigned)A(IDA_BASE), (unsigned)g_delta,
             ru[0] == '1' ? "runtime-packed" : "unpacked");
    log_info("env", "master=%s lang=%s fps=%d maxpackets=%d rawinput=%d gamepad=%d cef=%s dumps=%d recovery=%d verbose=%d\n",
             master, lang, max_fps, max_pkts, raw_in, gamepad, no_cef ? "off" : "on", dumps, rec,
             g_log_verbose ? 1 : 0);
}

/* g_dir, r1xo.log and the output lock; first thing main_thread does */
void console_open_log(void)
{
    char path[MAX_PATH], oldpath[MAX_PATH], ini[MAX_PATH], env[8] = "";
    WIN32_FILE_ATTRIBUTE_DATA fad;
    HANDLE th;
    r1_home_dir(g_dir, sizeof g_dir);
    resolve_log_dir(g_log_dir, sizeof g_log_dir);
    r1cfg_migrate();
    r1cfg_ini_path(ini, sizeof ini);
    GetEnvironmentVariableA("R1MOD_LOG_VERBOSE", env, sizeof env);
    if (r1cfg_int(ini, "log_verbose", 0) || env[0] == '1')
        InterlockedExchange(&g_log_verbose, 1);

    /* Rotate every launch so r1xo.log always contains a single clean session for bug reports. */
    _snprintf(path, sizeof path, "%s" BRAND_LOG_FILE, g_log_dir);
    path[sizeof path - 1] = 0;
    if (GetFileAttributesExA(path, GetFileExInfoStandard, &fad)) {
        ULONGLONG sz = ((ULONGLONG)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
        if (sz > 0) {
            _snprintf(oldpath, sizeof oldpath, "%s" BRAND_LOG_OLD_FILE, g_log_dir);
            oldpath[sizeof oldpath - 1] = 0;
            MoveFileExA(path, oldpath, MOVEFILE_REPLACE_EXISTING);
        }
    }
    g_log = fopen(path, "wb");
    InitializeCriticalSection(&g_io);
    InterlockedExchange(&g_io_ready, 1);
    InterlockedExchange(&g_out_ready, 1);
    write_session_header_to_log();
    atexit(log_at_exit);
    th = CreateThread(NULL, 0, log_writer_thread, NULL, 0, NULL);
    if (th)
        CloseHandle(th);
}

void console_open_window(void)
{
    char ini[MAX_PATH], env[8] = "";
    AllocConsole();
    /* background=1 (automated tests) or R1MOD_BACKGROUND=1: the window is not shown; r1xo.log has the same text */
    r1cfg_ini_path(ini, sizeof ini);
    ini[sizeof ini - 1] = 0;
    GetEnvironmentVariableA("R1MOD_BACKGROUND", env, sizeof env);
    if (r1cfg_int(ini, "background", 0) || env[0] == '1')
        ShowWindow(GetConsoleWindow(), SW_HIDE);
    SetConsoleTitleA(BRAND_NAME " " R1_VERSION_LONG);
    SetConsoleOutputCP(CP_UTF8);
    if (g_io_ready)
        EnterCriticalSection(&g_io);
    freopen("CONOUT$", "w", stdout);
    freopen("CONIN$", "r", stdin);
    {
        HANDLE h_out = GetStdHandle(STD_OUTPUT_HANDLE);
        DWORD out_mode = 0;
        if (h_out && h_out != INVALID_HANDLE_VALUE && GetConsoleMode(h_out, &out_mode)) {
            if (SetConsoleMode(h_out, out_mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING))
                InterlockedExchange(&g_vt_enabled, 1);
        }
    }
    if (g_session_header_len) {
        write_stdout_chunk(g_session_header, g_session_header_len);
        fflush(stdout);
    }
    if (g_io_ready)
        LeaveCriticalSection(&g_io);
    {
        /* no QuickEdit: a stray click put the console in selection mode, which blocks output */
        HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
        DWORD mode;
        if (GetConsoleMode(in, &mode))
            SetConsoleMode(in, (mode & ~ENABLE_QUICK_EDIT_MODE) | ENABLE_EXTENDED_FLAGS);
    }
}

/* ---- a dvar's type, value, default and accepted values ----
 * Layout (both builds, IW4's): name +0x00, type +0x08, current +0x0C, reset +0x2C (16 bytes each), domain +0x3C:
 * int min/max and float min/max at +0x3C/+0x40, an enum's option count at +0x3C and its option names at +0x40
 * (Dvar_RegisterEnum 3.19 0x770CB0 passes them in that order). Types: 0 bool, 1 float, 2-4 vec2-vec4, 5 int,
 * 6 enum, 7 string, 8 color (4 bytes RGBA). */
static const char *const g_dvar_types[] = {"bool", "float", "vec2", "vec3", "vec4", "int", "enum", "string", "color"};

static const char *enum_option(const unsigned char *d, int index, char *buf, size_t size)
{
    int count = *(const int *)(d + 0x3C);
    const char *const *names = *(const char *const *const *)(d + 0x40);
    if (index < 0 || index >= count || count > 4096 || !names || !safe_str(names[index], buf, size))
        return NULL;
    return buf;
}

/* one value of type `type` stored at v (current or reset) */
static void format_value(const unsigned char *d, unsigned char type, const unsigned char *v, char *out_text, size_t n)
{
    char sv[160];
    const float *f = (const float *)v;
    switch (type) {
    case 0: _snprintf(out_text, n, "%u", v[0]); break;
    case 1: _snprintf(out_text, n, "%g", f[0]); break;
    case 2: _snprintf(out_text, n, "%g %g", f[0], f[1]); break;
    case 3: _snprintf(out_text, n, "%g %g %g", f[0], f[1], f[2]); break;
    case 4: _snprintf(out_text, n, "%g %g %g %g", f[0], f[1], f[2], f[3]); break;
    case 5: _snprintf(out_text, n, "%d", *(const int *)v); break;
    case 6:
        if (enum_option(d, *(const int *)v, sv, sizeof sv))
            _snprintf(out_text, n, "%s", sv);
        else
            _snprintf(out_text, n, "#%d", *(const int *)v);
        break;
    case 7:
        if (safe_str(*(const void *const *)v, sv, sizeof sv))
            _snprintf(out_text, n, "\"%s\"", sv);
        else
            _snprintf(out_text, n, "<unreadable>");
        break;
    case 8:
        _snprintf(out_text, n, "%.3g %.3g %.3g %.3g", v[0] / 255.0, v[1] / 255.0, v[2] / 255.0, v[3] / 255.0);
        break;
    default: _snprintf(out_text, n, "0x%08x", *(const unsigned *)v); break;
    }
    out_text[n - 1] = 0;
}

static int unbounded(float x)
{
    return x <= -1e37f || x >= 1e37f;
}

static void format_domain(const unsigned char *d, unsigned char type, char *out_text, size_t n)
{
    size_t len = 0;
    int i, count;
    float fmin = *(const float *)(d + 0x3C), fmax = *(const float *)(d + 0x40);
    int imin = *(const int *)(d + 0x3C), imax = *(const int *)(d + 0x40);
    out_text[0] = 0;
    switch (type) {
    case 0: _snprintf(out_text, n, "0 / 1"); break;
    case 1: case 2: case 3: case 4:
        if (unbounded(fmin) && unbounded(fmax))
            _snprintf(out_text, n, type == 1 ? "any number" : "any numbers");
        else if (unbounded(fmax))
            _snprintf(out_text, n, "%g or more%s", fmin, type == 1 ? "" : " each");
        else if (unbounded(fmin))
            _snprintf(out_text, n, "up to %g%s", fmax, type == 1 ? "" : " each");
        else
            _snprintf(out_text, n, "%g .. %g%s", fmin, fmax, type == 1 ? "" : " each");
        break;
    case 5:
        if (imin == INT_MIN && imax == INT_MAX)
            _snprintf(out_text, n, "any whole number");
        else if (imax == INT_MAX)
            _snprintf(out_text, n, "%d or more", imin);
        else
            _snprintf(out_text, n, "%d .. %d", imin, imax);
        break;
    case 6:
        count = *(const int *)(d + 0x3C);
        for (i = 0; i < count && i < 64 && len + 4 < n; i++) {
            char opt[64];
            if (!enum_option(d, i, opt, sizeof opt))
                break;
            len += _snprintf(out_text + len, n - len, "%s%s", i ? " | " : "", opt);
        }
        if (i < count && len + 6 < n)
            _snprintf(out_text + len, n - len, " | ...");
        break;
    case 7: _snprintf(out_text, n, "text"); break;
    case 8: _snprintf(out_text, n, "r g b a (0..1)"); break;
    default: break;
    }
    out_text[n - 1] = 0;
}

/* the whole description; 0 if the dvar cannot be read */
static int describe_dvar(unsigned char *d, char *nm, size_t nn, struct r1_dvar *o)
{
    __try {
        unsigned char type = d[8];
        if (!safe_str(*(const void **)d, nm, nn))
            return 0;
        memset(o, 0, sizeof *o);
        o->type = type;
        _snprintf(o->type_name, sizeof o->type_name - 1, "%s",
                  type < sizeof g_dvar_types / sizeof g_dvar_types[0] ? g_dvar_types[type] : "?");
        format_value(d, type, d + 0x0C, o->value, sizeof o->value);
        format_value(d, type, d + 0x2C, o->reset, sizeof o->reset);
        format_domain(d, type, o->domain, sizeof o->domain);
        o->is_default = !strcmp(o->value, o->reset);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

static void print_dvar(const char *name)
{
    unsigned char *d = Dvar_FindVar(name);
    char nm[128];
    struct r1_dvar o;
    if (!d) {
        out("dvar '%s' not found\n", name);
        return;
    }
    if (!describe_dvar(d, nm, sizeof nm, &o)) {
        out("dvar '%s': access fault\n", name);
        return;
    }
    out("%s = %s  (%s; accepts %s; default %s)\n", nm, o.value, o.type_name, o.domain[0] ? o.domain : "?",
        o.is_default ? "unchanged" : o.reset);
}

static void list_commands(const char *filter)
{
    unsigned *n = *(unsigned **)A(g_engine->cmd_head);
    int count = 0;
    while (n && count < 4096) {
        const char *nm = (const char *)n[1];
        char tmp[96];
        if (nm && safe_str(nm, tmp, sizeof tmp) && (!filter || strstr(tmp, filter)))
            out("  %s\n", tmp);
        n = (unsigned *)n[0];
        count++;
    }
    out("%d commands\n", count);
}

static void __cdecl cmd_r1mod(void)
{
    out(BRAND_LOG_PREFIX "%s, module base 0x%08x, delta 0x%x\n", engine_build_label(),(unsigned)(A(IDA_BASE)),
        (unsigned)g_delta);
}

static void __cdecl cmd_cx_dvar(void)
{
    if (Cmd_Argc() < 2) {
        out("usage: cx_dvar <name>\n");
        return;
    }
    print_dvar(Cmd_Argv(1));
}

void console_register(void)
{
    command_add("r1mod", cmd_r1mod);
    command_add("cx_dvar", cmd_cx_dvar);
    command_add("cx_logflush", cmd_cx_logflush);
    command_add("cx_logstats", cmd_cx_logstats);
    command_add("cx_logtest", cmd_cx_logtest);
    command_add("cx_logverbose", cmd_cx_logverbose);
}

static void trim(char *s)
{
    size_t n = strlen(s);
    while (n && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' '))
        s[--n] = 0;
}

/* echo: print "> line" for text sent to the game (the overlay console echoes on its own) */
void console_run_line(char *line, int echo)
{
    trim(line);
    if (!*line)
        return;
    if (!strncmp(line, "dvar ", 5)) {
        print_dvar(line + 5);
    } else if (!strncmp(line, "cmdlist", 7)) {
        list_commands(line[7] == ' ' ? line + 8 : NULL);
    } else if (!strcmp(line, "help")) {
        out(BRAND_NAME " console: 'dvar <name>', 'cmdlist [filter]', anything else goes to the game command buffer\n");
        if (g_engine->build == BUILD_QA_3333)
            out("in game: ` opens the console (Shift+` taller, Tab completes), F6 or cx_browser the server browser\n");
        else
            out("on %s: ` opens the in-game console (Shift+` taller, Tab completes); this window and r1-mod_in.txt\n"
                "take lines too; '<dvar> <value>' sets a dvar\n",
                engine_build_label());
    } else if (binds_console_line(line)) {
        /* bind / unbind / unbindall: binds.c keeps them across restarts */
    } else {
        /* the engine buffers text until a newline; without one, queued lines run together */
        char text[1100];
        _snprintf(text, sizeof text - 1, "%s\n", line);
        text[sizeof text - 1] = 0;
        Cbuf_AddText(text);
        if (echo)
            out("> %s\n", line);
    }
}

/* ---- lines to run ----
 * Lines from the console window, r1-mod_in.txt and the overlay console go into a queue that the game thread empties,
 * one line per frame (console_frame, from the frame hook): the game's command buffer is then only fed from its own
 * thread, in order, and two commands sent together (disconnect + cx_match, cx_shot after a key) never land in the same
 * frame. While no frame has run for a second (start-up, a map load) a line runs at once on the thread that read it,
 * as before. */
#define LINEQ_SLOTS 256
#define LINEQ_LEN 1024
static struct { char text[LINEQ_LEN]; int echo; } g_lineq[LINEQ_SLOTS];
static volatile unsigned g_lineq_head, g_lineq_tail;
static SRWLOCK g_lineq_lock = SRWLOCK_INIT;
static volatile LONG g_lineq_dropped;
static volatile DWORD g_last_frame_tick;

void console_queue_line(const char *line, int echo)
{
    DWORD last = g_last_frame_tick;
    if (!last || GetTickCount() - last > 1000) {
        char tmp[LINEQ_LEN];
        strncpy(tmp, line, sizeof tmp - 1);
        tmp[sizeof tmp - 1] = 0;
        console_run_line(tmp, echo);
        return;
    }
    AcquireSRWLockExclusive(&g_lineq_lock);
    if (g_lineq_head - g_lineq_tail >= LINEQ_SLOTS) {
        ReleaseSRWLockExclusive(&g_lineq_lock);
        InterlockedIncrement(&g_lineq_dropped);
        return;
    }
    strncpy(g_lineq[g_lineq_head % LINEQ_SLOTS].text, line, LINEQ_LEN - 1);
    g_lineq[g_lineq_head % LINEQ_SLOTS].text[LINEQ_LEN - 1] = 0;
    g_lineq[g_lineq_head % LINEQ_SLOTS].echo = echo;
    g_lineq_head++;
    ReleaseSRWLockExclusive(&g_lineq_lock);
}

/* game thread, every frame: the oldest queued line */
void console_frame(void)
{
    char tmp[LINEQ_LEN];
    int echo, have = 0;
    LONG dropped;
    g_last_frame_tick = GetTickCount() | 1;
    if (g_lineq_tail != g_lineq_head) {
        AcquireSRWLockExclusive(&g_lineq_lock);
        if (g_lineq_tail != g_lineq_head) {
            memcpy(tmp, g_lineq[g_lineq_tail % LINEQ_SLOTS].text, sizeof tmp);
            echo = g_lineq[g_lineq_tail % LINEQ_SLOTS].echo;
            g_lineq_tail++;
            have = 1;
        }
        ReleaseSRWLockExclusive(&g_lineq_lock);
        if (have)
            console_run_line(tmp, echo);
    }
    dropped = g_lineq_dropped;
    if (dropped && InterlockedCompareExchange(&g_lineq_dropped, 0, dropped) == dropped)
        out(BRAND_LOG_PREFIX "%ld console line(s) dropped (more than %d waiting)\n", (long)dropped, LINEQ_SLOTS);
}

DWORD WINAPI console_input_thread(LPVOID unused)
{
    char line[1024];
    (void)unused;
    while (fgets(line, sizeof line, stdin))
        console_queue_line(line, 1);
    return 0;
}

/* r1-mod_in.txt: every whole line appended since the last look (every 200 ms), in order. A line still being written
 * (no newline yet) waits for the next look instead of running in two halves. */
DWORD WINAPI console_file_thread(LPVOID unused)
{
    char path[MAX_PATH];
    long offset = 0;
    (void)unused;
    _snprintf(path, sizeof path, "%sr1-mod_in.txt", g_dir);
    {
        /* only lines appended from now on: what earlier sessions left is not run again */
        FILE *f = fopen(path, "rb");
        if (f) {
            fseek(f, 0, SEEK_END);
            offset = ftell(f);
            fclose(f);
        }
    }
    for (;;) {
        FILE *f = fopen(path, "rb");
        if (f) {
            long size;
            fseek(f, 0, SEEK_END);
            size = ftell(f);
            if (size < offset)
                offset = 0;
            if (size > offset) {
                char *buf = (char *)malloc(size - offset + 1);
                if (buf) {
                    char *p, *end;
                    fseek(f, offset, SEEK_SET);
                    size = (long)fread(buf, 1, size - offset, f);
                    buf[size] = 0;
                    end = strrchr(buf, '\n');
                    if (end) {
                        end[1] = 0;
                        offset += (long)(end + 1 - buf);
                        for (p = buf; *p;) {
                            char *nl = strchr(p, '\n');
                            *nl = 0;
                            console_queue_line(p, 1);
                            p = nl + 1;
                        }
                    }
                    free(buf);
                }
            }
            fclose(f);
        }
        Sleep(200);
    }
}

/* ---- interface for the overlay (overlay.h) ---- */
const char *r1_build(void)
{
    return engine_build_label();
}

uintptr_t r1_addr(unsigned ida_va)
{
    return A(ida_va);
}

void r1_log(const char *fmt, ...)
{
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf(buf, sizeof buf - 1, fmt, ap);
    va_end(ap);
    buf[sizeof buf - 1] = 0;
    out("%s", buf);
}

/* the overlay console's lines (render thread): run on the game thread like the others */
void r1_exec(const char *line)
{
    console_queue_line(line, 0);
}

const char *r1_dir(void)
{
    return g_dir;
}

/* a command's argument forms and description, from docs/CLIENT.md (command_usage.h, tools/gen_command_usage.py) */
#include "component/command_usage.h"

int r1_command_usage(const char *name, const char **args, const char **desc)
{
    size_t i;
    for (i = 0; i < sizeof g_command_usage / sizeof g_command_usage[0]; i++)
        if (!_stricmp(g_command_usage[i].name, name)) {
            *args = g_command_usage[i].args;
            *desc = g_command_usage[i].desc;
            return 1;
        }
    return 0;
}

int r1_complete(const char *prefix, int max, void (*cb)(const char *, const struct r1_dvar *, void *), void *ctx)
{
    size_t n = strlen(prefix);
    int found = 0, count = 0, b;
    unsigned *node = *(unsigned **)A(g_engine->cmd_head);
    char nm[128];
    struct r1_dvar o;
    while (node && count++ < 4096 && found < max) {
        if (safe_str((const void *)node[1], nm, sizeof nm) && !_strnicmp(nm, prefix, n)) {
            cb(nm, NULL, ctx);
            found++;
        }
        node = (unsigned *)node[0];
    }
    for (b = 0; b < 1024 && found < max; b++) {
        unsigned char *d = ((unsigned char **)A(g_engine->dvar_hash))[b];
        for (count = 0; d && count < 256 && found < max; count++) {
            if (describe_dvar(d, nm, sizeof nm, &o) && !_strnicmp(nm, prefix, n)) {
                cb(nm, &o, ctx);
                found++;
            }
            if (!safe_ptr(d + 0x48, (void **)&d))
                break;
        }
    }
    return found;
}

/* ---- game message windows mirrored into the overlay console ----
 * The QA build has no Com_Printf; what remains of console text goes through 0x45B070,
 * which prints into a con_gameMsgWindow: chat, obituaries and server prints. Its 7 callers are
 * hooked at the call site (cdecl, 6 arguments, the text is the third). */
#define VA_GAMEMSG 0x45B070u
static const unsigned g_gamemsg_sites[] = {0x442ED5u, 0x442F25u, 0x442FA4u, 0x45B523u, 0x45B7A2u, 0x4F982Eu, 0x52561Au};
typedef char(__cdecl *GameMsg_t)(int, int, const char *, int, int, int);
static void *g_orig_gamemsg;

/* A line the game sends again and again is shown once and then counted: "(repeated N more times)" follows when
 * another line arrives, and every 500 repeats r1xo.log names the call site, message window and stack. Seen
 * 2026-11-03 on mp_rust_long: the announcer subtitle "我们上吧" (UK_1mc_boost) ~950 times a second, because the
 * native server sent an entity loop sound as a C1 sound slot, which QA restarts every frame (fixed in its
 * sv_snapshot.c). Messages arrive on the game thread only. */
#define GAMEMSG_REPORT_EVERY 500
static char g_last_msg[1024];
static unsigned g_last_repeats;

static char __cdecl gamemsg_hook(int local, int window, const char *text, int a4, int a5, int a6)
{
    char buf[1024];
    if (text && safe_str(text, buf, sizeof buf - 1) && buf[0] && strcmp(buf, "\n")) {
        size_t len = strlen(buf);
        if (buf[len - 1] != '\n') {
            buf[len] = '\n';
            buf[len + 1] = 0;
        }
        if (!strcmp(buf, g_last_msg)) {
            if (++g_last_repeats % GAMEMSG_REPORT_EVERY == 0) {
                void *frames[12];
                char chain[160] = "";
                USHORT i, n = RtlCaptureStackBackTrace(1, 12, frames, NULL);
                for (i = 0; i < n && strlen(chain) < sizeof chain - 12; i++)
                    _snprintf(chain + strlen(chain), sizeof chain - strlen(chain) - 1, " %x",
                              (unsigned)((uintptr_t)frames[i] - g_delta));
                out(BRAND_LOG_PREFIX "game message repeated %u times (window %d, called from ida 0x%08x; stack%s): %s",
                    g_last_repeats, window, (unsigned)((uintptr_t)_ReturnAddress() - 5 - g_delta), chain, buf);
            }
        } else {
            if (g_last_repeats) {
                char note[64];
                _snprintf(note, sizeof note, "  (repeated %u more times)\n", g_last_repeats);
                note[sizeof note - 1] = 0;
                overlay_print(note);
            }
            memcpy(g_last_msg, buf, sizeof g_last_msg);
            g_last_repeats = 0;
            overlay_print(buf);
        }
    }
    return ((GameMsg_t)g_orig_gamemsg)(local, window, text, a4, a5, a6);
}

int console_gamemsg_site_count(void)
{
    return (int)(sizeof g_gamemsg_sites / sizeof g_gamemsg_sites[0]);
}

int console_install_gamemsg_hooks(void)
{
    int i, ok = 0;
    for (i = 0; i < console_gamemsg_site_count(); i++)
        ok += patch_call(g_gamemsg_sites[i], VA_GAMEMSG, (void *)gamemsg_hook, &g_orig_gamemsg);
    return ok;
}
