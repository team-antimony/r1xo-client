/* r1-mod - injected client extension for the CoD Online 3.3.3.3 QA build (formerly codolx).
 *
 * DllMain installs the loopback redirects (they must precede Demonware start-up) and starts main_thread, which
 * waits for the engine's commands, then installs every component in a fixed order. Addresses are in game/game.h
 * and in each component (IDA base 0x400000, rebased from the loaded module). */
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"
#include "component/overlay.h"

HMODULE g_self;
char g_dir[MAX_PATH];
static int g_redirects, g_scaleform, g_onboarding, g_intro;

/* log fatal exceptions with IDA-relative addresses, then let the process die as usual */
static LONG CALLBACK crash_logger(EXCEPTION_POINTERS *ep)
{
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_ILLEGAL_INSTRUCTION ||
        code == EXCEPTION_STACK_OVERFLOW || code == EXCEPTION_INT_DIVIDE_BY_ZERO) {
        out("EXCEPTION 0x%08x at ida 0x%08x (eip 0x%08x) fault addr 0x%08x\n", (unsigned)code,
            (unsigned)((uintptr_t)ep->ExceptionRecord->ExceptionAddress - g_delta),
            (unsigned)(uintptr_t)ep->ExceptionRecord->ExceptionAddress,
            (unsigned)(ep->ExceptionRecord->NumberParameters > 1
                           ? ep->ExceptionRecord->ExceptionInformation[1] : 0));
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

/* Cbuf_AddText starts with push ebx / push esi / push edi / push imm32 */
static int right_build(void)
{
    return memcmp((void *)A(VA_CBUF_ADDTEXT), "\x53\x56\x57\x68", 4) == 0;
}

static void register_commands(void)
{
    console_register();
    direct_connect_register();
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
    mod_register();
    movement_register();
    operators_register();
    turn_speed_register();
    command_register_all();
}

static DWORD WINAPI main_thread(LPVOID unused)
{
    int stable = 0, last = -1;
    (void)unused;
    console_open_log();

    /* the loosefs exe declares a different ImageBase than the IDB, so rebase from IDA_BASE */
    g_delta = (uintptr_t)GetModuleHandleA(NULL) - IDA_BASE;
    if (!right_build()) {
        AllocConsole();
        freopen("CONOUT$", "w", stdout);
        out("r1-mod: Cbuf_AddText signature mismatch, wrong build; refusing to hook\n");
        return 1;
    }
    console_open_window();

    /* wait for the engine to finish registering its commands */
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

    AddVectoredExceptionHandler(1, crash_logger);
    if (!direct_connect_install())
        out("r1-mod: net hook install failed, connect unavailable\n");
    redirects_report(g_redirects);
    scaleform_report(g_scaleform);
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
        if (right_build()) {
            g_redirects = redirects_install();
            g_scaleform = scaleform_install();
            g_onboarding = onboarding_install();
            g_intro = intro_install();
        }
        CreateThread(NULL, 0, main_thread, NULL, 0, NULL);
    }
    return TRUE;
}
