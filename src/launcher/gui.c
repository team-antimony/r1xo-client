/* The launcher window: a compact dark launcher (profile, player name, client, Play) with the folder / exe / backend
 * settings on a second "Settings" view and the launch log folded away under the status line.
 *
 * Everything is drawn with plain GDI on one borderless window; the only child controls are single-line EDITs for
 * text (coloured through WM_CTLCOLOREDIT) and the read-only log. No WebView, .NET, GDI+ or DWM dependency (the
 * Windows 11 rounded corners are asked for when dwmapi has them), so it looks the same under Wine and Proton. */
#include "launcher.h"
#include "version.h"

#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "msimg32.lib") /* GradientFill */

#define WM_APP_LOG (WM_APP + 1)
#define WM_APP_DONE (WM_APP + 2)

/* ---- palette: sampled from CoD Online 3.19's own menus (the loadout / pre-match screen) ----
 * charcoal background darkening to the top, a dark slate panel with a steel-blue frame and a blue stripe on its top
 * edge, blue captions, blue selection fill with a light-blue edge, square corners everywhere, and
 * dark grey gradient buttons. The game's orange main-action button is left out on purpose: Play is blue. */
#define C_BG_TOP RGB(0x0b, 0x0b, 0x0c)
#define C_BG_BOTTOM RGB(0x24, 0x24, 0x24)
#define C_BORDER RGB(0x2b, 0x35, 0x3b)
#define C_PANEL RGB(0x1d, 0x23, 0x27)
#define C_PANEL_LINE RGB(0x4d, 0x69, 0x77)
#define C_STRIPE RGB(0x2e, 0x8c, 0xb2)
#define C_FIELD RGB(0x11, 0x15, 0x18)
#define C_FIELD_LINE RGB(0x28, 0x50, 0x5c)
#define C_FIELD_HOT RGB(0x40, 0x95, 0xbe)
#define C_FOCUS RGB(0x42, 0xc3, 0xfd)
#define C_SELECT RGB(0x11, 0x55, 0x84)
#define C_SELECT_LINE RGB(0x40, 0x95, 0xbe)
#define C_CHECK RGB(0x1f, 0x8f, 0xd0)
#define C_TEXT RGB(0xea, 0xec, 0xed)
#define C_CAPTION RGB(0x49, 0x86, 0xa2)
#define C_DIM RGB(0x86, 0x95, 0x9c)
#define C_FAINT RGB(0x55, 0x63, 0x6a)
#define C_LOG_TEXT RGB(0x9f, 0xb3, 0xbd)
/* Play: the game's slot blue as a button gradient (no orange: dark and blue only) */
#define C_PRIMARY_TOP RGB(0x2b, 0x8f, 0xd0)
#define C_PRIMARY_BOTTOM RGB(0x13, 0x5c, 0x92)
#define C_PRIMARY_HOT_TOP RGB(0x3e, 0xa8, 0xe8)
#define C_PRIMARY_HOT_BOTTOM RGB(0x1a, 0x6e, 0xab)
#define C_PRIMARY_DOWN_TOP RGB(0x13, 0x5c, 0x92)
#define C_PRIMARY_DOWN_BOTTOM RGB(0x0e, 0x48, 0x74)
#define C_PRIMARY_OFF_TOP RGB(0x22, 0x33, 0x40)
#define C_PRIMARY_OFF_BOTTOM RGB(0x1a, 0x27, 0x31)
#define C_PRIMARY_FRAME RGB(0x08, 0x26, 0x3b)
#define C_GREY_TOP RGB(0x39, 0x39, 0x39)
#define C_GREY_BOTTOM RGB(0x2a, 0x2c, 0x2b)
#define C_GREY_HOT_TOP RGB(0x47, 0x48, 0x49)
#define C_GREY_HOT_BOTTOM RGB(0x34, 0x36, 0x36)
#define C_GREY_LINE RGB(0x0b, 0x0b, 0x0b)
#define C_CLOSE_HOT RGB(0x11, 0x55, 0x84)
#define C_TITLE_HOT RGB(0x26, 0x2c, 0x30)

enum { VIEW_MAIN, VIEW_SETTINGS };
enum { F_TEXT, F_CHECK };
enum { B_NONE, B_DIR, B_EXE };

struct field {
    const char *section, *key, *def, *label;
    int kind, browse;
    int dir_field; /* B_EXE: the folder field the exe is looked up in (-1: none) */
    int view;
    HWND hwnd; /* F_TEXT */
    int on;    /* F_CHECK */
};

enum {
    FI_NAME, FI_DIR, FI_EXE, FI_ARGS, FI_DIR319, FI_EXE319, FI_ARGS319, FI_SERVER319, FI_BACKEND,
    FI_SKIP_INTRO, FI_CLOSE, FI_START_BACKEND, FI_NOADMIN, FI_AUTOSTART, NFIELDS
};

static struct field g_fields[NFIELDS] = {
    {SECTION, "name", "player", "Player name", F_TEXT, B_NONE, -1, VIEW_MAIN},
    {SECTION, "game_dir", "", "Folder", F_TEXT, B_DIR, -1, VIEW_SETTINGS},
    {SECTION, "game_exe", "codoMP_client_shipRetail_loosefs_v2.exe", "Executable", F_TEXT, B_EXE, FI_DIR,
     VIEW_SETTINGS},
    {SECTION, "extra_args", "", "Arguments", F_TEXT, B_NONE, -1, VIEW_SETTINGS},
    {SECTION, "game_dir_319", "", "Folder", F_TEXT, B_DIR, -1, VIEW_SETTINGS},
    {SECTION, "game_exe_319", "cod319_1649370_unpacked.exe", "Executable", F_TEXT, B_EXE, FI_DIR319, VIEW_SETTINGS},
    {SECTION, "extra_args_319", "", "Arguments", F_TEXT, B_NONE, -1, VIEW_SETTINGS},
    {SECTION, "game_server_319", "none", "Match server", F_TEXT, B_NONE, -1, VIEW_SETTINGS},
    {SECTION, "backend_dir", "", "Folder", F_TEXT, B_DIR, -1, VIEW_SETTINGS},
    {SECTION, "skip_intro", "0", "Skip intro videos", F_CHECK, B_NONE, -1, VIEW_MAIN},
    {LAUNCHER_SECTION, "close_on_launch", "0", "Close after launch", F_CHECK, B_NONE, -1, VIEW_MAIN},
    {SECTION, "start_backend", "1", "Start the local backend", F_CHECK, B_NONE, -1, VIEW_SETTINGS},
    {SECTION, "iips_noadmin_319", "1", "3.19 without admin", F_CHECK, B_NONE, -1, VIEW_SETTINGS},
    {SECTION, "auto_start", "0", "QA rooms auto-start", F_CHECK, B_NONE, -1, VIEW_SETTINGS},
};

