/* r1-mod overlay: in-game console and server browser (Dear ImGui over the game's Direct3D 9 device).
 *
 * The QA build compiled IW4's console out (the console material and font are still loaded by
 * CL_InitRenderer 0x467E20, but nothing draws them), so this is r1-mod's own:
 *
 *  - Drawing: on the render thread, inside the frame's last scene: render.c hooks the call to
 *    0xAD3DA0 right before the EndScene of 0xA986B0 and calls overlay_render_scene, which draws on
 *    the back buffer of dx.device (0x103208C). The device itself is not modified.
 *  - Input: the game window (0x3749AAC) is subclassed. While a panel is open, keyboard and mouse
 *    messages go to ImGui instead of the game (key and button releases still reach the game, so
 *    nothing stays held), and keyCatchers (0x1A2E7E4) bit 0, IW4's KEYCATCH_CONSOLE, is set: the
 *    game's IN_MouseMove (0x45EE80) then frees the cursor instead of re-centring it.
 *  - Console (` or ~, Shift+` for a taller one): r1-mod output and the game message windows
 *    (chat, obituaries, server prints); commands go through the r1-mod line runner. Tab completes
 *    engine commands and dvars, Up/Down walk the history.
 *  - Server browser (F6, or cx_browser): asks the master in r1xo.ini ([r1xo] master=, default
 *    the backend's 127.0.0.1:20810) for the server list, asks each server for getinfo, and joins
 *    through cx_match (the lobby's StartGame path).
 *
 * Addresses above are QA 3.3.3.3's. On 3.19.26.22 the same four globals and both hook sites exist with the
 * same code around them (render.c lists them); only the console runs there (overlay_engine.console_only).
 *
 * ImGui runs on the render thread; the window procedure (main thread) feeds it under g_imgui.
 * Console lines arrive from any thread under g_lines, which is never held while taking g_imgui.
 */
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define _WINSOCK_DEPRECATED_NO_WARNINGS
#include <winsock2.h>
#include <ws2tcpip.h>
#include "component/fastdl.h"
#include <windows.h>
#include <initguid.h>
#include <d3d9.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>
#include <deque>
#include <algorithm>
#include <cmath>
#include "brand.h"
#include "brand_palette.h"
#include "r1cfg.h"
#include "component/log_format.h"

#include "component/overlay.h"
#include "component/r1xo_fsr1.h"
#include "imgui.h"
#include "imgui_impl_dx9.h"
#include "imgui_impl_win32.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

/* The engine globals, per build (render.c: QA 3.3.3.3 and 3.19.26.22). QA's until overlay_start: the frame hook
 * that calls overlay_game_frame goes in before it on QA. */
static struct overlay_engine g_eng = {
    0x103208Cu, /* dx.device, created by the renderer init 0xA9E4B0 */
    0x3749AACu, /* hWnd of IN_MouseMove 0x63DE70; 0x3749478 is a startup window, null in game */
    0x1A2E7E4u, /* keyCatchers, see CL_MouseMove 0x45EE80 */
    0x1A2E7ECu, /* connState: 0 lobby, 1..8 connecting and loading, 9 in a match (0x4FA590) */
    0,
};

/* IDirect3DDevice9(Ex) vtable slots */
enum { VT_RESET = 16, VT_PRESENT = 17, VT_ENDSCENE = 42, VT_PRESENTEX = 121, VT_RESETEX = 132,
       VT_COUNT9 = 119, VT_COUNT9EX = 134 };

static const char OOB[] = "\xff\xff\xff\xff";

/* ---- console lines ---- */

/* initialised by the CRT before DllMain, so prints and window messages that come before
 * overlay_start are safe */
struct Lock {
    CRITICAL_SECTION cs;
    Lock() { InitializeCriticalSection(&cs); }
};
/* A line without a newline (a malformed print or a very long game message) must not
 * grow without bound while the console is open. */
static const size_t MAX_PARTIAL = 16384;
static Lock g_lines, g_imgui, g_browser;
static std::deque<std::string> g_line_list;  /* UTF-8, colour codes (^0..^9) kept */
static std::string g_line_partial;
static volatile LONG g_lines_added;
static const size_t MAX_LINES = 4000;

static bool valid_utf8(const char *s)
{
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        int n = *p < 0x80 ? 0 : (*p & 0xE0) == 0xC0 ? 1 : (*p & 0xF0) == 0xE0 ? 2 : (*p & 0xF8) == 0xF0 ? 3 : -1;
        if (n < 0)
            return false;
        for (++p; n > 0; --n, ++p)
            if ((*p & 0xC0) != 0x80)
                return false;
    }
    return true;
}

/* game and server text is UTF-8 or GBK (code page 936); ImGui wants UTF-8 */
static std::string to_utf8(const char *s)
{
    if (valid_utf8(s))
        return s;
    int wn = MultiByteToWideChar(936, 0, s, -1, NULL, 0);
    if (wn <= 0)
        return s;
    std::vector<wchar_t> w(wn);
    MultiByteToWideChar(936, 0, s, -1, w.data(), wn);
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), -1, NULL, 0, NULL, NULL);
    std::string out(n > 0 ? n - 1 : 0, '\0');
    if (n > 1)
        WideCharToMultiByte(CP_UTF8, 0, w.data(), -1, &out[0], n, NULL, NULL);
    return out;
}

extern "C" void overlay_print(const char *text)
{
    std::string t = to_utf8(text);
    EnterCriticalSection(&g_lines.cs);
    for (size_t i = 0; i < t.size(); ++i) {
        char c = t[i];
        if (c == '\n') {
            g_line_list.push_back(g_line_partial);
            g_line_partial.clear();
        } else if (c != '\r' && g_line_partial.size() < MAX_PARTIAL) {
            g_line_partial += c;
        }
    }
    while (g_line_list.size() > MAX_LINES)
        g_line_list.pop_front();
    LeaveCriticalSection(&g_lines.cs);
    InterlockedIncrement(&g_lines_added);
}

static std::string strip_colors(const std::string &s)
{
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '^' && i + 1 < s.size() && s[i + 1] >= '0' && s[i + 1] <= '9')
            ++i;
        else
            o += s[i];
    }
    return o;
}

static ImVec4 code_color(char c)
{
    switch (c) {
    case '0': return ImVec4(0.25f, 0.25f, 0.25f, 1);
    case '1': return ImVec4(1.00f, 0.36f, 0.36f, 1);
    case '2': return ImVec4(0.45f, 0.95f, 0.45f, 1);
    case '3': return ImVec4(1.00f, 0.92f, 0.40f, 1);
    case '4': return ImVec4(0.45f, 0.60f, 1.00f, 1);
    case '5': return ImVec4(0.40f, 0.90f, 1.00f, 1);
    case '6': return ImVec4(1.00f, 0.50f, 0.90f, 1);
    case '8': return ImVec4(1.00f, 0.65f, 0.25f, 1);
    case '9': return ImVec4(0.60f, 0.60f, 0.60f, 1);
    default:  return ImVec4(0.92f, 0.92f, 0.92f, 1);
    }
}

static ImVec4 rgb_vec4(uint32_t rgb, float a = 1.0f)
{
    return ImVec4(((rgb >> 16) & 0xFFu) / 255.0f, ((rgb >> 8) & 0xFFu) / 255.0f, (rgb & 0xFFu) / 255.0f, a);
}

static void draw_quake_colored(const char *p, size_t len, ImVec4 base_col, bool inline_first)
{
    ImVec4 col = base_col;
    size_t start = 0;
    bool first = true;
    for (size_t i = 0; i <= len; ++i) {
        bool code = i + 1 < len && p[i] == '^' && p[i + 1] >= '0' && p[i + 1] <= '9';
        if (i == len || code) {
            if (i > start || (first && i == len)) {
                if (!first || inline_first)
                    ImGui::SameLine(0, 0);
                ImGui::PushStyleColor(ImGuiCol_Text, col);
                ImGui::TextUnformatted(p + start, p + i);
                ImGui::PopStyleColor();
                first = false;
            }
            if (code) {
                col = code_color(p[i + 1]);
                start = i + 2;
                ++i;
            }
        }
    }
}

static void draw_colored(const std::string &s)
{
    if (s.size() >= 4 && s[0] == '=' && s[1] == '=' && s[2] == '=') {
        ImGui::PushStyleColor(ImGuiCol_Text, rgb_vec4(R1_RGB_BLUE_HI));
        ImGui::TextUnformatted(s.c_str(), s.c_str() + s.size());
        ImGui::PopStyleColor();
        return;
    }
    if (s.size() >= 5 && s.compare(0, strlen(BRAND_NAME) + 1, BRAND_NAME " ") == 0 && s.find("compat ") != std::string::npos) {
        ImGui::PushStyleColor(ImGuiCol_Text, rgb_vec4(R1_RGB_TEXT_STRONG));
        ImGui::TextUnformatted(s.c_str(), s.c_str() + s.size());
        ImGui::PopStyleColor();
        return;
    }
    if (s.size() > 11 && s[9] == ':' && s[10] == ' ' && s[0] != '[') {
        ImGui::PushStyleColor(ImGuiCol_Text, rgb_vec4(R1_RGB_TEXT_DIM));
        ImGui::TextUnformatted(s.c_str(), s.c_str() + 10);
        ImGui::PopStyleColor();
        ImGui::SameLine(0, 0);
        ImGui::PushStyleColor(ImGuiCol_Text, rgb_vec4(R1_RGB_TEXT_BODY));
        ImGui::TextUnformatted(s.c_str() + 10, s.c_str() + s.size());
        ImGui::PopStyleColor();
        return;
    }
    r1_log_parsed parsed;
    if (r1_log_parse(s.c_str(), s.size(), &parsed)) {
        ImVec4 lvl_col = rgb_vec4(R1_RGB_BLUE_HI);
        ImVec4 tag_col = rgb_vec4(R1_RGB_BLUE_HI);
        ImVec4 body_col = rgb_vec4(R1_RGB_TEXT_BODY);

        switch (parsed.level) {
        case R1_LOG_DEBUG:
            lvl_col = rgb_vec4(R1_RGB_TEXT_DIM);
            tag_col = rgb_vec4(R1_RGB_TEXT_DIM);
            body_col = rgb_vec4(R1_RGB_TEXT_DIM);
            break;
        case R1_LOG_OK:
            lvl_col = rgb_vec4(R1_RGB_EMERALD);
            break;
        case R1_LOG_WARN:
            lvl_col = rgb_vec4(R1_RGB_AMBER);
            body_col = rgb_vec4(R1_RGB_AMBER);
            break;
        case R1_LOG_ERROR:
            lvl_col = rgb_vec4(R1_RGB_RED_HI);
            body_col = rgb_vec4(R1_RGB_RED_HI);
            break;
        case R1_LOG_CMD:
            lvl_col = rgb_vec4(R1_RGB_AMBER);
            body_col = rgb_vec4(R1_RGB_TEXT_STRONG);
            break;
        case R1_LOG_RAW:
            lvl_col = rgb_vec4(R1_RGB_TEXT_MUTED);
            body_col = rgb_vec4(R1_RGB_TEXT_DIM);
            break;
        default:
            break;
        }

        ImGui::PushStyleColor(ImGuiCol_Text, rgb_vec4(R1_RGB_TEXT_MUTED));
        ImGui::TextUnformatted(s.c_str(), s.c_str() + 15);
        ImGui::PopStyleColor();

        ImGui::SameLine(0, 0);
        ImGui::PushStyleColor(ImGuiCol_Text, lvl_col);
        ImGui::TextUnformatted(s.c_str() + parsed.level_offset, s.c_str() + parsed.level_offset + parsed.level_len);
        ImGui::PopStyleColor();

        if (parsed.tag_len) {
            size_t tag_start = parsed.tag_offset;
            if (tag_start > 0 && s[tag_start - 1] == ' ')
                tag_start--;
            ImGui::SameLine(0, 0);
            ImGui::PushStyleColor(ImGuiCol_Text, tag_col);
            ImGui::TextUnformatted(s.c_str() + tag_start, s.c_str() + parsed.tag_offset + parsed.tag_len);
            ImGui::PopStyleColor();
        }
        if (parsed.body_offset < s.size())
            draw_quake_colored(s.c_str() + parsed.body_offset, s.size() - parsed.body_offset, body_col, true);
        return;
    }

    if (!s.empty() && s[0] == ']') {
        ImGui::PushStyleColor(ImGuiCol_Text, rgb_vec4(R1_RGB_AMBER));
        ImGui::TextUnformatted(s.c_str(), s.c_str() + 1);
        ImGui::PopStyleColor();
        draw_quake_colored(s.c_str() + 1, s.size() - 1, rgb_vec4(R1_RGB_TEXT_STRONG), true);
        return;
    }

    draw_quake_colored(s.c_str(), s.size(), rgb_vec4(R1_RGB_TEXT_BODY), false);
}

/* ---- state shared between the window procedure, the game frame and the render thread ---- */

static bool g_imgui_ready;
static IDirect3DDevice9 *g_imgui_dev;
static HWND g_imgui_hwnd;
static volatile LONG g_console_open, g_console_tall, g_browser_open, g_focus_console;
static volatile LONG g_stats_open, g_devgui_open, g_devgui_tab = -1;
static volatile LONG g_game_frames;
static HWND g_hwnd;
static WNDPROC g_orig_wndproc;
static bool g_eat_char, g_catcher_set, g_unicode;
static UINT g_console_key = VK_OEM_3, g_browser_key = VK_F6, g_stats_key = VK_F7, g_devgui_key = VK_F8;
static char g_master[128] = R1_DEFAULT_MASTER;

/* Panels stay hidden (input goes to the game, no console key catcher) while a match connects and
 * loads: a load with the console open crashed in the class item lookup (0x709603, stale item-table
 * name). Not proven to be the overlay's doing, but the console catcher changes UI paths mid-load. */
static bool loading(void)
{
    unsigned state = *(volatile unsigned *)r1_addr(g_eng.connstate);
    return state >= 1 && state <= 8;
}

static bool any_open(void)
{
    return (g_console_open || g_browser_open || g_stats_open || g_devgui_open) && !loading();
}

/* ---- console panel (render thread, under g_imgui) ---- */

struct Match {
    std::string name, value; /* value empty: an engine command */
    std::string type, domain, reset;
    int type_id = -1;
    bool is_default = true;
};
static char g_input[1024];
static std::vector<std::string> g_history;
static int g_history_pos = -1;
static std::vector<Match> g_matches;
static std::string g_matches_for = "\x01";
static std::vector<std::string> g_pending_exec;  /* run after g_imgui is released */
static volatile LONG g_pending_count;
static LONG g_lines_seen;
static float g_console_slide;                     /* 0..1 while the console drops down */
static const size_t MAX_HISTORY = 200;

/* command history survives restarts in r1-mod_history.txt next to the DLL */
static std::string history_path(void)
{
    return std::string(r1_dir()) + "r1-mod_history.txt";
}

static void load_history(void)
{
    FILE *f = fopen(history_path().c_str(), "rb");
    char line[1024];
    if (!f)
        return;
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (line[0])
            g_history.push_back(line);
    }
    fclose(f);
    if (g_history.size() > MAX_HISTORY)
        g_history.erase(g_history.begin(), g_history.end() - MAX_HISTORY);
}

static void add_history(const std::string &line)
{
    if (!g_history.empty() && g_history.back() == line)
        return;
    g_history.push_back(line);
    if (g_history.size() > MAX_HISTORY * 2) {
        /* rewrite trimmed now and then; otherwise just append */
        g_history.erase(g_history.begin(), g_history.end() - MAX_HISTORY);
        FILE *f = fopen(history_path().c_str(), "wb");
        if (f) {
            for (size_t i = 0; i < g_history.size(); ++i)
                fprintf(f, "%s\n", g_history[i].c_str());
            fclose(f);
        }
        return;
    }
    FILE *f = fopen(history_path().c_str(), "ab");
    if (f) {
        fprintf(f, "%s\n", line.c_str());
        fclose(f);
    }
}

static void clear_console(void)
{
    EnterCriticalSection(&g_lines.cs);
    g_line_list.clear();
    LeaveCriticalSection(&g_lines.cs);
}

static void collect_match(const char *name, const struct r1_dvar *d, void *ctx)
{
    Match m;
    m.name = name;
    if (d) {
        m.value = to_utf8(d->value);
        m.type = d->type_name;
        m.type_id = d->type;
        m.domain = to_utf8(d->domain);
        m.reset = to_utf8(d->reset);
        m.is_default = d->is_default != 0;
    } else {
        /* a command: its argument forms and description, when docs/CLIENT.md has them */
        const char *args = NULL, *desc = NULL;
        if (r1_command_usage(name, &args, &desc)) {
            m.value = args[0] ? args : "(no arguments)";
            m.domain = desc;
        }
    }
    ((std::vector<Match> *)ctx)->push_back(m);
}

