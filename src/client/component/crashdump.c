/* ---- crash minidumps and recovery (after h1-mod's exception component) ----
 * A crash nothing else handles reaches the last-chance filter. r1-mod's filter writes
 *   <dll dir>\minidumps\r1-mod-<qa|319>-<date>-<time>-<ms>.dmp (open in Visual Studio / WinDbg with the exe and the DLL)
 *   <dll dir>\minidumps\r1-mod-<qa|319>-<date>-<time>-<ms>.txt (version, build, exception, IDA address, module)
 * and then, when it can, puts the game back in the menu instead of closing it: a crash on the main thread is turned
 * into Com_Error(ERR_DROP), which unwinds to the start of the frame (longjmp to the jmp_buf the frame set up, TLS slot
 * +16 -> +8 in both builds), as h1-mod does with H1. At most 3 recoveries a session, at least a minute apart; a stack
 * overflow, a crash on another thread or one before the first frame goes to the game's own filter as before.
 *
 * The games set their own filter (QA 0x63FB20 / 0x641E10, and the C runtime's); the exe's import of
 * SetUnhandledExceptionFilter is pointed at a stub that keeps r1-mod's in place and remembers theirs, which r1-mod
 * calls when it does not recover. A debugger attached to the game sees the crash first, so nothing here runs then.
 * On the packed 3.19 exe that import is only reachable once the game has started, so crashdump_register hooks it
 * there; until then keep_filter alone takes the filter back.
 *
 * r1-mod.ini: crash_dumps=0 writes no dumps, crash_recovery=0 never recovers. cx_crashtest makes a deliberate
 * crash on the main thread to try it. */
#include "std_include.h"
#include <dbghelp.h>
#include "game/game.h"
#include "component/components.h"
#include "component/overlay.h"
#include "utils/imports.h"

#define EA_QA_MAIN_THREAD_ID  0x2F24558u /* Com_Error compares GetCurrentThreadId() with it */
#define EA319_MAIN_THREAD_ID  0x7886E68u
/* this engine's drop-to-menu code: the frame's error handler (QA 0x596FE0, 3.19 0x4F7DA0) puts the text in the
 * error dvar "1846" for code 2 and calls Sys_Error("ERR_SCRIPT_FATAL") for code 1 (seen 2026-11-17 23:42: the first
 * live recovery used 1, h1-mod's number, and the game closed) */
#define ERR_DROP 2
/* 3.19's import slot for SetUnhandledExceptionFilter and one call through it, for the packed exe (utils/imports.h) */
#define FILTER_SLOT_319 0xCA8210u
#define FILTER_CALL_319 0x77CBADu

typedef BOOL(WINAPI *minidump_fn)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION,
                                  PMINIDUMP_USER_STREAM_INFORMATION, PMINIDUMP_CALLBACK_INFORMATION);
typedef void(__cdecl *com_error_fn)(int code, const char *fmt, ...);

static minidump_fn g_minidump;
/* kernel32's own, called directly: the exe's import of it is r1-mod's stub */
static LPTOP_LEVEL_EXCEPTION_FILTER(WINAPI *g_real_set_filter)(LPTOP_LEVEL_EXCEPTION_FILTER);
static LPTOP_LEVEL_EXCEPTION_FILTER g_prev_filter;
static int g_dumps = 1, g_recovery = 1;
static volatile LONG g_recoveries, g_in_filter;
static DWORD g_last_recovery;
static int g_import_hooked;
static char g_message[512];

static int is_319(void)
{
    return g_engine && g_engine->build == BUILD_RETAIL_319;
}

static DWORD main_thread_id(void)
{
    return *(const DWORD *)A(is_319() ? EA319_MAIN_THREAD_ID : EA_QA_MAIN_THREAD_ID);
}

/* the jmp_buf Com_Error longjmps to: [TLS slot of the exe + 16] + 8, 0 when this thread has none (yet) */
static uintptr_t frame_jmp_buf(void)
{
    uintptr_t *tls = *(uintptr_t **)(__readfsdword(0x2C)), block;
    if (!tls)
        return 0;
    block = *(uintptr_t *)((unsigned char *)tls + 16);
    return block ? *(uintptr_t *)(block + 8) : 0;
}

/* runs in place of the crashed code, on the main thread, with a fresh piece of the same stack */
static void __cdecl recover(void)
{
    ((com_error_fn)A(is_319() ? EA319_COM_ERROR : EA_COM_ERROR))(ERR_DROP, "%s", g_message);
    ExitProcess(1); /* Com_Error does not come back */
}