/* ---- widgets: everything drawn and clicked on the window itself ---- */
enum {
    W_TITLE, W_CAPTION, W_SECTION, W_LABEL, W_FIELD, W_DROPDOWN, W_SEG, W_CHECK, W_BUTTON, W_PRIMARY, W_BACK,
    W_TITLEBTN, W_LINK, W_STATUS, W_DIMTEXT
};
enum {
    CMD_NONE, CMD_CLOSE, CMD_MIN, CMD_PROFILE, CMD_SEG, CMD_PLAY, CMD_SETTINGS, CMD_BACK, CMD_LOG, CMD_EDIT_INI,
    CMD_OPEN_DIR, CMD_FOCUS = 100, CMD_CHECK = 200, CMD_BROWSE = 300
};
enum { MENU_PROFILE = 1000, MENU_NEW = 1900, MENU_RENAME, MENU_DELETE };

struct widget {
    int kind, cmd;
    RECT r;
    const char *text;
    int field;
};

static struct widget g_w[64];
static int g_nw, g_hot = -1, g_down = -1, g_tracking;
static int g_view = VIEW_MAIN, g_show_log, g_is319, g_running, g_width;
static int g_inline; /* 0, MENU_NEW or MENU_RENAME: the profile name is being typed */
static HWND g_wnd, g_log, g_inline_edit;
static HFONT g_font, g_font_small, g_font_bold, g_font_title, g_font_log;
static HBRUSH g_field_brush, g_bg_brush;
static int g_font_h;
static double g_scale = 1.0;
static FILETIME g_ini_time;
static char g_status[512] = "Ready";
static int g_quiet; /* start-up notes: log only, the status line keeps "Ready" */
static char g_profile_names[PROFILE_MAX][PROFILE_NAME_MAX];
static int g_profile_count;

static int S(int v)
{
    return (int)(v * g_scale + 0.5);
}

static FILETIME ini_time(void)
{
    WIN32_FILE_ATTRIBUTE_DATA a;
    FILETIME zero = {0, 0};
    return GetFileAttributesExA(g_ini, GetFileExInfoStandard, &a) ? a.ftLastWriteTime : zero;
}

/* ---- log and status line ---- */

static void sink(const char *text)
{
    size_t n = strlen(text), i, w = 0;
    char *copy = (char *)malloc(n * 2 + 1);
    if (!copy)
        return;
    for (i = 0; i < n; i++) { /* the edit control wants \r\n */
        if (text[i] == '\n' && (i == 0 || text[i - 1] != '\r'))
            copy[w++] = '\r';
        copy[w++] = text[i];
    }
    copy[w] = 0;
    if (!g_wnd || !PostMessageA(g_wnd, WM_APP_LOG, !g_quiet, (LPARAM)copy))
        free(copy);
}

static void invalidate_cmd(int cmd)
{
    int i;
    for (i = 0; i < g_nw; i++)
        if (g_w[i].cmd == cmd || (cmd == CMD_NONE && g_w[i].kind == W_STATUS))
            InvalidateRect(g_wnd, &g_w[i].r, FALSE);
}

/* status: also show the line under the Play button (not for the start-up notes) */
static void log_append(const char *text, int status)
{
    int len = GetWindowTextLengthA(g_log);
    const char *p, *last = NULL, *end;
    if (len > 60000) { /* keep the box from growing without end */
        SendMessageA(g_log, EM_SETSEL, 0, len / 2);
        SendMessageA(g_log, EM_REPLACESEL, FALSE, (LPARAM) "");
        len = GetWindowTextLengthA(g_log);
    }
    SendMessageA(g_log, EM_SETSEL, len, len);
    SendMessageA(g_log, EM_REPLACESEL, FALSE, (LPARAM)text);
    /* the status line shows the last non-empty line */
    for (p = text; *p; p = end) {
        end = p + strcspn(p, "\r\n");
        if (end > p && strncmp(p, "----", 4))
            last = p;
        while (*end == '\r' || *end == '\n')
            end++;
    }
    if (last && status) {
        size_t n = strcspn(last, "\r\n");
        if (n >= sizeof g_status)
            n = sizeof g_status - 1;
        memcpy(g_status, last, n);
        g_status[n] = 0;
        invalidate_cmd(CMD_NONE);
    }
}

/* ---- settings <-> controls ---- */

static void load_fields(void)
{
    char v[1024], build[16];
    int i;
    for (i = 0; i < NFIELDS; i++) {
        struct field *f = &g_fields[i];
        GetPrivateProfileStringA(f->section, f->key, f->def, v, sizeof v, g_ini);
        if (f->kind == F_TEXT)
            SetWindowTextA(f->hwnd, v);
        else
            f->on = atoi(v) != 0;
    }
    cfg("build", "qa", build, sizeof build);
    g_is319 = !_stricmp(build, "319") || !_stricmp(build, "3.19");
    g_ini_time = ini_time();
    InvalidateRect(g_wnd, NULL, FALSE);
}

/* only keys whose value changed are written, so the comments and layout of r1-mod.ini stay as they are */
static void save_fields(void)
{
    char want[1024], have[1024];
    int i;
    for (i = 0; i < NFIELDS; i++) {
        struct field *f = &g_fields[i];
        if (f->kind == F_TEXT)
            GetWindowTextA(f->hwnd, want, sizeof want);
        else
            _snprintf(want, sizeof want, "%d", f->on);
        GetPrivateProfileStringA(f->section, f->key, "\x01", have, sizeof have, g_ini);
        if (strcmp(want, have) && !(have[0] == 1 && !strcmp(want, f->def)))
            WritePrivateProfileStringA(f->section, f->key, want, g_ini);
    }
    cfg("build", "qa", have, sizeof have);
    if (g_is319 != (!_stricmp(have, "319") || !_stricmp(have, "3.19")))
        WritePrivateProfileStringA(SECTION, "build", g_is319 ? "319" : "qa", g_ini);
    profile_save();
    g_ini_time = ini_time();
}

static void reload(void)
{
    g_profile_count = profile_list(g_profile_names, PROFILE_MAX);
    load_fields();
}

/* ---- drawing ---- */

/* square frame and fill, as every CoD Online panel, slot and button is */
static void box(HDC dc, const RECT *r, COLORREF fill_c, COLORREF line_c)
{
    HBRUSH b = CreateSolidBrush(fill_c);
    FillRect(dc, r, b);
    DeleteObject(b);
    b = CreateSolidBrush(line_c);
    FrameRect(dc, r, b);
    DeleteObject(b);
}

static void fill(HDC dc, const RECT *r, COLORREF c)
{
    HBRUSH b = CreateSolidBrush(c);
    FillRect(dc, r, b);
    DeleteObject(b);
}