/* a colour per dvar type, so a bool, a number, a list and text read apart at a glance */
static ImVec4 type_colour(int type)
{
    switch (type) {
    case 0: return ImVec4(0.45f, 0.95f, 0.45f, 1.0f);           /* bool: green */
    case 5: return ImVec4(1.0f, 0.85f, 0.35f, 1.0f);            /* int: amber */
    case 1: case 2: case 3: case 4: return ImVec4(1.0f, 0.65f, 0.3f, 1.0f); /* float, vec: orange */
    case 6: return ImVec4(0.8f, 0.6f, 1.0f, 1.0f);              /* enum: violet */
    case 7: return ImVec4(0.55f, 0.85f, 1.0f, 1.0f);            /* string: light blue */
    case 8: return ImVec4(1.0f, 0.55f, 0.75f, 1.0f);            /* color: pink */
    default: return ImVec4(0.7f, 0.7f, 0.7f, 1.0f);
    }
}

static std::string first_token(const char *s)
{
    while (*s == ' ' || *s == '/' || *s == '\\')
        ++s;
    const char *e = s;
    while (*e && *e != ' ')
        ++e;
    return std::string(s, e);
}

static void refresh_matches(void)
{
    std::string tok = first_token(g_input);
    const char *at = tok.empty() ? NULL : strstr(g_input, tok.c_str());
    bool has_args = at && at[tok.size()] == ' ';
    std::string key = tok + (has_args ? " " : "");
    if (key == g_matches_for)
        return;
    g_matches_for = key;
    g_matches.clear();
    if (tok.empty())
        return;
    r1_complete(tok.c_str(), 64, collect_match, &g_matches);
    if (has_args) {
        /* once arguments follow, keep only the exact command or dvar (it shows its value) */
        std::vector<Match> exact;
        for (size_t i = 0; i < g_matches.size(); ++i)
            if (!_stricmp(g_matches[i].name.c_str(), tok.c_str()))
                exact.push_back(g_matches[i]);
        g_matches.swap(exact);
    }
    std::sort(g_matches.begin(), g_matches.end(),
              [](const Match &a, const Match &b) { return _stricmp(a.name.c_str(), b.name.c_str()) < 0; });
}

static int input_callback(ImGuiInputTextCallbackData *data)
{
    if (data->EventFlag == ImGuiInputTextFlags_CallbackHistory && !g_history.empty()) {
        if (data->EventKey == ImGuiKey_UpArrow)
            g_history_pos = g_history_pos < 0 ? (int)g_history.size() - 1 : std::max(0, g_history_pos - 1);
        else if (g_history_pos >= 0 && ++g_history_pos >= (int)g_history.size())
            g_history_pos = -1;
        data->DeleteChars(0, data->BufTextLen);
        if (g_history_pos >= 0)
            data->InsertChars(0, g_history[g_history_pos].c_str());
    } else if (data->EventFlag == ImGuiInputTextFlags_CallbackCompletion) {
        std::string tok = first_token(data->Buf);
        std::vector<Match> m;
        if (tok.empty())
            return 0;
        r1_complete(tok.c_str(), 256, collect_match, &m);
        if (m.empty())
            return 0;
        /* complete to the longest prefix all matches share; a single match also gets a space */
        std::string common = m[0].name;
        for (size_t i = 1; i < m.size(); ++i) {
            size_t n = 0;
            while (n < common.size() && n < m[i].name.size() &&
                   tolower((unsigned char)common[n]) == tolower((unsigned char)m[i].name[n]))
                ++n;
            common.resize(n);
        }
        if (common.size() < tok.size())
            return 0;
        const char *rest = strstr(data->Buf, tok.c_str());
        std::string tail = rest ? std::string(rest + tok.size()) : std::string();
        std::string line = common + (m.size() == 1 && tail.empty() ? " " : "") + tail;
        data->DeleteChars(0, data->BufTextLen);
        data->InsertChars(0, line.c_str());
    }
    return 0;
}

/* ---- stats panel (F7 / cx_statspanel) ----
 * The stats overlay's settings and per-flag overrides (stats.c). Every change is a cx_stats line run on the game
 * thread after the frame, the same command a player can type, so the panel holds no state of its own beyond the
 * edit fields. Values come from stats_get_view / stats_find_flags, which read only memory stats.c owns and the
 * secure buffer (no asset lookups on the render thread). */
static void stats_exec(const char *fmt, ...)
{
    char line[192];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf(line, sizeof line - 1, fmt, ap);
    va_end(ap);
    line[sizeof line - 1] = 0;
    g_pending_exec.push_back(line);
    InterlockedIncrement(&g_pending_count);
}