static void write_files(EXCEPTION_POINTERS *ep, char *dmp_name, size_t name_size, int *wrote)
{
    char dir[MAX_PATH], base[MAX_PATH], path[MAX_PATH], text[2048];
    SYSTEMTIME t;
    HANDLE f;
    DWORD n;
    uintptr_t eip = (uintptr_t)ep->ExceptionRecord->ExceptionAddress;
    HMODULE mod = NULL;
    char modpath[MAX_PATH] = "?";
    const char *modname;
    *wrote = 0;
    GetLocalTime(&t);
    _snprintf(dir, sizeof dir, "%sminidumps", g_dir);
    CreateDirectoryA(dir, NULL);
    _snprintf(base, sizeof base, BRAND_NAME "-%s-%04u%02u%02u-%02u%02u%02u-%03u", is_319() ? "319" : "qa", t.wYear,
              t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    _snprintf(dmp_name, name_size, "%s.dmp", base);
    if (g_minidump) {
        MINIDUMP_EXCEPTION_INFORMATION mei;
        _snprintf(path, sizeof path, "%s\\%s.dmp", dir, base);
        f = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (f != INVALID_HANDLE_VALUE) {
            mei.ThreadId = GetCurrentThreadId();
            mei.ExceptionPointers = ep;
            mei.ClientPointers = FALSE;
            *wrote = g_minidump(GetCurrentProcess(), GetCurrentProcessId(), f,
                                (MINIDUMP_TYPE)(MiniDumpWithIndirectlyReferencedMemory | MiniDumpWithThreadInfo |
                                                MiniDumpWithUnloadedModules | MiniDumpWithProcessThreadData),
                                &mei, NULL, NULL) != 0;
            CloseHandle(f);
        }
    }
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)eip, &mod) && mod)
        GetModuleFileNameA(mod, modpath, sizeof modpath);
    modname = strrchr(modpath, '\\') ? strrchr(modpath, '\\') + 1 : modpath;
    n = (DWORD)_snprintf(text, sizeof text - 1,
                         BRAND_NAME " crash\r\n\r\n" BRAND_NAME ": %s\r\ngame: %s\r\ntime: %04u-%02u-%02u %02u:%02u:%02u\r\n"
                         "exception: 0x%08x\r\naddress: 0x%08x (ida 0x%08x), %s +0x%x\r\nfault address: 0x%08x\r\n"
                         "thread: %u (%s)\r\ndump: %s\r\n",
                         R1_VERSION_LONG, engine_build_label(), t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond,
                         (unsigned)ep->ExceptionRecord->ExceptionCode, (unsigned)eip, (unsigned)(eip - g_delta),
                         modname, mod ? (unsigned)(eip - (uintptr_t)mod) : 0u,
                         (unsigned)(ep->ExceptionRecord->NumberParameters > 1
                                        ? ep->ExceptionRecord->ExceptionInformation[1] : 0),
                         (unsigned)GetCurrentThreadId(),
                         GetCurrentThreadId() == main_thread_id() ? "main" : "other",
                         *wrote ? dmp_name : "not written");
    _snprintf(path, sizeof path, "%s\\%s.txt", dir, base);
    f = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f != INVALID_HANDLE_VALUE) {
        WriteFile(f, text, n, &n, NULL);
        CloseHandle(f);
    }
}

static const char *why_no_recovery(DWORD code)
{
    DWORD now = GetTickCount();
    if (!g_recovery)
        return "crash_recovery=0";
    if (code == EXCEPTION_STACK_OVERFLOW)
        return "stack overflow";
    if (GetCurrentThreadId() != main_thread_id())
        return "not the main thread";
    if (!frame_jmp_buf())
        return "no frame to return to yet";
    if (g_recoveries >= 3)
        return "already recovered 3 times";
    if (g_recoveries && now - g_last_recovery < 60000)
        return "less than a minute since the last recovery";
    return NULL;
}

static LONG WINAPI crash_filter(EXCEPTION_POINTERS *ep)
{
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    char dmp[MAX_PATH] = "";
    const char *why;
    int wrote = 0;
    if (code == EXCEPTION_BREAKPOINT || code == EXCEPTION_SINGLE_STEP)
        return g_prev_filter ? g_prev_filter(ep) : EXCEPTION_CONTINUE_SEARCH;
    if (InterlockedCompareExchange(&g_in_filter, 1, 0) != 0)
        return EXCEPTION_CONTINUE_SEARCH; /* a crash while handling one */
    if (g_dumps)
        write_files(ep, dmp, sizeof dmp, &wrote);
    why = why_no_recovery(code);
    out(BRAND_LOG_PREFIX "crash 0x%08x at ida 0x%08x; %s%s%s\n", (unsigned)code,
        (unsigned)((uintptr_t)ep->ExceptionRecord->ExceptionAddress - g_delta),
        wrote ? "minidump minidumps\\" : "no minidump", wrote ? dmp : "",
        why ? "" : "; returning to the menu");
    if (why) {
        out(BRAND_LOG_PREFIX "not recovering (%s); the game's own crash handling follows\n", why);
        log_flush(); /* the writer thread may never run again */
        InterlockedExchange(&g_in_filter, 0);
        return g_prev_filter ? g_prev_filter(ep) : EXCEPTION_CONTINUE_SEARCH;
    }
    log_flush();
    InterlockedIncrement(&g_recoveries);
    g_last_recovery = GetTickCount();
    _snprintf(g_message, sizeof g_message - 1,
              BRAND_NAME " caught a crash (0x%08X at 0x%06X) and brought the game back to the menu.%s%s "
              "It may not run stable until it is restarted.",
              (unsigned)code, (unsigned)((uintptr_t)ep->ExceptionRecord->ExceptionAddress - g_delta),
              wrote ? " Minidump: minidumps\\" : "", wrote ? dmp : "");
    /* continue in recover() on a fresh, aligned part of the same stack (below what the crashed code used) */
    ep->ContextRecord->Esp = ((ep->ContextRecord->Esp - 0x1000) & ~0xFu) - 4;
    ep->ContextRecord->Eip = (DWORD)(uintptr_t)recover;
    InterlockedExchange(&g_in_filter, 0);
    return EXCEPTION_CONTINUE_EXECUTION;
}

