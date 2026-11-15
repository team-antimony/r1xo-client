/* r1-mod - injected client extension for the CoD Online 3.3.3.3 QA build.
 *
 * DllMain installs the loopback redirects (they must precede Demonware start-up) and starts main_thread, which
 * waits for the engine's commands, then installs every component in a fixed order. Addresses are in game/game.h
 * and in each component (IDA base 0x400000, rebased from the loaded module).
 *
 * In a 3.19.26.22 client only the console and the commands that need nothing but the command and dvar layer
 * start (main_thread, BUILD_RETAIL_319): the other components hold QA addresses. */
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"
#include "component/overlay.h"

HMODULE g_self;
char g_dir[MAX_PATH];
static int g_redirects, g_scaleform, g_onboarding, g_intro, g_fsmod;

/* p .. p+size readable committed memory (asked of the system: a read that faults inside the crash logger would
 * enter it again) */
static int readable(uintptr_t p, size_t size)
{
    MEMORY_BASIC_INFORMATION mbi;
    if (p < 0x10000 || !VirtualQuery((const void *)p, &mbi, sizeof mbi) || mbi.State != MEM_COMMIT ||
        (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) ||
        !(mbi.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE |
                         PAGE_EXECUTE_WRITECOPY)))
        return 0;
    return p + size <= (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
}

/* the name an object starts with (an asset header's first field), or NULL: a pointer to 3..80 printable chars */
static const char *object_name(uintptr_t p, char *buf, size_t size)
{
    const char *s;
    size_t n = 0;
    if (!readable(p, 4))
        return NULL;
    s = *(const char *const *)p;
    if (!readable((uintptr_t)s, 1))
        return NULL;
    while (n < 80 && n < size - 1 && readable((uintptr_t)s + n, 1) && s[n] >= 0x20 && s[n] < 0x7F) {
        buf[n] = s[n];
        n++;
    }
    if (n < 3 || !readable((uintptr_t)s + n, 1) || s[n] != 0)
        return NULL;
    buf[n] = 0;
    return buf;
}