static void draw_stats(void)
{
    static stats_view edit;
    static bool edit_loaded;
    static char search[64] = "_rank";
    static stats_flag_row rows[100];
    static int flag_edit[2048];  /* by flag index */
    static bool flag_edited[2048];
    stats_view v;
    bool open = true;
    int n, i;
    stats_get_view(&v);
    ImGui::SetNextWindowSize(ImVec2(620 * (ImGui::GetFontSize() / 13.0f), 560 * (ImGui::GetFontSize() / 13.0f)), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(BRAND_STATS_TITLE, &open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::End();
        if (!open)
            g_stats_open = 0;
        return;
    }
    if (!open)
        g_stats_open = 0;
    if (!edit_loaded || ImGui::IsWindowAppearing()) {
        stats_flag_row probe[1];
        edit = v;
        edit_loaded = true;
        r1_log("overlay: stats panel open (overlay %s, level %d, %d replaced values, tables %s, flag search %s)\n",
               v.on ? "on" : "off", v.level, v.replaced, v.tables ? "loaded" : "not loaded",
               stats_find_flags("", probe, 1) ? "ready" : "empty");
    }
    if (!v.tables) {
        ImGui::TextDisabled("Waiting for the rank and unlock tables (they load once Demonware is up).");
        ImGui::End();
        return;
    }
    bool on = v.on != 0;
    if (ImGui::Checkbox("Overlay on", &on))
        stats_exec("cx_stats %d", on ? 1 : 0);
    ImGui::SameLine();
    ImGui::TextDisabled("%d values replaced, %d overrides; off puts the profile's own values back", v.replaced,
                        v.overrides);
    ImGui::Separator();
    ImGui::PushItemWidth(140 * (ImGui::GetFontSize() / 13.0f));
    ImGui::SliderInt("Level", &edit.level, 1, v.max_level);
    ImGui::SameLine();
    ImGui::SliderInt("Prestige", &edit.prestige, 0, v.max_prestige);
    ImGui::InputInt("XP in rank (-1 = keep)", &edit.xp);
    ImGui::InputInt("Gate flag level", &edit.flags);
    ImGui::SameLine();
    if (v.has_wallet)
        ImGui::TextDisabled("(weapon XP: QA only)");
    else
        ImGui::InputInt("Weapon XP", &edit.weapon_xp);
    if (v.has_wallet) {
        ImGui::InputInt("COD points (-1 = keep)", &edit.cp, 100, 10000);
        ImGui::SameLine();
        ImGui::InputInt("Coins (-1 = keep)", &edit.coins, 100, 10000);
    }
    ImGui::PopItemWidth();
    if (ImGui::Button("Apply")) {
        stats_exec("cx_stats level %d prestige %d xp %d flags %d weaponxp %d", edit.level, edit.prestige, edit.xp,
                   edit.flags, edit.weapon_xp);
        if (v.has_wallet)
            stats_exec("cx_stats cp %d coins %d", edit.cp, edit.coins);
    }
    ImGui::SameLine();
    if (ImGui::Button("Revert fields"))
        edit = v;
    ImGui::SameLine();
    if (ImGui::Button("Clear all overrides"))
        stats_exec("cx_stats clearall");
    ImGui::Separator();
    if (ImGui::BeginTabBar("##stats_tabs")) {
        if (ImGui::BeginTabItem("Unlock Flags")) {
            ImGui::SetNextItemWidth(260 * (ImGui::GetFontSize() / 13.0f));
            ImGui::InputText("Find unlock flags", search, sizeof search);
            n = stats_find_flags(search, rows, 100);
            ImGui::SameLine();
            ImGui::TextDisabled("%d%s shown", n, n == 100 ? "+" : "");
            if (ImGui::BeginTable("##flags", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV,
                                  ImVec2(0, ImGui::GetContentRegionAvail().y))) {
                ImGui::TableSetupScrollFreeze(0, 1);
                ImGui::TableSetupColumn("Flag", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("Live", ImGuiTableColumnFlags_WidthFixed, 50 * (ImGui::GetFontSize() / 13.0f));
                ImGui::TableSetupColumn("Profile", ImGuiTableColumnFlags_WidthFixed, 55 * (ImGui::GetFontSize() / 13.0f));
                ImGui::TableSetupColumn("Override", ImGuiTableColumnFlags_WidthFixed, 110 * (ImGui::GetFontSize() / 13.0f));
                ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 90 * (ImGui::GetFontSize() / 13.0f));
                ImGui::TableHeadersRow();
                for (i = 0; i < n; i++) {
                    ImGui::PushID(i);
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(rows[i].name);
                    ImGui::TableNextColumn();
                    ImGui::Text("%d", rows[i].live);
                    ImGui::TableNextColumn();
                    if (rows[i].profile >= 0)
                        ImGui::Text("%d", rows[i].profile);
                    else
                        ImGui::TextDisabled("-");
                    ImGui::TableNextColumn();
                    int fi = rows[i].index & 2047;
                    if (!flag_edited[fi])
                        flag_edit[fi] = rows[i].override >= 0 ? rows[i].override : rows[i].live;
                    ImGui::SetNextItemWidth(-1);
                    if (ImGui::InputInt("##v", &flag_edit[fi], 1, 10))
                        flag_edited[fi] = true;
                    ImGui::TableNextColumn();
                    if (ImGui::SmallButton("Set")) {
                        stats_exec("cx_stats flag %s %d", rows[i].name, flag_edit[fi]);
                        flag_edited[fi] = false;
                    }
                    if (rows[i].override >= 0) {
                        ImGui::SameLine();
                        if (ImGui::SmallButton("Clear")) {
                            stats_exec("cx_stats flag %s clear", rows[i].name);
                            flag_edited[fi] = false;
                        }
                    }
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
            ImGui::EndTabItem();
        }
        if (v.has_wallet && ImGui::BeginTabItem("Inventory & Consumables")) {
            static stats_inv_row inv_rows[32];
            static int inv_val[32];
            static int custom_id = 50000, custom_val = 10;
            int inv_n = stats_get_inventory(inv_rows, 32);
            float scale = ImGui::GetFontSize() / 13.0f;
            if (ImGui::SmallButton("Sync from Backend"))
                stats_exec("cx_stats invsync");
            ImGui::SameLine();
            ImGui::TextDisabled("Live memory + store319.sqlite stay in lockstep; Set = exact qty, +Add = pending delta");
            if (ImGui::BeginTable("##inv", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV,
                                  ImVec2(0, ImGui::GetContentRegionAvail().y - 34 * scale))) {
                ImGui::TableSetupScrollFreeze(0, 1);
                ImGui::TableSetupColumn("Item", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("ID", ImGuiTableColumnFlags_WidthFixed, 52 * scale);
                ImGui::TableSetupColumn("Live", ImGuiTableColumnFlags_WidthFixed, 48 * scale);
                ImGui::TableSetupColumn("Backend", ImGuiTableColumnFlags_WidthFixed, 58 * scale);
                ImGui::TableSetupColumn("Qty / Delta", ImGuiTableColumnFlags_WidthFixed, 100 * scale);
                ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 96 * scale);
                ImGui::TableHeadersRow();
                for (i = 0; i < inv_n; i++) {
                    ImGui::PushID(1000 + i);
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::Text("%s (%s)", inv_rows[i].name, inv_rows[i].category);
                    ImGui::TableNextColumn();
                    ImGui::TextDisabled("%d", inv_rows[i].item_id);
                    ImGui::TableNextColumn();
                    if (inv_rows[i].live >= 0)
                        ImGui::Text("%d", inv_rows[i].live);
                    else
                        ImGui::TextDisabled("-");
                    ImGui::TableNextColumn();
                    if (inv_rows[i].backend >= 0)
                        ImGui::Text("%d", inv_rows[i].backend);
                    else
                        ImGui::TextDisabled("-");
                    ImGui::TableNextColumn();
                    if (inv_val[i] == 0)
                        inv_val[i] = 10;
                    ImGui::SetNextItemWidth(-1);
                    ImGui::InputInt("##iv", &inv_val[i], 1, 10);
                    ImGui::TableNextColumn();
                    if (ImGui::SmallButton("Set"))
                        stats_exec("cx_stats item %d %d", inv_rows[i].item_id, inv_val[i]);
                    ImGui::SameLine();
                    if (ImGui::SmallButton("+Add"))
                        stats_exec("cx_stats itemadd %d %d", inv_rows[i].item_id, inv_val[i]);
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
            ImGui::Separator();
            ImGui::PushItemWidth(90 * scale);
            ImGui::InputInt("Item ID", &custom_id, 0, 0);
            ImGui::SameLine();
            ImGui::InputInt("Qty / Delta", &custom_val, 1, 10);
            ImGui::PopItemWidth();
            ImGui::SameLine();
            if (ImGui::Button("Set ID"))
                stats_exec("cx_stats item %d %d", custom_id, custom_val);
            ImGui::SameLine();
            if (ImGui::Button("+Add ID"))
                stats_exec("cx_stats itemadd %d %d", custom_id, custom_val);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
}

static void draw_console(void)
{
    ImGuiViewport *vp = ImGui::GetMainViewport();
    /* drops down like IW4's console: eased over ~0.15 s */
    g_console_slide = std::min(1.0f, g_console_slide + ImGui::GetIO().DeltaTime * 7.0f);
    float ease = 1.0f - (1.0f - g_console_slide) * (1.0f - g_console_slide);
    float height = std::floor(vp->Size.y * (g_console_tall ? 0.85f : 0.42f) * ease);
    if (height < ImGui::GetFrameHeightWithSpacing() * 3)
        height = ImGui::GetFrameHeightWithSpacing() * 3;
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(ImVec2(vp->Size.x, height));
    ImGui::SetNextWindowBgAlpha(0.90f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::Begin("##r1console", NULL,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                 ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                 ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImGui::PopStyleVar();

    float footer = ImGui::GetStyle().ItemSpacing.y + ImGui::GetFrameHeightWithSpacing();
    ImGui::BeginChild("##output", ImVec2(0, -footer), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
    {
        bool stick = ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 2.0f;
        LONG added = g_lines_added;
        EnterCriticalSection(&g_lines.cs);
        ImGuiListClipper clipper;
        clipper.Begin((int)g_line_list.size());
        while (clipper.Step())
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
                draw_colored(g_line_list[i]);
        LeaveCriticalSection(&g_lines.cs);
        if (added != g_lines_seen && stick)
            ImGui::SetScrollHereY(1.0f);
        g_lines_seen = added;
        /* the input keeps focus, so page keys scroll the output from here */
        float page = ImGui::GetWindowHeight() * 0.8f;
        if (ImGui::IsKeyPressed(ImGuiKey_PageUp))
            ImGui::SetScrollY(std::max(0.0f, ImGui::GetScrollY() - page));
        if (ImGui::IsKeyPressed(ImGuiKey_PageDown))
            ImGui::SetScrollY(std::min(ImGui::GetScrollMaxY(), ImGui::GetScrollY() + page));
    }
    ImGui::EndChild();
    {
        /* separator with the version on the right, where IW4 printed its build */
        ImVec2 p = ImGui::GetCursorScreenPos();
        float w = ImGui::GetContentRegionAvail().x;
        char tag[80];
        _snprintf(tag, sizeof tag, "%.0f fps | " BRAND_NAME " " R1_VERSION_LONG " | %s", ImGui::GetIO().Framerate, r1_build());
        tag[sizeof tag - 1] = 0;
        ImVec2 ts = ImGui::CalcTextSize(tag);
        ImDrawList *dl = ImGui::GetWindowDrawList();
        float y = p.y + ImGui::GetStyle().ItemSpacing.y * 0.5f;
        dl->AddLine(ImVec2(p.x, y), ImVec2(p.x + w - ts.x - 12.0f, y), ImGui::GetColorU32(ImVec4(0.85f, 0.55f, 0.15f, 0.8f)));
        dl->AddText(ImVec2(p.x + w - ts.x, y - ts.y * 0.5f), ImGui::GetColorU32(ImGuiCol_TextDisabled), tag);
        ImGui::Dummy(ImVec2(w, ImGui::GetStyle().ItemSpacing.y));
    }
    if (ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_L))
        clear_console();

    ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.3f, 1.0f), "]");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1);
    if (g_focus_console) {
        ImGui::SetKeyboardFocusHere();
        g_focus_console = 0;
    }
    if (ImGui::InputText("##input", g_input, sizeof g_input,
                         ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackHistory |
                         ImGuiInputTextFlags_CallbackCompletion, input_callback)) {
        std::string line = g_input;
        size_t a = line.find_first_not_of(" /\\"), b = line.find_last_not_of(' ');
        line = a == std::string::npos ? "" : line.substr(a, b - a + 1);
        if (!line.empty()) {
            add_history(line);
            if (!_stricmp(line.c_str(), "clear") || !_stricmp(line.c_str(), "cls")) {
                clear_console();
            } else {
                overlay_print(("]" + line + "\n").c_str());
                g_pending_exec.push_back(line);
                InterlockedIncrement(&g_pending_count);
            }
        }
        g_history_pos = -1;
        g_input[0] = 0;
        ImGui::SetKeyboardFocusHere(-1);
    }
    ImVec2 below(vp->Pos.x + 24.0f, vp->Pos.y + height + 2.0f);
    ImGui::End();

    refresh_matches();
    if (!g_matches.empty()) {
        ImGui::SetNextWindowPos(below);
        ImGui::SetNextWindowBgAlpha(0.92f);
        ImGui::Begin("##r1complete", NULL,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                     ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings);
        /* name | type | value | what it accepts (and the default when the value differs) */
        if (ImGui::BeginTable("##m", 4, ImGuiTableFlags_SizingFixedFit)) {
            for (size_t i = 0; i < g_matches.size(); ++i) {
                const Match &m = g_matches[i];
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(m.name.c_str());
                ImGui::TableNextColumn();
                if (m.type_id < 0) {
                    /* a command: what it takes (docs/CLIENT.md, command_usage.h) and what it does */
                    ImGui::TextColored(ImVec4(0.95f, 0.95f, 0.95f, 0.7f), "command");
                    if (m.value.empty())
                        continue;
                    ImGui::TableNextColumn();
                    ImGui::TextColored(ImVec4(0.75f, 0.9f, 0.75f, 1.0f), "%s", m.value.c_str());
                    ImGui::TableNextColumn();
                    std::string what = m.domain.size() > 90 ? m.domain.substr(0, 87) + "..." : m.domain;
                    ImGui::TextDisabled("%s", what.c_str());
                    continue;
                }
                ImGui::TextColored(type_colour(m.type_id), "%s", m.type.c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(m.value.c_str());
                ImGui::TableNextColumn();
                std::string acc = m.domain.size() > 90 ? m.domain.substr(0, 87) + "..." : m.domain;
                if (m.is_default)
                    ImGui::TextDisabled("%s", acc.c_str());
                else
                    ImGui::TextDisabled("%s   default %s", acc.c_str(), m.reset.c_str());
            }
            ImGui::EndTable();
        }
        if (g_matches.size() >= 64)
            ImGui::TextDisabled("more...");
        ImGui::End();
    }
}

/* ---- server browser ---- */

struct Server {
    unsigned ip;               /* network order */
    unsigned short port;       /* host order */
    bool answered;
    bool password;
    int ping, clients, humans, maxclients;
    std::string address, host, map, gametype, compat; /* compat: its r1_compat, "" when it declares none */
    std::string gamename, wfirst, ncs;                 /* codoMP_319's join-check keys (r1-mod COMPATIBILITY.md) */
    std::string blocked;       /* why this client cannot join it ("" = it can) */
    ULONGLONG sent;
};

#define DEFAULT_PORT 28960 /* = DEFAULT_JOIN_PORT (components.h) */
extern "C" int ncs319_expected_first(const char *map, unsigned *checksum); /* checksum.c */
extern "C" const char *match_gamename(void);                               /* match.c: "CoDOL319" / "CoDOLQA" */
extern "C" void match_join(const char *ip, unsigned short port, const char *password, const char *map,
                           const char *mode);                              /* match.c, any thread */

static std::vector<Server> g_servers;      /* under g_browser */
static std::string g_browser_status = "Not refreshed yet";
static volatile LONG g_refreshing;
static volatile LONG g_browser_seq = 1;
static ULONGLONG g_last_refresh;
static int g_selected = -1;
static bool g_hide_empty, g_hide_full, g_compatible_only = true;
static int g_max_ping;                     /* 0 = any */
static int g_tab;                          /* 0 internet, 1 favourites, 2 recent */
static char g_filter[64];

/* ---- favourites and recent servers: <dll folder>\r1-mod_servers.txt, lines "fav <ip:port>" / "recent <ip:port>" ----
 * (newest recent first, at most 20). Read at the first refresh, written on every change; under g_browser. */
static std::vector<std::string> g_favourites, g_recent;
static bool g_lists_loaded;

static std::string servers_file(void)
{
    return std::string(r1_dir()) + "r1-mod_servers.txt";
}

static void load_server_lists(void)
{
    if (g_lists_loaded)
        return;
    g_lists_loaded = true;
    FILE *f = fopen(servers_file().c_str(), "rb");
    if (!f)
        return;
    char line[160];
    while (fgets(line, sizeof line, f)) {
        char kind[16], addr[128];
        if (sscanf(line, "%15s %127s", kind, addr) != 2)
            continue;
        if (!strcmp(kind, "fav"))
            g_favourites.push_back(addr);
        else if (!strcmp(kind, "recent") && g_recent.size() < 20)
            g_recent.push_back(addr);
    }
    fclose(f);
}

static void save_server_lists(void)
{
    FILE *f = fopen(servers_file().c_str(), "wb");
    if (!f)
        return;
    fputs("# " BRAND_NAME " server browser: favourites and recent joins\n", f);
    for (size_t i = 0; i < g_favourites.size(); ++i)
        fprintf(f, "fav %s\n", g_favourites[i].c_str());
    for (size_t i = 0; i < g_recent.size(); ++i)
        fprintf(f, "recent %s\n", g_recent[i].c_str());
    fclose(f);
}

static bool in_list(const std::vector<std::string> &l, const std::string &a)
{
    return std::find(l.begin(), l.end(), a) != l.end();
}

static bool parse_hostport(const char *s, sockaddr_in *out, unsigned short defport)
{
    char host[128];
    const char *colon = strrchr(s, ':');
    size_t n = colon ? (size_t)(colon - s) : strlen(s);
    addrinfo hints = {0}, *res = NULL;
    if (n >= sizeof host)
        return false;
    memcpy(host, s, n);
    host[n] = 0;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(host, NULL, &hints, &res) != 0 || !res)
        return false;
    *out = *(sockaddr_in *)res->ai_addr;
    out->sin_port = htons(colon ? (unsigned short)atoi(colon + 1) : defport);
    freeaddrinfo(res);
    return true;
}

static std::string info_value(const std::string &info, const char *key)
{
    /* \key\value\key\value... */
    size_t i = 0;
    while (i < info.size()) {
        if (info[i] == '\\')
            ++i;
        size_t k = info.find('\\', i);
        if (k == std::string::npos)
            break;
        size_t v = info.find('\\', k + 1);
        if (v == std::string::npos)
            v = info.size();
        if (!_stricmp(info.substr(i, k - i).c_str(), key))
            return info.substr(k + 1, v - k - 1);
        i = v;
    }
    return "";
}

static bool is_local_usermap(const char *map)
{
    char exe[MAX_PATH], path[MAX_PATH];
    char *slash;
    if (!map || !map[0] || strlen(map) > 63 || strpbrk(map, "\\/.:"))
        return false;
    if (!GetModuleFileNameA(NULL, exe, sizeof exe))
        return false;
    slash = strrchr(exe, '\\');
    if (!slash)
        slash = strrchr(exe, '/');
    if (!slash)
        return false;
    slash[1] = '\0';
    _snprintf(path, sizeof path - 1, "%susermaps\\%s\\%s.ff", exe, map, map);
    path[sizeof path - 1] = '\0';
    return GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
}

/* Why this client cannot join a server, "" when it can. codoMP_319 now computes r1_wfirst natively from v461 zones,
 * so maps / usermaps without a debug r1-mod_ncs319_<map>.tsv file (and local usermaps in usermaps/<map>/<map>.ff)
 * are never blocked by missing or stale .tsv files. */
static std::string join_blocker(const Server &sv)
{
    if (!sv.answered)
        return "";
    const char *mine = match_gamename();
    if (!sv.gamename.empty() && _stricmp(sv.gamename.c_str(), mine))
        return "this server is for " + sv.gamename + ", this client is " + mine;
    if (!sv.wfirst.empty() && !strcmp(mine, "CoDOL319")) {
        int srv_first = atoi(sv.wfirst.c_str());
        if (srv_first <= 0 || srv_first >= 2048)
            return "server reported invalid r1_wfirst (" + sv.wfirst + ")";
        if (!is_local_usermap(sv.map.c_str())) {
            unsigned crc = 0;
            int first = ncs319_expected_first(sv.map.c_str(), &crc);
            if (first > 0 && first != srv_first) {
                char why[200];
                _snprintf(why, sizeof why - 1, "composed weapons start at %s on the server and at %d on this client on %s "
                          "(the join would end in error 181)", sv.wfirst.c_str(), first, sv.map.c_str());
                why[sizeof why - 1] = 0;
                return why;
            }
        }
    }
    return "";
}

static DWORD WINAPI refresh_thread(LPVOID unused)
{
    (void)unused;
    std::vector<Server> list;
    std::string status;
    sockaddr_in master;
    SOCKET s = INVALID_SOCKET;
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    do {
        if (!parse_hostport(g_master, &master, R1_DEFAULT_MASTER_PORT)) {
            status = std::string("Cannot resolve master ") + g_master;
            break;
        }
        s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (s == INVALID_SOCKET) {
            status = "Cannot open a UDP socket";
            break;
        }
        DWORD timeout = 100;
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof timeout);
        std::string req = std::string(OOB) + "getservers " + match_gamename() + " 6 full empty";
        sendto(s, req.data(), (int)req.size(), 0, (sockaddr *)&master, sizeof master);

        bool eot = false, any = false;
        ULONGLONG until = GetTickCount64() + 1500;
        while (!eot && GetTickCount64() < until) {
            char buf[2048];
            sockaddr_in from;
            int fl = sizeof from;
            int n = recvfrom(s, buf, sizeof buf, 0, (sockaddr *)&from, &fl);
            static const char head[] = "\xff\xff\xff\xffgetserversResponse";
            if (n < (int)sizeof head - 1 || from.sin_addr.s_addr != master.sin_addr.s_addr ||
                memcmp(buf, head, sizeof head - 1))
                continue;
            any = true;
            for (int i = sizeof head - 1; i < n; ++i) {
                if (buf[i] != '\\')
                    continue;
                if (i + 4 <= n && !memcmp(buf + i + 1, "EOT", 3)) {
                    eot = true;
                    break;
                }
                if (i + 7 > n)
                    break;
                Server sv = Server();
                memcpy(&sv.ip, buf + i + 1, 4);
                sv.port = (unsigned short)(((unsigned char)buf[i + 5] << 8) | (unsigned char)buf[i + 6]);
                in_addr a;
                a.s_addr = sv.ip;
                char addr[32];
                _snprintf(addr, sizeof addr, "%s:%u", inet_ntoa(a), sv.port);
                sv.address = addr;
                sv.ping = -1;
                list.push_back(sv);
                i += 6;
            }
        }
        /* favourites and recent servers are asked too, listed by the master or not */
        std::vector<std::string> extra;
        EnterCriticalSection(&g_browser.cs);
        load_server_lists();
        extra = g_favourites;
        extra.insert(extra.end(), g_recent.begin(), g_recent.end());
        LeaveCriticalSection(&g_browser.cs);
        for (size_t e = 0; e < extra.size(); ++e) {
            sockaddr_in a;
            if (!parse_hostport(extra[e].c_str(), &a, DEFAULT_PORT))
                continue;
            bool have = false;
            for (size_t i = 0; i < list.size() && !have; ++i)
                have = list[i].ip == a.sin_addr.s_addr && list[i].port == ntohs(a.sin_port);
            if (have)
                continue;
            Server sv = Server();
            sv.ip = a.sin_addr.s_addr;
            sv.port = ntohs(a.sin_port);
            char addr[32];
            _snprintf(addr, sizeof addr, "%s:%u", inet_ntoa(a.sin_addr), sv.port);
            sv.address = addr;
            sv.ping = -1;
            list.push_back(sv);
        }
        if (!any && list.empty()) {
            status = std::string("The master at ") + g_master + " did not answer (is the backend's master running?)";
            break;
        }

        size_t answered = 0;
        /* two rounds: whoever did not answer the first getinfo is asked once more */
        for (int round = 0; round < 2 && answered < list.size(); ++round) {
        for (size_t i = 0; i < list.size(); ++i) {
            if (list[i].answered)
                continue;
            sockaddr_in to = {0};
            to.sin_family = AF_INET;
            to.sin_addr.s_addr = list[i].ip;
            to.sin_port = htons(list[i].port);
            std::string q = std::string(OOB) + "getinfo r1mod";
            list[i].sent = GetTickCount64();
            sendto(s, q.data(), (int)q.size(), 0, (sockaddr *)&to, sizeof to);
        }
        until = GetTickCount64() + (round ? 1200 : 2000);
        while (answered < list.size() && GetTickCount64() < until) {
            char buf[4096];
            sockaddr_in from;
            int fl = sizeof from;
            int n = recvfrom(s, buf, sizeof buf - 1, 0, (sockaddr *)&from, &fl);
            static const char head[] = "\xff\xff\xff\xffinfoResponse";
            if (n < (int)sizeof head - 1 || memcmp(buf, head, sizeof head - 1))
                continue;
            buf[n] = 0;
            ULONGLONG now = GetTickCount64();
            for (size_t i = 0; i < list.size(); ++i) {
                Server &sv = list[i];
                if (sv.answered || sv.ip != from.sin_addr.s_addr || sv.port != ntohs(from.sin_port))
                    continue;
                const char *nl = strchr(buf, '\n');
                std::string info = to_utf8(nl ? nl + 1 : "");
                sv.answered = true;
                sv.ping = (int)(now - sv.sent);
                sv.host = strip_colors(info_value(info, "hostname"));
                sv.map = info_value(info, "mapname");
                sv.gametype = info_value(info, "gametype");
                sv.clients = atoi(info_value(info, "clients").c_str());
                std::string humans = info_value(info, "g_humanplayers");
                sv.humans = humans.empty() ? sv.clients : atoi(humans.c_str());
                sv.maxclients = atoi(info_value(info, "sv_maxclients").c_str());
                sv.password = info_value(info, "pswrd") == "1";
                sv.compat = info_value(info, "r1_compat");
                sv.gamename = info_value(info, "gamename");
                sv.wfirst = info_value(info, "r1_wfirst");
                sv.ncs = info_value(info, "r1_ncs");
                ++answered;
                break;
            }
        }
        }
        for (size_t i = 0; i < list.size(); ++i)
            list[i].blocked = join_blocker(list[i]);
        char line[160];
        _snprintf(line, sizeof line, "%u server%s listed, %u answered%s", (unsigned)list.size(),
                  list.size() == 1 ? "" : "s", (unsigned)answered, any ? "" : " (the master did not answer)");
        status = line;
    } while (0);
    if (s != INVALID_SOCKET)
        closesocket(s);

    EnterCriticalSection(&g_browser.cs);
    if (!list.empty() || g_servers.empty()) {
        g_servers.swap(list);
        g_selected = -1;
    } else {
        status += "; the last list is kept";  /* a failed refresh does not wipe what was there */
    }
    g_browser_status = status;
    InterlockedIncrement(&g_browser_seq);
    LeaveCriticalSection(&g_browser.cs);
    r1_log("browser: %s\n", status.c_str());
    InterlockedExchange(&g_refreshing, 0);
    return 0;
}

static void start_refresh(void)
{
    if (InterlockedCompareExchange(&g_refreshing, 1, 0) != 0)
        return;
    g_last_refresh = GetTickCount64();
    EnterCriticalSection(&g_browser.cs);
    g_browser_status = std::string("Refreshing from ") + g_master + "...";
    InterlockedIncrement(&g_browser_seq);
    LeaveCriticalSection(&g_browser.cs);
    HANDLE t = CreateThread(NULL, 0, refresh_thread, NULL, 0, NULL);
    if (t)
        CloseHandle(t);
    else
        InterlockedExchange(&g_refreshing, 0);
}

/* ---- message of the day (Plutonium / TeknoMW3 style) ----
 * r1-server reports sv_motd and its hostname in its getinfo reply. When a join starts (cx_match / cx_start, so the
 * browser too) the server is asked once; match.c puts the answer into the game's own loading-screen tip (the
 * setLoadingHint UI command), so nothing is drawn by r1-mod. The text is kept as the server sent it (the game's
 * character set, not UTF-8); match.c reduces it to plain text before the UI sees it. */
static std::string g_motd_host, g_motd_text;  /* under g_browser */
static volatile LONG g_motd_seq;

struct MotdQuery {
    sockaddr_in to;
    LONG seq;
};

static DWORD WINAPI motd_thread(LPVOID param)
{
    MotdQuery *q = (MotdQuery *)param;
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s != INVALID_SOCKET) {
        DWORD timeout = 250;
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof timeout);
        static const char head[] = "\xff\xff\xff\xffinfoResponse";
        for (int attempt = 0; attempt < 4; ++attempt) {
            std::string req = std::string(OOB) + "getinfo r1motd";
            sendto(s, req.data(), (int)req.size(), 0, (sockaddr *)&q->to, sizeof q->to);
            char buf[4096];
            sockaddr_in from;
            int fl = sizeof from;
            int n = recvfrom(s, buf, sizeof buf - 1, 0, (sockaddr *)&from, &fl);
            if (n < (int)sizeof head - 1 || memcmp(buf, head, sizeof head - 1) ||
                from.sin_addr.s_addr != q->to.sin_addr.s_addr)
                continue;
            buf[n] = 0;
            const char *nl = strchr(buf, '\n');
            std::string info = nl ? nl + 1 : "";
            std::string host = info_value(info, "hostname"), motd = info_value(info, "sv_motd");
            std::string color = info_value(info, "sv_customTextColor");
            if (q->seq == g_motd_seq) {
                textcolor_set_custom(color.c_str()); /* ^; is this server's colour */
                compat_server_answer(info_value(info, "r1_compat").c_str());
                EnterCriticalSection(&g_browser.cs);
                g_motd_host = host;
                g_motd_text = motd;
                LeaveCriticalSection(&g_browser.cs);
                if (!motd.empty())
                    r1_log("%s^7: %s\n", to_utf8(host.c_str()).c_str(), to_utf8(motd.c_str()).c_str());
            }
            break;
        }
        closesocket(s);
    }
    delete q;
    return 0;
}

extern "C" void overlay_motd_query(const char *ip, unsigned short port)
{
    MotdQuery *q = new MotdQuery();
    char addr[80];
    _snprintf(addr, sizeof addr - 1, "%s:%u", ip, port);
    addr[sizeof addr - 1] = 0;
    q->seq = InterlockedIncrement(&g_motd_seq);
    EnterCriticalSection(&g_browser.cs);
    g_motd_host.clear();
    g_motd_text.clear();
    LeaveCriticalSection(&g_browser.cs);
    if (!parse_hostport(addr, &q->to, port)) {
        delete q;
        return;
    }
    HANDLE t = CreateThread(NULL, 0, motd_thread, q, 0, NULL);
    if (t)
        CloseHandle(t);
    else
        delete q;
}

extern "C" int overlay_motd_get(char *host, int host_size, char *motd, int motd_size)
{
    int have;
    EnterCriticalSection(&g_browser.cs);
    have = !g_motd_text.empty();
    _snprintf(host, host_size - 1, "%s", g_motd_host.c_str());
    host[host_size - 1] = 0;
    _snprintf(motd, motd_size - 1, "%s", g_motd_text.c_str());
    motd[motd_size - 1] = 0;
    LeaveCriticalSection(&g_browser.cs);
    return have;
}

static std::string pretty_map(const std::string &map)
{
    static const char *const names[][2] = {
        {"mp_terminal_cls", "Terminal"}, {"mp_seatown", "Seatown"}, {"mp_mideast", "Mideast"},
        {"mp_crash_tropical", "Crash Tropical"}, {"mp_killhouse_sh", "Killhouse"},
        {"mp_shipment_long", "Shipment Long"}, {"mp_rust_long", "Rust Long"}, {"mp_cargoship", "Cargoship"},
        {"mp_bridge", "Bridge"}, {"mp_boomtown", "Boomtown"}, {"mp_subbase_sh", "Sub Base"},
        {"mp_suburbs", "Suburbs"}, {"mp_mountain", "Mountain"}, {"mp_firingrange", "Firing Range"},
        {"mp_seatown", "Seatown"}, {"mp_dr_box", "Box"}, {"mp_dr_cistern", "Cistern"},
        {"mp_ambush_sh", "Ambush"}, {"mp_abandon_sh_mk", "Abandon"}, {"mp_cha_quad", "Quad"},
        {"mp_con_spring", "Construction"}, {"mp_hunted_spring", "Hunted"}, {"mp_nuked", "Nuketown"},
    };
    for (size_t i = 0; i < sizeof names / sizeof names[0]; ++i)
        if (map == names[i][0])
            return names[i][1];
    return map;
}

static const char *pretty_gametype(const std::string &g)
{
    static const char *const names[][2] = {
        {"war", "Team Deathmatch"}, {"dm", "Free-for-all"}, {"dom", "Domination"}, {"sd", "Search and Destroy"},
        {"sab", "Sabotage"}, {"koth", "Headquarters"}, {"ctf", "Capture the Flag"}, {"conf", "Kill Confirmed"},
        {"dd", "Demolition"}, {"gun", "Gun Game"}, {"infect", "Infected"},
    };
    for (size_t i = 0; i < sizeof names / sizeof names[0]; ++i)
        if (g == names[i][0])
            return names[i][1];
    return g.c_str();
}

static Server g_pw_server;          /* the server the password prompt is for */
static char g_pw_input[64];
static bool g_pw_open;

static void remember_recent(const std::string &address)
{
    EnterCriticalSection(&g_browser.cs);
    load_server_lists();
    g_recent.erase(std::remove(g_recent.begin(), g_recent.end(), address), g_recent.end());
    g_recent.insert(g_recent.begin(), address);
    if (g_recent.size() > 20)
        g_recent.resize(20);
    save_server_lists();
    LeaveCriticalSection(&g_browser.cs);
}

/* the join itself: match_join (match.c) with the map and mode the browser already has, so the client preloads
 * without asking the server again; the password goes to the backend only */
static void join_now(const Server &sv, const char *password)
{
    in_addr a;
    a.s_addr = sv.ip;
    r1_log("%s", ("^3Joining " + (sv.host.empty() ? sv.address : sv.host) + " (" + sv.address + ")\n").c_str());
    remember_recent(sv.address);
    /* off the render thread (it holds the overlay lock; the join queues console commands) */
    struct JoinArgs { char ip[32], pw[64], map[64], mode[32]; unsigned short port; };
    JoinArgs *j = new JoinArgs();
    _snprintf(j->ip, sizeof j->ip - 1, "%s", inet_ntoa(a));
    _snprintf(j->pw, sizeof j->pw - 1, "%s", password ? password : "");
    _snprintf(j->map, sizeof j->map - 1, "%s", sv.map.c_str());
    _snprintf(j->mode, sizeof j->mode - 1, "%s", sv.gametype.c_str());
    j->port = sv.port;
    HANDLE t = CreateThread(NULL, 0, [](LPVOID p) -> DWORD {
        JoinArgs *j = (JoinArgs *)p;
        match_join(j->ip, j->port, j->pw[0] ? j->pw : NULL, j->map, j->mode);
        SecureZeroMemory(j, sizeof *j);
        delete j;
        return 0;
    }, j, 0, NULL);
    if (t) {
        CloseHandle(t);
    } else {
        SecureZeroMemory(j, sizeof *j);
        delete j;
    }
    g_browser_open = 0;
    g_console_open = 0;
}

static void join_server(const Server &sv)
{
    if (!sv.blocked.empty()) {
        r1_log("%s", ("^1Not joining " + (sv.host.empty() ? sv.address : sv.host) + ": " + sv.blocked + "\n").c_str());
        return;
    }
    if (sv.password) {
        g_pw_server = sv;
        SecureZeroMemory(g_pw_input, sizeof g_pw_input);
        g_pw_open = true;
        return;
    }
    join_now(sv, NULL);
}

/* the join password prompt (a server with pswrd 1); the text is not echoed, logged or kept */
static void draw_password_prompt(void)
{
    if (g_pw_open) {
        ImGui::OpenPopup("Join password###r1joinpw");
        g_pw_open = false;
    }
    if (!ImGui::BeginPopupModal("Join password###r1joinpw", NULL, ImGuiWindowFlags_AlwaysAutoResize))
        return;
    ImGui::Text("%s needs a join password", g_pw_server.host.empty() ? g_pw_server.address.c_str()
                                                                     : g_pw_server.host.c_str());
    if (ImGui::IsWindowAppearing())
        ImGui::SetKeyboardFocusHere();
    bool go = ImGui::InputText("##pw", g_pw_input, sizeof g_pw_input,
                               ImGuiInputTextFlags_Password | ImGuiInputTextFlags_EnterReturnsTrue);
    if (ImGui::Button("Join") || go) {
        join_now(g_pw_server, g_pw_input);
        SecureZeroMemory(g_pw_input, sizeof g_pw_input);
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        SecureZeroMemory(g_pw_input, sizeof g_pw_input);
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

static void draw_browser(void)
{
    ImGuiViewport *vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowSize(ImVec2(std::min(980.0f, vp->Size.x - 40), std::min(560.0f, vp->Size.y - 80)),
                             ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + vp->Size.y * 0.5f),
                            ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    EnterCriticalSection(&g_browser.cs);
    std::vector<Server> list = g_servers;
    std::string status = g_browser_status;
    LeaveCriticalSection(&g_browser.cs);

    char title[64];
    _snprintf(title, sizeof title, "Server Browser (%u)###r1browser", (unsigned)list.size());
    bool open = true;
    if (!ImGui::Begin(title, &open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::End();
        return;
    }
    if (!open)
        g_browser_open = 0;
    bool typing = ImGui::IsAnyItemActive();
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !typing && ImGui::IsKeyPressed(ImGuiKey_F5))
        start_refresh();

    ImGui::BeginDisabled(g_refreshing != 0);
    if (ImGui::Button(g_refreshing ? "Refreshing..." : "Refresh"))
        start_refresh();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::Checkbox("Compatible only", &g_compatible_only);
    ImGui::SameLine();
    ImGui::Checkbox("Hide empty", &g_hide_empty);
    ImGui::SameLine();
    ImGui::Checkbox("Hide full", &g_hide_full);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(110);
    ImGui::SliderInt("##maxping", &g_max_ping, 0, 400, g_max_ping ? "ping <= %d" : "any ping");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(200);
    ImGui::InputTextWithHint("##filter", "Search name or map", g_filter, sizeof g_filter);
    if (ImGui::BeginTabBar("##lists")) {
        if (ImGui::BeginTabItem("Internet")) { g_tab = 0; ImGui::EndTabItem(); }
        if (ImGui::BeginTabItem("Favourites")) { g_tab = 1; ImGui::EndTabItem(); }
        if (ImGui::BeginTabItem("Recent")) { g_tab = 2; ImGui::EndTabItem(); }
        ImGui::EndTabBar();
    }
    std::vector<std::string> favs, recent;
    EnterCriticalSection(&g_browser.cs);
    favs = g_favourites;
    recent = g_recent;
    LeaveCriticalSection(&g_browser.cs);

    std::vector<int> rows;
    std::string needle = g_filter;
    std::transform(needle.begin(), needle.end(), needle.begin(), ::tolower);
    for (int i = 0; i < (int)list.size(); ++i) {
        const Server &sv = list[i];
        if (g_tab == 1 && !in_list(favs, sv.address))
            continue;
        if (g_tab == 2 && !in_list(recent, sv.address))
            continue;
        if (g_compatible_only && !sv.blocked.empty())
            continue;
        if (g_max_ping > 0 && sv.answered && sv.ping > g_max_ping)
            continue;
        if (g_hide_empty && sv.answered && sv.humans == 0)
            continue;
        if (g_hide_full && sv.answered && sv.maxclients > 0 && sv.clients >= sv.maxclients)
            continue;
        if (!needle.empty()) {
            std::string hay = sv.host + " " + sv.map + " " + pretty_map(sv.map) + " " + sv.address;
            std::transform(hay.begin(), hay.end(), hay.begin(), ::tolower);
            if (hay.find(needle) == std::string::npos)
                continue;
        }
        rows.push_back(i);
    }

    float footer = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
    ImGuiTableFlags tf = ImGuiTableFlags_Sortable | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY |
                         ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_BordersOuter;
    if (ImGui::BeginTable("##servers", 5, tf, ImVec2(0, -footer))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Server", ImGuiTableColumnFlags_WidthStretch, 0, 0);
        float em = ImGui::GetFontSize();
        ImGui::TableSetupColumn("Map", ImGuiTableColumnFlags_WidthFixed, em * 9, 1);
        ImGui::TableSetupColumn("Mode", ImGuiTableColumnFlags_WidthFixed, em * 10, 2);
        ImGui::TableSetupColumn("Players", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_PreferSortDescending, em * 8, 3);
        ImGui::TableSetupColumn("Ping", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_DefaultSort, em * 3.5f, 4);
        ImGui::TableHeadersRow();

        if (ImGuiTableSortSpecs *spec = ImGui::TableGetSortSpecs()) {
            if (spec->SpecsCount > 0) {
                const ImGuiTableColumnSortSpecs &c = spec->Specs[0];
                std::stable_sort(rows.begin(), rows.end(), [&](int a, int b) {
                    const Server &x = list[a], &y = list[b];
                    int d = 0;
                    switch (c.ColumnUserID) {
                    case 0: d = _stricmp(x.host.c_str(), y.host.c_str()); break;
                    case 1: d = _stricmp(pretty_map(x.map).c_str(), pretty_map(y.map).c_str()); break;
                    case 2: d = _stricmp(x.gametype.c_str(), y.gametype.c_str()); break;
                    case 3: d = x.humans != y.humans ? x.humans - y.humans : x.clients - y.clients; break;
                    default: d = (x.ping < 0 ? 1 << 30 : x.ping) - (y.ping < 0 ? 1 << 30 : y.ping); break;
                    }
                    return c.SortDirection == ImGuiSortDirection_Ascending ? d < 0 : d > 0;
                });
            }
        }

        for (size_t r = 0; r < rows.size(); ++r) {
            const Server &sv = list[rows[r]];
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::PushID(rows[r]);
            std::string name = sv.answered ? (sv.host.empty() ? sv.address : sv.host) : sv.address + "  (no answer)";
            if (sv.password)
                name = "[password] " + name;
            /* a server on another compatibility number (one that declares none is not marked) */
            if (sv.answered && !sv.compat.empty() && atoi(sv.compat.c_str()) != R1_COMPAT)
                name = "[r1_compat " + sv.compat + "] " + name;
            bool fav = in_list(favs, sv.address);
            if (fav)
                name = "* " + name;
            if (!sv.blocked.empty())
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            if (ImGui::Selectable(name.c_str(), g_selected == rows[r],
                                  ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick)) {
                g_selected = rows[r];
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && sv.answered)
                    join_server(sv);
            }
            if (!sv.blocked.empty())
                ImGui::PopStyleColor();
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s\n%s\nr1_compat: %s (this client: %d)%s%s%s", sv.address.c_str(), sv.map.c_str(),
                                  sv.compat.empty() ? "not declared" : sv.compat.c_str(), R1_COMPAT,
                                  sv.blocked.empty() ? "" : "\nCannot join: ", sv.blocked.c_str(),
                                  fav ? "\nFavourite (right-click to remove)" : "\nRight-click: add to favourites");
            if (ImGui::BeginPopupContextItem("##row")) {
                if (ImGui::MenuItem(fav ? "Remove from favourites" : "Add to favourites")) {
                    EnterCriticalSection(&g_browser.cs);
                    load_server_lists();
                    if (fav)
                        g_favourites.erase(std::remove(g_favourites.begin(), g_favourites.end(), sv.address),
                                           g_favourites.end());
                    else
                        g_favourites.push_back(sv.address);
                    save_server_lists();
                    LeaveCriticalSection(&g_browser.cs);
                }
                ImGui::EndPopup();
            }
            ImGui::PopID();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(pretty_map(sv.map).c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(pretty_gametype(sv.gametype));
            ImGui::TableNextColumn();
            if (sv.answered) {
                int bots = sv.clients - sv.humans;
                bool full = sv.maxclients > 0 && sv.clients >= sv.maxclients;
                if (full)
                    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                if (bots > 0)
                    ImGui::Text("%d/%d +%d bots", sv.humans, sv.maxclients, bots);
                else
                    ImGui::Text("%d/%d", sv.humans, sv.maxclients);
                if (full)
                    ImGui::PopStyleColor();
            }
            ImGui::TableNextColumn();
            if (sv.answered) {
                ImVec4 c = sv.ping < 60 ? ImVec4(0.45f, 0.95f, 0.45f, 1) : sv.ping < 120 ? ImVec4(1.0f, 0.85f, 0.35f, 1)
                                                                              : ImVec4(1.0f, 0.4f, 0.4f, 1);
                ImGui::TextColored(c, "%d", sv.ping);
            } else {
                ImGui::TextDisabled("-");
            }
        }
        if (rows.empty()) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", g_refreshing ? "Asking the master for servers..."
                                      : list.empty() ? status.c_str() : "No server matches the filters");
        }
        ImGui::EndTable();
    }

    bool can_join = g_selected >= 0 && g_selected < (int)list.size() && list[g_selected].answered &&
                    list[g_selected].blocked.empty();
    if (can_join && !typing && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
        (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)))
        join_server(list[g_selected]);
    ImGui::BeginDisabled(!can_join);
    if (ImGui::Button("Join") && can_join)
        join_server(list[g_selected]);
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (g_last_refresh && !g_refreshing)
        ImGui::TextDisabled("%s, %us ago  |  F5 refresh, Enter join  |  master %s", status.c_str(),
                            (unsigned)((GetTickCount64() - g_last_refresh) / 1000), g_master);
    else
        ImGui::TextDisabled("%s  |  master %s", status.c_str(), g_master);
    draw_password_prompt();
    ImGui::End();
}

/* ---- ImGui frame ---- */

static void load_fonts(ImGuiIO &io)
{
    char windir[MAX_PATH], path[MAX_PATH];
    GetWindowsDirectoryA(windir, sizeof windir);
    _snprintf(path, sizeof path, "%s\\Fonts\\consola.ttf", windir);
    if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES || !io.Fonts->AddFontFromFileTTF(path, 16.0f))
        io.Fonts->AddFontDefault();
    /* Chinese text in chat, server names and dvar values */
    static const char *const cjk[] = {"msyh.ttc", "msyh.ttf", "simsun.ttc"};
    for (size_t i = 0; i < sizeof cjk / sizeof cjk[0]; ++i) {
        _snprintf(path, sizeof path, "%s\\Fonts\\%s", windir, cjk[i]);
        if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) {
            ImFontConfig merge;
            merge.MergeMode = true;
            io.Fonts->AddFontFromFileTTF(path, 16.0f, &merge);
            break;
        }
    }
}

