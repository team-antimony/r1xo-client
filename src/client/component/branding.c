/* r1xo in-memory icon patcher: applies the embedded r1xo-icon.ico resource from r1xo.dll
 * to the game's main window, splash window, and console window (titlebar, taskbar, Alt-Tab). */

#include "std_include.h"
#include "branding.h"

extern HMODULE g_self;

static HICON g_r1xo_icon_big;
static HICON g_r1xo_icon_small;

struct patched_list {
    HWND wnds[32];
    int count;
};

static struct patched_list g_patched;

static int already_patched(HWND hwnd)
{
    int i;
    for (i = 0; i < g_patched.count; i++) {
        if (g_patched.wnds[i] == hwnd)
            return 1;
    }
    return 0;
}

static void mark_patched(HWND hwnd)
{
    if (g_patched.count < (int)(sizeof g_patched.wnds / sizeof g_patched.wnds[0]))
        g_patched.wnds[g_patched.count++] = hwnd;
}

static void apply_icon_to_hwnd(HWND hwnd)
{
    DWORD_PTR res = 0;
    if (!hwnd || !IsWindow(hwnd) || already_patched(hwnd))
        return;

    if (g_r1xo_icon_big) {
        SetClassLongPtrA(hwnd, GCLP_HICON, (LONG_PTR)g_r1xo_icon_big);
        SendMessageTimeoutA(hwnd, WM_SETICON, ICON_BIG, (LPARAM)g_r1xo_icon_big,
                            SMTO_ABORTIFHUNG | SMTO_NORMAL, 50, &res);
    }
    if (g_r1xo_icon_small) {
        SetClassLongPtrA(hwnd, GCLP_HICONSM, (LONG_PTR)g_r1xo_icon_small);
        SendMessageTimeoutA(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)g_r1xo_icon_small,
                            SMTO_ABORTIFHUNG | SMTO_NORMAL, 50, &res);
    }
    mark_patched(hwnd);
}

static BOOL CALLBACK enum_own_windows(HWND hwnd, LPARAM param)
{
    DWORD pid = 0;
    DWORD self_pid = (DWORD)param;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == self_pid)
        apply_icon_to_hwnd(hwnd);
    return TRUE;
}

static DWORD WINAPI branding_thread(LPVOID unused)
{
    DWORD self_pid = GetCurrentProcessId();
    int tick;
    (void)unused;

    /* Fast poll during startup (first 15 s) to catch splash, console, and main game window quickly,
     * then slow poll for any recreated D3D/game windows. */
    for (tick = 0;; tick++) {
        HWND con = GetConsoleWindow();
        if (con)
            apply_icon_to_hwnd(con);
        EnumWindows(enum_own_windows, (LPARAM)self_pid);
        Sleep(tick < 60 ? 250 : 2000);
    }
    return 0;
}

void branding_start(void)
{
    int big_sz, small_sz;
    if (!g_self || g_r1xo_icon_big || g_r1xo_icon_small)
        return;

    big_sz = GetSystemMetrics(SM_CXICON);
    small_sz = GetSystemMetrics(SM_CXSMICON);
    if (big_sz <= 0)
        big_sz = 32;
    if (small_sz <= 0)
        small_sz = 16;

    g_r1xo_icon_big = (HICON)LoadImageA(g_self, MAKEINTRESOURCEA(1), IMAGE_ICON, big_sz, big_sz, LR_DEFAULTCOLOR);
    g_r1xo_icon_small = (HICON)LoadImageA(g_self, MAKEINTRESOURCEA(1), IMAGE_ICON, small_sz, small_sz, LR_DEFAULTCOLOR);
    if (!g_r1xo_icon_big && !g_r1xo_icon_small)
        return;

    CreateThread(NULL, 0, branding_thread, NULL, 0, NULL);
}
