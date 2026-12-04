/* The launcher window: a compact dark launcher (profile, player name, Play) with the game, backend, localization,
 * and appearance settings on a second "Settings" view and the launch log folded away under the status line.
 *
 * Everything is drawn with plain GDI on one borderless window; the only child controls are single-line EDITs for
 * text (coloured through WM_CTLCOLOREDIT) and the read-only log. No WebView, .NET, GDI+ or DWM dependency (the
 * Windows 11 rounded corners are asked for when dwmapi has them), so it looks the same under Wine and Proton. */
#include "launcher.h"
#include "skin.h"
#include "version.h"
#include "cfgpath.h"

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

/* ---- palettes ----
 * "plain" (the default) follows site/css/tokens.css: matte charcoal surfaces (#0d0d11 / #111115 / #19191d), a 1px
 * hairline border, the CoDOL electric blue (#2f80ff) as the only accent, white / #c9d0da / #8f98a6 type, and the
 * web's flat 2-4px corners. The primary button is #1b6fe0 so white text still reaches 4.5:1 (the site's #2f80ff
 * fill is 3.7:1); the hue stays r1xo blue.
 * "anon" is the optional skin (skin.c + skins\anon\*.bmp): a light green panel, the profile's pony in the left
 * column, and one character beside the launcher's controls. Every text pair is >= 4.5:1 and every edge / focus
 * ring >= 3:1 (tools/assets/contrast.py checks both palettes). */
struct palette {
    COLORREF bg_top, bg_bottom, border, panel, panel_line, stripe, field, field_line, field_hot, focus, select,
        select_line, check, text, caption, dim, faint, log_text, primary_top, primary_bottom, primary_hot_top,
        primary_hot_bottom, primary_down_top, primary_down_bottom, primary_off_top, primary_off_bottom, primary_frame,
        grey_top, grey_bottom, grey_hot_top, grey_hot_bottom, grey_line, close_hot, title_hot, check_text, grey_edge,
        grey_hot_edge, primary_edge, primary_hot_edge, primary_off_edge, primary_text, check_mark;
};
#define PAL(...) {__VA_ARGS__}
#define H(v) RGB(((v) >> 16) & 255, ((v) >> 8) & 255, (v) & 255)
static const struct palette PAL_PLAIN = PAL(
    H(0x0d0d11), H(0x111115), H(0x5e5e6b), H(0x19191d), H(0x26262b), H(0x2f80ff), H(0x0f1014), H(0x666673),
    H(0x8a8a97), H(0x2f80ff), H(0x232a3a), H(0x2f80ff), H(0x1b6fe0), H(0xffffff), H(0x8f98a6), H(0x8f98a6),
    H(0x7a8390), H(0xc9d0da), H(0x1b6fe0), H(0x1b6fe0), H(0x2470e8), H(0x2470e8), H(0x1556b8), H(0x1556b8),
    H(0x1b1b20), H(0x1b1b20), H(0x2f80ff), H(0x16161b), H(0x16161b), H(0x232329), H(0x232329), H(0x666673),
    H(0x2f2f36), H(0x222226), H(0xc9d0da), H(0x8a8a97), H(0xffffff), H(0x2f80ff), H(0x2470e8), H(0x666673),
    H(0xffffff), H(0xffffff));
/* the skin's palette: every text / background pair is >= 4.5:1 and every edge / focus ring >= 3:1 against what it sits
 * on (tools/assets/contrast.py checks the pairs) */
static const struct palette PAL_ANON = PAL(
    H(0xe3f6dc), H(0xbee5b4), H(0x2e7d32), H(0xffffff), H(0x2e7d32), H(0x1b7a22), H(0xffffff), H(0x2e7d32),
    H(0x14501a), H(0x007a1a), H(0xc8f0c4), H(0x14501a), H(0x1b7a22), H(0x0b2410), H(0x1b5e20), H(0x2f4f33),
    H(0x44624a), H(0x0b2410), H(0x1a7c26), H(0x1a7c26), H(0x14661f), H(0x14661f), H(0x0c4d14), H(0x0c4d14),
    H(0xdde8db), H(0xcfdecb), H(0x083d0f), H(0xe9f5e5), H(0xe9f5e5), H(0xf4fbf1), H(0xf4fbf1), H(0x2e7d32),
    H(0xbfe6b8), H(0xd8efd3), H(0x0b2410), H(0xffffff), H(0xffffff), H(0x4fb05c), H(0x6fc87a), H(0xffffff),
    H(0xffffff), H(0xffffff));
enum { THEME_DEFAULT, THEME_ANON, N_THEMES };
static const struct palette *const THEME_PALS[N_THEMES] = {&PAL_PLAIN, &PAL_ANON};
static const char *const THEME_KEYS[N_THEMES] = {"default", "anon"};
static const char *const THEME_LABELS[N_THEMES] = {"Default", "Anon"};
static const struct palette *g_pal = &PAL_PLAIN;
#define C_BG_TOP (g_pal->bg_top)
#define C_BG_BOTTOM (g_pal->bg_bottom)
#define C_BORDER (g_pal->border)
#define C_PANEL (g_pal->panel)
#define C_PANEL_LINE (g_pal->panel_line)
#define C_STRIPE (g_pal->stripe)
#define C_FIELD (g_pal->field)
#define C_FIELD_LINE (g_pal->field_line)
#define C_FIELD_HOT (g_pal->field_hot)
#define C_FOCUS (g_pal->focus)
#define C_SELECT (g_pal->select)
#define C_SELECT_LINE (g_pal->select_line)
#define C_CHECK (g_pal->check)
#define C_TEXT (g_pal->text)
#define C_CAPTION (g_pal->caption)
#define C_DIM (g_pal->dim)
#define C_FAINT (g_pal->faint)
#define C_LOG_TEXT (g_pal->log_text)
#define C_PRIMARY_TOP (g_pal->primary_top)
#define C_PRIMARY_BOTTOM (g_pal->primary_bottom)
#define C_PRIMARY_HOT_TOP (g_pal->primary_hot_top)
#define C_PRIMARY_HOT_BOTTOM (g_pal->primary_hot_bottom)
#define C_PRIMARY_DOWN_TOP (g_pal->primary_down_top)
#define C_PRIMARY_DOWN_BOTTOM (g_pal->primary_down_bottom)
#define C_PRIMARY_OFF_TOP (g_pal->primary_off_top)
#define C_PRIMARY_OFF_BOTTOM (g_pal->primary_off_bottom)
#define C_PRIMARY_FRAME (g_pal->primary_frame)
#define C_GREY_TOP (g_pal->grey_top)
#define C_GREY_BOTTOM (g_pal->grey_bottom)
#define C_GREY_HOT_TOP (g_pal->grey_hot_top)
#define C_GREY_HOT_BOTTOM (g_pal->grey_hot_bottom)
#define C_GREY_LINE (g_pal->grey_line)
#define C_CLOSE_HOT (g_pal->close_hot)
#define C_TITLE_HOT (g_pal->title_hot)
#define C_CHECK_TEXT (g_pal->check_text)
#define C_GREY_EDGE (g_pal->grey_edge)
#define C_GREY_HOT_EDGE (g_pal->grey_hot_edge)
#define C_PRIMARY_EDGE (g_pal->primary_edge)
#define C_PRIMARY_HOT_EDGE (g_pal->primary_hot_edge)
#define C_PRIMARY_OFF_EDGE (g_pal->primary_off_edge)
#define C_PRIMARY_TEXT (g_pal->primary_text)
#define C_CHECK_MARK (g_pal->check_mark)

enum { VIEW_MAIN, VIEW_SETTINGS };
enum { F_TEXT, F_CHECK };
enum { B_NONE, B_DIR, B_EXE, B_TXT };

struct field {
    const char *section, *key, *def, *label;
    int kind, browse;
    int dir_field; /* B_EXE: the folder field the exe is looked up in (-1: none) */
    int view;
    HWND hwnd; /* F_TEXT */
    int on;    /* F_CHECK */
};

enum {
    FI_NAME, FI_DIR319, FI_EXE319, FI_ARGS319, FI_SERVER319, FI_BACKEND,
    FI_SKIP_INTRO, FI_CLOSE, FI_START_BACKEND, FI_ENGLISH, FI_LOCFILES, NFIELDS
};

static struct field g_fields[NFIELDS] = {
    {SECTION, "name", "player", "Player name", F_TEXT, B_NONE, -1, VIEW_MAIN},
    {SECTION, "game_dir_319", "", "Folder", F_TEXT, B_DIR, -1, VIEW_SETTINGS},
    {SECTION, "game_exe_319", "codoMP_client_shipRetail.exe", "Executable", F_TEXT, B_EXE, FI_DIR319, VIEW_SETTINGS},
    {SECTION, "extra_args_319", "", "Arguments", F_TEXT, B_NONE, -1, VIEW_SETTINGS},
    /* auto = custom games start a server of their own (backend custom_server.py); ip:port = a dedicated server */
    {SECTION, "game_server_319", "auto", "Match server", F_TEXT, B_NONE, -1, VIEW_SETTINGS},
    {SECTION, "backend_dir", "", "Folder", F_TEXT, B_DIR, -1, VIEW_SETTINGS},
    {SECTION, "skip_intro", "1", "Skip intro videos", F_CHECK, B_NONE, -1, VIEW_MAIN},
    {LAUNCHER_SECTION, "close_on_launch", "0", "Close after launch", F_CHECK, B_NONE, -1, VIEW_MAIN},
    {SECTION, "start_backend", "1", "Start the local backend", F_CHECK, B_NONE, -1, VIEW_SETTINGS},
    /* r1_english.txt and the localization= files over the game's Chinese text (component\localize.c; cx_loc on|off) */
    {SECTION, "english", "1", "Custom text", F_CHECK, B_NONE, -1, VIEW_SETTINGS},
    /* more KEY<TAB>text files or folders, ';' between them, read after r1_english.txt (cx_loc files) */
    {SECTION, "localization", "custom_localization.txt", "Text files", F_TEXT, B_TXT, -1, VIEW_SETTINGS},
};