static bool init_imgui(IDirect3DDevice9 *dev)
{
    if (!g_hwnd)
        return false;
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = NULL;
    io.LogFilename = NULL;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NoMouseCursorChange;
    ImGui::StyleColorsDark();
    ImGuiStyle &st = ImGui::GetStyle();
    st.WindowRounding = 4.0f;
    st.FrameRounding = 3.0f;
    st.ScrollbarRounding = 3.0f;
    st.WindowBorderSize = 1.0f;
    st.Colors[ImGuiCol_WindowBg] = ImVec4(0.06f, 0.07f, 0.08f, 0.94f);
    st.Colors[ImGuiCol_Header] = ImVec4(0.85f, 0.55f, 0.15f, 0.35f);
    st.Colors[ImGuiCol_HeaderHovered] = ImVec4(0.85f, 0.55f, 0.15f, 0.55f);
    st.Colors[ImGuiCol_HeaderActive] = ImVec4(0.85f, 0.55f, 0.15f, 0.75f);
    st.Colors[ImGuiCol_Button] = ImVec4(0.85f, 0.55f, 0.15f, 0.45f);
    st.Colors[ImGuiCol_ButtonHovered] = ImVec4(0.85f, 0.55f, 0.15f, 0.70f);
    st.Colors[ImGuiCol_ButtonActive] = ImVec4(0.95f, 0.60f, 0.15f, 0.90f);
    st.Colors[ImGuiCol_TitleBgActive] = ImVec4(0.30f, 0.20f, 0.08f, 1.00f);
    {
        /* sized for 1080p; larger screens scale text and spacing up */
        RECT rc;
        float scale = 1.0f;
        if (GetClientRect(g_hwnd, &rc) && rc.bottom > 1080)
            scale = std::min(2.5f, rc.bottom / 1080.0f);
        st.ScaleAllSizes(scale);
        st.FontScaleMain = scale;
    }
    load_fonts(io);
    if (!ImGui_ImplWin32_Init(g_hwnd) || !ImGui_ImplDX9_Init(dev)) {
        r1_log("overlay: ImGui backend init failed\n");
        ImGui::DestroyContext();
        return false;
    }
    g_imgui_dev = dev;
    g_imgui_hwnd = g_hwnd;
    g_imgui_ready = true;
    r1_log("overlay: ImGui %s ready\n", IMGUI_VERSION);
    return true;
}