/* the exe's SetUnhandledExceptionFilter: theirs is kept to fall back on, r1-mod's stays installed */
static LPTOP_LEVEL_EXCEPTION_FILTER WINAPI set_filter_stub(LPTOP_LEVEL_EXCEPTION_FILTER filter)
{
    LPTOP_LEVEL_EXCEPTION_FILTER was = g_prev_filter;
    if (filter != crash_filter)
        g_prev_filter = filter;
    return was;
}

static int hook_set_filter_import(void)
{
    FARPROC target = GetProcAddress(GetModuleHandleA("kernel32.dll"), "SetUnhandledExceptionFilter");
    DWORD *slot;
    int hooked = 0;
    /* every slot that holds it: a hooked one no longer does, so the search moves on to the next */
    while ((slot = import_slot(target)) != NULL && import_slot_set(slot, (const void *)set_filter_stub))
        hooked++;
    return hooked;
}

/* the packed 3.19 exe, once it has started: its slot taken from the code */
static void hook_set_filter_import_319(void)
{
    FARPROC target = GetProcAddress(GetModuleHandleA("kernel32.dll"), "SetUnhandledExceptionFilter");
    DWORD *slot = import_slot_319(FILTER_SLOT_319, FILTER_CALL_319);
    int held_system = slot && *slot == (DWORD)(uintptr_t)target;
    if (!slot || !import_slot_set(slot, (const void *)set_filter_stub)) {
        out(BRAND_LOG_PREFIX "crash handler: the exe's filter import was not found\n");
        return;
    }
    g_import_hooked = 1;
    out(BRAND_LOG_PREFIX "crash handler: filter import slot taken from the code (it held %s)\n",
        held_system ? "kernel32's function" : "another address");
}

/* another module may still set a filter: take it back every 2 s, keeping theirs to fall back on */
static DWORD WINAPI keep_filter(LPVOID unused)
{
    (void)unused;
    for (;;) {
        LPTOP_LEVEL_EXCEPTION_FILTER was = g_real_set_filter(crash_filter);
        if (was && was != crash_filter) {
            g_prev_filter = was;
            out(BRAND_LOG_PREFIX "another crash filter was set (0x%p); " BRAND_NAME "'s is back in front of it\n", (void *)was);
        }
        Sleep(2000);
    }
}

/* cx_crashtest: a deliberate crash on the main thread (commands run there) */
static void __cdecl cmd_cx_crashtest(void)
{
    out("cx_crashtest: crashing the main thread on purpose (recoveries so far: %ld)\n", g_recoveries);
    *(volatile int *)(uintptr_t)0x10 = 0;
}

void crashdump_install(void)
{
    char ini[MAX_PATH];
    HMODULE dbghelp;
    _snprintf(ini, sizeof ini, "%sr1-mod.ini", g_dir);
    g_dumps = GetPrivateProfileIntA("r1-mod", "crash_dumps", 1, ini) != 0;
    g_recovery = GetPrivateProfileIntA("r1-mod", "crash_recovery", 1, ini) != 0;
    dbghelp = LoadLibraryA("dbghelp.dll"); /* loaded now: a crash is no time to load a DLL */
    g_minidump = dbghelp ? (minidump_fn)GetProcAddress(dbghelp, "MiniDumpWriteDump") : NULL;
    g_real_set_filter = (LPTOP_LEVEL_EXCEPTION_FILTER(WINAPI *)(LPTOP_LEVEL_EXCEPTION_FILTER))GetProcAddress(
        GetModuleHandleA("kernel32.dll"), "SetUnhandledExceptionFilter");
    if (!g_real_set_filter)
        return;
    g_import_hooked = hook_set_filter_import() > 0;
    g_prev_filter = g_real_set_filter(crash_filter);
    if (g_prev_filter == crash_filter)
        g_prev_filter = NULL;
    CreateThread(NULL, 0, keep_filter, NULL, 0, NULL);
    out(BRAND_LOG_PREFIX "crash handler on (minidumps %s, recovery %s%s)\n", g_dumps && g_minidump ? "on" : "off",
        g_recovery ? "on" : "off", g_import_hooked || is_319() ? "" : "; the exe's filter import was not found");
}

void crashdump_register(void)
{
    command_add("cx_crashtest", cmd_cx_crashtest);
    if (is_319() && g_real_set_filter && !g_import_hooked)
        hook_set_filter_import_319();
}