/* log fatal exceptions with IDA-relative addresses, then let the process die as usual */
static LONG CALLBACK crash_logger(EXCEPTION_POINTERS *ep)
{
    static volatile LONG busy;
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (g_fault_expected_tid && g_fault_expected_tid == GetCurrentThreadId())
        return EXCEPTION_CONTINUE_SEARCH; /* a guarded read's own __except takes it */
    if (InterlockedCompareExchange(&busy, 1, 0) != 0)
        return EXCEPTION_CONTINUE_SEARCH; /* a fault while logging one */
    if (code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_ILLEGAL_INSTRUCTION ||
        code == EXCEPTION_STACK_OVERFLOW || code == EXCEPTION_INT_DIVIDE_BY_ZERO) {
        out("EXCEPTION 0x%08x at ida 0x%08x (eip 0x%08x) fault addr 0x%08x\n", (unsigned)code,
            (unsigned)((uintptr_t)ep->ExceptionRecord->ExceptionAddress - g_delta),
            (unsigned)(uintptr_t)ep->ExceptionRecord->ExceptionAddress,
            (unsigned)(ep->ExceptionRecord->NumberParameters > 1
                           ? ep->ExceptionRecord->ExceptionInformation[1] : 0));
        {
            HMODULE mod = NULL;
            char path[MAX_PATH] = "?";
            if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   (LPCSTR)ep->ExceptionRecord->ExceptionAddress, &mod) && mod)
                GetModuleFileNameA(mod, path, sizeof path);
            out("  in %s +0x%x\n", strrchr(path, '\\') ? strrchr(path, '\\') + 1 : path,
                mod ? (unsigned)((uintptr_t)ep->ExceptionRecord->ExceptionAddress - (uintptr_t)mod) : 0u);
        }
        out("  eax %08x ebx %08x ecx %08x edx %08x esi %08x edi %08x ebp %08x esp %08x\n",
            (unsigned)ep->ContextRecord->Eax, (unsigned)ep->ContextRecord->Ebx, (unsigned)ep->ContextRecord->Ecx,
            (unsigned)ep->ContextRecord->Edx, (unsigned)ep->ContextRecord->Esi, (unsigned)ep->ContextRecord->Edi,
            (unsigned)ep->ContextRecord->Ebp, (unsigned)ep->ContextRecord->Esp);
        {
            /* the exe's code addresses on the stack, nearest first: likely return addresses (the callers) */
            HMODULE exe = GetModuleHandleA(NULL);
            const IMAGE_NT_HEADERS *nt = (const IMAGE_NT_HEADERS *)((const unsigned char *)exe +
                                                                    ((const IMAGE_DOS_HEADER *)exe)->e_lfanew);
            uintptr_t lo = (uintptr_t)exe + nt->OptionalHeader.BaseOfCode;
            uintptr_t hi = lo + nt->OptionalHeader.SizeOfCode;
            const uintptr_t *sp = (const uintptr_t *)(uintptr_t)ep->ContextRecord->Esp;
            MEMORY_BASIC_INFORMATION mbi;
            int i, n = 0;
            char line[256];
            size_t len = 0;
            if (VirtualQuery(sp, &mbi, sizeof mbi) && mbi.State == MEM_COMMIT) {
                const uintptr_t *end = (const uintptr_t *)((uintptr_t)mbi.BaseAddress + mbi.RegionSize);
                for (i = 0; i < 2048 && sp + i < end && n < 12; i++)
                    if (sp[i] >= lo && sp[i] < hi) {
                        len += _snprintf(line + len, sizeof line - len, " %06x", (unsigned)(sp[i] - g_delta));
                        n++;
                    }
            }
            if (n)
                out("  stack (ida):%s\n", line);
        }
        {
            /* the objects registers and the nearest stack words point at, by the name they start with (an asset's
             * header: which model or material a fault was walking) */
            const CONTEXT *c = ep->ContextRecord;
            const DWORD regs[] = {c->Eax, c->Ebx, c->Ecx, c->Edx, c->Esi, c->Edi};
            static const char *const reg_names[] = {"eax", "ebx", "ecx", "edx", "esi", "edi"};
            const uintptr_t *sp = (const uintptr_t *)(uintptr_t)c->Esp;
            char name[96];
            int i, shown = 0;
            for (i = 0; i < 6; i++)
                if (object_name(regs[i], name, sizeof name))
                    out("  %s -> \"%s\"\n", reg_names[i], name);
            for (i = 0; i < 64 && shown < 12 && readable((uintptr_t)(sp + i), 4); i++)
                if (object_name(sp[i], name, sizeof name)) {
                    out("  [esp+0x%02x] -> \"%s\"\n", 4 * i, name);
                    shown++;
                }
        }
    }
    InterlockedExchange(&busy, 0);
    return EXCEPTION_CONTINUE_SEARCH;
}

/* A QA exe is recognised at once. A packed 3.19 exe unpacks its code after its modules load, so a DLL
 * that is in before that has to look again for a while. */
static int wait_for_build(void)
{
    int tries;
    for (tries = 0; tries < 240; tries++) {
        if (g_engine || engine_detect())
            return 1;
        Sleep(250);
    }
    return 0;
}

static void wait_for_commands(int *count_out)
{
    int stable = 0, last = -1;
    for (;;) {
        int count = command_engine_count();
        if (count == last && count > 100) {
            if (++stable >= 5)
                break;
        } else {
            stable = 0;
            last = count;
        }
        Sleep(500);
    }
    *count_out = last;
}

/* 3.19.26.22: the console window, r1-mod_in.txt and the commands of console.c. Nothing is hooked or patched. */
static DWORD run_retail_319(void)
{
    int count;
    wait_for_commands(&count);
    AddVectoredExceptionHandler(1, crash_logger);
    console_register();
    command_register_all();
    out("r1-mod ready on %s: %d engine commands, base 0x%08x. Console and dvars only (type 'help');\n"
        "the QA components (overlay, connect, playerdata, ...) are not ported to this build.\n",
        g_engine->label, count, (unsigned)A(IDA_BASE));
    CreateThread(NULL, 0, console_file_thread, NULL, 0, NULL);
    console_input_thread(NULL);
    return 0;
}