static bool os_cursor_visible(void)
{
    CURSORINFO ci = {sizeof ci};
    return GetCursorInfo(&ci) && (ci.flags & CURSOR_SHOWING);
}

/* an ImGui frame is also needed, with no panel open, for the debug collision scene (collision.c) */
static bool want_frame(void)
{
    return any_open() || fastdl_ui_visible() || (!loading() && collision_active());
}

/* debug collision (collision.c): this frame's polygons in screen pixels, on the background list so every panel is
 * above them. No fill anti-aliasing (the triangles overlap on purpose); the winding does not matter then. */
static void draw_collision_scene(void)
{
    coll_scene sc;
    ImDrawList *dl;
    ImDrawListFlags saved;
    int i;
    collision_scene(&sc);
    if (sc.npoly <= 0)
        return;
    dl = ImGui::GetBackgroundDrawList();
    saved = dl->Flags;
    dl->Flags &= ~ImDrawListFlags_AntiAliasedFill;
    for (i = 0; i < sc.npoly; i++) {
        const coll_poly &p = sc.poly[i];
        const ImVec2 *pts = (const ImVec2 *)sc.vert[p.start];
        if (p.fill >> 24)
            dl->AddConvexPolyFilled(pts, p.count, p.fill);
        if (p.line >> 24)
            dl->AddPolyline(pts, p.count, p.line, ImDrawFlags_Closed, 1.0f);
    }
    dl->Flags = saved;
}

/* ---- DevGui (F8 / cx_devgui, 3.19) ----
 * Rendering dvars, the sun and a day cycle (devgui.c), debug collision and the path trail (collision.c, path.c). The
 * panel reads values each frame and queues changes: dvar edits go to devgui.c (applied on the main thread through
 * the engine's setter), collision and path settings are console lines run after the frame like the stats panel's. */
static void devgui_exec(const char *fmt, ...)
{
    char line[256];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf(line, sizeof line - 1, fmt, ap);
    va_end(ap);
    line[sizeof line - 1] = 0;
    g_pending_exec.push_back(line);
    InterlockedIncrement(&g_pending_count);
}

/* text typed for a console line: drop the characters that would end a quoted value or start another command */
static void strip_line_chars(char *s)
{
    char *w = s;
    for (; *s; s++)
        if (*s != '"' && *s != ';' && *s != '\n' && *s != '\r')
            *w++ = *s;
    *w = 0;
}

static bool devgui_dvar_widget(int i, const devgui_dvar *row, const devgui_dvar_state &s)
{
    unsigned raw[4];
    bool changed = false;
    float f[4];
    memcpy(raw, s.raw, sizeof raw);
    memcpy(f, s.raw, sizeof f);
    bool huge = s.max - s.min > 1.0e6f || s.max <= s.min;
    switch (s.type) {
    case 0: { /* bool */
        bool b = (raw[0] & 0xFF) != 0;
        if ((changed = ImGui::Checkbox(row->label, &b)))
            raw[0] = b ? 1 : 0;
        break;
    }
    case 1: /* float */
        changed = huge ? ImGui::DragFloat(row->label, &f[0], 1.0f) : ImGui::SliderFloat(row->label, &f[0], s.min, s.max);
        memcpy(raw, f, sizeof raw);
        break;
    case 2: case 3: case 4: /* vec2..vec4 */
        if (huge)
            changed = ImGui::DragScalarN(row->label, ImGuiDataType_Float, f, s.type, 1.0f);
        else
            changed = ImGui::SliderScalarN(row->label, ImGuiDataType_Float, f, s.type, &s.min, &s.max);
        memcpy(raw, f, sizeof raw);
        break;
    case 9: /* linear colour: three floats */
        changed = ImGui::ColorEdit3(row->label, f, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR);
        memcpy(raw, f, sizeof raw);
        break;
    case 5: { /* int */
        int v = (int)raw[0];
        changed = ImGui::SliderInt(row->label, &v, (int)s.min, (int)s.max);
        raw[0] = (unsigned)v;
        break;
    }
    case 6: { /* enum */
        int v = (int)raw[0];
        if (s.enum_count > 0) {
            const char *cur = v >= 0 && v < s.enum_count ? s.enum_names[v] : "?";
            if (ImGui::BeginCombo(row->label, cur)) {
                for (int k = 0; k < s.enum_count; k++)
                    if (ImGui::Selectable(s.enum_names[k], k == v))
                        v = k, changed = true;
                ImGui::EndCombo();
            }
        } else {
            changed = ImGui::InputInt(row->label, &v);
        }
        raw[0] = (unsigned)v;
        break;
    }
    case 8: { /* colour: four bytes */
        unsigned char *c = (unsigned char *)&raw[0];
        float col[4] = {c[0] / 255.0f, c[1] / 255.0f, c[2] / 255.0f, c[3] / 255.0f};
        if ((changed = ImGui::ColorEdit4(row->label, col)))
            for (int k = 0; k < 4; k++)
                c[k] = (unsigned char)(col[k] * 255.0f + 0.5f);
        break;
    }
    default:
        ImGui::TextDisabled("%s (type %d, not editable here)", row->label, s.type);
        return false;
    }
    if (changed)
        devgui_dvar_set(i, raw);
    return changed;
}

static void devgui_lighting_tab(bool allowed)
{
    static char search[64];
    ImGui::SetNextItemWidth(220 * (ImGui::GetFontSize() / 13.0f));
    ImGui::InputTextWithHint("##find", "find a dvar", search, sizeof search);
    ImGui::SameLine();
    ImGui::TextDisabled("hover a name for the engine's own name and default");
    ImGui::BeginChild("##rows", ImVec2(0, 0));
    int n = devgui_dvar_count();
    const char *group = NULL;
    bool open = false;
    ImGui::PushItemWidth(-260 * (ImGui::GetFontSize() / 13.0f));
    for (int i = 0; i < n; i++) {
        const devgui_dvar *row = devgui_dvar_row(i);
        devgui_dvar_state s;
        if (search[0] && !strstr(row->label, search) && !strstr(row->group, search))
            continue;
        if (!group || strcmp(group, row->group)) {
            group = row->group;
            open = ImGui::CollapsingHeader(group, search[0] ? ImGuiTreeNodeFlags_DefaultOpen : 0);
        }
        if (!open)
            continue;
        ImGui::PushID(i);
        if (!devgui_dvar_read(i, &s)) {
            ImGui::TextDisabled("%s: not registered in this build", row->label);
            ImGui::PopID();
            continue;
        }
        ImGui::BeginDisabled(!allowed);
        devgui_dvar_widget(i, row, s);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("engine name %s%s%s", s.engine_name, s.cheat ? ", a cheat dvar" : "",
                              s.changed ? "\nchanged by the DevGui (reset puts the old value back)" : "");
        if (s.changed) {
            ImGui::SameLine();
            if (ImGui::SmallButton("reset"))
                devgui_dvar_reset(i);
        }
        ImGui::PopID();
    }
    ImGui::PopItemWidth();
    ImGui::EndChild();
}

static void devgui_sun_tab(bool allowed)
{
    devgui_sun s;
    bool changed = false;
    devgui_sun_get(&s);
    if (s.have_original) {
        float y, p;
        devgui_angles_of(s.orig_dir, &y, &p);
        ImGui::Text("Map sun: yaw %.1f, pitch %.1f, colour %.2f %.2f %.2f%s", y, p, s.orig_color[0], s.orig_color[1],
                    s.orig_color[2], s.original_colour_found ? "" : " (colour not found: white)");
    } else {
        ImGui::TextDisabled("Map sun: not read yet (no map loaded, or the server's script overrides the sun)");
    }
    ImGui::TextDisabled("The direction moves the sun's shadows and shine; the light maps are baked and stay.");
    ImGui::Separator();
    ImGui::BeginDisabled(!allowed);
    ImGui::PushItemWidth(260 * (ImGui::GetFontSize() / 13.0f));
    ImGui::BeginDisabled(s.cycle_on != 0);
    bool b = s.dir_on != 0;
    if (ImGui::Checkbox("Sun direction", &b)) {
        s.dir_on = b, changed = true;
        if (b && s.have_original)
            devgui_angles_of(s.orig_dir, &s.yaw, &s.pitch);
    }
    changed |= ImGui::SliderFloat("Yaw", &s.yaw, -180.0f, 180.0f, "%.1f deg");
    changed |= ImGui::SliderFloat("Pitch (height)", &s.pitch, -10.0f, 90.0f, "%.1f deg");
    b = s.color_on != 0;
    if (ImGui::Checkbox("Sun colour", &b)) {
        s.color_on = b, changed = true;
        if (b && s.have_original) {
            float m = std::max(s.orig_color[0], std::max(s.orig_color[1], s.orig_color[2]));
            m = m > 0.0f ? m : 1.0f;
            for (int k = 0; k < 3; k++)
                s.color[k] = s.orig_color[k] / m;
            s.intensity = m;
        }
    }
    changed |= ImGui::ColorEdit3("Colour", s.color);
    ImGui::EndDisabled();
    changed |= ImGui::SliderFloat("Intensity", &s.intensity, 0.0f, 8.0f, "%.2f");
    ImGui::Separator();
    b = s.cycle_on != 0;
    if (ImGui::Checkbox("Day cycle", &b)) {
        s.cycle_on = b, changed = true;
        if (b && s.intensity <= 0.0f)
            s.intensity = 1.0f;
    }
    ImGui::SameLine();
    ImGui::TextDisabled("sun height, side, colour and the light grid follow the hour");
    changed |= ImGui::SliderFloat("Hour", &s.hour, 0.0f, 24.0f, "%.2f h");
    const float presets[4] = {6.5f, 12.0f, 18.0f, 0.0f};
    const char *names[4] = {"Dawn", "Noon", "Dusk", "Night"};
    for (int k = 0; k < 4; k++) {
        if (k)
            ImGui::SameLine();
        if (ImGui::Button(names[k]))
            s.hour = presets[k], s.cycle_on = 1, changed = true;
    }
    b = s.cycle_run != 0;
    if (ImGui::Checkbox("Run", &b))
        s.cycle_run = b, changed = true;
    ImGui::SameLine();
    ImGui::SetNextItemWidth(160 * (ImGui::GetFontSize() / 13.0f));
    changed |= ImGui::SliderFloat("minutes per day", &s.day_minutes, 0.5f, 120.0f, "%.1f");
    changed |= ImGui::SliderFloat("Night ambient", &s.night_ambient, 0.05f, 1.0f, "%.2f");
    ImGui::PopItemWidth();
    ImGui::EndDisabled();
    if (changed)
        devgui_sun_set(&s);
}

