/* ---- raw mouse input (IW4x's m_rawinput) ----
 * Both builds read the mouse the IW4 way: IN_MouseMove (QA 0x63DE70, 3.19 0x77AD80) takes the cursor position,
 * works out how far it moved since the last frame and hands that to CL_MouseEvent (QA 0x45EE80 at 0x63DEE2, 3.19
 * 0x5B1490 at 0x77ADF2; dx in edi, x and y of the cursor and dy on the stack), then re-centres the cursor. Those
 * deltas carry Windows' pointer speed and acceleration ("Enhance pointer precision") and lose sub-pixel motion.
 *
 * With raw input the same call gets the mouse's own counts from WM_INPUT instead: the window is registered for raw
 * mouse input (RIDEV flags 0: legacy messages still come, so menus, the cursor, Scaleform and r1-mod's overlay work as
 * before), the counts are summed as they arrive (overlay.cpp's window hook passes WM_INPUT here, on the main thread),
 * and each IN_MouseMove takes and clears the sum. The game's own recentring and menu handling are unchanged.
 * Absolute devices (tablets, remote desktop) send no relative counts; for them the game's own deltas stay.
 *
 * r1-mod.ini raw_input=0|1 (default 1); cx_rawinput 0|1 switches at run time and saves it. */
#include "std_include.h"
#include "game/game.h"
#include "utils/hook.h"
#include "component/components.h"
#include "component/overlay.h"

#define QA_MOUSE_SITE   0x63DEE2u
#define QA_MOUSE_EVENT  0x45EE80u
#define R319_MOUSE_SITE 0x77ADF2u
#define R319_MOUSE_EVENT 0x5B1490u

static void *g_orig_mouse_event;
static volatile LONG g_on = 1;       /* setting */
static volatile LONG g_dx, g_dy;     /* counts since the last IN_MouseMove */
static volatile LONG g_live;         /* relative WM_INPUT seen since the registration */
static volatile LONG g_absolute;     /* the device reports absolute positions */
static HWND g_registered;            /* window the device is registered for (main thread) */
static int g_installed;
static long g_events;

/* window hook, main thread: one WM_INPUT */
void rawmouse_input(intptr_t lparam)
{
    RAWINPUT ri;
    UINT size = sizeof ri;
    if (!g_on || GetRawInputData((HRAWINPUT)lparam, RID_INPUT, &ri, &size, sizeof(RAWINPUTHEADER)) == (UINT)-1 ||
        ri.header.dwType != RIM_TYPEMOUSE)
        return;
    if (ri.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE) {
        InterlockedExchange(&g_absolute, 1);
        return;
    }
    InterlockedExchange(&g_absolute, 0);
    InterlockedExchangeAdd(&g_dx, ri.data.mouse.lLastX);
    InterlockedExchangeAdd(&g_dy, ri.data.mouse.lLastY);
    InterlockedExchange(&g_live, 1);
    g_events++;
}

/* window hook, main thread: focus changes drop what was summed, so a refocus does not snap the view */
void rawmouse_focus(void)
{
    InterlockedExchange(&g_dx, 0);
    InterlockedExchange(&g_dy, 0);
}

/* main thread, every frame (overlay_game_frame): keep the registration on the game's window */
void rawmouse_frame(void *hwnd_ptr)
{
    HWND hwnd = (HWND)hwnd_ptr;
    RAWINPUTDEVICE rid;
    if (!g_installed || !hwnd)
        return;
    if (g_on && hwnd != g_registered) {
        rid.usUsagePage = 0x01; /* generic desktop */
        rid.usUsage = 0x02;     /* mouse */
        rid.dwFlags = 0;        /* only while the window has focus; legacy messages stay */
        rid.hwndTarget = hwnd;
        if (RegisterRawInputDevices(&rid, 1, sizeof rid)) {
            g_registered = hwnd;
            InterlockedExchange(&g_live, 0);
            out("r1-mod: raw mouse input on (cx_rawinput)\n");
        } else {
            out("r1-mod: raw mouse input could not be registered (error %lu); the game's own mouse stays\n",
                GetLastError());
            InterlockedExchange(&g_on, 0);
        }
    } else if (!g_on && g_registered) {
        rid.usUsagePage = 0x01;
        rid.usUsage = 0x02;
        rid.dwFlags = RIDEV_REMOVE;
        rid.hwndTarget = NULL;
        RegisterRawInputDevices(&rid, 1, sizeof rid);
        g_registered = NULL;
        InterlockedExchange(&g_live, 0);
    }
}

/* the deltas for this IN_MouseMove: 1 = use dx/dy (raw), 0 = keep the game's */
static int __cdecl take_raw(int *dx, int *dy)
{
    if (!g_on || !g_live || g_absolute) {
        InterlockedExchange(&g_dx, 0);
        InterlockedExchange(&g_dy, 0);
        return 0;
    }
    *dx = InterlockedExchange(&g_dx, 0);
    *dy = InterlockedExchange(&g_dy, 0);
    return 1;
}

static int g_raw_dx, g_raw_dy;

/* in place of the call to CL_MouseEvent: [esp] return, [esp+4] x, [esp+8] y, [esp+0Ch] dy, edi dx */
static __declspec(naked) void mouse_event_hook(void)
{
    __asm {
        pushad
        push offset g_raw_dy
        push offset g_raw_dx
        call take_raw
        add esp, 8
        test eax, eax
        popad
        jz keep
        mov edi, g_raw_dx
        push eax
        mov eax, g_raw_dy
        mov [esp + 10h], eax        /* dy, one push deeper */
        pop eax
    keep:
        jmp dword ptr [g_orig_mouse_event]
    }
}

static void save(void)
{
    char ini[MAX_PATH];
    _snprintf(ini, sizeof ini, "%sr1-mod.ini", g_dir);
    WritePrivateProfileStringA("r1-mod", "raw_input", g_on ? "1" : "0", ini);
}

/* cx_rawinput [0|1] */
static void __cdecl cmd_cx_rawinput(void)
{
    if (Cmd_Argc() >= 2) {
        InterlockedExchange(&g_on, atoi(Cmd_Argv(1)) != 0);
        save();
    }
    if (!g_installed)
        out("raw mouse input: not available (the mouse call was not recognised on this build)\n");
    else
        out("raw mouse input: %s%s (%ld raw events so far)\n", g_on ? "on" : "off",
            !g_on ? "" : g_absolute ? ", but the device reports absolute positions: the game's own mouse is used"
                       : g_live ? "" : ", waiting for the first raw event",
            g_events);
}

void rawmouse_register(void)
{
    char ini[MAX_PATH];
    int is319 = g_engine && g_engine->build == BUILD_RETAIL_319;
    _snprintf(ini, sizeof ini, "%sr1-mod.ini", g_dir);
    g_on = GetPrivateProfileIntA("r1-mod", "raw_input", 1, ini) != 0;
    command_add("cx_rawinput", cmd_cx_rawinput);
    g_installed = patch_call(is319 ? R319_MOUSE_SITE : QA_MOUSE_SITE, is319 ? R319_MOUSE_EVENT : QA_MOUSE_EVENT,
                             (void *)mouse_event_hook, &g_orig_mouse_event);
    if (!g_installed)
        out("r1-mod: mouse call not recognised; raw mouse input unavailable\n");
}
