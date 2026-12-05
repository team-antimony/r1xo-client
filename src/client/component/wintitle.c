/* ---- the game window's title on a non-Chinese Windows ----
 * Both builds make their main window (class "CODO") with CreateWindowExA and the title from string dvar "1436"
 * (3.19: registered at 0xBD77FC, default 0xDDBD8C, read at 0xBE4DAA): "Call of Duty online" in Chinese, as GBK bytes.
 * An ANSI title is read in the system code page, so outside code page 936 it shows garbled (Latin letters with accents,
 * then "online"). When the code page is not 936 and the window still has that title, it gets an English one. Checked every second (a vid_restart makes the window
 * again), with no hooks or game addresses. */
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"

#define WINTITLE_CLASS   "CODO"
#define WINTITLE_ENGLISH BRAND_GAME_TITLE_W

/* the title as the GBK bytes the exe holds */
static const char g_gbk_title[] = "\xCA\xB9\xC3\xFC\xD5\xD9\xBB\xBD" "online";

static WCHAR g_garbled[64]; /* g_gbk_title as Windows shows it in this code page */

typedef int(WINAPI *internal_get_text_fn)(HWND, LPWSTR, int);
static internal_get_text_fn g_internal_get_text;

static BOOL CALLBACK find_game_window(HWND hwnd, LPARAM lp)
{
    DWORD pid = 0;
    char cls[16];
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != GetCurrentProcessId())
        return TRUE;
    if (!GetClassNameA(hwnd, cls, sizeof cls) || strcmp(cls, WINTITLE_CLASS))
        return TRUE;
    *(HWND *)lp = hwnd;
    return FALSE;
}

void wintitle_keep(void)
{
    static int disabled;
    static DWORD next;
    HWND hwnd = NULL;
    WCHAR now[64];
    DWORD_PTR res;
    if (disabled || (LONG)(GetTickCount() - next) < 0)
        return;
    next = GetTickCount() + 1000;
    if (!g_garbled[0]) {
        /* on a Chinese code page the title shows as meant */
        if (GetACP() == 936 ||
            !MultiByteToWideChar(CP_ACP, 0, g_gbk_title, -1, g_garbled, sizeof g_garbled / sizeof *g_garbled)) {
            disabled = 1;
            return;
        }
        /* reads the title without a message to the game thread */
        g_internal_get_text =
            (internal_get_text_fn)GetProcAddress(GetModuleHandleA("user32.dll"), "InternalGetWindowText");
        if (!g_internal_get_text) {
            disabled = 1;
            return;
        }
    }
    EnumWindows(find_game_window, (LPARAM)&hwnd);
    if (!hwnd)
        return;
    now[0] = 0;
    g_internal_get_text(hwnd, now, sizeof now / sizeof *now);
    if (wcscmp(now, g_garbled))
        return;
    /* WM_SETTEXT is handled on the game thread; never wait on it for long */
    if (SendMessageTimeoutW(hwnd, WM_SETTEXT, 0, (LPARAM)WINTITLE_ENGLISH, SMTO_ABORTIFHUNG | SMTO_NORMAL, 500, &res))
        out(BRAND_LOG_PREFIX "game window title set to \"%ls\" (code page %u shows the Chinese title garbled)\n",
            WINTITLE_ENGLISH, GetACP());
}