/* top colour to bottom colour (msimg32, which Wine has too) */
static void gradient(HDC dc, const RECT *r, COLORREF top, COLORREF bottom)
{
    TRIVERTEX v[2];
    GRADIENT_RECT g = {0, 1};
    v[0].x = r->left;
    v[0].y = r->top;
    v[0].Red = (COLOR16)(GetRValue(top) << 8);
    v[0].Green = (COLOR16)(GetGValue(top) << 8);
    v[0].Blue = (COLOR16)(GetBValue(top) << 8);
    v[0].Alpha = 0;
    v[1].x = r->right;
    v[1].y = r->bottom;
    v[1].Red = (COLOR16)(GetRValue(bottom) << 8);
    v[1].Green = (COLOR16)(GetGValue(bottom) << 8);
    v[1].Blue = (COLOR16)(GetBValue(bottom) << 8);
    v[1].Alpha = 0;
    GradientFill(dc, v, 2, &g, 1, GRADIENT_FILL_RECT_V);
}

static void text(HDC dc, HFONT f, COLORREF c, RECT r, const char *s, UINT flags)
{
    SelectObject(dc, f);
    SetTextColor(dc, c);
    DrawTextA(dc, s, -1, &r, flags | DT_NOPREFIX);
}

static void line(HDC dc, COLORREF c, int width, int x0, int y0, int x1, int y1)
{
    HPEN p = CreatePen(PS_SOLID, width, c);
    HGDIOBJ op = SelectObject(dc, p);
    MoveToEx(dc, x0, y0, NULL);
    LineTo(dc, x1, y1);
    SelectObject(dc, op);
    DeleteObject(p);
}

static void polygon(HDC dc, COLORREF c, const POINT *pts, int n)
{
    HBRUSH b = CreateSolidBrush(c);
    HPEN p = CreatePen(PS_SOLID, 1, c);
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p);
    Polygon(dc, pts, n);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(b);
    DeleteObject(p);
}

/* the small corner triangles the game puts inside a selected slot (top left, bottom right) */
static void corner_ticks(HDC dc, const RECT *r, COLORREF c)
{
    int k = S(5);
    POINT a[3] = {{r->left + 1, r->top + 1}, {r->left + 1 + k, r->top + 1}, {r->left + 1, r->top + 1 + k}};
    POINT b[3] = {{r->right - 2, r->bottom - 2}, {r->right - 2 - k, r->bottom - 2}, {r->right - 2, r->bottom - 2 - k}};
    polygon(dc, c, a, 3);
    polygon(dc, c, b, 3);
}

static void chevron(HDC dc, COLORREF c, int cx, int cy, int size, int down)
{
    HPEN p = CreatePen(PS_SOLID, S(2), c);
    HGDIOBJ op = SelectObject(dc, p);
    POINT pts[3];
    if (down) {
        pts[0].x = cx - size; pts[0].y = cy - size / 2;
        pts[1].x = cx;        pts[1].y = cy + size / 2;
        pts[2].x = cx + size; pts[2].y = cy - size / 2;
    } else { /* pointing left */
        pts[0].x = cx + size / 2; pts[0].y = cy - size;
        pts[1].x = cx - size / 2; pts[1].y = cy;
        pts[2].x = cx + size / 2; pts[2].y = cy + size;
    }
    Polyline(dc, pts, 3);
    SelectObject(dc, op);
    DeleteObject(p);
}

/* a game-style button: vertical gradient, dark frame, a one-pixel highlight along the top */
static void bevel(HDC dc, const RECT *r, COLORREF top, COLORREF bottom, COLORREF frame, COLORREF highlight)
{
    RECT in = *r;
    gradient(dc, r, top, bottom);
    InflateRect(&in, -1, -1);
    line(dc, highlight, 1, in.left, in.top, in.right, in.top);
    {
        HBRUSH b = CreateSolidBrush(frame);
        FrameRect(dc, r, b);
        DeleteObject(b);
    }
}

static int field_focused(int fi)
{
    return fi >= 0 && g_fields[fi].kind == F_TEXT && GetFocus() == g_fields[fi].hwnd;
}