static void devgui_collision_tab(void)
{
    static coll_brush_info near_list[40];
    static int near_n, near_tick;
    static char filter[128], index[64];
    static bool loaded;
    coll_settings c;
    coll_brush_info aimed;
    collision_get_settings(&c);
    if (!loaded || ImGui::IsWindowAppearing()) {
        strcpy(filter, c.filter);
        strcpy(index, c.index);
        loaded = true;
    }
    ImGui::TextDisabled("Drawn only while the server allows cheats (sv_cheats 1, e.g. cx_devmap).");
    ImGui::PushItemWidth(260 * (ImGui::GetFontSize() / 13.0f));
    const char *modes[] = {"off", "faces and edges", "edges", "faces"};
    int mode = c.mode;
    if (ImGui::Combo("Collision", &mode, modes, 4))
        devgui_exec("r1_drawCollision %d", mode);
    if (ImGui::InputText("Filter (materials, kinds)", filter, sizeof filter, ImGuiInputTextFlags_EnterReturnsTrue)) {
        strip_line_chars(filter); /* a " or ; would end the quoted value or chain a second command */
        devgui_exec("r1_drawCollisionFilter \"%s\"", filter);
    }
    ImGui::SameLine();
    ImGui::TextDisabled("Enter");
    if (ImGui::InputText("Brushes (12 40-55)", index, sizeof index, ImGuiInputTextFlags_EnterReturnsTrue)) {
        strip_line_chars(index);
        devgui_exec("r1_drawCollisionIndex \"%s\"", index);
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("all")) {
        index[0] = 0;
        devgui_exec("r1_drawCollisionIndex \"\"");
    }
    /* sliders are sent when let go: each change is saved in r1xo.ini */
    static float dist, alpha;
    static int max, drag = -1;
    if (drag != 0) dist = c.dist;
    if (drag != 1) max = c.max;
    if (drag != 2) alpha = c.alpha;
    ImGui::SliderFloat("Distance", &dist, 64.0f, 20000.0f, "%.0f", ImGuiSliderFlags_Logarithmic);
    if (ImGui::IsItemActive()) drag = 0;
    if (ImGui::IsItemDeactivatedAfterEdit()) { devgui_exec("r1_drawCollisionDist %g", dist); drag = -1; }
    ImGui::SliderInt("Most brushes", &max, 1, 5000);
    if (ImGui::IsItemActive()) drag = 1;
    if (ImGui::IsItemDeactivatedAfterEdit()) { devgui_exec("r1_drawCollisionMax %d", max); drag = -1; }
    ImGui::SliderFloat("Opacity", &alpha, 0.02f, 1.0f);
    if (ImGui::IsItemActive()) drag = 2;
    if (ImGui::IsItemDeactivatedAfterEdit()) { devgui_exec("r1_drawCollisionAlpha %g", alpha); drag = -1; }
    ImGui::PopItemWidth();
    ImGui::Text("%d brushes drawn last frame%s", c.last_brushes, c.hook_ok ? "" : " (frame hook NOT installed)");
    ImGui::Separator();
    /* the crosshair brush scans the whole map: a few times a second, like the nearest list */
    static coll_brush_info aimed_cache;
    static int aimed_ok, aimed_tick;
    if (++aimed_tick % 15 == 1)
        aimed_ok = collision_aimed(&aimed_cache);
    aimed = aimed_cache;
    if (aimed_ok) {
        ImGui::Text("Under the crosshair: #%d, %.0f units, %s, %s", aimed.index, aimed.dist, aimed.kinds,
                    aimed.material);
        ImGui::SameLine();
        if (ImGui::SmallButton("only this")) {
            _snprintf(index, sizeof index - 1, "%d", aimed.index);
            devgui_exec("r1_drawCollisionIndex \"%d\"", aimed.index);
        }
    } else {
        ImGui::TextDisabled("Under the crosshair: no brush passing the filters");
    }
    if (++near_tick % 15 == 1) /* the nearest list a few times a second */
        near_n = collision_nearest(near_list, 40);
    if (ImGui::BeginTable("##near", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV,
                          ImVec2(0, ImGui::GetContentRegionAvail().y))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Brush", ImGuiTableColumnFlags_WidthFixed, 60 * (ImGui::GetFontSize() / 13.0f));
        ImGui::TableSetupColumn("Dist", ImGuiTableColumnFlags_WidthFixed, 50 * (ImGui::GetFontSize() / 13.0f));
        ImGui::TableSetupColumn("Kinds", ImGuiTableColumnFlags_WidthFixed, 150 * (ImGui::GetFontSize() / 13.0f));
        ImGui::TableSetupColumn("Material", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 80 * (ImGui::GetFontSize() / 13.0f));
        ImGui::TableHeadersRow();
        for (int i = 0; i < near_n; i++) {
            ImGui::PushID(i);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::Text("#%d", near_list[i].index);
            ImGui::TableNextColumn();
            ImGui::Text("%.0f", near_list[i].dist);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(near_list[i].kinds);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(near_list[i].material);
            ImGui::TableNextColumn();
            if (ImGui::SmallButton("only")) {
                _snprintf(index, sizeof index - 1, "%d", near_list[i].index);
                devgui_exec("r1_drawCollisionIndex \"%d\"", near_list[i].index);
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("add")) {
                size_t len = strlen(index);
                _snprintf(index + len, sizeof index - 1 - len, "%s%d", len ? " " : "", near_list[i].index);
                index[sizeof index - 1] = 0;
                devgui_exec("r1_drawCollisionIndex \"%s\"", index);
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
}

static void devgui_path_tab(void)
{
    coll_settings c;
    collision_get_settings(&c);
    ImGui::TextDisabled("Recorded and drawn only while the server allows cheats.");
    ImGui::PushItemWidth(260 * (ImGui::GetFontSize() / 13.0f));
    const char *modes[] = {"off", "trail", "velocity", "trail and velocity"};
    int mode = c.path_mode;
    if (ImGui::Combo("Path", &mode, modes, 4))
        devgui_exec("r1_drawPath %d", mode);
    static float t, sp;
    static int drag = -1; /* sent when let go, as on the Collision tab */
    if (drag != 0) t = c.path_time;
    if (drag != 1) sp = c.path_speed;
    ImGui::SliderFloat("Seconds kept", &t, 1.0f, 120.0f, "%.0f");
    if (ImGui::IsItemActive()) drag = 0;
    if (ImGui::IsItemDeactivatedAfterEdit()) { devgui_exec("r1_drawPathTime %g", t); drag = -1; }
    ImGui::SliderFloat("Red at (units/s)", &sp, 50.0f, 2000.0f, "%.0f");
    if (ImGui::IsItemActive()) drag = 1;
    if (ImGui::IsItemDeactivatedAfterEdit()) { devgui_exec("r1_drawPathSpeed %g", sp); drag = -1; }
    ImGui::PopItemWidth();
    ImGui::Text("%ld points in the trail", c.path_points);
    ImGui::SameLine();
    if (ImGui::Button("Clear"))
        devgui_exec("cx_path clear");
    ImGui::TextDisabled("Colour: blue slow, green, yellow, red at the speed above. The white line is the velocity\n"
                        "(where you would be in a quarter of a second), the coloured one its horizontal part.");
}

/* a drawn controller: the live state of every button, trigger and stick (generated, no art files) */
static void draw_pad_picture(const gp_view &v)
{
    float u = ImGui::GetFontSize() / 13.0f;
    ImVec2 o = ImGui::GetCursorScreenPos(), size(420 * u, 210 * u);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImU32 body = IM_COL32(48, 52, 60, 255), edge = IM_COL32(120, 128, 140, 255), off = IM_COL32(70, 76, 86, 255);
    ImU32 text = IM_COL32(235, 235, 235, 255);
    auto P = [&](float x, float y) { return ImVec2(o.x + x * u, o.y + y * u); };
    auto down = [&](int i) { return v.button[i].mask && (v.buttons & v.button[i].mask) != 0; };
    ImGui::Dummy(size);
    /* body and grips */
    dl->AddRectFilled(P(60, 40), P(360, 150), body, 50 * u);
    dl->AddCircleFilled(P(95, 150), 45 * u, body);
    dl->AddCircleFilled(P(325, 150), 45 * u, body);
    dl->AddRect(P(60, 40), P(360, 150), edge, 50 * u, 0, 2.0f);
    /* triggers (fill = how far pulled) and bumpers */
    const float trig[2] = {v.lt / 255.0f, v.rt / 255.0f};
    for (int side = 0; side < 2; side++) {
        float x0 = side ? 280.0f : 80.0f;
        dl->AddRectFilled(P(x0, 0), P(x0 + 60, 18), off, 4 * u);
        dl->AddRectFilled(P(x0, 18 - 18 * trig[side]), P(x0 + 60, 18), IM_COL32(90, 170, 255, 255), 4 * u);
        dl->AddText(P(x0 + 4, 2), text, v.button[6 + side].label);
        bool b = down(4 + side);
        dl->AddRectFilled(P(x0, 24), P(x0 + 60, 38), b ? IM_COL32(90, 170, 255, 255) : off, 6 * u);
        dl->AddText(P(x0 + 4, 24), text, v.button[4 + side].label);
    }
    /* sticks: deadzone ring, the stick's position */
    const short sx[2] = {v.lx, v.rx}, sy[2] = {v.ly, v.ry};
    const ImVec2 sc[2] = {P(120, 85), P(255, 125)};
    float dz = v.nset > 0 ? v.set[0].value : 0.2f;
    for (int k = 0; k < 2; k++) {
        bool click = down(8 + k);
        dl->AddCircleFilled(sc[k], 24 * u, click ? IM_COL32(90, 170, 255, 255) : off);
        dl->AddCircle(sc[k], 24 * u * dz, IM_COL32(200, 200, 200, 120), 0, 1.0f);
        ImVec2 p(sc[k].x + sx[k] / 32767.0f * 20 * u, sc[k].y - sy[k] / 32767.0f * 20 * u);
        dl->AddCircleFilled(p, 7 * u, IM_COL32(230, 230, 230, 255));
    }
    /* D-pad */
    const ImVec2 dc = P(165, 125);
    const float arm = 11, w = 8;
    struct { int b; float x0, y0, x1, y1; } dp[4] = {{10, -w, -arm - w, w, -w}, {11, -w, w, w, arm + w},
                                                     {12, -arm - w, -w, -w, w}, {13, w, -w, arm + w, w}};
    for (int k = 0; k < 4; k++)
        dl->AddRectFilled(ImVec2(dc.x + dp[k].x0 * u, dc.y + dp[k].y0 * u), ImVec2(dc.x + dp[k].x1 * u, dc.y + dp[k].y1 * u),
                          down(dp[k].b) ? IM_COL32(90, 170, 255, 255) : off, 2 * u);
    /* face buttons: Xbox colours, or the PlayStation shapes' colours */
    const ImU32 col_x[4] = {IM_COL32(80, 190, 80, 255), IM_COL32(220, 70, 70, 255), IM_COL32(70, 130, 230, 255),
                            IM_COL32(230, 200, 60, 255)};
    const ImU32 col_ps[4] = {IM_COL32(120, 160, 240, 255), IM_COL32(230, 90, 90, 255), IM_COL32(220, 120, 200, 255),
                             IM_COL32(80, 200, 160, 255)};
    const ImVec2 fc[4] = {P(300, 105), P(325, 80), P(275, 80), P(300, 55)}; /* A B X Y */
    for (int k = 0; k < 4; k++) {
        ImU32 c = v.playstation ? col_ps[k] : col_x[k];
        bool b = down(k);
        dl->AddCircleFilled(fc[k], 11 * u, b ? c : off);
        dl->AddCircle(fc[k], 11 * u, c, 0, 2.0f);
        const char *lab = v.playstation ? (k == 0 ? "X" : k == 1 ? "O" : k == 2 ? "[]" : "^") : v.button[k].label;
        ImVec2 ts = ImGui::CalcTextSize(lab);
        dl->AddText(ImVec2(fc[k].x - ts.x / 2, fc[k].y - ts.y / 2), text, lab);
    }
    /* Back / Start */
    dl->AddRectFilled(P(178, 70), P(198, 80), down(15) ? IM_COL32(90, 170, 255, 255) : off, 4 * u);
    dl->AddRectFilled(P(222, 70), P(242, 80), down(14) ? IM_COL32(90, 170, 255, 255) : off, 4 * u);
}

static void devgui_controller_tab(void)
{
    static const char *actions[128];
    static int nactions;
    gp_view v;
    gamepad_get_view(&v);
    if (!nactions) {
        nactions = gamepad_action_names(actions, 120);
        if (nactions) {
            actions[nactions++] = "menu";
            actions[nactions++] = "none";
        }
    }
    bool on = v.on != 0;
    if (ImGui::Checkbox("Controller on", &on))
        devgui_exec("cx_gpad %d", on ? 1 : 0);
    ImGui::SameLine();
    if (!v.installed)
        ImGui::TextColored(ImVec4(1, 0.5f, 0.3f, 1), "input hooks not installed on this build");
    else if (v.connected)
        ImGui::Text("%s connected; %s is the input used last; %ld presses", v.source[0] ? v.source : "a pad",
                    v.last_pad ? "the pad" : "keyboard and mouse", v.presses);
    else
        ImGui::TextDisabled("no controller found (Xbox pads through XInput, DualSense / DualShock 4 directly)");
    draw_pad_picture(v);
    if (ImGui::CollapsingHeader("Settings", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::PushItemWidth(240 * (ImGui::GetFontSize() / 13.0f));
        static float edit[GP_VIEW_SETS];
        static int editing = -1; /* the slider being dragged: sent once, when it is let go (each send writes the ini) */
        for (int i = 0; i < v.nset; i++) {
            float f = editing == i ? edit[i] : v.set[i].value;
            ImGui::PushID(i);
            bool whole = v.set[i].hi - v.set[i].lo <= 3.0f && v.set[i].lo == 0.0f && !strstr(v.set[i].name, "dead") &&
                         strcmp(v.set[i].name, "trigger") && strcmp(v.set[i].name, "curve");
            bool changed;
            if (whole) {
                int n = (int)(f + 0.5f);
                changed = ImGui::SliderInt(v.set[i].name, &n, (int)v.set[i].lo, (int)v.set[i].hi);
                f = (float)n;
            } else {
                changed = ImGui::SliderFloat(v.set[i].name, &f, v.set[i].lo, v.set[i].hi, "%.2f",
                                             v.set[i].hi > 100.0f ? ImGuiSliderFlags_Logarithmic : 0);
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s (default %g)", v.set[i].help, v.set[i].def);
            if (ImGui::IsItemActive()) {
                editing = i;
                edit[i] = f;
            }
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                devgui_exec("cx_gpadset %s %g", v.set[i].name, edit[i]);
                editing = -1;
            }
            (void)changed;
            ImGui::PopID();
        }
        ImGui::PopItemWidth();
    }
    if (ImGui::CollapsingHeader("Buttons", ImGuiTreeNodeFlags_DefaultOpen) &&
        ImGui::BeginTable("##binds", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV)) {
        float u = ImGui::GetFontSize() / 13.0f;
        ImGui::TableSetupColumn("Button", ImGuiTableColumnFlags_WidthFixed, 90 * u);
        ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 60 * u);
        for (int i = 0; i < GP_VIEW_BUTTONS && v.button[i].name; i++) {
            ImGui::PushID(100 + i);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(v.button[i].label);
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-1);
            if (ImGui::BeginCombo("##act", v.button[i].action)) {
                for (int k = 0; k < nactions; k++)
                    if (ImGui::Selectable(actions[k], !strcmp(actions[k], v.button[i].action)))
                        devgui_exec("cx_gpadbind %s %s", v.button[i].name, actions[k]);
                ImGui::EndCombo();
            }
            ImGui::TableNextColumn();
            if (ImGui::SmallButton("default"))
                devgui_exec("cx_gpadbind %s default", v.button[i].name);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::TextDisabled("Hints show the pad's buttons while it is the input used last (%d of 6 hint sites hooked).",
                        v.prompt_sites);
}

static void devgui_fsr1_tab(void)
{
    struct r1xo_fsr1_status st;
    r1xo_fsr1_get_status(&st);

    ImGui::TextUnformatted("AMD FidelityFX Super Resolution 1.0 (D3D9 SM3.0)");
    ImGui::TextDisabled("Upscales only the 3D scene before HUD, Scaleform UI, and overlay composition.");
    ImGui::Separator();

    const char *modes[R1XO_FSR_MODE_COUNT] = {
        "Off (Native 100%)",
        "Ultra Quality (77%)",
        "Quality (67%)",
        "Balanced (59%)",
        "Performance (50%)",
        "Native RCAS Sharpen (100%)",
    };
    int mode = st.mode;
    if (ImGui::Combo("FSR 1 Mode", &mode, modes, R1XO_FSR_MODE_COUNT))
        r1xo_fsr1_set_mode(mode, 1);

    bool rcas = st.rcas_enabled != 0;
    if (ImGui::Checkbox("RCAS Sharpening Pass", &rcas))
        r1xo_fsr1_set_rcas(rcas ? 1 : 0, 1);

    float stops = st.sharpness;
    if (ImGui::SliderFloat("RCAS Sharpness (stops, 0 = sharpest)", &stops, 0.0f, 2.0f, "%.2f"))
        r1xo_fsr1_set_sharpness(stops, 1);

    int target_w = 0, target_h = 0;
    if (st.display_w > 0 && st.display_h > 0)
        r1xo_fsr1_calc_scene_size(st.display_w, st.display_h, mode, &target_w, &target_h);

    ImGui::Separator();
    ImGui::Text("Display: %dx%d   Active Scene: %dx%d   Target Scene: %dx%d",
                st.display_w, st.display_h, st.scene_w, st.scene_h, target_w, target_h);
    ImGui::Text("Passes: EASU=%u frames, RCAS=%u frames   Hooks: 0x%02x",
                st.frames_easu, st.frames_rcas, st.hooks_installed);

    if (st.needs_vid_restart) {
        ImGui::Spacing();
        ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.25f, 1.0f),
                           "Scene resolution change queued. Click Apply (vid_restart) to reallocate render targets.");
        if (ImGui::Button("Apply Resolution (vid_restart)"))
            devgui_exec("r1xo_fsr apply");
    }
}

static void draw_devgui(void)
{
    bool open = true;
    ImGui::SetNextWindowSize(ImVec2(640 * (ImGui::GetFontSize() / 13.0f), 600 * (ImGui::GetFontSize() / 13.0f)),
                             ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(BRAND_DEVGUI_TITLE, &open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::End();
        if (!open)
            g_devgui_open = 0;
        return;
    }
    if (!open)
        g_devgui_open = 0;
    bool allowed = devgui_allowed() != 0;
    if (allowed)
        ImGui::TextDisabled("Changes are local and are put back when you leave the match or cheats go off.");
    else
        ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f), "In a match the server must allow cheats (sv_cheats 1).");
    ImGui::SameLine(ImGui::GetWindowWidth() - 110 * (ImGui::GetFontSize() / 13.0f));
    if (ImGui::Button("Reset all"))
        devgui_reset_all();
    LONG want = InterlockedExchange(&g_devgui_tab, -1); /* cx_devgui tab <n> */
    if (ImGui::BeginTabBar("##devgui")) {
        if (ImGui::BeginTabItem("Lighting", NULL, want == 0 ? ImGuiTabItemFlags_SetSelected : 0)) {
            devgui_lighting_tab(allowed);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Sun and time", NULL, want == 1 ? ImGuiTabItemFlags_SetSelected : 0)) {
            devgui_sun_tab(allowed);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Collision", NULL, want == 2 ? ImGuiTabItemFlags_SetSelected : 0)) {
            devgui_collision_tab();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Path", NULL, want == 3 ? ImGuiTabItemFlags_SetSelected : 0)) {
            devgui_path_tab();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Controller", NULL, want == 4 ? ImGuiTabItemFlags_SetSelected : 0)) {
            devgui_controller_tab();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("FSR 1", NULL, want == 5 ? ImGuiTabItemFlags_SetSelected : 0)) {
            devgui_fsr1_tab();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
}

static void input_drain(void);

/* Builds this frame's panels and debug collision scene; false when neither is wanted. Takes g_imgui and leaves it
 * held only when it returns true. */
static void draw_fastdl(void)
{
    fastdl_status_t st;
    fastdl_get_status(&st);
    if (!st.active && !st.failed)
        return;
    ImGuiIO &io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f),
                            ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(480.0f, 0.0f), ImGuiCond_Always);
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                             ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize;
    if (ImGui::Begin("FastDL Transfer", NULL, flags)) {
        if (st.server_name[0])
            ImGui::TextUnformatted(st.server_name);
        if (st.pkg_label[0])
            ImGui::Text("Package: %s", st.pkg_label);

        if (st.failed) {
            ImGui::Separator();
            ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "Download failed: %s",
                               st.error_text[0] ? st.error_text : "Unknown error");
            ImGui::Spacing();
            if (st.can_retry) {
                if (ImGui::Button("Retry"))
                    fastdl_retry_last();
                ImGui::SameLine();
            }
            if (ImGui::Button("Close (Esc)") || ImGui::IsKeyPressed(ImGuiKey_Escape))
                fastdl_dismiss_error();
        } else {
            if (st.file_count > 0)
                ImGui::Text("File %d / %d: %s", st.file_index, st.file_count, st.current_file);
            else
                ImGui::Text("%s", st.status_text[0] ? st.status_text : "Preparing download...");

            float file_frac = 0.0f;
            if (st.file_total > 0)
                file_frac = (float)((double)st.file_done / (double)st.file_total);
            if (file_frac < 0.0f) file_frac = 0.0f;
            if (file_frac > 1.0f) file_frac = 1.0f;
            ImGui::ProgressBar(file_frac, ImVec2(-1.0f, 0.0f));

            double done_mb = (double)st.file_done / (1024.0 * 1024.0);
            double tot_mb = (double)st.file_total / (1024.0 * 1024.0);
            char rate_buf[64], eta_buf[32];
            if (st.speed_mbps >= 1.0)
                _snprintf(rate_buf, sizeof(rate_buf), "%.2f MB/s", st.speed_mbps);
            else
                _snprintf(rate_buf, sizeof(rate_buf), "%.0f KB/s", st.speed_mbps * 1024.0);
            rate_buf[sizeof(rate_buf) - 1] = '\0';

            if (st.eta_seconds > 0.5 && st.eta_seconds < 86400.0) {
                int eta = (int)(st.eta_seconds + 0.5);
                if (eta >= 60)
                    _snprintf(eta_buf, sizeof(eta_buf), "  ETA %d:%02d", eta / 60, eta % 60);
                else
                    _snprintf(eta_buf, sizeof(eta_buf), "  ETA %ds", eta);
                eta_buf[sizeof(eta_buf) - 1] = '\0';
            } else {
                eta_buf[0] = '\0';
            }

            if (st.file_total > 0)
                ImGui::Text("%.2f / %.2f MB  (%s%s)", done_mb, tot_mb, rate_buf, eta_buf);
            else
                ImGui::Text("%.2f MB  (%s%s)", done_mb, rate_buf, eta_buf);

            if (st.total_bytes > 0 && st.file_count > 1) {
                float total_frac = (float)((double)st.total_done / (double)st.total_bytes);
                if (total_frac < 0.0f) total_frac = 0.0f;
                if (total_frac > 1.0f) total_frac = 1.0f;
                ImGui::Spacing();
                ImGui::Text("Overall: %.2f / %.2f MB",
                            (double)st.total_done / (1024.0 * 1024.0),
                            (double)st.total_bytes / (1024.0 * 1024.0));
                ImGui::ProgressBar(total_frac, ImVec2(-1.0f, 0.0f));
            }

            ImGui::Spacing();
            if (ImGui::Button("Cancel (Esc)") || ImGui::IsKeyPressed(ImGuiKey_Escape))
                fastdl_cancel();
        }
    }
    ImGui::End();
}