#define SIDE_W 230
#define HEADER_H 52
#define N_CHARS 5
static int g_side, g_theme, g_pony; /* column width; THEME_*; non-default skin theme on */
static struct sprite g_char, g_char_fit, g_avatar, g_avatar_fit, g_logo, g_logo_fit;
static int g_fit_w, g_fit_h, g_av_w, g_av_h, g_lg_w, g_lg_h;
static const char *const CHAR_FILES[N_CHARS] = {"char_sit", "char_bust", "char_point", "char_shrug", "char_stand"};
static const struct sprite *fit_sprite(const struct sprite *src, struct sprite *cache, int *cw, int *ch, int maxw, int maxh);

/* ---- widgets: everything drawn and clicked on the window itself ---- */
enum {
    W_TITLE, W_CAPTION, W_SECTION, W_LABEL, W_FIELD, W_DROPDOWN, W_LANG, W_THEME, W_CHOICE, W_CHECK, W_BUTTON, W_PRIMARY,
    W_BACK, W_TITLEBTN, W_LINK, W_STATUS, W_DIMTEXT
};
enum {
    CMD_NONE, CMD_CLOSE, CMD_MIN, CMD_PROFILE, CMD_LANG, CMD_THEME, CMD_PLAY, CMD_SETTINGS, CMD_BACK, CMD_LOG,
    CMD_EDIT_INI, CMD_OPEN_DIR, CMD_VIDEO_RES, CMD_VIDEO_MODE, CMD_VIDEO_REFRESH, CMD_FOCUS = 100, CMD_CHECK = 200,
    CMD_BROWSE = 300
};
enum {
    MENU_PROFILE = 1000, MENU_NEW = 1900, MENU_RENAME, MENU_DELETE,
    MENU_LANG_ORIG = 2000, MENU_LANG_EN, MENU_LANG_CUSTOM, MENU_LANG_PACK = 2100,
    MENU_VIDEO_GAME = 3000, MENU_VIDEO_DESKTOP, MENU_VIDEO_MODE = 3100, MENU_VIDEO_REFRESH_GAME = 3200,
    MENU_VIDEO_REFRESH = 3210, MENU_VIDEO_WINDOW_GAME = 3400, MENU_VIDEO_WINDOW = 3410
};

/* video settings: empty keeps the value the game's own settings have. Applied as +set r_mode / r_displayMode /
 * r_displayRefresh at launch (main.c); the 3.19 renderer registers all three at start-up (0xBE4370). */
#define VIDEO_RES_MAX 32
#define VIDEO_REFRESH_MAX 16
static char g_resolution[VIDEO_RES_MAX];
static char g_refresh[VIDEO_REFRESH_MAX];
static int g_window_mode; /* 0 game, 1 fullscreen, 2 borderless, 3 windowed */
static const char *const WINDOW_MODE_KEYS[] = {"", "fullscreen", "borderless", "windowed"};
static const char *const WINDOW_MODE_LABELS[] = {"Game", "Fullscreen", "Borderless", "Windowed"};
#define N_WINDOW_MODES ((int)(sizeof WINDOW_MODE_KEYS / sizeof WINDOW_MODE_KEYS[0]))

struct widget {
    int kind, cmd;
    RECT r;
    const char *text;
    int field;
    int anim; /* hover fade, 0..255 */
};

static struct widget g_w[64];
static int g_nw, g_hot = -1, g_down = -1, g_tracking, g_hover_seg = -1;
static int g_view = VIEW_MAIN, g_show_log, g_running, g_width;
static int g_inline; /* 0, MENU_NEW or MENU_RENAME: the profile name is being typed */
static HWND g_wnd, g_log, g_inline_edit;
static HFONT g_font_semi, g_font_mono, g_font_mono_logo, g_font_mark, g_font, g_font_small, g_font_title, g_font_log,
    g_font_eyebrow;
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
    char v[1024];
    int i;
    for (i = 0; i < NFIELDS; i++) {
        struct field *f = &g_fields[i];
        GetPrivateProfileStringA(f->section, f->key, f->def, v, sizeof v, g_ini);
        if (f->kind == F_TEXT)
            SetWindowTextA(f->hwnd, v);
        else
            f->on = atoi(v) != 0;
    }
    GetPrivateProfileStringA(SECTION, "video_resolution", "", g_resolution, sizeof g_resolution, g_ini);
    GetPrivateProfileStringA(SECTION, "video_refresh", "", g_refresh, sizeof g_refresh, g_ini);
    {
        char mode[32];
        int i;
        GetPrivateProfileStringA(SECTION, "video_window_mode", "", mode, sizeof mode, g_ini);
        g_window_mode = 0;
        for (i = 1; i < N_WINDOW_MODES; i++)
            if (!_stricmp(mode, WINDOW_MODE_KEYS[i]))
                g_window_mode = i;
    }
    g_ini_time = ini_time();
    InvalidateRect(g_wnd, NULL, FALSE);
}

static void save_video_key(const char *key, const char *want)
{
    char have[VIDEO_RES_MAX];
    GetPrivateProfileStringA(SECTION, key, "", have, sizeof have, g_ini);
    if (strcmp(want, have))
        WritePrivateProfileStringA(SECTION, key, want, g_ini);
}

/* only keys whose value changed are written, so the comments and layout of r1-mod.ini stay as they are */
static void save_fields(void)
{
    char want[1024], have[1024];
    int i;
    save_video_key("video_resolution", g_resolution);
    save_video_key("video_refresh", g_refresh);
    save_video_key("video_window_mode", WINDOW_MODE_KEYS[g_window_mode]);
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
    profile_save();
    g_ini_time = ini_time();
}

static void reload(void)
{
    g_profile_count = profile_list(g_profile_names, PROFILE_MAX);
    load_fields();
}

/* ---- drawing ---- */

/* rounded frame and fill with custom corner diameter */
static void box_r(HDC dc, const RECT *r, COLORREF fill_c, COLORREF line_c, int radius)
{
    HPEN pen = CreatePen(PS_SOLID, 1, line_c);
    HBRUSH b = CreateSolidBrush(fill_c);
    HGDIOBJ op = SelectObject(dc, pen), ob = SelectObject(dc, b);
    RoundRect(dc, r->left, r->top, r->right, r->bottom, radius, radius);
    SelectObject(dc, op);
    SelectObject(dc, ob);
    DeleteObject(pen);
    DeleteObject(b);
}

