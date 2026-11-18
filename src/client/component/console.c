/* ---- console ----
 * Output goes to r1-mod.log, the console window and the overlay console. Lines come from the console window
 * (stdin), from r1-mod_in.txt next to the DLL (only lines appended while the game runs) and from the overlay. */
#include "std_include.h"
#include <intrin.h>
#include <limits.h>
#include "game/game.h"
#include "utils/hook.h"
#include "utils/memory.h"
#include "component/components.h"
#include "component/overlay.h"

static FILE *g_log;
static CRITICAL_SECTION g_out;

void out(const char *fmt, ...)
{
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf(buf, sizeof buf - 1, fmt, ap);
    va_end(ap);
    buf[sizeof buf - 1] = 0;
    EnterCriticalSection(&g_out);
    if (g_log) {
        fputs(buf, g_log);
        fflush(g_log);
    }
    LeaveCriticalSection(&g_out);
    overlay_print(buf);
    /* outside g_out: a console paused in selection mode ("Select r1-mod") blocks every write,
     * which used to hold g_out and stall every thread that logs, timescale_guard included */
    fputs(buf, stdout);
    fflush(stdout);
}

/* g_dir, r1-mod.log and the output lock; first thing main_thread does */
void console_open_log(void)
{
    char path[MAX_PATH];
    GetModuleFileNameA(g_self, g_dir, sizeof g_dir);
    {
        char *slash = strrchr(g_dir, '\\');
        if (slash)
            slash[1] = 0;
    }
    _snprintf(path, sizeof path, "%sr1-mod.log", g_dir);
    g_log = fopen(path, "ab");
    InitializeCriticalSection(&g_out);
}

void console_open_window(void)
{
    AllocConsole();
    SetConsoleTitleA("r1-mod " R1_VERSION_LONG);
    freopen("CONOUT$", "w", stdout);
    freopen("CONIN$", "r", stdin);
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
    out("r1-mod: %s, module base 0x%08x, delta 0x%x\n", engine_build_label(),(unsigned)(A(IDA_BASE)),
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
        out("r1-mod console: 'dvar <name>', 'cmdlist [filter]', anything else goes to the game command buffer\n");
        if (g_engine->build == BUILD_QA_3333)
            out("in game: ` opens the console (Shift+` taller, Tab completes), F6 or cx_browser the server browser\n");
        else
            out("on %s: ` opens the in-game console (Shift+` taller, Tab completes); this window and r1-mod_in.txt\n"
                "take lines too; '<dvar> <value>' sets a dvar\n",
                engine_build_label());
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

DWORD WINAPI console_input_thread(LPVOID unused)
{
    char line[1024];
    (void)unused;
    while (fgets(line, sizeof line, stdin))
        console_run_line(line, 1);
    return 0;
}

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
                fseek(f, offset, SEEK_SET);
                size = (long)fread(buf, 1, size - offset, f);
                buf[size] = 0;
                offset += size;
                {
                    char *p = strtok(buf, "\n");
                    while (p) {
                        console_run_line(p, 1);
                        p = strtok(NULL, "\n");
                    }
                }
                free(buf);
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

void r1_exec(const char *line)
{
    char tmp[1024];
    strncpy(tmp, line, sizeof tmp - 1);
    tmp[sizeof tmp - 1] = 0;
    console_run_line(tmp, 0);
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
 * another line arrives, and every 500 repeats r1-mod.log names the call site, message window and stack. Seen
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
                out("r1-mod: game message repeated %u times (window %d, called from ida 0x%08x; stack%s): %s",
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