static bool build_frame(IDirect3DDevice9 *dev)
{
    if (!want_frame())
        return false;
    EnterCriticalSection(&g_imgui.cs);
    if (!g_imgui_ready && !init_imgui(dev)) {
        LeaveCriticalSection(&g_imgui.cs);
        return false;
    }
    if (dev != g_imgui_dev) {
        /* the renderer created a new device (vid_restart) */
        ImGui_ImplDX9_Shutdown();
        ImGui_ImplDX9_Init(dev);
        g_imgui_dev = dev;
    }
    if (g_hwnd != g_imgui_hwnd) {
        /* the game made a new window (overlay_game_frame moved the input hook to it); the Win32
         * backend reads the display size from its window every frame, and the old one is gone */
        ImGui_ImplWin32_Shutdown();
        ImGui_ImplWin32_Init(g_hwnd);
        g_imgui_hwnd = g_hwnd;
        r1_log("overlay: ImGui moved to window 0x%p\n", (void *)g_hwnd);
    }
    ImGui::GetIO().MouseDrawCursor = (any_open() || fastdl_ui_visible()) && !os_cursor_visible(); /* no cursor for the collision scene alone */
    input_drain();
    ImGui_ImplDX9_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    if (g_browser_open && !g_refreshing && GetTickCount64() - g_last_refresh > 30000)
        start_refresh();
    if (collision_active())
        draw_collision_scene();
    if (any_open()) {
        if (g_console_open)
            draw_console();
        if (g_browser_open)
            draw_browser();
        if (g_stats_open)
            draw_stats();
        if (g_devgui_open)
            draw_devgui();
    }
    if (fastdl_ui_visible())
        draw_fastdl();
    ImGui::Render();
    return true;
}

static void run_pending(void)
{
    std::vector<std::string> run;
    if (!g_pending_count)
        return;
    EnterCriticalSection(&g_imgui.cs);
    run.swap(g_pending_exec);
    InterlockedExchange(&g_pending_count, 0);
    LeaveCriticalSection(&g_imgui.cs);
    for (size_t i = 0; i < run.size(); ++i)
        r1_exec(run[i].c_str());
}

/* ---- drawing ----
 * Runs on the render thread from the call to 0xAD3DA0 that ends the frame (RB_EndFrame-like
 * 0xA986B0, right before its EndScene), so the scene is still open. Nothing in the device is
 * modified: swapping dx.device's vtable crashed the renderer (0xA945F8). */

static void release_device_objects(void)
{
    if (g_imgui_ready)
        ImGui_ImplDX9_InvalidateDeviceObjects();
}

/* frame times for cx_frametime: the interval between two calls of overlay_render_scene (once per drawn frame), the
 * last FT_RING of them, in milliseconds. Exported (r1_ft_ms, r1_ft_n, r1_ft_ring) so a test script can read them
 * from outside with ReadProcessMemory: sample i of the newest n is r1_ft_ms[(r1_ft_n - n + i) & (r1_ft_ring - 1)]. */
#define FT_RING 65536
extern "C" __declspec(dllexport) float r1_ft_ms[FT_RING];
extern "C" __declspec(dllexport) volatile LONG r1_ft_n;
extern "C" __declspec(dllexport) const LONG r1_ft_ring = FT_RING;
float r1_ft_ms[FT_RING];
volatile LONG r1_ft_n;
#define g_ft_ms r1_ft_ms
#define g_ft_n r1_ft_n
static LONGLONG g_ft_last, g_ft_freq;

/* input wait: QPC ticks the window procedure spent before an input message could go on, while a panel was open */
static volatile LONGLONG g_in_max_ticks;
static volatile LONG g_in_count, g_in_slow;

static LONGLONG qpc_freq(void)
{
    static LONGLONG f;
    if (!f) {
        LARGE_INTEGER q;
        QueryPerformanceFrequency(&q);
        f = q.QuadPart;
    }
    return f;
}

static void note_input_wait(LONGLONG ticks)
{
    LONGLONG prev = g_in_max_ticks;
    InterlockedIncrement(&g_in_count);
    if (ticks * 1000 > qpc_freq())
        InterlockedIncrement(&g_in_slow);
    while (ticks > prev) {
        LONGLONG seen = InterlockedCompareExchange64(&g_in_max_ticks, ticks, prev);
        if (seen == prev)
            break;
        prev = seen;
    }
}

/* ---- input for ImGui ----
 * The window procedure (game thread) used to call ImGui's Win32 handler under g_imgui, which the render thread holds
 * for its whole overlay frame; with a panel open every mouse move then waited for a frame of ImGui drawing. Messages now
 * go into this queue (a short lock around a copy) and the render thread hands them to ImGui at the start of its next
 * frame, under g_imgui, which the game thread no longer takes for input. */
struct InputMsg {
    HWND h;
    UINT m;
    WPARAM w;
    LPARAM l;
};
static const unsigned INPUTQ_SLOTS = 1024; /* a power of two */
static InputMsg g_inq[INPUTQ_SLOTS];
static unsigned g_inq_head, g_inq_tail;
static SRWLOCK g_inq_lock = SRWLOCK_INIT;
static volatile LONG g_clear_input; /* a panel closed: forget held keys and buttons */

static void input_push(HWND h, UINT m, WPARAM w, LPARAM l)
{
    AcquireSRWLockExclusive(&g_inq_lock);
    if (g_inq_head - g_inq_tail >= INPUTQ_SLOTS) {
        /* full (no overlay frame for a while, 1024 messages): the oldest message goes */
        g_inq_tail++;
    }
    InputMsg &e = g_inq[g_inq_head & (INPUTQ_SLOTS - 1)];
    e.h = h;
    e.m = m;
    e.w = w;
    e.l = l;
    g_inq_head++;
    ReleaseSRWLockExclusive(&g_inq_lock);
}

/* render thread, holding g_imgui, ImGui ready: the queued messages into ImGui */
static void input_drain(void)
{
    InputMsg batch[64];
    if (InterlockedExchange(&g_clear_input, 0)) {
        AcquireSRWLockExclusive(&g_inq_lock);
        g_inq_tail = g_inq_head;
        ReleaseSRWLockExclusive(&g_inq_lock);
        ImGui::GetIO().ClearInputKeys();
        ImGui::GetIO().ClearInputMouse();
        return;
    }
    for (;;) {
        unsigned n = 0;
        AcquireSRWLockExclusive(&g_inq_lock);
        while (g_inq_tail != g_inq_head && n < 64)
            batch[n++] = g_inq[g_inq_tail++ & (INPUTQ_SLOTS - 1)];
        ReleaseSRWLockExclusive(&g_inq_lock);
        if (!n)
            break;
        for (unsigned i = 0; i < n; i++)
            ImGui_ImplWin32_WndProcHandler(batch[i].h, batch[i].m, batch[i].w, batch[i].l);
    }
}

/* cx_pumpstats: time in the game's own window procedure per message class (keyboard incl. WM_CHAR, mouse, other) */
struct MsgStat {
    volatile LONG n, over4;
    volatile LONGLONG total, max;
};
static MsgStat g_msg[3];
static const char *const g_msg_names[3] = {"wp key", "wp mouse", "wp other"};

/* the same per message id (0..0x3FF; higher ids share the last slot): which message costs the time */
static const unsigned MSG_IDS = 0x401;
static MsgStat g_msg_id[MSG_IDS];

static void msg_stat_one(MsgStat &s, LONGLONG t)
{
    LONGLONG prev = s.max;
    InterlockedIncrement(&s.n);
    InterlockedExchangeAdd64(&s.total, t);
    if (t * 250 > qpc_freq())
        InterlockedIncrement(&s.over4);
    while (t > prev) {
        LONGLONG seen = InterlockedCompareExchange64(&s.max, t, prev);
        if (seen == prev)
            break;
        prev = seen;
    }
}

static void msg_stat_add(UINT m, LONGLONG t)
{
    msg_stat_one(g_msg_id[m < MSG_IDS - 1 ? m : MSG_IDS - 1], t);
    MsgStat &s = g_msg[(m >= WM_KEYFIRST && m <= WM_KEYLAST) ? 0 : (m >= WM_MOUSEFIRST && m <= WM_MOUSELAST) ? 1 : 2];
    LONGLONG prev = s.max;
    InterlockedIncrement(&s.n);
    InterlockedExchangeAdd64(&s.total, t);
    if (t * 250 > qpc_freq())
        InterlockedIncrement(&s.over4);
    while (t > prev) {
        LONGLONG seen = InterlockedCompareExchange64(&s.max, t, prev);
        if (seen == prev)
            break;
        prev = seen;
    }
}

extern "C" void out(const char *fmt, ...);

extern "C" void overlay_msg_stats_print(void)
{
    double f = (double)qpc_freq();
    for (int i = 0; i < 3; i++)
        out("  %-8s %7ld calls, total %8.1f ms, avg %.3f ms, max %7.2f ms, %ld over 4 ms\n", g_msg_names[i],
            (long)g_msg[i].n, (double)g_msg[i].total * 1000.0 / f,
            g_msg[i].n ? (double)g_msg[i].total * 1000.0 / f / g_msg[i].n : 0.0, (double)g_msg[i].max * 1000.0 / f,
            (long)g_msg[i].over4);
    /* the 10 message ids with the most time */
    unsigned top[10];
    int ntop = 0;
    for (unsigned id = 0; id < MSG_IDS; id++) {
        if (!g_msg_id[id].n)
            continue;
        int pos;
        if (ntop < 10) {
            pos = ntop++;
        } else {
            if (g_msg_id[top[9]].total >= g_msg_id[id].total)
                continue;
            pos = 9;
        }
        top[pos] = id;
        while (pos > 0 && g_msg_id[top[pos - 1]].total < g_msg_id[top[pos]].total) {
            unsigned x = top[pos - 1];
            top[pos - 1] = top[pos];
            top[pos] = x;
            pos--;
        }
    }
    for (int i = 0; i < ntop; i++) {
        const MsgStat &s = g_msg_id[top[i]];
        out("    msg 0x%04x%s %6ld calls, total %8.1f ms, avg %.3f ms, max %7.2f ms, %ld over 4 ms\n", top[i],
            top[i] == MSG_IDS - 1 ? "+" : " ", (long)s.n, (double)s.total * 1000.0 / f,
            (double)s.total * 1000.0 / f / s.n, (double)s.max * 1000.0 / f, (long)s.over4);
    }
}

extern "C" void overlay_msg_stats_reset(void)
{
    memset((void *)g_msg, 0, sizeof g_msg);
    memset((void *)g_msg_id, 0, sizeof g_msg_id);
}

extern "C" void overlay_input_stats(double *max_ms, long *count, long *over_1ms)
{
    *max_ms = (double)g_in_max_ticks * 1000.0 / (double)qpc_freq();
    *count = g_in_count;
    *over_1ms = g_in_slow;
}

static void frame_tick(void)
{
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (!g_ft_freq) {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        g_ft_freq = f.QuadPart;
    }
    if (g_ft_last) {
        g_ft_ms[g_ft_n & (FT_RING - 1)] = (float)((now.QuadPart - g_ft_last) * 1000.0 / (double)g_ft_freq);
        InterlockedIncrement(&g_ft_n);
    }
    g_ft_last = now.QuadPart;
}

/* the most recent frame intervals (ms), oldest first; returns how many were copied */
extern "C" int overlay_frame_times(float *out, int max)
{
    LONG n = g_ft_n;
    int count = n < FT_RING ? (int)n : FT_RING, i;
    if (count > max)
        count = max;
    for (i = 0; i < count; i++)
        out[i] = g_ft_ms[(n - count + i) & (FT_RING - 1)];
    return count;
}

/* forget the samples so far (a new measurement starts) */
extern "C" void overlay_frame_times_reset(void)
{
    g_ft_n = 0;
    g_ft_last = 0;
    InterlockedExchange64(&g_in_max_ticks, 0);
    InterlockedExchange(&g_in_count, 0);
    InterlockedExchange(&g_in_slow, 0);
}

/* ---- cx_shot: the frame as the game drew it, to a file ----
 * The back buffer at the end of a frame, written as a 32-bit BMP: a picture of the game for a test that needs no
 * focus change and shows no window that happens to be in front of it (a screen copy does both). */
extern "C" void out(const char *fmt, ...);
static char g_shot_path[MAX_PATH];
static volatile LONG g_shot_pending;