static void draw_widget(HDC dc, int i)
{
    struct widget *w = &g_w[i];
    RECT r = w->r;
    int hot = i == g_hot && w->cmd != CMD_NONE, down = hot && i == g_down;
    int disabled = g_running && (w->cmd == CMD_PLAY || w->cmd == CMD_PROFILE || w->cmd == CMD_SEG);

    switch (w->kind) {
    case W_TITLE: {
        RECT t = r;
        char sub[128], wine[64];
        RECT mark = {r.left, r.top + (r.bottom - r.top) / 2 - S(8), r.left + S(4), r.top + (r.bottom - r.top) / 2 + S(8)};
        fill(dc, &mark, C_STRIPE);
        t.left += S(12);
        text(dc, g_font_title, C_TEXT, t, "R1-MOD", DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        _snprintf(sub, sizeof sub, "%s%s%s", R1_VERSION_LONG, wine_version(wine, sizeof wine) ? "   |   Wine " : "",
                  wine_version(wine, sizeof wine) ? wine : "");
        sub[sizeof sub - 1] = 0;
        t.left += S(74);
        text(dc, g_font_small, C_FAINT, t, sub, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        break;
    }
    case W_TITLEBTN: {
        int cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2, k = S(5);
        COLORREF g = hot ? C_TEXT : C_DIM;
        if (hot)
            fill(dc, &r, w->cmd == CMD_CLOSE ? C_CLOSE_HOT : C_TITLE_HOT);
        if (w->cmd == CMD_CLOSE) {
            line(dc, g, 1, cx - k, cy - k, cx + k + 1, cy + k + 1);
            line(dc, g, 1, cx + k, cy - k, cx - k - 1, cy + k + 1);
        } else {
            line(dc, g, 1, cx - k, cy, cx + k + 1, cy);
        }
        break;
    }
    case W_CAPTION:
        text(dc, g_font_small, C_CAPTION, r, w->text, DT_LEFT | DT_BOTTOM | DT_SINGLELINE);
        break;
    case W_SECTION: {
        SIZE sz;
        SelectObject(dc, g_font_small);
        GetTextExtentPoint32A(dc, w->text, (int)strlen(w->text), &sz);
        text(dc, g_font_small, C_STRIPE, r, w->text, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        line(dc, C_FIELD_LINE, 1, r.left + sz.cx + S(10), (r.top + r.bottom) / 2, r.right, (r.top + r.bottom) / 2);
        break;
    }
    case W_LABEL:
        text(dc, g_font, C_DIM, r, w->text, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        break;
    case W_DIMTEXT:
        text(dc, g_font_small, C_FAINT, r, w->text, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        break;
    case W_FIELD:
        box(dc, &r, C_FIELD, field_focused(w->field) ? C_FOCUS : hot ? C_FIELD_HOT : C_FIELD_LINE);
        break;
    case W_DROPDOWN: {
        char active[PROFILE_NAME_MAX];
        RECT t = r;
        box(dc, &r, C_FIELD, g_inline ? C_FOCUS : hot && !disabled ? C_FIELD_HOT : C_FIELD_LINE);
        if (!g_inline) {
            profile_active(active, sizeof active);
            t.left += S(12);
            t.right -= S(32);
            text(dc, g_font, disabled ? C_DIM : C_TEXT, t, active, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            chevron(dc, hot && !disabled ? C_FOCUS : C_CAPTION, r.right - S(18), (r.top + r.bottom) / 2, S(4), 1);
        }
        break;
    }
    case W_SEG: {
        RECT a = r, b = r, *sel;
        int mid = (r.left + r.right) / 2, inset = S(3);
        box(dc, &r, C_FIELD, hot && !disabled ? C_FIELD_HOT : C_FIELD_LINE);
        a.right = mid;
        b.left = mid;
        InflateRect(&a, -inset, -inset);
        InflateRect(&b, -inset, -inset);
        sel = g_is319 ? &b : &a;
        box(dc, sel, disabled ? C_PANEL : C_SELECT, disabled ? C_FIELD_LINE : C_SELECT_LINE);
        if (!disabled)
            corner_ticks(dc, sel, C_FOCUS);
        text(dc, g_font, g_is319 ? C_DIM : C_TEXT, a, "QA 3.3.3.3", DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        text(dc, g_font, g_is319 ? C_TEXT : C_DIM, b, "3.19.26.22", DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        break;
    }
    case W_CHECK: {
        int on = g_fields[w->field].on, size = S(16);
        RECT b = {r.left, (r.top + r.bottom - size) / 2, r.left + size, (r.top + r.bottom + size) / 2}, t = r;
        box(dc, &b, on ? C_CHECK : C_FIELD, on ? C_FOCUS : hot ? C_FIELD_HOT : C_PANEL_LINE);
        if (on) {
            HPEN p = CreatePen(PS_SOLID, S(2), RGB(255, 255, 255));
            HGDIOBJ op = SelectObject(dc, p);
            POINT pts[3] = {{b.left + S(3), b.top + S(8)}, {b.left + S(6), b.top + S(11)}, {b.left + S(12), b.top + S(4)}};
            Polyline(dc, pts, 3);
            SelectObject(dc, op);
            DeleteObject(p);
        }
        t.left += size + S(9);
        text(dc, g_font, hot ? C_TEXT : RGB(0xc6, 0xcd, 0xd0), t, w->text, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        break;
    }
    case W_BUTTON:
    case W_BACK: {
        RECT t = r;
        if (down)
            bevel(dc, &r, C_GREY_BOTTOM, C_GREY_TOP, C_GREY_LINE, C_GREY_BOTTOM);
        else if (hot)
            bevel(dc, &r, C_GREY_HOT_TOP, C_GREY_HOT_BOTTOM, C_GREY_LINE, RGB(0x58, 0x5a, 0x5c));
        else
            bevel(dc, &r, C_GREY_TOP, C_GREY_BOTTOM, C_GREY_LINE, RGB(0x4a, 0x4a, 0x4a));
        if (w->kind == W_BACK) {
            chevron(dc, C_TEXT, r.left + S(16), (r.top + r.bottom) / 2, S(4), 0);
            t.left += S(14);
        }
        text(dc, g_font, C_TEXT, t, w->text, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        break;
    }
    case W_PRIMARY:
        if (disabled)
            bevel(dc, &r, C_PRIMARY_OFF_TOP, C_PRIMARY_OFF_BOTTOM, C_PRIMARY_FRAME, RGB(0x2e, 0x44, 0x54));
        else if (down)
            bevel(dc, &r, C_PRIMARY_DOWN_TOP, C_PRIMARY_DOWN_BOTTOM, C_PRIMARY_FRAME, C_PRIMARY_DOWN_TOP);
        else if (hot)
            bevel(dc, &r, C_PRIMARY_HOT_TOP, C_PRIMARY_HOT_BOTTOM, C_PRIMARY_FRAME, RGB(0x8a, 0xd4, 0xfa));
        else
            bevel(dc, &r, C_PRIMARY_TOP, C_PRIMARY_BOTTOM, C_PRIMARY_FRAME, RGB(0x6c, 0xc4, 0xf5));
        text(dc, g_font_bold, disabled ? C_DIM : RGB(255, 255, 255), r,
             g_running ? "RUNNING" : w->text, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        break;
    case W_STATUS: {
        RECT dot = {r.left, (r.top + r.bottom) / 2 - S(3), r.left + S(6), (r.top + r.bottom) / 2 + S(3)}, t = r;
        fill(dc, &dot, g_running ? C_FOCUS : C_FAINT);
        t.left += S(14);
        text(dc, g_font_small, C_DIM, t, g_status, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        break;
    }
    case W_LINK:
        text(dc, g_font_small, hot ? C_FOCUS : C_CAPTION, r, g_show_log ? "Hide log" : "Show log",
             DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        break;
    }
}

/* the backdrop: charcoal gradient, then the slate panel the content sits on, with the game's blue stripe along its
 * top edge and a corner triangle at its bottom left */
static void draw_backdrop(HDC dc, const RECT *rc)
{
    RECT panel = {rc->left + S(10), rc->top + S(46), rc->right - S(10), rc->bottom - S(10)};
    int x0 = panel.left + (panel.right - panel.left) * 45 / 100, x1 = panel.right - S(28), t = S(4);
    POINT stripe[4] = {{x0, panel.top}, {x0 + t, panel.top - t}, {x1 - t, panel.top - t}, {x1, panel.top}};
    POINT tri[3] = {{panel.left, panel.bottom - S(7)}, {panel.left, panel.bottom}, {panel.left + S(7), panel.bottom}};
    gradient(dc, rc, C_BG_TOP, C_BG_BOTTOM);
    box(dc, &panel, C_PANEL, C_BORDER);
    polygon(dc, C_STRIPE, stripe, 4);
    polygon(dc, C_STRIPE, tri, 3);
    {
        HBRUSH b = CreateSolidBrush(C_BORDER);
        FrameRect(dc, rc, b);
        DeleteObject(b);
    }
}

static void paint(HWND hwnd)
{
    PAINTSTRUCT ps;
    RECT rc;
    HDC dc = BeginPaint(hwnd, &ps), mem;
    HBITMAP bmp;
    HGDIOBJ old;
    int i;
    GetClientRect(hwnd, &rc);
    mem = CreateCompatibleDC(dc);
    bmp = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
    old = SelectObject(mem, bmp);
    SetBkMode(mem, TRANSPARENT);
    draw_backdrop(mem, &rc);
    for (i = 0; i < g_nw; i++)
        draw_widget(mem, i);
    BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(hwnd, &ps);
}

/* ---- layout ---- */

#define WIN_W 420
#define PAD 20

static struct widget *add_w(int kind, int cmd, int x0, int y0, int x1, int y1, const char *t, int field)
{
    struct widget *w = &g_w[g_nw < 63 ? g_nw++ : 63];
    w->kind = kind;
    w->cmd = cmd;
    SetRect(&w->r, S(x0), S(y0), S(x1), S(y1));
    w->text = t;
    w->field = field;
    return w;
}

/* a text field's frame, with its EDIT inside it */
static void place_field(int fi, int x0, int y0, int x1, int y1)
{
    struct widget *w = add_w(W_FIELD, CMD_FOCUS + fi, x0, y0, x1, y1, NULL, fi);
    int h = w->r.bottom - w->r.top;
    SetWindowPos(g_fields[fi].hwnd, NULL, w->r.left + S(11), w->r.top + (h - g_font_h) / 2,
                 w->r.right - w->r.left - S(22), g_font_h, SWP_NOZORDER | SWP_NOACTIVATE);
    ShowWindow(g_fields[fi].hwnd, SW_SHOWNA);
}

/* settings row: label on the left, the field (and its browse button) on the right */
static int settings_row(int fi, int y)
{
    int x1 = WIN_W - PAD - (g_fields[fi].browse ? 40 : 0);
    add_w(W_LABEL, CMD_NONE, PAD, y, PAD + 100, y + 32, g_fields[fi].label, -1);
    place_field(fi, PAD + 104, y, x1, y + 32);
    if (g_fields[fi].browse)
        add_w(W_BUTTON, CMD_BROWSE + fi, WIN_W - PAD - 34, y, WIN_W - PAD, y + 32, "...", -1);
    return y + 38;
}

static int layout(void)
{
    int y, i;
    g_nw = 0;
    g_hot = g_down = -1;
    for (i = 0; i < NFIELDS; i++)
        if (g_fields[i].kind == F_TEXT)
            ShowWindow(g_fields[i].hwnd, SW_HIDE);
    ShowWindow(g_inline_edit, SW_HIDE);
    ShowWindow(g_log, SW_HIDE);

    add_w(W_TITLE, CMD_NONE, PAD, 0, WIN_W - 100, 44, NULL, -1);
    add_w(W_TITLEBTN, CMD_MIN, WIN_W - 92, 1, WIN_W - 47, 36, NULL, -1);
    add_w(W_TITLEBTN, CMD_CLOSE, WIN_W - 46, 1, WIN_W - 1, 36, NULL, -1);
    y = 56;

    if (g_view == VIEW_MAIN) {
        struct widget *dd;
        add_w(W_CAPTION, CMD_NONE, PAD, y, WIN_W - PAD, y + 16, "PROFILE", -1);
        y += 22;
        dd = add_w(W_DROPDOWN, CMD_PROFILE, PAD, y, WIN_W - PAD, y + 38, NULL, -1);
        if (g_inline) {
            int h = dd->r.bottom - dd->r.top;
            SetWindowPos(g_inline_edit, NULL, dd->r.left + S(12), dd->r.top + (h - g_font_h) / 2,
                         dd->r.right - dd->r.left - S(24), g_font_h, SWP_NOZORDER | SWP_NOACTIVATE);
            ShowWindow(g_inline_edit, SW_SHOWNA);
        }
        y += 38 + 16;
        add_w(W_CAPTION, CMD_NONE, PAD, y, WIN_W - PAD, y + 16, "PLAYER NAME", -1);
        y += 22;
        place_field(FI_NAME, PAD, y, WIN_W - PAD, y + 38);
        y += 38 + 16;
        add_w(W_CAPTION, CMD_NONE, PAD, y, WIN_W - PAD, y + 16, "CLIENT", -1);
        y += 22;
        add_w(W_SEG, CMD_SEG, PAD, y, WIN_W - PAD, y + 38, NULL, -1);
        y += 38 + 18;
        add_w(W_CHECK, CMD_CHECK + FI_SKIP_INTRO, PAD, y, WIN_W / 2, y + 24, g_fields[FI_SKIP_INTRO].label, FI_SKIP_INTRO);
        add_w(W_CHECK, CMD_CHECK + FI_CLOSE, WIN_W / 2 + 4, y, WIN_W - PAD, y + 24, g_fields[FI_CLOSE].label, FI_CLOSE);
        y += 24 + 22;
        add_w(W_BUTTON, CMD_SETTINGS, PAD, y, PAD + 108, y + 48, "Settings", -1);
        add_w(W_PRIMARY, CMD_PLAY, PAD + 118, y, WIN_W - PAD, y + 48, "PLAY", -1);
        y += 48 + 14;
        add_w(W_STATUS, CMD_NONE, PAD, y, WIN_W - PAD - 76, y + 20, NULL, -1);
        add_w(W_LINK, CMD_LOG, WIN_W - PAD - 70, y, WIN_W - PAD, y + 20, NULL, -1);
        y += 20 + 14;
        if (g_show_log) {
            SetWindowPos(g_log, NULL, S(PAD), S(y), S(WIN_W - 2 * PAD), S(170), SWP_NOZORDER | SWP_NOACTIVATE);
            ShowWindow(g_log, SW_SHOWNA);
            y += 170 + PAD;
        }
    } else {
        static char who[PROFILE_NAME_MAX + 16];
        char active[PROFILE_NAME_MAX];
        profile_active(active, sizeof active);
        _snprintf(who, sizeof who, "profile: %s", active);
        who[sizeof who - 1] = 0;
        add_w(W_BACK, CMD_BACK, PAD, y, PAD + 86, y + 32, "Back", -1);
        add_w(W_DIMTEXT, CMD_NONE, PAD + 100, y, WIN_W - PAD, y + 32, who, -1);
        y += 32 + 18;
        add_w(W_SECTION, CMD_NONE, PAD, y, WIN_W - PAD, y + 18, "QA 3.3.3.3", -1);
        y += 26;
        y = settings_row(FI_DIR, y);
        y = settings_row(FI_EXE, y);
        y = settings_row(FI_ARGS, y);
        y += 8;
        add_w(W_SECTION, CMD_NONE, PAD, y, WIN_W - PAD, y + 18, "3.19.26.22", -1);
        y += 26;
        y = settings_row(FI_DIR319, y);
        y = settings_row(FI_EXE319, y);
        y = settings_row(FI_ARGS319, y);
        y = settings_row(FI_SERVER319, y);
        y += 8;
        add_w(W_SECTION, CMD_NONE, PAD, y, WIN_W - PAD, y + 18, "BACKEND & OPTIONS", -1);
        y += 26;
        y = settings_row(FI_BACKEND, y);
        add_w(W_CHECK, CMD_CHECK + FI_START_BACKEND, PAD, y, WIN_W / 2, y + 26, g_fields[FI_START_BACKEND].label,
              FI_START_BACKEND);
        add_w(W_CHECK, CMD_CHECK + FI_NOADMIN, WIN_W / 2 + 4, y, WIN_W - PAD, y + 26, g_fields[FI_NOADMIN].label,
              FI_NOADMIN);
        y += 30;
        add_w(W_CHECK, CMD_CHECK + FI_AUTOSTART, PAD, y, WIN_W / 2, y + 26, g_fields[FI_AUTOSTART].label, FI_AUTOSTART);
        y += 26 + 20;
        add_w(W_BUTTON, CMD_EDIT_INI, PAD, y, WIN_W / 2 - 5, y + 36, "Edit r1-mod.ini", -1);
        add_w(W_BUTTON, CMD_OPEN_DIR, WIN_W / 2 + 5, y, WIN_W - PAD, y + 36, "Open folder", -1);
        y += 36 + PAD;
    }
    return y;
}

static void relayout(void)
{
    int h = layout();
    SetWindowPos(g_wnd, NULL, 0, 0, S(WIN_W), S(h), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    InvalidateRect(g_wnd, NULL, FALSE);
}

static void set_view(int view)
{
    if (view == g_view)
        return;
    save_fields();
    g_view = view;
    relayout();
}

static int widget_at(int x, int y)
{
    POINT p = {x, y};
    int i;
    for (i = g_nw - 1; i >= 0; i--)
        if (g_w[i].cmd != CMD_NONE && PtInRect(&g_w[i].r, p))
            return i;
    return -1;
}

/* ---- profiles ---- */

static void inline_start(int mode)
{
    char active[PROFILE_NAME_MAX];
    profile_active(active, sizeof active);
    g_inline = mode;
    SetWindowTextA(g_inline_edit, mode == MENU_RENAME ? active : "");
    relayout();
    SetFocus(g_inline_edit);
    SendMessageA(g_inline_edit, EM_SETSEL, 0, -1);
    _snprintf(g_status, sizeof g_status, "%s", mode == MENU_RENAME ? "Type the new name, Enter to rename, Esc to cancel"
                                                                    : "Name the new profile, Enter to create, Esc to cancel");
    invalidate_cmd(CMD_NONE);
}

static void inline_end(int commit)
{
    char name[PROFILE_NAME_MAX], *p;
    int mode = g_inline;
    if (!mode)
        return;
    GetWindowTextA(g_inline_edit, name, sizeof name);
    for (p = name; *p == ' '; p++)
        ;
    memmove(name, p, strlen(p) + 1);
    while (*name && name[strlen(name) - 1] == ' ')
        name[strlen(name) - 1] = 0;
    g_inline = 0;
    SetFocus(g_wnd);
    if (commit && name[0]) {
        save_fields();
        if (mode == MENU_NEW) {
            char path[MAX_PATH];
            _snprintf(path, sizeof path, "%sprofiles\\%s.ini", g_dir, name);
            if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES)
                say("profiles: \"%s\" already exists\n", name);
            else
                profile_switch(name);
        } else {
            profile_rename(name);
        }
        reload();
    } else {
        _snprintf(g_status, sizeof g_status, "Ready");
    }
    relayout();
}

static void profile_menu(void)
{
    struct widget *dd = NULL;
    char active[PROFILE_NAME_MAX], del[PROFILE_NAME_MAX + 16];
    HMENU m = CreatePopupMenu();
    POINT pt;
    int i, cmd;
    for (i = 0; i < g_nw; i++)
        if (g_w[i].cmd == CMD_PROFILE)
            dd = &g_w[i];
    if (!dd || !m)
        return;
    g_profile_count = profile_list(g_profile_names, PROFILE_MAX);
    profile_active(active, sizeof active);
    for (i = 0; i < g_profile_count; i++)
        AppendMenuA(m, MF_STRING | (strcmp(g_profile_names[i], active) ? 0 : MF_CHECKED), MENU_PROFILE + i,
                    g_profile_names[i]);
    AppendMenuA(m, MF_SEPARATOR, 0, NULL);
    AppendMenuA(m, MF_STRING, MENU_NEW, "New profile...");
    AppendMenuA(m, MF_STRING, MENU_RENAME, "Rename...");
    _snprintf(del, sizeof del, "Delete \"%s\"", active);
    AppendMenuA(m, MF_STRING | (g_profile_count < 2 ? MF_GRAYED : 0), MENU_DELETE, del);
    pt.x = dd->r.left;
    pt.y = dd->r.bottom + S(4);
    ClientToScreen(g_wnd, &pt);
    cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, 0, g_wnd, NULL);
    DestroyMenu(m);

    if (cmd >= MENU_PROFILE && cmd < MENU_PROFILE + g_profile_count) {
        save_fields();
        profile_switch(g_profile_names[cmd - MENU_PROFILE]);
        reload();
    } else if (cmd == MENU_NEW || cmd == MENU_RENAME) {
        inline_start(cmd);
    } else if (cmd == MENU_DELETE) {
        char msg[256];
        _snprintf(msg, sizeof msg, "Delete the profile \"%s\"? Its settings cannot be recovered.", active);
        if (MessageBoxA(g_wnd, msg, "r1-mod", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
            return;
        save_fields();
        for (i = 0; i < g_profile_count; i++)
            if (strcmp(g_profile_names[i], active)) {
                if (profile_switch(g_profile_names[i]))
                    profile_delete(active);
                break;
            }
        reload();
    }
    InvalidateRect(g_wnd, NULL, FALSE);
}

/* ---- browse ---- */

static int CALLBACK browse_init(HWND hwnd, UINT msg, LPARAM lp, LPARAM data)
{
    (void)lp;
    if (msg == BFFM_INITIALIZED && data && *(const char *)data)
        SendMessageA(hwnd, BFFM_SETSELECTIONA, TRUE, data);
    return 0;
}

static void on_browse(int idx)
{
    struct field *f = &g_fields[idx];
    char cur[MAX_PATH], dir[MAX_PATH] = "", title[64];
    GetWindowTextA(f->hwnd, cur, sizeof cur);
    _snprintf(title, sizeof title, "%s %s", idx == FI_BACKEND ? "Backend" : idx >= FI_DIR319 ? "3.19" : "QA", f->label);
    if (f->browse == B_DIR) {
        BROWSEINFOA bi;
        LPITEMIDLIST pidl;
        memset(&bi, 0, sizeof bi);
        bi.hwndOwner = g_wnd;
        bi.lpszTitle = title;
        bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
        bi.lpfn = browse_init;
        bi.lParam = (LPARAM)cur;
        pidl = SHBrowseForFolderA(&bi);
        if (pidl) {
            if (SHGetPathFromIDListA(pidl, dir))
                SetWindowTextA(f->hwnd, dir);
            CoTaskMemFree(pidl);
        }
    } else {
        OPENFILENAMEA ofn;
        char file[MAX_PATH] = "";
        size_t dl;
        if (f->dir_field >= 0)
            GetWindowTextA(g_fields[f->dir_field].hwnd, dir, sizeof dir);
        memset(&ofn, 0, sizeof ofn);
        ofn.lStructSize = sizeof ofn;
        ofn.hwndOwner = g_wnd;
        ofn.lpstrFilter = "Programs (*.exe)\0*.exe\0All files\0*.*\0";
        ofn.lpstrFile = file;
        ofn.nMaxFile = sizeof file;
        ofn.lpstrInitialDir = dir[0] ? dir : NULL;
        ofn.lpstrTitle = title;
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
        if (!GetOpenFileNameA(&ofn))
            return;
        /* a file inside the game folder is stored by its name, as the defaults are; anything else whole */
        dl = strlen(dir);
        while (dl && (dir[dl - 1] == '\\' || dir[dl - 1] == '/'))
            dir[--dl] = 0;
        if (dl && !_strnicmp(file, dir, dl) && file[dl] == '\\' && !strchr(file + dl + 1, '\\'))
            SetWindowTextA(f->hwnd, file + dl + 1);
        else if (idx == FI_EXE) /* the QA exe is always looked up inside game_dir */
            say("the QA client has to be inside the QA folder (%s)\n", dir[0] ? dir : "not set");
        else
            SetWindowTextA(f->hwnd, file);
    }
}

/* ---- launch ---- */

static DWORD WINAPI launch_thread(LPVOID arg)
{
    struct launch_opts o;
    int close_after = (int)(INT_PTR)arg, code;
    o.wait = !close_after;
    o.skip_intro = -1;
    o.is319 = -1;
    code = launch_game(&o);
    PostMessageA(g_wnd, WM_APP_DONE, (WPARAM)code, (LPARAM)close_after);
    return 0;
}

static void on_play(void)
{
    HANDLE t;
    if (g_running || g_inline)
        return;
    save_fields();
    say("\n---- launch ----\n");
    g_running = 1;
    InvalidateRect(g_wnd, NULL, FALSE);
    t = CreateThread(NULL, 0, launch_thread, (LPVOID)(INT_PTR)g_fields[FI_CLOSE].on, 0, NULL);
    if (t) {
        CloseHandle(t);
    } else {
        g_running = 0;
        InvalidateRect(g_wnd, NULL, FALSE);
    }
}

static void open_path(const char *path)
{
    if ((INT_PTR)ShellExecuteA(g_wnd, "open", path, NULL, NULL, SW_SHOWNORMAL) <= 32)
        /* no association (common in a fresh Wine prefix): notepad / explorer are always there */
        ShellExecuteA(g_wnd, "open", GetFileAttributesA(path) & FILE_ATTRIBUTE_DIRECTORY ? "explorer.exe"
                                                                                          : "notepad.exe",
                      path, NULL, SW_SHOWNORMAL);
}

static void run_cmd(int cmd, int x)
{
    if (cmd == CMD_CLOSE) {
        PostMessageA(g_wnd, WM_CLOSE, 0, 0);
    } else if (cmd == CMD_MIN) {
        ShowWindow(g_wnd, SW_MINIMIZE);
    } else if (cmd == CMD_PROFILE) {
        if (!g_running && !g_inline)
            profile_menu();
    } else if (cmd == CMD_SEG) {
        int i;
        for (i = 0; i < g_nw; i++)
            if (g_w[i].cmd == CMD_SEG && !g_running) {
                g_is319 = x >= (g_w[i].r.left + g_w[i].r.right) / 2;
                save_fields();
                InvalidateRect(g_wnd, &g_w[i].r, FALSE);
            }
    } else if (cmd == CMD_PLAY) {
        on_play();
    } else if (cmd == CMD_SETTINGS) {
        set_view(VIEW_SETTINGS);
    } else if (cmd == CMD_BACK) {
        set_view(VIEW_MAIN);
    } else if (cmd == CMD_LOG) {
        g_show_log = !g_show_log;
        relayout();
    } else if (cmd == CMD_EDIT_INI) {
        save_fields();
        open_path(g_ini);
    } else if (cmd == CMD_OPEN_DIR) {
        open_path(g_dir);
    } else if (cmd >= CMD_BROWSE && cmd < CMD_BROWSE + NFIELDS) {
        on_browse(cmd - CMD_BROWSE);
    } else if (cmd >= CMD_CHECK && cmd < CMD_CHECK + NFIELDS) {
        g_fields[cmd - CMD_CHECK].on = !g_fields[cmd - CMD_CHECK].on;
        save_fields();
        InvalidateRect(g_wnd, NULL, FALSE);
    } else if (cmd >= CMD_FOCUS && cmd < CMD_FOCUS + NFIELDS) {
        SetFocus(g_fields[cmd - CMD_FOCUS].hwnd);
    }
}

static LRESULT CALLBACK wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_PAINT:
        paint(hwnd);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_NCHITTEST: {
        POINT p = {(short)LOWORD(lp), (short)HIWORD(lp)};
        ScreenToClient(hwnd, &p);
        if (p.y < S(44) && widget_at(p.x, p.y) < 0)
            return HTCAPTION; /* drag the window by its title area */
        return HTCLIENT;
    }
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            POINT p;
            int i;
            GetCursorPos(&p);
            ScreenToClient(hwnd, &p);
            i = widget_at(p.x, p.y);
            SetCursor(LoadCursor(NULL, i >= 0 && g_w[i].kind != W_FIELD ? IDC_HAND : IDC_ARROW));
            return TRUE;
        }
        break;
    case WM_MOUSEMOVE: {
        int i = widget_at((short)LOWORD(lp), (short)HIWORD(lp));
        if (!g_tracking) {
            TRACKMOUSEEVENT t = {sizeof t, TME_LEAVE, hwnd, 0};
            g_tracking = TrackMouseEvent(&t);
        }
        if (i != g_hot) {
            if (g_hot >= 0)
                InvalidateRect(hwnd, &g_w[g_hot].r, FALSE);
            g_hot = i;
            if (i >= 0)
                InvalidateRect(hwnd, &g_w[i].r, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        g_tracking = 0;
        if (g_hot >= 0)
            InvalidateRect(hwnd, &g_w[g_hot].r, FALSE);
        g_hot = -1;
        if (GetCapture() != hwnd) /* a press in progress keeps its button until the release */
            g_down = -1;
        return 0;
    case WM_LBUTTONDOWN:
        if (g_inline)
            inline_end(1);
        g_down = widget_at((short)LOWORD(lp), (short)HIWORD(lp));
        if (g_down >= 0) {
            SetCapture(hwnd);
            InvalidateRect(hwnd, &g_w[g_down].r, FALSE);
        }
        return 0;
    case WM_LBUTTONUP: {
        int x = (short)LOWORD(lp), i = widget_at(x, (short)HIWORD(lp)), d = g_down;
        ReleaseCapture();
        g_down = -1;
        if (d >= 0 && d < g_nw) {
            InvalidateRect(hwnd, &g_w[d].r, FALSE);
            if (i == d)
                run_cmd(g_w[d].cmd, x);
        }
        return 0;
    }
    case WM_COMMAND:
        if (LOWORD(wp) == IDOK) { /* Enter (IsDialogMessage) */
            if (g_inline)
                inline_end(1);
            else if (g_view == VIEW_MAIN)
                on_play();
            else
                set_view(VIEW_MAIN);
        } else if (LOWORD(wp) == IDCANCEL) { /* Esc */
            if (g_inline)
                inline_end(0);
            else if (g_view == VIEW_SETTINGS)
                set_view(VIEW_MAIN);
        } else if (HIWORD(wp) == EN_SETFOCUS || HIWORD(wp) == EN_KILLFOCUS) {
            int i;
            if (HIWORD(wp) == EN_KILLFOCUS && (HWND)lp == g_inline_edit && g_inline)
                inline_end(1);
            for (i = 0; i < g_nw; i++)
                if (g_w[i].kind == W_FIELD)
                    InvalidateRect(hwnd, &g_w[i].r, FALSE);
        }
        return 0;
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC:
        SetTextColor((HDC)wp, (HWND)lp == g_log ? C_LOG_TEXT : C_TEXT);
        SetBkColor((HDC)wp, C_FIELD);
        return (LRESULT)g_field_brush;
    case WM_ACTIVATE:
        /* back from editing r1-mod.ini by hand (or a cx_ command saving into it): show what is in the file now */
        if (LOWORD(wp) != WA_INACTIVE && !g_running && g_log) {
            FILETIME now = ini_time();
            if (CompareFileTime(&now, &g_ini_time)) {
                load_fields();
                say("r1-mod.ini changed outside the launcher; reloaded\n");
            }
        }
        break;
    case WM_APP_LOG:
        log_append((char *)lp, (int)wp);
        free((char *)lp);
        return 0;
    case WM_APP_DONE:
        g_running = 0;
        InvalidateRect(hwnd, NULL, FALSE);
        if ((int)wp == 0 && lp) {
            DestroyWindow(hwnd);
            return 0;
        }
        if ((int)wp != 0) {
            say("launch failed (see above)\n");
            if (!g_show_log) {
                g_show_log = 1;
                if (g_view == VIEW_MAIN)
                    relayout();
            }
        }
        load_fields(); /* the game may have saved settings (cx_ commands) */
        return 0;
    case WM_CLOSE:
        if (!g_running)
            save_fields();
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

/* Segoe UI for text; Bahnschrift (Windows 10+, close to the game's condensed headings) for the title and Play.
 * A face that is missing (Wine) falls back to the system sans. */
static HFONT make_font(int px, int weight, const char *face)
{
    return CreateFontA(-S(px), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                       CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, face);
}

static HWND make_edit(DWORD style)
{
    HWND e = CreateWindowExA(0, "EDIT", "", WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL | style, 0, 0, 10, 10, g_wnd, NULL,
                             GetModuleHandleA(NULL), NULL);
    SendMessageA(e, WM_SETFONT, (WPARAM)g_font, FALSE);
    SendMessageA(e, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
    return e;
}

int gui_run(void)
{
    WNDCLASSEXA wc;
    TEXTMETRICA tm;
    MSG m;
    HDC dc;
    int i, h;
    BOOL(WINAPI * dpi_aware)(void) =
        (BOOL(WINAPI *)(void))GetProcAddress(GetModuleHandleA("user32.dll"), "SetProcessDPIAware");

    if (dpi_aware)
        dpi_aware();
    OleInitialize(NULL); /* SHBrowseForFolder's new-style dialog */

    dc = GetDC(NULL);
    g_scale = GetDeviceCaps(dc, LOGPIXELSY) / 96.0;
    if (g_scale < 1.0)
        g_scale = 1.0;
    g_font = make_font(14, FW_NORMAL, "Segoe UI");
    g_font_small = make_font(12, FW_SEMIBOLD, "Segoe UI");
    g_font_log = make_font(12, FW_NORMAL, "Segoe UI");
    g_font_bold = make_font(19, FW_BOLD, "Bahnschrift");
    g_font_title = make_font(19, FW_BOLD, "Bahnschrift");
    SelectObject(dc, g_font);
    GetTextMetricsA(dc, &tm);
    g_font_h = tm.tmHeight + 1;
    ReleaseDC(NULL, dc);
    g_field_brush = CreateSolidBrush(C_FIELD);
    g_bg_brush = CreateSolidBrush(C_BG_BOTTOM);

    memset(&wc, 0, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = g_bg_brush;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.lpszClassName = "r1-mod-launcher";
    RegisterClassExA(&wc);

    g_width = S(WIN_W);
    g_wnd = CreateWindowExA(WS_EX_APPWINDOW, wc.lpszClassName, "r1-mod launcher",
                            WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN,
                            CW_USEDEFAULT, CW_USEDEFAULT, g_width, S(500), NULL, NULL, wc.hInstance, NULL);
    if (!g_wnd)
        return 1;
    { /* Windows 11 rounds the corners of a borderless window only when asked (DWMWA_WINDOW_CORNER_PREFERENCE) */
        HMODULE dwm = LoadLibraryA("dwmapi.dll");
        typedef HRESULT(WINAPI * set_attr_fn)(HWND, DWORD, const void *, DWORD);
        set_attr_fn set_attr = dwm ? (set_attr_fn)GetProcAddress(dwm, "DwmSetWindowAttribute") : NULL;
        int round = 2;
        if (set_attr)
            set_attr(g_wnd, 33, &round, sizeof round);
    }
    for (i = 0; i < NFIELDS; i++)
        if (g_fields[i].kind == F_TEXT)
            g_fields[i].hwnd = make_edit(0);
    SendMessageA(g_fields[FI_NAME].hwnd, EM_LIMITTEXT, 31, 0);
    g_inline_edit = make_edit(0);
    SendMessageA(g_inline_edit, EM_LIMITTEXT, PROFILE_NAME_MAX - 1, 0);
    g_log = CreateWindowExA(0, "EDIT", "", WS_CHILD | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL, 0, 0,
                            10, 10, g_wnd, NULL, wc.hInstance, NULL);
    SendMessageA(g_log, WM_SETFONT, (WPARAM)g_font_log, FALSE);
    SendMessageA(g_log, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(S(8), S(8)));
    SendMessageA(g_log, EM_SETLIMITTEXT, 0, 0);
    g_say_sink = sink;

    g_quiet = 1;
    write_default_ini();
    profile_save(); /* an install from before profiles gets profiles\default.ini */
    reload();
    say("r1-mod launcher %s\n", R1_VERSION_LONG);
    {
        char wine[64];
        if (wine_version(wine, sizeof wine))
            say("running under Wine %s; with start_backend off, a backend you run natively on Linux is used as is\n",
                wine);
    }
    say("settings: %s\n", g_ini);
    g_quiet = 0;

    h = layout();
    {
        RECT work;
        int x, y;
        SystemParametersInfoA(SPI_GETWORKAREA, 0, &work, 0);
        x = work.left + (work.right - work.left - S(WIN_W)) / 2;
        y = work.top + (work.bottom - work.top - S(h)) / 2;
        SetWindowPos(g_wnd, NULL, x, y, S(WIN_W), S(h), SWP_NOZORDER | SWP_NOACTIVATE);
    }
    ShowWindow(g_wnd, SW_SHOWDEFAULT); /* a shortcut's "Run: minimized" applies */
    UpdateWindow(g_wnd);
    while (GetMessageA(&m, NULL, 0, 0) > 0) {
        if (IsDialogMessageA(g_wnd, &m))
            continue;
        TranslateMessage(&m);
        DispatchMessageA(&m);
    }
    g_say_sink = NULL;
    OleUninitialize();
    return 0;
}