static void register_commands(void)
{
    console_register();
    direct_connect_register();
    compat_register();
    trace_register();
    render_register();
    name_register();
    onboarding_register();
    playerdata_register();
    unlock_register();
    checksum_register();
    match_register();
    stats_register();
    fps_register();
    rcon_register();
    chat_register();
    textcolor_register();
    localize_register();
    mod_register();
    fsmod_register();
    weapon_anims_register();
#ifdef R1_PRIVATE
    private_register();
#endif
    movement_register();
    operators_register();
    turn_speed_register();
    command_register_all();
}

static DWORD WINAPI main_thread(LPVOID unused)
{
    int last;
    (void)unused;
    console_open_log();

    /* the loosefs exe declares a different ImageBase than the IDB, so rebase from IDA_BASE */
    g_delta = (uintptr_t)GetModuleHandleA(NULL) - IDA_BASE;
    if (!wait_for_build()) {
        AllocConsole();
        freopen("CONOUT$", "w", stdout);
        out("r1-mod: this exe is neither QA 3.3.3.3 nor 3.19.26.22 (code signatures differ); refusing to hook\n");
        return 1;
    }
    console_open_window();
    if (g_engine->build == BUILD_RETAIL_319)
        return run_retail_319();

    /* wait for the engine to finish registering its commands */
    wait_for_commands(&last);

    AddVectoredExceptionHandler(1, crash_logger);
    if (!direct_connect_install())
        out("r1-mod: net hook install failed, connect unavailable\n");
    redirects_report(g_redirects);
    scaleform_report(g_scaleform);
    fsmod_report(g_fsmod);
    onboarding_report(g_onboarding);
    intro_report(g_intro);
    unlock_startup();
    stats_startup();
    checksum_startup();
    if (!render_install_frame_hook())
        out("r1-mod: frame hook signature mismatch, version banner unavailable\n");
    if (!trace_install())
        out("r1-mod: Com_sprintf signature mismatch, cx_trace unavailable\n");
    if (console_install_gamemsg_hooks() != console_gamemsg_site_count())
        out("r1-mod: some game message call sites not recognised, the overlay console misses their text\n");
    overlay_start();
    if (!render_install_endframe_hook())
        out("r1-mod: end-of-frame call not recognised, the in-game console and browser cannot draw\n");
    register_commands();
    movement_start();
    weapon_anims_start();
    fsmod_start();
    out("r1-mod ready: %d engine commands, base 0x%08x (type 'help')\n", last,
        (unsigned)A(IDA_BASE));
    CreateThread(NULL, 0, console_file_thread, NULL, 0, NULL);
    CreateThread(NULL, 0, onboarding_thread, NULL, 0, NULL);
    CreateThread(NULL, 0, name_thread, NULL, 0, NULL);
    CreateThread(NULL, 0, playerdata_thread, NULL, 0, NULL);
    CreateThread(NULL, 0, stats_thread, NULL, 0, NULL);
    fps_load_config();
    turn_speed_load_config();
    CreateThread(NULL, 0, timescale_guard, NULL, 0, NULL);
    console_input_thread(NULL);
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = (HMODULE)inst;
        DisableThreadLibraryCalls(inst);
        /* only memory patches here (no loader calls beyond GetModuleHandle/GetProcAddress of loaded modules) */
        g_delta = (uintptr_t)GetModuleHandleA(NULL) - IDA_BASE;
        if (engine_detect() && g_engine->build == BUILD_QA_3333) {
            g_redirects = redirects_install();
            g_scaleform = scaleform_install();
            g_fsmod = fsmod_install();
            g_onboarding = onboarding_install();
            g_intro = intro_install();
#ifdef R1_PRIVATE
            private_early();
#endif
        }
        CreateThread(NULL, 0, main_thread, NULL, 0, NULL);
    }
    return TRUE;
}