extern "C" void overlay_shot(const char *path)
{
    strncpy(g_shot_path, path, sizeof g_shot_path - 1);
    g_shot_path[sizeof g_shot_path - 1] = 0;
    InterlockedExchange(&g_shot_pending, 1);
}

static void take_shot(IDirect3DDevice9 *dev)
{
    IDirect3DSurface9 *bb = NULL, *sys = NULL, *plain = NULL;
    D3DSURFACE_DESC d;
    D3DLOCKED_RECT lr;
    HRESULT hr;
    int ok = 0;
    if (FAILED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)))
        return;
    bb->GetDesc(&d);
    if (SUCCEEDED(dev->CreateOffscreenPlainSurface(d.Width, d.Height, d.Format, D3DPOOL_SYSTEMMEM, &sys, NULL))) {
        hr = dev->GetRenderTargetData(bb, sys);
        /* a multisampled back buffer is resolved into a plain render target first */
        if (FAILED(hr) && SUCCEEDED(dev->CreateRenderTarget(d.Width, d.Height, d.Format, D3DMULTISAMPLE_NONE, 0, FALSE,
                                                            &plain, NULL))) {
            if (SUCCEEDED(dev->StretchRect(bb, NULL, plain, NULL, D3DTEXF_NONE)))
                hr = dev->GetRenderTargetData(plain, sys);
            plain->Release();
        }
        if (SUCCEEDED(hr) && (d.Format == D3DFMT_X8R8G8B8 || d.Format == D3DFMT_A8R8G8B8) &&
            SUCCEEDED(sys->LockRect(&lr, NULL, D3DLOCK_READONLY))) {
            FILE *f = fopen(g_shot_path, "wb");
            if (f) {
                BITMAPFILEHEADER fh;
                BITMAPINFOHEADER ih;
                UINT y;
                memset(&fh, 0, sizeof fh);
                memset(&ih, 0, sizeof ih);
                fh.bfType = 0x4D42;
                fh.bfOffBits = sizeof fh + sizeof ih;
                fh.bfSize = fh.bfOffBits + d.Width * d.Height * 4;
                ih.biSize = sizeof ih;
                ih.biWidth = (LONG)d.Width;
                ih.biHeight = -(LONG)d.Height; /* top-down */
                ih.biPlanes = 1;
                ih.biBitCount = 32;
                fwrite(&fh, sizeof fh, 1, f);
                fwrite(&ih, sizeof ih, 1, f);
                for (y = 0; y < d.Height; y++)
                    fwrite((const unsigned char *)lr.pBits + (size_t)y * lr.Pitch, 4, d.Width, f);
                fclose(f);
                ok = 1;
            }
            sys->UnlockRect();
        }
        sys->Release();
    }
    bb->Release();
    out("cx_shot: %s %s (%ux%u)\n", g_shot_path, ok ? "written" : "NOT written", d.Width, d.Height);
}

extern "C" void overlay_render_scene(void)
{
    static bool was_open;
    IDirect3DDevice9 *dev = *(IDirect3DDevice9 **)r1_addr(g_eng.device);
    bool open;
    frame_tick();
    open = want_frame();
    /* with a panel open the shot is taken after the overlay drew, so it shows the panel too (cx_shot of the browser) */
    if (dev && (!open || dev->TestCooperativeLevel() != D3D_OK) && InterlockedExchange(&g_shot_pending, 0))
        take_shot(dev);
    if (!open || !dev) {
        if (was_open) {
            /* default-pool buffers would block a later Reset of a non-Ex device */
            EnterCriticalSection(&g_imgui.cs);
            release_device_objects();
            LeaveCriticalSection(&g_imgui.cs);
            was_open = false;
        }
        run_pending();
        return;
    }
    was_open = true;
    if (dev->TestCooperativeLevel() != D3D_OK) {
        EnterCriticalSection(&g_imgui.cs);
        release_device_objects();
        LeaveCriticalSection(&g_imgui.cs);
        return;
    }
    IDirect3DSurface9 *bb = NULL, *rt = NULL;
    if (FAILED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)))
        return;
    dev->GetRenderTarget(0, &rt);
    if (build_frame(dev)) {
        if (rt != bb)
            dev->SetRenderTarget(0, bb);
        ImGui_ImplDX9_RenderDrawData(ImGui::GetDrawData());
        if (rt && rt != bb)
            dev->SetRenderTarget(0, rt);
        LeaveCriticalSection(&g_imgui.cs);
    }
    if (rt)
        rt->Release();
    bb->Release();
    if (InterlockedExchange(&g_shot_pending, 0))
        take_shot(dev);
    run_pending();
}

/* ---- window and input ---- */

static void close_all(void)
{
    g_console_open = 0;
    g_browser_open = 0;
    g_stats_open = 0;
    g_devgui_open = 0;
}

/* connection state 10 (in a match) and no key catcher (console, menu, chat, scoreboard UI) */
static bool in_match_no_catcher(void)
{
    unsigned state = *(volatile unsigned *)r1_addr(g_eng.connstate);
    LONG catchers = *(volatile LONG *)r1_addr(g_eng.keycatchers);
    return state == 10 && catchers == 0;
}

static bool is_input_message(UINT m)
{
    return (m >= WM_KEYFIRST && m <= WM_KEYLAST) || (m >= WM_MOUSEFIRST && m <= WM_MOUSELAST);
}

static bool is_release(UINT m)
{
    return m == WM_KEYUP || m == WM_SYSKEYUP || m == WM_LBUTTONUP || m == WM_RBUTTONUP || m == WM_MBUTTONUP ||
           m == WM_XBUTTONUP;
}

static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    bool was_open = any_open();
    /* cx_rawinput: the mouse's own counts, summed for the game's next mouse move; the message still goes on */
    if (m == WM_INPUT)
        rawmouse_input((intptr_t)l);
    else if (m == WM_KILLFOCUS || m == WM_SETFOCUS)
        rawmouse_focus();
    if (m == WM_KEYDOWN || m == WM_SYSKEYDOWN || m == WM_LBUTTONDOWN || m == WM_RBUTTONDOWN || m == WM_MBUTTONDOWN ||
        m == WM_XBUTTONDOWN || m == WM_MOUSEWHEEL)
        gamepad_input_kbm();
    if (m == WM_KEYDOWN && !(l & (1 << 30))) {
        if (w == g_console_key) {
            if (!g_console_open)
                g_console_slide = 0.0f;
            if (GetKeyState(VK_SHIFT) & 0x8000) {
                g_console_tall = !g_console_tall || !g_console_open;
                g_console_open = 1;
            } else {
                g_console_open = !g_console_open;
                g_console_tall = 0;
            }
            if (g_console_open)
                g_focus_console = 1;
            g_eat_char = true;
            goto toggled;
        }
        if (w == g_browser_key && !g_eng.console_only) {
            g_browser_open = !g_browser_open;
            goto toggled;
        }
        if (w == g_stats_key && (!g_eng.console_only || g_eng.stats_panel)) {
            g_stats_open = !g_stats_open;
            goto toggled;
        }
        if (w == g_devgui_key && devgui_dvar_count() > 0) {
            g_devgui_open = !g_devgui_open;
            goto toggled;
        }
        if (w == VK_ESCAPE && was_open) {
            close_all();
            goto toggled;
        }
    }
    if (m == WM_CHAR && g_eat_char) {
        g_eat_char = false;
        return 0;
    }
    if (was_open && is_input_message(m) && m != WM_SYSKEYDOWN && m != WM_SYSKEYUP && m != WM_SYSCHAR) {
        LARGE_INTEGER t0, t1;
        QueryPerformanceCounter(&t0);
        input_push(h, m, w, l); /* ImGui takes it at the start of the next overlay frame (render thread) */
        QueryPerformanceCounter(&t1);
        note_input_wait(t1.QuadPart - t0.QuadPart);
        /* releases still reach the game, so nothing pressed before opening stays held */
        if (!is_release(m))
            return 0;
    }
    /* cx_bind: a bound key in a match is r1-mod's, the game does not see it */
    if (!was_open && binds_key(m, (uintptr_t)w, (intptr_t)l))
        return 0;
    {
        LARGE_INTEGER t0, t1;
        LRESULT r;
        int stats_on = pumpstats_enabled();
        if (stats_on)
            QueryPerformanceCounter(&t0);
        /* cx_pumpfix: Windows sends WM_NCHITTEST and WM_SETCURSOR for every mouse movement. 3.19's window procedure
         * (0x780860) calls SetThreadExecutionState and a UI object's message handler for every message before it
         * hands these two to DefWindowProc anyway; that cost ~0.1 and ~0.3 ms each on the render thread, which the
         * game thread waits for every frame (2026-11-26: 2.5 s of 15 s while moving the mouse). */
        static WORD last_hit = 0xFFFF;
        bool fast = pumpfix_fast_cursor();
        if (fast && m == WM_SETCURSOR && LOWORD(l) == HTCLIENT && last_hit == HTCLIENT) {
            /* still inside the window: the cursor is already what DefWindowProc set; resetting it cost ~0.13 ms per
             * mouse movement */
            r = TRUE;
        } else if (fast && m == WM_MOUSEMOVE && !was_open && in_match_no_catcher()) {
            /* in a match with no console, menu or chat the game aims from the cursor position it reads each frame
             * (IN_MouseMove) or raw input; the message itself only cost its window procedure ~0.12 ms per movement */
            r = 0;
        } else if (fast && (m == WM_NCHITTEST || m == WM_SETCURSOR)) {
            if (m == WM_SETCURSOR)
                last_hit = LOWORD(l);
            r = g_unicode ? DefWindowProcW(h, m, w, l) : DefWindowProcA(h, m, w, l);
        } else
            r = g_unicode ? CallWindowProcW(g_orig_wndproc, h, m, w, l) : CallWindowProcA(g_orig_wndproc, h, m, w, l);
        if (stats_on) {
            QueryPerformanceCounter(&t1);
            msg_stat_add(m, t1.QuadPart - t0.QuadPart);
        }
        return r;
    }

toggled:
    if (was_open && !any_open())
        InterlockedExchange(&g_clear_input, 1); /* done by the render thread before its next ImGui frame */
    return 0;
}

extern "C" void overlay_game_frame(void)
{
    InterlockedIncrement(&g_game_frames);
    HWND h = *(HWND *)r1_addr(g_eng.hwnd);
    if (h && h != g_hwnd && IsWindow(h)) {
        /* main thread, which owns the window */
        /* subclass with the window's own character set, so WM_CHAR reaches ImGui as the window sends it */
        bool unicode = IsWindowUnicode(h) != FALSE;
        WNDPROC prev = unicode ? (WNDPROC)SetWindowLongPtrW(h, GWLP_WNDPROC, (LONG_PTR)wndproc)
                               : (WNDPROC)SetWindowLongPtrA(h, GWLP_WNDPROC, (LONG_PTR)wndproc);
        if (prev && prev != wndproc) {
            g_unicode = unicode;
            g_orig_wndproc = prev;
            g_hwnd = h;
            r1_log("overlay: input hooked on window 0x%p\n", (void *)h);
        }
    }
    rawmouse_frame(g_hwnd); /* cx_rawinput: tells the raw input thread which window is the game's */
    /* keep the game's console catcher set while a panel is open: the mouse is freed, not re-centred */
    volatile LONG *catchers = (volatile LONG *)r1_addr(g_eng.keycatchers);
    if (any_open()) {
        if (!(*catchers & 1))
            InterlockedOr(catchers, 1);
        g_catcher_set = true;
    } else if (g_catcher_set) {
        InterlockedAnd(catchers, ~1);
        g_catcher_set = false;
    }
}

/* cx_browser_join <ip:port>: the browser's own join for a listed server (its refusal, its password prompt), from the
 * console: for keyboard players and the unattended tests. The browser opens for the prompt. */
extern "C" void overlay_browser_join(const char *address)
{
    Server found;
    bool have = false;
    EnterCriticalSection(&g_browser.cs);
    for (size_t i = 0; i < g_servers.size() && !have; ++i)
        if (g_servers[i].address == address) {
            found = g_servers[i];
            have = true;
        }
    LeaveCriticalSection(&g_browser.cs);
    if (!have) {
        r1_log("^1cx_browser_join: %s is not in the list (refresh with F5 first)\n", address);
        return;
    }
    if (!found.answered) {
        r1_log("^1cx_browser_join: %s did not answer\n", address);
        return;
    }
    EnterCriticalSection(&g_imgui.cs);
    if (found.password)
        g_browser_open = 1;
    join_server(found);
    LeaveCriticalSection(&g_imgui.cs);
}

/* cx_browser_refresh: ask the master again (the browser's F5) */
extern "C" void overlay_browser_refresh(void)
{
    start_refresh();
}

extern "C" void overlay_browser_join_pw(const char *address, const char *password)
{
    Server found;
    bool have = false;
    if (!address || !*address)
        return;
    EnterCriticalSection(&g_browser.cs);
    for (size_t i = 0; i < g_servers.size() && !have; ++i)
        if (g_servers[i].address == address) {
            found = g_servers[i];
            have = true;
        }
    LeaveCriticalSection(&g_browser.cs);
    if (!have) {
        r1_log("^1cx_browser_join: %s is not in the list (refresh first)\n", address);
        return;
    }
    if (!found.answered) {
        r1_log("^1cx_browser_join: %s did not answer\n", address);
        return;
    }
    if (!found.blocked.empty()) {
        r1_log("^1cx_browser_join: %s (%s)\n", found.address.c_str(), found.blocked.c_str());
        return;
    }
    if (found.password && (!password || !*password)) {
        overlay_browser_join(address);
        return;
    }
    join_now(found, (password && *password) ? password : NULL);
}

extern "C" int overlay_browser_snapshot(struct r1_browser_server *out, int max, char *status, int status_size,
                                        int *refreshing, unsigned *seq)
{
    int count = 0;
    EnterCriticalSection(&g_browser.cs);
    if (status && status_size > 0) {
        strncpy(status, g_browser_status.c_str(), (size_t)status_size - 1);
        status[status_size - 1] = 0;
    }
    if (refreshing)
        *refreshing = (int)g_refreshing;
    if (seq)
        *seq = (unsigned)g_browser_seq;
    for (size_t i = 0; i < g_servers.size() && count < max; ++i) {
        const Server &sv = g_servers[i];
        struct r1_browser_server *dst = &out[count++];
        memset(dst, 0, sizeof *dst);
        strncpy(dst->address, sv.address.c_str(), sizeof dst->address - 1);
        strncpy(dst->host, sv.host.c_str(), sizeof dst->host - 1);
        strncpy(dst->map, sv.map.c_str(), sizeof dst->map - 1);
        strncpy(dst->gametype, sv.gametype.c_str(), sizeof dst->gametype - 1);
        dst->ping = sv.ping;
        dst->clients = sv.clients;
        dst->humans = sv.humans;
        dst->maxclients = sv.maxclients;
        dst->password = sv.password ? 1 : 0;
        dst->answered = sv.answered ? 1 : 0;
        strncpy(dst->blocked, sv.blocked.c_str(), sizeof dst->blocked - 1);
    }
    LeaveCriticalSection(&g_browser.cs);
    return count;
}

extern "C" void overlay_toggle_browser(void)
{
    if (!g_eng.console_only)
        g_browser_open = !g_browser_open;
}

extern "C" void overlay_set_console(int open)
{
    LONG want = open < 0 ? !g_console_open : open != 0;
    if (want && !g_console_open)
        g_console_slide = 0.0f;
    g_console_tall = 0;
    g_console_open = want;
}

extern "C" void overlay_toggle_stats(void)
{
    if (!g_eng.console_only || g_eng.stats_panel)
        g_stats_open = !g_stats_open;
}

extern "C" void overlay_toggle_devgui(void)
{
    if (devgui_dvar_count() > 0)
        g_devgui_open = !g_devgui_open;
}

extern "C" void overlay_devgui_tab(int tab)
{
    if (devgui_dvar_count() > 0 && tab >= 0 && tab <= 5) {
        g_devgui_open = 1;
        InterlockedExchange(&g_devgui_tab, tab);
    }
}

extern "C" void overlay_start(const struct overlay_engine *e)
{
    char ini[MAX_PATH];
    g_eng = *e;
    r1cfg_ini_path(ini, sizeof ini);
    g_console_key = r1cfg_int(ini, "console_key", VK_OEM_3);
    g_browser_key = r1cfg_int(ini, "browser_key", VK_F6);
    g_stats_key = r1cfg_int(ini, "stats_key", VK_F7);
    g_devgui_key = r1cfg_int(ini, "devgui_key", VK_F8);
    r1cfg_get(ini, "master", R1_DEFAULT_MASTER, g_master, sizeof g_master);
    load_history();
    if (g_eng.console_only)
        r1_log("overlay: console key 0x%02X (console only on this build)\n", g_console_key);
    else
        r1_log("overlay: console key 0x%02X, browser key 0x%02X, master %s\n", g_console_key, g_browser_key,
               g_master);
}