static void box(HDC dc, const RECT *r, COLORREF fill_c, COLORREF line_c)
{
    box_r(dc, r, fill_c, line_c, S(4));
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

/* the site's flat buttons: one solid fill, a 1px border, a 2px corner. The palette still carries top/bottom
 * variants for hover and press; only the top one is used so the surface stays flat like site/css/components.css. */
static void bevel(HDC dc, const RECT *r, COLORREF top, COLORREF bottom, COLORREF frame, COLORREF highlight)
{
    (void)bottom, (void)highlight;
    box_r(dc, r, top, frame, S(2));
}

static int field_focused(int fi)
{
    return fi >= 0 && g_fields[fi].kind == F_TEXT && GetFocus() == g_fields[fi].hwnd;
}

static COLORREF lerp_c(COLORREF a, COLORREF b, int t)
{
    return RGB(GetRValue(a) + (GetRValue(b) - GetRValue(a)) * t / 255, GetGValue(a) + (GetGValue(b) - GetGValue(a)) * t / 255,
               GetBValue(a) + (GetBValue(b) - GetBValue(a)) * t / 255);
}

/* a soft focus ring: two faint outlines just outside the box, fading into the panel */
static void glow_ring(HDC dc, const RECT *r, COLORREF c)
{
    int k;
    for (k = 1; k <= 2; k++) {
        HPEN pen = CreatePen(PS_SOLID, 1, lerp_c(c, C_PANEL, k == 1 ? 120 : 200));
        HGDIOBJ op = SelectObject(dc, pen), ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
        RoundRect(dc, r->left - k, r->top - k, r->right + k, r->bottom + k, S(4) + 2 * k, S(4) + 2 * k);
        SelectObject(dc, op);
        SelectObject(dc, ob);
        DeleteObject(pen);
    }
}

/* a faint drop shadow under the panel: stacked translucent black sheets, outside the panel only */
static void panel_shadow(HDC dc, const RECT *panel)
{
    int i, a = GetRValue(C_PANEL) < 128 ? 26 : 9;
    SaveDC(dc);
    ExcludeClipRect(dc, panel->left, panel->top, panel->right, panel->bottom);
    for (i = 7; i >= 1; i--) {
        RECT q = *panel;
        OffsetRect(&q, 0, S(3));
        InflateRect(&q, S(i), S(i));
        blend_rect(dc, &q, RGB(0, 0, 0), a);
    }
    RestoreDC(dc, -1);
}

static void lang_current_label(char *out, size_t n);

static void choice_label(int cmd, char *out, size_t n)
{
    if (cmd == CMD_VIDEO_RES)
        _snprintf(out, n, "%s", g_resolution[0] ? g_resolution : "Default");
    else if (cmd == CMD_VIDEO_MODE)
        _snprintf(out, n, "%s", WINDOW_MODE_LABELS[g_window_mode]);
    else if (cmd == CMD_VIDEO_REFRESH) {
        if (g_refresh[0])
            _snprintf(out, n, "%s Hz", g_refresh);
        else
            _snprintf(out, n, "%s", "Default");
    }
    else
        _snprintf(out, n, "%s", "Game default");
    out[n - 1] = 0;
}

static void draw_widget(HDC dc, int i)
{
    struct widget *w = &g_w[i];
    RECT r = w->r;
    int hot = i == g_hot && w->cmd != CMD_NONE, down = hot && i == g_down;
    int disabled = g_running && (w->cmd == CMD_PLAY || w->cmd == CMD_PROFILE || w->cmd == CMD_VIDEO_RES ||
                                 w->cmd == CMD_VIDEO_MODE || w->cmd == CMD_VIDEO_REFRESH);

    switch (w->kind) {
    case W_TITLE: {
        RECT t = r;
        char sub[128];
        if (g_side && g_avatar.bmp) {
            int sz = S(30);
            const struct sprite *av = fit_sprite(&g_avatar, &g_avatar_fit, &g_av_w, &g_av_h, sz, sz);
            if (av)
                sprite_draw(dc, av, r.left, r.top + (r.bottom - r.top - av->h) / 2, 255);
            t.left += sz + S(9);
        } else {
            /* the site's wordmark (branding/r1xo/logo.bmp: white R X O, electric-blue 1), never stretched */
            const struct sprite *lg = fit_sprite(&g_logo, &g_logo_fit, &g_lg_w, &g_lg_h, S(1000), S(22));
            if (lg) {
                sprite_draw(dc, lg, r.left, r.top + (r.bottom - r.top - lg->h) / 2, 255);
                t.left += lg->w + S(12);
            } else {
                /* no resource (a hand-built exe): draw R1XO with the 1 in brand blue */
                RECT q = t;
                SIZE sz;
                const char *parts[3] = {"R", "1", "XO"};
                int k;
                for (k = 0; k < 3; k++) {
                    SelectObject(dc, g_font_title);
                    GetTextExtentPoint32A(dc, parts[k], (int)strlen(parts[k]), &sz);
                    q.right = q.left + sz.cx + S(2);
                    text(dc, g_font_title, k == 1 ? C_STRIPE : C_TEXT, q, parts[k], DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                    q.left += sz.cx;
                }
                t.left = q.left + S(12);
            }
        }
        if (g_pony) {
            SIZE lw;
            SelectObject(dc, g_font_mono_logo);
            GetTextExtentPoint32A(dc, BRAND_NAME_UPPER, (int)strlen(BRAND_NAME_UPPER), &lw);
            text(dc, g_font_mono_logo, C_TEXT, t, BRAND_NAME_UPPER, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            t.left += lw.cx + S(12);
            _snprintf(sub, sizeof sub, "anon // %s", R1_VERSION);
            sub[sizeof sub - 1] = 0;
            text(dc, g_font_mono, C_FAINT, t, sub, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        } else {
            /* version over the game build, like the identity card in the reference launcher */
            RECT vt = {t.left, r.top + S(8), r.right, r.top + S(27)};
            RECT bt = {t.left, r.top + S(26), r.right, r.top + S(45)};
            text(dc, g_font_eyebrow, C_TEXT, vt, R1_VERSION, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            text(dc, g_font_eyebrow, C_FAINT, bt, "build 1649370", DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        }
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
        text(dc, g_pony ? g_font_mono : g_font_eyebrow, C_CAPTION, r, w->text, DT_LEFT | DT_BOTTOM | DT_SINGLELINE);
        break;
    case W_SECTION: {
        HFONT sf = g_pony ? g_font_mono : g_font_eyebrow;
        SIZE sz;
        SelectObject(dc, sf);
        GetTextExtentPoint32A(dc, w->text, (int)strlen(w->text), &sz);
        text(dc, sf, C_STRIPE, r, w->text, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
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
        box(dc, &r, C_FIELD, field_focused(w->field) ? C_FOCUS : lerp_c(C_FIELD_LINE, C_FIELD_HOT, w->anim));
        if (field_focused(w->field))
            glow_ring(dc, &r, C_FOCUS);
        break;
    case W_DROPDOWN: {
        char active[PROFILE_NAME_MAX];
        RECT t = r;
        box(dc, &r, C_FIELD, g_inline ? C_FOCUS : disabled ? C_FIELD_LINE : lerp_c(C_FIELD_LINE, C_FIELD_HOT, w->anim));
        if (g_inline)
            glow_ring(dc, &r, C_FOCUS);
        if (!g_inline) {
            profile_active(active, sizeof active);
            t.left += S(12);
            t.right -= S(32);
            text(dc, g_font, disabled ? C_DIM : C_TEXT, t, active, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            chevron(dc, disabled ? C_CAPTION : lerp_c(C_CAPTION, C_FOCUS, w->anim), r.right - S(18), (r.top + r.bottom) / 2, S(4), 1);
        }
        break;
    }
    case W_LANG: {
        char label[64];
        RECT t = r;
        box(dc, &r, C_FIELD, lerp_c(C_FIELD_LINE, C_FIELD_HOT, w->anim));
        lang_current_label(label, sizeof label);
        t.left += S(12);
        t.right -= S(32);
        text(dc, g_font, C_TEXT, t, label, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        chevron(dc, lerp_c(C_CAPTION, C_FOCUS, w->anim), r.right - S(18), (r.top + r.bottom) / 2, S(4), 1);
        break;
    }
    case W_CHOICE: {
        char label[64];
        RECT t = r;
        box(dc, &r, C_FIELD, disabled ? C_FIELD_LINE : lerp_c(C_FIELD_LINE, C_FIELD_HOT, w->anim));
        choice_label(w->cmd, label, sizeof label);
        t.left += S(12);
        t.right -= S(28);
        text(dc, g_font, disabled ? C_DIM : C_TEXT, t, label, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        chevron(dc, disabled ? C_CAPTION : lerp_c(C_CAPTION, C_FOCUS, w->anim), r.right - S(16),
                (r.top + r.bottom) / 2, S(4), 1);
        break;
    }
    case W_THEME: {
        int s, inset = S(3), total = r.right - r.left;
        box(dc, &r, C_FIELD, lerp_c(C_FIELD_LINE, C_FIELD_HOT, w->anim));
        for (s = 0; s < N_THEMES; s++) {
            RECT seg = r;
            int active = s == g_theme;
            int seg_hot = hot && g_hover_seg == s;
            seg.left = r.left + total * s / N_THEMES;
            seg.right = r.left + total * (s + 1) / N_THEMES;
            InflateRect(&seg, -inset, -inset);
            if (active)
                box_r(dc, &seg, C_SELECT, C_SELECT_LINE, S(3));
            else if (seg_hot)
                box_r(dc, &seg, lerp_c(C_FIELD, C_TITLE_HOT, 160), C_FIELD, S(3));
            text(dc, active ? g_font_semi : g_font, active ? C_TEXT : seg_hot ? C_CHECK_TEXT : C_DIM, seg,
                 THEME_LABELS[s], DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        break;
    }
    case W_CHECK: {
        int on = g_fields[w->field].on, size = S(16);
        RECT b = {r.left, (r.top + r.bottom - size) / 2, r.left + size, (r.top + r.bottom + size) / 2}, t = r;
        box_r(dc, &b, on ? C_CHECK : C_FIELD, on ? C_FOCUS : lerp_c(C_PANEL_LINE, C_FIELD_HOT, w->anim), S(2));
        if (on) {
            HPEN p = CreatePen(PS_SOLID, S(2), C_CHECK_MARK);
            HGDIOBJ op = SelectObject(dc, p);
            POINT pts[3] = {{b.left + S(3), b.top + S(8)}, {b.left + S(6), b.top + S(11)}, {b.left + S(12), b.top + S(4)}};
            Polyline(dc, pts, 3);
            SelectObject(dc, op);
            DeleteObject(p);
        }
        t.left += size + S(9);
        text(dc, g_font, lerp_c(C_CHECK_TEXT, C_TEXT, w->anim), t, w->text, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        break;
    }
    case W_BUTTON:
    case W_BACK: {
        RECT t = r;
        if (down)
            bevel(dc, &r, C_GREY_BOTTOM, C_GREY_TOP, C_GREY_LINE, C_GREY_BOTTOM);
        else
            bevel(dc, &r, lerp_c(C_GREY_TOP, C_GREY_HOT_TOP, w->anim), lerp_c(C_GREY_BOTTOM, C_GREY_HOT_BOTTOM, w->anim),
                  C_GREY_LINE, C_GREY_EDGE);
        if (w->kind == W_BACK) {
            chevron(dc, C_TEXT, r.left + S(16), (r.top + r.bottom) / 2, S(4), 0);
            t.left += S(14);
        }
        text(dc, g_font, C_TEXT, t, w->text, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        break;
    }
    case W_PRIMARY:
        if (disabled)
            bevel(dc, &r, C_PRIMARY_OFF_TOP, C_PRIMARY_OFF_BOTTOM, C_PRIMARY_FRAME, C_PRIMARY_OFF_EDGE);
        else if (down)
            bevel(dc, &r, C_PRIMARY_DOWN_TOP, C_PRIMARY_DOWN_BOTTOM, C_PRIMARY_FRAME, C_PRIMARY_DOWN_TOP);
        else
            bevel(dc, &r, lerp_c(C_PRIMARY_TOP, C_PRIMARY_HOT_TOP, w->anim),
                  lerp_c(C_PRIMARY_BOTTOM, C_PRIMARY_HOT_BOTTOM, w->anim), C_PRIMARY_FRAME, C_PRIMARY_EDGE);
        text(dc, g_font_semi, disabled ? C_DIM : C_PRIMARY_TEXT, r,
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
        text(dc, g_font_small, lerp_c(C_CAPTION, C_FOCUS, w->anim), r, g_show_log ? "Hide log" : "Show log",
             DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        break;
    }
}

/* the backdrop: charcoal gradient, then the slate panel the content sits on, with the game's blue stripe along its
 * top edge and a corner triangle at its bottom left */
/* a sprite fitted inside w x h (logical px scaled by g_scale), kept as a pre-scaled copy so it is never stretched */
static const struct sprite *fit_sprite(const struct sprite *src, struct sprite *cache, int *cw, int *ch, int maxw, int maxh)
{
    int w = maxw, h;
    if (!src->bmp)
        return NULL;
    h = (int)((double)src->h * w / src->w);
    if (h > maxh) {
        h = maxh;
        w = (int)((double)src->w * h / src->h);
    }
    if (w < 1 || h < 1)
        return NULL;
    if (*cw != w || *ch != h) {
        sprite_free(cache);
        if (!sprite_scaled(cache, src, w, h))
            return NULL;
        *cw = w, *ch = h;
    }
    return cache;
}

/* the anon backdrop: light green gradient, the profile's cutie mark faint in the left column, the character fitted
 * inside that column (never past the window edge), then the white panel */
static void draw_backdrop_pony(HDC dc, const RECT *rc)
{
    RECT panel = {rc->left + S(g_side - 14), rc->top + S(HEADER_H + 4), rc->right - S(12), rc->bottom - S(12)};
    const struct sprite *sp;
    gradient(dc, rc, C_BG_TOP, C_BG_BOTTOM);
    {   /* her cutie mark, very faint, high in the left column */
        RECT q = {rc->left, rc->top + S(HEADER_H + 8), rc->left + S(g_side), rc->top + S(HEADER_H + 260)};
        text(dc, g_font_mark, C_BG_BOTTOM, q, "?", DT_CENTER | DT_TOP | DT_SINGLELINE);
    }
    sp = fit_sprite(&g_char, &g_char_fit, &g_fit_w, &g_fit_h, S(g_side - 26),
                    rc->bottom - S(HEADER_H + 16) - S(12));
    if (sp)
        sprite_draw(dc, sp, rc->left + S(12), rc->bottom - S(12) - sp->h, 255);
    panel_shadow(dc, &panel);
    box_r(dc, &panel, C_PANEL, C_BORDER, S(6)); /* the white sheet, fully opaque so the art stays in its column */
    line(dc, C_PANEL_LINE, 1, rc->left, S(HEADER_H), rc->right, S(HEADER_H));
}

/* the main backdrop: the site's matte charcoal, a hairline header, and the content card on #19191d */
static void draw_backdrop(HDC dc, const RECT *rc)
{
    RECT panel = {rc->left + S(10), rc->top + S(HEADER_H + 4), rc->right - S(10), rc->bottom - S(10)};
    RECT head = {rc->left, rc->top, rc->right, rc->top + S(HEADER_H)};
    gradient(dc, rc, C_BG_TOP, C_BG_BOTTOM);
    fill(dc, &head, C_BG_TOP);
    line(dc, C_PANEL_LINE, 1, rc->left, S(HEADER_H) - 1, rc->right, S(HEADER_H) - 1);
    panel_shadow(dc, &panel);
    box(dc, &panel, C_PANEL, C_BORDER);
    {
        HBRUSH b = CreateSolidBrush(C_BORDER);
        FrameRect(dc, rc, b);
        DeleteObject(b);
    }
}

static void paint_dc(HWND hwnd, HDC dc)
{
    RECT rc;
    HDC mem;
    HBITMAP bmp;
    HGDIOBJ old;
    int i;
    GetClientRect(hwnd, &rc);
    mem = CreateCompatibleDC(dc);
    bmp = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
    old = SelectObject(mem, bmp);
    SetBkMode(mem, TRANSPARENT);
    if (g_side)
        draw_backdrop_pony(mem, &rc);
    else
        draw_backdrop(mem, &rc);
    for (i = 0; i < g_nw; i++)
        draw_widget(mem, i);
    BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
}

static void paint(HWND hwnd)
{
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd, &ps);
    paint_dc(hwnd, dc);
    EndPaint(hwnd, &ps);
}

/* ---- anon skin ----
 * g_side is the width (logical px) of the character column left of the panel; 0 in the default theme. The pictures
 * live in skins/anon/ next to the exe; if they are missing the theme is just the green palette. */

static void skin_unload(void)
{
    sprite_free(&g_char), sprite_free(&g_char_fit), sprite_free(&g_avatar), sprite_free(&g_avatar_fit);
    g_fit_w = g_fit_h = g_av_w = g_av_h = 0;
}

/* Load loose skins/<skin>/<file>.bmp if present on disk, else fall back to the embedded RCDATA resource in r1xo.exe. */
static int skin_sprite_load(struct sprite *s, const char *skin_dir, const char *file)
{
    char path[MAX_PATH + 64], res[64], *p;
    _snprintf(path, sizeof path, "%sskins/%s/%s.bmp", g_dir, skin_dir, file);
    path[sizeof path - 1] = 0;
    if (sprite_load(s, path))
        return 1;
    _snprintf(res, sizeof res, "SKIN_%s_%s", skin_dir, file);
    res[sizeof res - 1] = 0;
    for (p = res; *p; p++)
        if (*p >= 'a' && *p <= 'z')
            *p = (char)(*p - 'a' + 'A');
    return sprite_load_res(s, res);
}

/* the profile name picks the character, so each profile has its own anon (the first, "default", sits) */
static void skin_pick(void)
{
    char name[PROFILE_NAME_MAX];
    unsigned h = 5381;
    const char *c;
    profile_active(name, sizeof name);
    for (c = name; *c; c++)
        h = h * 33 + (unsigned char)*c;
    if (!_stricmp(name, "default"))
        h = 0;
    sprite_free(&g_char), sprite_free(&g_char_fit);
    g_fit_w = g_fit_h = 0;
    skin_sprite_load(&g_char, "anon", CHAR_FILES[h % N_CHARS]);
}

static void skin_load_all(void)
{
    skin_unload();
    if (g_theme != THEME_ANON)
        return; /* the default theme has no sprites */
    skin_sprite_load(&g_avatar, "anon", "avatar");
    skin_pick();
    if (!g_char.bmp)
        say("skin: pictures not found in %sskins/anon/ or embedded resources (the palette is used alone)%c", g_dir, 10);
}

/* ---- window / taskbar icon: the avatar when the anon skin has one, else a small "R1" tile in the palette ---- */
static HICON g_icon_big, g_icon_small;

static HICON icon_from_sprite(const struct sprite *src, int size)
{
    struct sprite sc;
    ICONINFO ii;
    unsigned char zero[512];
    HICON ic = NULL;
    memset(zero, 0, sizeof zero);
    if (!src->bmp || size > 64 || !sprite_scaled(&sc, src, size, size))
        return NULL;
    ii.fIcon = TRUE, ii.xHotspot = ii.yHotspot = 0;
    ii.hbmColor = sc.bmp;
    ii.hbmMask = CreateBitmap(size, size, 1, 1, zero);
    if (ii.hbmMask) {
        ic = CreateIconIndirect(&ii);
        DeleteObject(ii.hbmMask);
    }
    sprite_free(&sc);
    return ic;
}

static HICON icon_from_text(int size)
{
    HDC sdc = GetDC(NULL), mdc = CreateCompatibleDC(sdc);
    HBITMAP col = CreateCompatibleBitmap(sdc, size, size), mask = CreateBitmap(size, size, 1, 1, NULL);
    RECT rc = {0, 0, size, size};
    HICON ic = NULL;
    HFONT f = CreateFontA(-size * 11 / 20, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                          CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, "Segoe UI");
    if (col && mask) {
        ICONINFO ii;
        HGDIOBJ old = SelectObject(mdc, col), of;
        gradient(mdc, &rc, C_PRIMARY_TOP, C_PRIMARY_BOTTOM);
        SetBkMode(mdc, TRANSPARENT);
        SetTextColor(mdc, C_PRIMARY_TEXT);
        of = SelectObject(mdc, f);
        DrawTextA(mdc, BRAND_NAME_UPPER, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(mdc, of);
        SelectObject(mdc, mask); /* white = see-through, black = the tile */
        PatBlt(mdc, 0, 0, size, size, WHITENESS);
        {
            HGDIOBJ op = SelectObject(mdc, GetStockObject(BLACK_PEN)), ob = SelectObject(mdc, GetStockObject(BLACK_BRUSH));
            RoundRect(mdc, 0, 0, size + 1, size + 1, size / 3, size / 3);
            SelectObject(mdc, op);
            SelectObject(mdc, ob);
        }
        SelectObject(mdc, old);
        ii.fIcon = TRUE, ii.xHotspot = ii.yHotspot = 0, ii.hbmColor = col, ii.hbmMask = mask;
        ic = CreateIconIndirect(&ii);
    }
    if (f)
        DeleteObject(f);
    if (col)
        DeleteObject(col);
    if (mask)
        DeleteObject(mask);
    DeleteDC(mdc);
    ReleaseDC(NULL, sdc);
    return ic;
}

static void apply_icon(void)
{
    int big = GetSystemMetrics(SM_CXICON), small_ = GetSystemMetrics(SM_CXSMICON);
    HMODULE self = GetModuleHandleA(NULL);
    HICON nb = g_side && g_theme == THEME_ANON ? icon_from_sprite(&g_avatar, big) : NULL, ns = NULL;
    if (g_side && g_theme == THEME_ANON)
        ns = icon_from_sprite(&g_avatar, small_);
    if (!nb)
        nb = (HICON)LoadImageA(self, MAKEINTRESOURCEA(1), IMAGE_ICON, big, big, LR_DEFAULTCOLOR);
    if (!ns)
        ns = (HICON)LoadImageA(self, MAKEINTRESOURCEA(1), IMAGE_ICON, small_, small_, LR_DEFAULTCOLOR);
    if (!nb)
        nb = icon_from_text(big);
    if (!ns)
        ns = icon_from_text(small_);
    if (nb)
        SendMessageA(g_wnd, WM_SETICON, ICON_BIG, (LPARAM)nb);
    if (ns)
        SendMessageA(g_wnd, WM_SETICON, ICON_SMALL, (LPARAM)ns);
    if (g_icon_big)
        DestroyIcon(g_icon_big);
    if (g_icon_small)
        DestroyIcon(g_icon_small);
    g_icon_big = nb, g_icon_small = ns;
}

static int parse_theme_name(const char *s)
{
    /* only two themes remain: an old skin=night / skin=clean (the removed hooded and no-art variants) lands on the
     * anon skin instead of silently dropping the user back to the default theme */
    if (!s[0] || !_stricmp(s, "default") || !_stricmp(s, "plain"))
        return THEME_DEFAULT;
    return THEME_ANON;
}

static int read_theme_ini(void)
{
    char sk[16];
    int pony = GetPrivateProfileIntA(LAUNCHER_SECTION, "theme_pony", 0, g_ini) != 0;
    GetPrivateProfileStringA(LAUNCHER_SECTION, "skin", "", sk, sizeof sk, g_ini);
    if (sk[0]) {
        if (!_stricmp(sk, "default") || !_stricmp(sk, "plain"))
            return THEME_DEFAULT;
        if (pony)
            return parse_theme_name(sk);
    }
    return pony ? THEME_ANON : THEME_DEFAULT;
}

static void set_theme_state(int theme)
{
    if (theme < 0 || theme >= N_THEMES)
        theme = THEME_DEFAULT;
    g_theme = theme;
    g_pony = theme != THEME_DEFAULT;
    g_pal = THEME_PALS[theme];
    g_side = theme == THEME_ANON ? SIDE_W : 0;
    if (g_field_brush)
        DeleteObject(g_field_brush);
    g_field_brush = CreateSolidBrush(C_FIELD);
    if (g_pony)
        skin_load_all();
    else
        skin_unload();
    apply_icon();
}

static void apply_theme(void)
{
    set_theme_state(read_theme_ini());
}

/* ---- layout ---- */

#define WIN_W 420
#define PAD 20

static struct widget *add_w(int kind, int cmd, int x0, int y0, int x1, int y1, const char *t, int field)
{
    struct widget *w = &g_w[g_nw < 63 ? g_nw++ : 63];
    w->kind = kind;
    w->cmd = cmd;
    SetRect(&w->r, S(x0 + g_side), S(y0), S(x1 + g_side), S(y1));
    w->text = t;
    w->field = field;
    w->anim = 0;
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
    add_w(W_LABEL, CMD_NONE, PAD, y, PAD + 100, y + 34, g_fields[fi].label, -1);
    place_field(fi, PAD + 104, y, x1, y + 34);
    if (g_fields[fi].browse)
        add_w(W_BUTTON, CMD_BROWSE + fi, WIN_W - PAD - 34, y, WIN_W - PAD, y + 34, "...", -1);
    return y + 40;
}

static int layout(void)
{
    int y, i;
    g_nw = 0;
    g_hot = g_down = -1;
    g_hover_seg = -1;
    for (i = 0; i < NFIELDS; i++)
        if (g_fields[i].kind == F_TEXT)
            ShowWindow(g_fields[i].hwnd, SW_HIDE);
    ShowWindow(g_inline_edit, SW_HIDE);
    ShowWindow(g_log, SW_HIDE);

    add_w(W_TITLE, CMD_NONE, PAD, 0, WIN_W - 104, HEADER_H, NULL, -1);
    add_w(W_TITLEBTN, CMD_MIN, WIN_W - 96, 8, WIN_W - 60, 44, NULL, -1);
    add_w(W_TITLEBTN, CMD_CLOSE, WIN_W - 52, 8, WIN_W - 16, 44, NULL, -1);
    y = HEADER_H + 14;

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
        y += 38 + 18;
        add_w(W_CHECK, CMD_CHECK + FI_SKIP_INTRO, PAD, y, WIN_W / 2, y + 24, g_fields[FI_SKIP_INTRO].label, FI_SKIP_INTRO);
        add_w(W_CHECK, CMD_CHECK + FI_CLOSE, WIN_W / 2 + 4, y, WIN_W - PAD, y + 24, g_fields[FI_CLOSE].label, FI_CLOSE);
        y += 24 + 20;
        /* the three launch-time video dvars, one row of the site's compact selects */
        add_w(W_CAPTION, CMD_NONE, PAD, y, PAD + 120, y + 14, "RESOLUTION", -1);
        add_w(W_CAPTION, CMD_NONE, PAD + 130, y, PAD + 250, y + 14, "WINDOW MODE", -1);
        add_w(W_CAPTION, CMD_NONE, PAD + 260, y, WIN_W - PAD, y + 14, "REFRESH RATE", -1);
        y += 16;
        add_w(W_CHOICE, CMD_VIDEO_RES, PAD, y, PAD + 120, y + 34, NULL, -1);
        add_w(W_CHOICE, CMD_VIDEO_MODE, PAD + 130, y, PAD + 250, y + 34, NULL, -1);
        add_w(W_CHOICE, CMD_VIDEO_REFRESH, PAD + 260, y, WIN_W - PAD, y + 34, NULL, -1);
        y += 34 + 20;
        add_w(W_BUTTON, CMD_SETTINGS, PAD, y, PAD + 112, y + 40, "Settings", -1);
        add_w(W_PRIMARY, CMD_PLAY, PAD + 122, y, WIN_W - PAD, y + 40, "PLAY", -1);
        y += 40 + 14;
        add_w(W_STATUS, CMD_NONE, PAD, y, WIN_W - PAD - 76, y + 20, NULL, -1);
        add_w(W_LINK, CMD_LOG, WIN_W - PAD - 70, y, WIN_W - PAD, y + 20, NULL, -1);
        y += 20 + 14;
        if (g_show_log) {
            SetWindowPos(g_log, NULL, S(PAD + g_side), S(y), S(WIN_W - 2 * PAD), S(170), SWP_NOZORDER | SWP_NOACTIVATE);
            ShowWindow(g_log, SW_SHOWNA);
            y += 170 + PAD;
        }
    } else {
        static char who[PROFILE_NAME_MAX + 16];
        char active[PROFILE_NAME_MAX];
        profile_active(active, sizeof active);
        _snprintf(who, sizeof who, "profile: %s", active);
        who[sizeof who - 1] = 0;
        add_w(W_BACK, CMD_BACK, PAD, y, PAD + 86, y + 34, "Back", -1);
        add_w(W_DIMTEXT, CMD_NONE, PAD + 100, y, WIN_W - PAD, y + 34, who, -1);
        y += 34 + 16;
        add_w(W_SECTION, CMD_NONE, PAD, y, WIN_W - PAD, y + 18, "GAME", -1);
        y += 24;
        y = settings_row(FI_DIR319, y);
        y = settings_row(FI_EXE319, y);
        y = settings_row(FI_ARGS319, y);
        y = settings_row(FI_SERVER319, y);
        y += 8;
        add_w(W_SECTION, CMD_NONE, PAD, y, WIN_W - PAD, y + 18, "BACKEND", -1);
        y += 24;
        y = settings_row(FI_BACKEND, y);
        add_w(W_CHECK, CMD_CHECK + FI_START_BACKEND, PAD, y, WIN_W - PAD, y + 24, g_fields[FI_START_BACKEND].label,
              FI_START_BACKEND);
        y += 24 + 12;
        add_w(W_SECTION, CMD_NONE, PAD, y, WIN_W - PAD, y + 18, "LOCALIZATION", -1);
        y += 24;
        add_w(W_LABEL, CMD_NONE, PAD, y, PAD + 100, y + 34, "Language", -1);
        add_w(W_LANG, CMD_LANG, PAD + 104, y, WIN_W - PAD, y + 34, NULL, -1);
        y += 40;
        if (g_fields[FI_ENGLISH].on)
            y = settings_row(FI_LOCFILES, y);
        y += 8;
        add_w(W_SECTION, CMD_NONE, PAD, y, WIN_W - PAD, y + 18, "APPEARANCE", -1);
        y += 24;
        add_w(W_THEME, CMD_THEME, PAD, y, WIN_W - PAD, y + 34, NULL, -1);
        y += 34 + 18;
        add_w(W_BUTTON, CMD_EDIT_INI, PAD, y, WIN_W / 2 - 5, y + 34, "Edit r1-mod.ini", -1);
        add_w(W_BUTTON, CMD_OPEN_DIR, WIN_W / 2 + 5, y, WIN_W - PAD, y + 34, "Open folder", -1);
        y += 34 + PAD;
    }
    return y;
}

static void relayout(void)
{
    int h = layout(), new_w = S(WIN_W + g_side), new_h = S(h);
    RECT wr, work;
    if (GetWindowRect(g_wnd, &wr) && g_width > 0 && new_w != g_width) {
        int x = wr.left - (new_w - g_width) / 2, y = wr.top;
        SystemParametersInfoA(SPI_GETWORKAREA, 0, &work, 0);
        if (x + new_w > work.right)
            x = work.right - new_w;
        if (x < work.left)
            x = work.left;
        if (y + new_h > work.bottom)
            y = work.bottom - new_h;
        if (y < work.top)
            y = work.top;
        g_width = new_w;
        SetWindowPos(g_wnd, NULL, x, y, new_w, new_h, SWP_NOZORDER | SWP_NOACTIVATE);
    } else {
        g_width = new_w;
        SetWindowPos(g_wnd, NULL, 0, 0, new_w, new_h, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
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
        apply_theme();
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
        apply_theme();
        relayout();
    } else if (cmd == MENU_NEW || cmd == MENU_RENAME) {
        inline_start(cmd);
    } else if (cmd == MENU_DELETE) {
        char msg[256];
        _snprintf(msg, sizeof msg, "Delete the profile \"%s\"? Its settings cannot be recovered.", active);
        if (MessageBoxA(g_wnd, msg, BRAND_NAME, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
            return;
        save_fields();
        for (i = 0; i < g_profile_count; i++)
            if (strcmp(g_profile_names[i], active)) {
                if (profile_switch(g_profile_names[i]))
                    profile_delete(active);
                break;
            }
        reload();
        apply_theme();
        relayout();
    }
    InvalidateRect(g_wnd, NULL, FALSE);
}

/* ---- localization ---- */

#define LANG_MAX_PACKS 32

static void lang_pack_label(const char *file, char *out, size_t n)
{
    static const struct { const char *code, *name; } known[] = {
        {"ja", "Japanese"}, {"ko", "Korean"}, {"ru", "Russian"}, {"de", "German"}, {"es", "Spanish"},
        {"fr", "French"},   {"it", "Italian"}, {"pl", "Polish"}, {"pt", "Portuguese"}, {"tr", "Turkish"},
        {"uk", "Ukrainian"}, {"zh_tw", "Traditional Chinese"},
    };
    char code[48];
    const char *base = strrchr(file, '\\'), *dot;
    size_t len, i;
    base = base ? base + 1 : file;
    if (_strnicmp(base, "localization_", 13) != 0) {
        _snprintf(out, n, "%s", base);
        out[n - 1] = 0;
        return;
    }
    base += 13;
    dot = strrchr(base, '.');
    len = dot ? (size_t)(dot - base) : strlen(base);
    if (len >= sizeof code)
        len = sizeof code - 1;
    memcpy(code, base, len);
    code[len] = 0;
    for (i = 0; i < sizeof known / sizeof known[0]; i++) {
        if (!_stricmp(code, known[i].code)) {
            _snprintf(out, n, "%s", known[i].name);
            out[n - 1] = 0;
            return;
        }
    }
    if (code[0] >= 'a' && code[0] <= 'z')
        code[0] = (char)(code[0] - 'a' + 'A');
    _snprintf(out, n, "%s", code[0] ? code : "Custom");
    out[n - 1] = 0;
}

static int cmp_pack(const void *a, const void *b)
{
    return _stricmp((const char *)a, (const char *)b);
}

static int lang_scan(char files[][64], int max)
{
    char pat[MAX_PATH];
    WIN32_FIND_DATAA fd;
    HANDLE h;
    int n = 0;
    _snprintf(pat, sizeof pat, "%slocalization_*.txt", g_dir);
    pat[sizeof pat - 1] = 0;
    h = FindFirstFileA(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && n < max) {
                _snprintf(files[n], 64, "%s", fd.cFileName);
                files[n][63] = 0;
                n++;
            }
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    if (n > 1)
        qsort(files, n, 64, cmp_pack);
    return n;
}

static void lang_current_label(char *out, size_t n)
{
    char v[1024], *p, *end;
    if (!g_fields[FI_ENGLISH].on) {
        _snprintf(out, n, "Chinese (Original)");
        out[n - 1] = 0;
        return;
    }
    GetWindowTextA(g_fields[FI_LOCFILES].hwnd, v, sizeof v);
    p = v;
    while (*p == ' ' || *p == '\t')
        p++;
    end = p + strlen(p);
    while (end > p && (end[-1] == ' ' || end[-1] == '\t'))
        *--end = 0;
    if (!p[0] || !_stricmp(p, "custom_localization.txt")) {
        _snprintf(out, n, "English");
        out[n - 1] = 0;
        return;
    }
    if (!strchr(p, ';') && !_strnicmp(p, "localization_", 13) && strlen(p) > 17 &&
        !_stricmp(p + strlen(p) - 4, ".txt")) {
        lang_pack_label(p, out, n);
        return;
    }
    _snprintf(out, n, "Custom");
    out[n - 1] = 0;
}

static void on_browse(int idx);

static void lang_menu(void)
{
    struct widget *dd = NULL;
    char files[LANG_MAX_PACKS][64], cur[1024], label[64];
    HMENU m = CreatePopupMenu();
    POINT pt;
    int i, n, cmd, on = g_fields[FI_ENGLISH].on, matched = 0;
    for (i = 0; i < g_nw; i++)
        if (g_w[i].cmd == CMD_LANG)
            dd = &g_w[i];
    if (!dd || !m)
        return;
    GetWindowTextA(g_fields[FI_LOCFILES].hwnd, cur, sizeof cur);
    n = lang_scan(files, LANG_MAX_PACKS);
    AppendMenuA(m, MF_STRING | (!on ? MF_CHECKED : 0), MENU_LANG_ORIG, "Chinese (Original)");
    if (on && (!cur[0] || !_stricmp(cur, "custom_localization.txt")))
        matched = 1;
    AppendMenuA(m, MF_STRING | (on && matched ? MF_CHECKED : 0), MENU_LANG_EN, "English");
    for (i = 0; i < n; i++) {
        int hit = on && !_stricmp(cur, files[i]);
        if (hit)
            matched = 1;
        lang_pack_label(files[i], label, sizeof label);
        AppendMenuA(m, MF_STRING | (hit ? MF_CHECKED : 0), MENU_LANG_PACK + i, label);
    }
    AppendMenuA(m, MF_SEPARATOR, 0, NULL);
    AppendMenuA(m, MF_STRING | (on && !matched ? MF_CHECKED : 0), MENU_LANG_CUSTOM, "Custom file...");
    pt.x = dd->r.left;
    pt.y = dd->r.bottom + S(4);
    ClientToScreen(g_wnd, &pt);
    cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, 0, g_wnd, NULL);
    DestroyMenu(m);

    if (cmd == MENU_LANG_ORIG) {
        g_fields[FI_ENGLISH].on = 0;
        save_fields();
        relayout();
    } else if (cmd == MENU_LANG_EN) {
        g_fields[FI_ENGLISH].on = 1;
        SetWindowTextA(g_fields[FI_LOCFILES].hwnd, "custom_localization.txt");
        save_fields();
        relayout();
    } else if (cmd >= MENU_LANG_PACK && cmd < MENU_LANG_PACK + n) {
        g_fields[FI_ENGLISH].on = 1;
        SetWindowTextA(g_fields[FI_LOCFILES].hwnd, files[cmd - MENU_LANG_PACK]);
        save_fields();
        relayout();
    } else if (cmd == MENU_LANG_CUSTOM) {
        g_fields[FI_ENGLISH].on = 1;
        relayout();
        on_browse(FI_LOCFILES);
        save_fields();
        InvalidateRect(g_wnd, NULL, FALSE);
    }
}

/* ---- video menus ----
 * r_mode is a WxH string ("1920x1080"), r_displayMode an enum (fullscreen / windowed fullscreen (no border) /
 * windowed) and r_displayRefresh a Hz value (verified in the unpacked 3.19 client: r_mode is parsed with
 * sscanf("%ix%i") at 0x4F9B70 and r_displayMode's three strings live at 0xE3CD18). The lists come from the
 * monitors as Windows reports them; a value not listed can still be typed into r1-mod.ini. */
struct res_mode {
    int w, h;
};
static int res_cmp(const void *a, const void *b)
{
    const struct res_mode *x = (const struct res_mode *)a, *y = (const struct res_mode *)b;
    int ax = x->w * x->h, ay = y->w * y->h;
    if (ax != ay)
        return ay - ax;
    return y->w - x->w;
}

static int res_scan(struct res_mode *out, int max)
{
    DEVMODEA dm;
    int i, n = 0, k;
    memset(&dm, 0, sizeof dm);
    dm.dmSize = sizeof dm;
    for (i = 0; i < 512 && EnumDisplaySettingsA(NULL, i, &dm) && n < max; i++) {
        for (k = 0; k < n; k++)
            if (out[k].w == (int)dm.dmPelsWidth && out[k].h == (int)dm.dmPelsHeight)
                break;
        /* the renderer only registers modes from 1024x720 up to the desktop (0xBE4370) */
        if (k == n && dm.dmPelsWidth >= 1024 && dm.dmPelsHeight >= 720 &&
            (int)dm.dmPelsWidth <= GetSystemMetrics(SM_CXSCREEN) &&
            (int)dm.dmPelsHeight <= GetSystemMetrics(SM_CYSCREEN)) {
            out[n].w = (int)dm.dmPelsWidth;
            out[n].h = (int)dm.dmPelsHeight;
            n++;
        }
    }
    if (n > 1)
        qsort(out, n, sizeof out[0], res_cmp);
    return n;
}

static struct widget *widget_for(int cmd)
{
    int i;
    for (i = 0; i < g_nw; i++)
        if (g_w[i].cmd == cmd)
            return &g_w[i];
    return NULL;
}

static int popup_at(HMENU m, struct widget *w)
{
    POINT pt = {w->r.left, w->r.bottom + S(4)};
    int cmd;
    ClientToScreen(g_wnd, &pt);
    cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, 0, g_wnd, NULL);
    DestroyMenu(m);
    return cmd;
}

static void video_res_menu(void)
{
    struct res_mode modes[96];
    struct widget *w = widget_for(CMD_VIDEO_RES);
    HMENU m = CreatePopupMenu();
    char cur[VIDEO_RES_MAX], label[48];
    int n, i, cmd, desktop_w = GetSystemMetrics(SM_CXSCREEN), desktop_h = GetSystemMetrics(SM_CYSCREEN);
    if (!w || !m)
        return;
    _snprintf(cur, sizeof cur, "%dx%d", desktop_w, desktop_h);
    AppendMenuA(m, MF_STRING | (!g_resolution[0] ? MF_CHECKED : 0), MENU_VIDEO_GAME, "Game default");
    AppendMenuA(m, MF_STRING | (!_stricmp(g_resolution, cur) ? MF_CHECKED : 0), MENU_VIDEO_DESKTOP, "Desktop");
    AppendMenuA(m, MF_SEPARATOR, 0, NULL);
    n = res_scan(modes, (int)(sizeof modes / sizeof modes[0]));
    for (i = 0; i < n; i++) {
        _snprintf(label, sizeof label, "%dx%d", modes[i].w, modes[i].h);
        AppendMenuA(m, MF_STRING | (!_stricmp(g_resolution, label) ? MF_CHECKED : 0), MENU_VIDEO_MODE + i, label);
    }
    cmd = popup_at(m, w);
    if (cmd == MENU_VIDEO_GAME)
        g_resolution[0] = 0;
    else if (cmd == MENU_VIDEO_DESKTOP)
        _snprintf(g_resolution, sizeof g_resolution, "%dx%d", desktop_w, desktop_h);
    else if (cmd >= MENU_VIDEO_MODE && cmd < MENU_VIDEO_MODE + n) {
        int k = cmd - MENU_VIDEO_MODE;
        _snprintf(g_resolution, sizeof g_resolution, "%dx%d", modes[k].w, modes[k].h);
    } else {
        return;
    }
    save_fields();
    InvalidateRect(g_wnd, NULL, FALSE);
}

static void video_mode_menu(void)
{
    struct widget *w = widget_for(CMD_VIDEO_MODE);
    HMENU m = CreatePopupMenu();
    int i, cmd;
    if (!w || !m)
        return;
    for (i = 0; i < N_WINDOW_MODES; i++)
        AppendMenuA(m, MF_STRING | (i == g_window_mode ? MF_CHECKED : 0), MENU_VIDEO_WINDOW + i, WINDOW_MODE_LABELS[i]);
    cmd = popup_at(m, w);
    if (cmd >= MENU_VIDEO_WINDOW && cmd < MENU_VIDEO_WINDOW + N_WINDOW_MODES) {
        g_window_mode = cmd - MENU_VIDEO_WINDOW;
        save_fields();
        InvalidateRect(g_wnd, NULL, FALSE);
    }
}

static int freq_cmp(const void *a, const void *b)
{
    return *(const int *)a - *(const int *)b;
}

static void video_refresh_menu(void)
{
    DEVMODEA dm;
    int freqs[96], n = 0, i, k, cmd;
    struct widget *w = widget_for(CMD_VIDEO_REFRESH);
    HMENU m = CreatePopupMenu();
    char label[32];
    if (!w || !m)
        return;
    memset(&dm, 0, sizeof dm);
    dm.dmSize = sizeof dm;
    for (i = 0; i < 512 && EnumDisplaySettingsA(NULL, i, &dm) && n < (int)(sizeof freqs / sizeof freqs[0]); i++) {
        int hz = (int)dm.dmDisplayFrequency;
        if (hz < 24 || hz > 500)
            continue;
        for (k = 0; k < n; k++)
            if (freqs[k] == hz)
                break;
        if (k == n)
            freqs[n++] = hz;
    }
    if (n > 1)
        qsort(freqs, n, sizeof freqs[0], freq_cmp);
    AppendMenuA(m, MF_STRING | (!g_refresh[0] ? MF_CHECKED : 0), MENU_VIDEO_REFRESH_GAME, "Game default");
    AppendMenuA(m, MF_SEPARATOR, 0, NULL);
    for (i = 0; i < n; i++) {
        _snprintf(label, sizeof label, "%d Hz", freqs[i]);
        AppendMenuA(m, MF_STRING | (atoi(g_refresh) == freqs[i] ? MF_CHECKED : 0), MENU_VIDEO_REFRESH + i, label);
    }
    cmd = popup_at(m, w);
    if (cmd == MENU_VIDEO_REFRESH_GAME)
        g_refresh[0] = 0;
    else if (cmd >= MENU_VIDEO_REFRESH && cmd < MENU_VIDEO_REFRESH + n) {
        /* the ini carries the number; the label carries the unit */
        _snprintf(g_refresh, sizeof g_refresh, "%d", freqs[cmd - MENU_VIDEO_REFRESH]);
    } else {
        return;
    }
    save_fields();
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
    cfgpath_resolve(g_dir, cur, sizeof cur);
    _snprintf(title, sizeof title, "%s %s", idx == FI_BACKEND ? "Backend" : idx == FI_LOCFILES ? "Localization" : "Game",
              f->label);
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
            if (SHGetPathFromIDListA(pidl, dir)) {
                char rel[MAX_PATH];
                cfgpath_relative(g_dir, dir, rel, sizeof rel);
                SetWindowTextA(f->hwnd, rel);
            }
            CoTaskMemFree(pidl);
        }
    } else if (f->browse == B_TXT) {
        OPENFILENAMEA ofn;
        char file[MAX_PATH] = "", rel[MAX_PATH];
        memset(&ofn, 0, sizeof ofn);
        ofn.lStructSize = sizeof ofn;
        ofn.hwndOwner = g_wnd;
        ofn.lpstrFilter = "Localization files (*.txt)\0*.txt\0All files\0*.*\0";
        ofn.lpstrFile = file;
        ofn.nMaxFile = sizeof file;
        ofn.lpstrInitialDir = g_dir[0] ? g_dir : NULL;
        ofn.lpstrTitle = title;
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
        if (!GetOpenFileNameA(&ofn))
            return;
        cfgpath_relative(g_dir, file, rel, sizeof rel);
        SetWindowTextA(f->hwnd, rel);
        invalidate_cmd(CMD_LANG);
    } else {
        OPENFILENAMEA ofn;
        char file[MAX_PATH] = "";
        size_t dl;
        if (f->dir_field >= 0) {
            GetWindowTextA(g_fields[f->dir_field].hwnd, dir, sizeof dir);
            cfgpath_resolve(g_dir, dir, sizeof dir);
        }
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
        /* a file inside the game folder is stored by its name, as the defaults are; anything else relative to that
         * folder (the launcher reads a relative executable from there) */
        dl = strlen(dir);
        while (dl && (dir[dl - 1] == '\\' || dir[dl - 1] == '/'))
            dir[--dl] = 0;
        if (dl && !_strnicmp(file, dir, dl) && file[dl] == '\\' && !strchr(file + dl + 1, '\\'))
            SetWindowTextA(f->hwnd, file + dl + 1);
        else {
            char rel[MAX_PATH];
            if (dl)
                cfgpath_relative(dir, file, rel, sizeof rel);
            else
                _snprintf(rel, sizeof rel, "%s", file);
            SetWindowTextA(f->hwnd, rel);
        }
    }
}

/* ---- launch ---- */

static DWORD WINAPI launch_thread(LPVOID arg)
{
    struct launch_opts o;
    int close_after = (int)(INT_PTR)arg, code;
    o.wait = !close_after;
    o.skip_intro = -1;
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
    } else if (cmd == CMD_LANG) {
        lang_menu();
    } else if (cmd == CMD_VIDEO_RES) {
        if (!g_running)
            video_res_menu();
    } else if (cmd == CMD_VIDEO_MODE) {
        if (!g_running)
            video_mode_menu();
    } else if (cmd == CMD_VIDEO_REFRESH) {
        if (!g_running)
            video_refresh_menu();
    } else if (cmd == CMD_THEME) {
        int i;
        for (i = 0; i < g_nw; i++)
            if (g_w[i].cmd == CMD_THEME) {
                int w = g_w[i].r.right - g_w[i].r.left;
                int seg = w > 0 ? (x - g_w[i].r.left) * N_THEMES / w : 0;
                if (seg < 0)
                    seg = 0;
                if (seg >= N_THEMES)
                    seg = N_THEMES - 1;
                if (seg != g_theme) {
                    WritePrivateProfileStringA(LAUNCHER_SECTION, "theme_pony", seg == THEME_DEFAULT ? "0" : "1", g_ini);
                    WritePrivateProfileStringA(LAUNCHER_SECTION, "skin", THEME_KEYS[seg], g_ini);
                    profile_save();
                    apply_theme();
                    relayout();
                }
                break;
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

#define ANIM_TIMER 77
/* eases each widget's hover value toward its target; the timer runs only while something is still moving */
static void anim_step(void)
{
    int i, busy = 0;
    for (i = 0; i < g_nw; i++) {
        int target = i == g_hot && g_w[i].cmd != CMD_NONE ? 255 : 0, a = g_w[i].anim;
        if (a == target)
            continue;
        a += a < target ? 51 : -34;
        if (a < 0)
            a = 0;
        if (a > 255)
            a = 255;
        g_w[i].anim = a;
        InvalidateRect(g_wnd, &g_w[i].r, FALSE);
        if (a != target)
            busy = 1;
    }
    if (!busy)
        KillTimer(g_wnd, ANIM_TIMER);
}

static LRESULT CALLBACK wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_PAINT:
        paint(hwnd);
        return 0;
    case WM_PRINTCLIENT: /* R1_LAUNCHER_SHOT, below */
        paint_dc(hwnd, (HDC)wp);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_NCHITTEST: {
        POINT p = {(short)LOWORD(lp), (short)HIWORD(lp)};
        ScreenToClient(hwnd, &p);
        if (p.y < S(HEADER_H) && widget_at(p.x, p.y) < 0)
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
        int x = (short)LOWORD(lp), y = (short)HIWORD(lp), i = widget_at(x, y), seg = -1;
        if (!g_tracking) {
            TRACKMOUSEEVENT t = {sizeof t, TME_LEAVE, hwnd, 0};
            g_tracking = TrackMouseEvent(&t);
        }
        if (i >= 0 && g_w[i].kind == W_THEME) {
            int w = g_w[i].r.right - g_w[i].r.left;
            seg = w > 0 ? (x - g_w[i].r.left) * N_THEMES / w : -1;
            if (seg < 0)
                seg = 0;
            if (seg >= N_THEMES)
                seg = N_THEMES - 1;
        }
        if (i != g_hot || seg != g_hover_seg) {
            if (g_hot >= 0)
                InvalidateRect(hwnd, &g_w[g_hot].r, FALSE);
            g_hot = i;
            g_hover_seg = seg;
            if (i >= 0)
                InvalidateRect(hwnd, &g_w[i].r, FALSE);
            SetTimer(hwnd, ANIM_TIMER, 16, NULL);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        g_tracking = 0;
        g_hover_seg = -1;
        if (g_hot >= 0)
            InvalidateRect(hwnd, &g_w[g_hot].r, FALSE);
        g_hot = -1;
        SetTimer(hwnd, ANIM_TIMER, 16, NULL);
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
        } else if (HIWORD(wp) == EN_CHANGE && (HWND)lp == g_fields[FI_LOCFILES].hwnd) {
            invalidate_cmd(CMD_LANG);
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
                int old_theme = g_theme;
                load_fields();
                apply_theme();
                if (g_theme != old_theme)
                    relayout();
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
    case WM_TIMER:
        if (wp == ANIM_TIMER)
            anim_step();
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
    g_font_mark = make_font(260, FW_BOLD, "Segoe UI");
    g_font_semi = make_font(14, FW_BOLD, "Segoe UI");
    g_font_mono = make_font(12, FW_BOLD, "Courier New"); /* the skin's banner and captions: a light keygen nod */
    g_font_mono_logo = make_font(21, FW_BOLD, "Courier New");
    g_font_eyebrow = make_font(11, FW_BOLD, "Consolas"); /* the site's mono eyebrow labels */
    g_font_title = make_font(19, FW_BOLD, "Bahnschrift");
    sprite_load_res(&g_logo, "R1XO_LOGO_BMP");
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
    wc.hIcon = (HICON)LoadImageA(wc.hInstance, MAKEINTRESOURCEA(1), IMAGE_ICON,
                                 GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR);
    wc.hIconSm = (HICON)LoadImageA(wc.hInstance, MAKEINTRESOURCEA(1), IMAGE_ICON,
                                   GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR);
    if (!wc.hIcon)
        wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.lpszClassName = "r1-mod-launcher";
    RegisterClassExA(&wc);

    g_width = S(WIN_W + g_side);
    g_wnd = CreateWindowExA(WS_EX_APPWINDOW, wc.lpszClassName, BRAND_LAUNCHER_TITLE,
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
    say(BRAND_LAUNCHER_TITLE " %s\n", R1_VERSION_LONG);
    {
        char wine[64];
        if (wine_version(wine, sizeof wine))
            say("running under Wine %s; with start_backend off, a backend you run natively on Linux is used as is\n",
                wine);
    }
    say("settings: %s\n", g_ini);
    apply_theme();
    g_quiet = 0;

    h = layout();
    {
        RECT work;
        int x, y;
        SystemParametersInfoA(SPI_GETWORKAREA, 0, &work, 0);
        x = work.left + (work.right - work.left - S(WIN_W + g_side)) / 2;
        y = work.top + (work.bottom - work.top - S(h)) / 2;
        SetWindowPos(g_wnd, NULL, x, y, S(WIN_W + g_side), S(h), SWP_NOZORDER | SWP_NOACTIVATE);
    }
    {   /* R1_LAUNCHER_SHOT=<file.bmp>: draw the window into a bitmap without showing it, write it, quit (for checking the
         * look on a machine nobody is sitting at) */
        char shot[MAX_PATH];
        if (GetEnvironmentVariableA("R1_LAUNCHER_SHOT", shot, sizeof shot)) {
            RECT cr;
            BITMAPINFO bi;
            void *bits = NULL;
            HDC mdc = CreateCompatibleDC(NULL);
            HBITMAP bmp;
            char view[16], theme[16];
            if (GetEnvironmentVariableA("R1_LAUNCHER_THEME", theme, sizeof theme) && theme[0]) {
                set_theme_state(parse_theme_name(theme));
                relayout();
            }
            if (GetEnvironmentVariableA("R1_LAUNCHER_VIEW", view, sizeof view) && !_stricmp(view, "settings")) {
                g_view = VIEW_SETTINGS;
                relayout();
            }
            GetClientRect(g_wnd, &cr);
            memset(&bi, 0, sizeof bi);
            bi.bmiHeader.biSize = sizeof bi.bmiHeader;
            bi.bmiHeader.biWidth = cr.right;
            bi.bmiHeader.biHeight = cr.bottom; /* bottom-up, as a BMP file is */
            bi.bmiHeader.biPlanes = 1;
            bi.bmiHeader.biBitCount = 32;
            bmp = CreateDIBSection(mdc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
            if (bmp) {
                BITMAPFILEHEADER fh;
                FILE *f;
                SelectObject(mdc, bmp);
                SendMessageA(g_wnd, WM_PRINTCLIENT, (WPARAM)mdc, PRF_CLIENT);
                memset(&fh, 0, sizeof fh);
                fh.bfType = 0x4d42;
                fh.bfOffBits = sizeof fh + sizeof bi.bmiHeader;
                fh.bfSize = fh.bfOffBits + cr.right * cr.bottom * 4;
                f = fopen(shot, "wb");
                if (f) {
                    fwrite(&fh, sizeof fh, 1, f);
                    fwrite(&bi.bmiHeader, sizeof bi.bmiHeader, 1, f);
                    fwrite(bits, 4, (size_t)cr.right * cr.bottom, f);
                    fclose(f);
                }
            }
            return 0;
        }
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
