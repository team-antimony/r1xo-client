/* ---- IW4x text colours: ^0 .. ^K ----
 * Both builds draw colour codes from "^<char>": the glyph loops of the text renderer take the code, ColorIndex maps it
 * to a number and a colour function turns the code into RGBA (^0..^7 from a table, ^8 / ^9 from two colours the game
 * sets, the axis and allies team colours). r1-mod gives them IW4x's full set (iw4x-client TextRenderer.cpp):
 *
 *   ^0..^9  the game's colours, or IW4x's "Warfare 2" palette for ^0..^7 (cg_newColors; cx_textcolors iw4x)
 *   ^:      rainbow: the hue cycles over time (every ^: on screen shows the same colour at a given moment)
 *   ^;      the server's colour: sv_customTextColor "r g b" (0..1), which r1-server reports in its getinfo reply and
 *           r1-mod reads when a join starts (cx_textcolors server r g b sets it by hand); orange until then
 *   ^<      the same colour as ^;. IW4x has real pink here, but a player name cannot hold ';' (userinfo, the game log),
 *           so r1-server turns a name's ^; into ^< (docs/COMPATIBILITY.md); r1-mod keeps that meaning
 *   ^= ^> ^? ^A ..^K   IW4x's extra colours: yellow, dark purple, teal, olive, blurple, pure red / green / blue,
 *           maroon, hot pink, mint, peach, pastel green, light red (^@ is IW4x's unused slot: white)
 *   ^a      3.19 only: the game's own gold (3.19 added it; QA does not have it)
 *
 * How: every "c <= '9'" of the text code (draw, width, wrap, clean) becomes "c <= 'K'"; QA's ColorIndex returns
 * c - '0' for '0'..'K' (its range check widened), 3.19's ColorIndex (which also takes 'a'..'f') is replaced by
 * color_index_319, and the colour function of each build is replaced by text_color. The two entry jumps are written
 * with one 8-byte interlocked store, since the render thread may be running the function. */
#include "std_include.h"
#include <math.h>
#include "game/game.h"
#include "component/components.h"
#include "component/overlay.h"

struct tc_build {
    const char *label;
    unsigned color_index;             /* ColorIndex, cdecl (char) -> index in al */
    unsigned color_fn;                /* cdecl (unsigned char code, int *rgba out) */
    unsigned char color_fn_head[8];   /* its first 8 bytes */
    unsigned table;                   /* ^0..^7, bytes R G B A (3.19: [10] is ^a) */
    unsigned color8, color9;
    unsigned sites[8];                /* the '9' immediates of the code checks, 0 ends */
};

static const struct tc_build g_qa = {
    "QA",
    0x6374F0u,
    0xA95A50u, {0x53, 0x8B, 0x5C, 0x24, 0x08, 0x53, 0xE8, 0x95}, /* push ebx; mov ebx,[esp+8]; push ebx; call */
    0xC10870u, 0x103512Cu, 0x1035130u,
    {0xA9639Eu, 0xA969BBu, /* glyph loops 0xA96230, 0xA96780 */
     0xAA3C34u, 0xAA3D28u, 0xAA3ED0u, /* text width / wrap 0xAA3B70, 0xAA3CA0, 0xAA3E60: a code has no width */
     0x637BB8u, 0}, /* colour stripper 0x637B90 */
};

static const struct tc_build g_319 = {
    "3.19",
    0x7741B0u,
    0xBDD850u, {0x8B, 0x4C, 0x24, 0x04, 0x0F, 0xB6, 0xC1, 0x83}, /* mov ecx,[esp+4]; movzx eax,cl; sub eax,'8' */
    0xD641A0u, 0x11C3F2Cu, 0x11C3F30u,
    {0xBDE29Au, 0xBDEA59u, /* glyph loops 0xBDE0F0, 0xBDE820 */
     0xBE915Bu, 0xBE9258u, 0xBE941Du, /* text width / wrap 0xBE9080, 0xBE91D0, 0xBE93B0 */
     0x7748D8u, 0}, /* colour stripper 0x7748B0 */
};

/* QA's ColorIndex: sub al,'0' / cmp al,10 / jb: the 10 at +9 */
#define QA_COLOR_INDEX_RANGE 0x6374F9u
#define COLOR_LAST 'K' /* '0' + 27, IW4x's TEXT_COLOR_COUNT - 1 */

static const struct tc_build *g_tc;

/* r, g, b */
static const unsigned char g_iw4x_new[8][3] = { /* cg_newColors 1, ^0..^7 */
    {0, 0, 0}, {255, 49, 49}, {134, 192, 0}, {255, 173, 34}, {0, 135, 193}, {32, 197, 255}, {151, 80, 221},
    {255, 255, 255},
};
static const unsigned char g_iw4x_old[8][3] = { /* cg_newColors 0: IW4's own */
    {0, 0, 0}, {255, 92, 92}, {0, 255, 0}, {255, 255, 0}, {0, 0, 255}, {0, 255, 255}, {255, 92, 255},
    {255, 255, 255},
};
static const unsigned char g_iw4x_ext[15][3] = { /* ^= (13) .. ^K (27) */
    {255, 240, 20},  /* = real yellow */
    {128, 0, 128},   /* > dark purple */
    {20, 180, 180},  /* ? teal */
    {255, 255, 255}, /* @ unused in IW4x */
    {60, 75, 35},    /* A olive */
    {93, 23, 255},   /* B blurple */
    {255, 0, 0},     /* C pure red */
    {0, 255, 0},     /* D pure green */
    {0, 0, 255},     /* E pure blue */
    {128, 0, 0},     /* F maroon */
    {255, 105, 180}, /* G hot pink */
    {170, 240, 209}, /* H mint */
    {255, 213, 165}, /* I peach */
    {187, 231, 151}, /* J pastel green */
    {255, 120, 120}, /* K light red */
};

enum { PALETTE_GAME, PALETTE_IW4X, PALETTE_IW4 };
static const char *const g_palette_names[] = {"game", "iw4x", "iw4"};
static volatile LONG g_palette = PALETTE_GAME;
static volatile LONG g_custom_rgba = (LONG)0xFF00B3FFu; /* R FF, G B3, B 00, A FF: orange */
static volatile LONG g_show_sample;
static int g_installed;

static unsigned rgb3(const unsigned char c[3])
{
    return c[0] | c[1] << 8 | c[2] << 16 | 0xFF000000u;
}

static unsigned rgba(double r, double g, double b)
{
    unsigned R = (unsigned)(r * 255.0 + 0.5), G = (unsigned)(g * 255.0 + 0.5), B = (unsigned)(b * 255.0 + 0.5);
    return R | G << 8 | B << 16 | 0xFF000000u;
}

static unsigned rainbow(void)
{
    double h = (double)(GetTickCount() % 3000u) / 500.0; /* one turn in 3 s, 0..6 */
    double x = 1.0 - fabs(fmod(h, 2.0) - 1.0);
    switch ((int)h) {
    case 0: return rgba(1, x, 0);
    case 1: return rgba(x, 1, 0);
    case 2: return rgba(0, 1, x);
    case 3: return rgba(0, x, 1);
    case 4: return rgba(x, 0, 1);
    default: return rgba(1, 0, x);
    }
}

static int __cdecl text_color(unsigned char code, int *out)
{
    const struct tc_build *b = g_tc;
    unsigned index = (unsigned char)(code - '0');
    if (index < 8) {
        LONG pal = g_palette;
        if (pal == PALETTE_IW4X)
            *out = (int)rgb3(g_iw4x_new[index]);
        else if (pal == PALETTE_IW4)
            *out = (int)rgb3(g_iw4x_old[index]);
        else
            *out = ((const int *)A(b->table))[index];
    } else if (code == '8')
        *out = *(const int *)A(b->color8);
    else if (code == '9')
        *out = *(const int *)A(b->color9);
    else if (code == ':')
        *out = (int)rainbow();
    else if (code == ';' || code == '<')
        *out = g_custom_rgba;
    else if (code >= '=' && code <= COLOR_LAST)
        *out = (int)rgb3(g_iw4x_ext[code - '=']);
    else if (code == 'a' && b == &g_319)
        *out = ((const int *)A(b->table))[10];
    else
        *out = -1;
    return *out;
}

/* 3.19's ColorIndex: '0'..'K' -> 0..27, its gold 'a' -> 28 (never compared with anything but '7' and '2'), else 7 */
static int __cdecl color_index_319(char c)
{
    if (c >= '0' && c <= COLOR_LAST)
        return c - '0';
    if (c == 'a')
        return 28;
    return 7;
}

/* "r g b" (0..1) from a server, as IW4x's sv_customTextColor */
void textcolor_set_custom(const char *text)
{
    float r, g, b;
    if (!text || sscanf(text, "%f %f %f", &r, &g, &b) != 3)
        return;
    if (r < 0) r = 0; if (r > 1) r = 1;
    if (g < 0) g = 0; if (g > 1) g = 1;
    if (b < 0) b = 0; if (b > 1) b = 1;
    InterlockedExchange(&g_custom_rgba, (LONG)rgba(r, g, b));
}

/* the sample line render.c draws above the banner while cx_textcolors show is on, NULL otherwise */
const char *textcolor_sample(void)
{
    if (!g_show_sample || !g_installed)
        return NULL;
    if (g_tc == &g_319)
        return "^00^11^22^33^44^55^66^77^88^99 ^::^;;^<< ^==^>>^??^AA^BB^CC^DD^EE^FF^GG^HH^II^JJ^KK ^aa";
    return "^00^11^22^33^44^55^66^77^88^99 ^::^;;^<< ^==^>>^??^AA^BB^CC^DD^EE^FF^GG^HH^II^JJ^KK";
}

/* ---- colour codes in Scaleform text ----
 * The Scaleform UI (the TAB scoreboard, the match results, menus) draws its text itself and shows a colour code as
 * the characters it is made of ("^<pla^:yer" on the scoreboard, 2026-11-11). Every string the game hands to it goes
 * through MultiByteToWideChar with the game's code page 936 (the scoreboard rows: 0x5C4520), and the engine's own
 * text renderer does not, so the exe's import of MultiByteToWideChar is pointed at a wrapper that removes colour
 * codes (^0..^K, and ^a on 3.19) from code-page-936 text first. */
typedef int(WINAPI *mbtwc_fn)(UINT, DWORD, LPCCH, int, LPWSTR, int);
static mbtwc_fn g_mbtwc;

static int is_code(const char *p, const char *end)
{
    return p + 1 < end && p[0] == '^' &&
           ((p[1] >= '0' && p[1] <= COLOR_LAST) || (p[1] == 'a' && g_tc == &g_319));
}

static int WINAPI mbtwc_hook(UINT cp, DWORD flags, LPCCH s, int n, LPWSTR w, int wn)
{
    char buf[2048];
    const char *p, *end;
    int len, k = 0, any = 0;
    if (cp != 936 || !s)
        return g_mbtwc(cp, flags, s, n, w, wn);
    len = n < 0 ? (int)strnlen(s, sizeof buf) : n;
    if (len >= (int)sizeof buf)
        return g_mbtwc(cp, flags, s, n, w, wn);
    end = s + len;
    for (p = s; p < end; p++)
        if (is_code(p, end)) {
            any = 1;
            break;
        }
    if (!any)
        return g_mbtwc(cp, flags, s, n, w, wn);
    for (p = s; p < end; p++) {
        if (is_code(p, end)) {
            p++;
            continue;
        }
        buf[k++] = *p;
    }
    if (n < 0)
        buf[k++] = 0; /* -1: the terminator counts */
    return g_mbtwc(cp, flags, buf, k, w, wn);
}

/* the exe's import slot for kernel32!MultiByteToWideChar */
static void hook_scaleform_text(void)
{
    unsigned char *base = (unsigned char *)GetModuleHandleA(NULL);
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    IMAGE_IMPORT_DESCRIPTOR *imp = (IMAGE_IMPORT_DESCRIPTOR *)(base + dir.VirtualAddress);
    FARPROC target = GetProcAddress(GetModuleHandleA("kernel32.dll"), "MultiByteToWideChar");
    if (!dir.VirtualAddress || !target)
        return;
    for (; imp->Name; imp++) {
        IMAGE_THUNK_DATA *t = (IMAGE_THUNK_DATA *)(base + imp->FirstThunk);
        for (; t->u1.Function; t++) {
            DWORD old;
            if ((FARPROC)t->u1.Function != target)
                continue;
            if (VirtualProtect(&t->u1.Function, sizeof t->u1.Function, PAGE_READWRITE, &old)) {
                g_mbtwc = (mbtwc_fn)target;
                t->u1.Function = (DWORD)(uintptr_t)mbtwc_hook;
                VirtualProtect(&t->u1.Function, sizeof t->u1.Function, old, &old);
            }
            return;
        }
    }
    out("r1-mod: Scaleform text keeps colour codes (MultiByteToWideChar import not found)\n");
}

/* a jmp to fn over the first 5 of the 8 bytes at at, in one store (at is 16-aligned in both builds) */
static int jump_8(unsigned char *at, void *fn)
{
    DWORD old;
    LONGLONG was, now;
    unsigned char *n = (unsigned char *)&now;
    if (((uintptr_t)at & 7) || !VirtualProtect(at, 8, PAGE_EXECUTE_READWRITE, &old))
        return 0;
    was = *(volatile LONGLONG *)at;
    now = was;
    n[0] = 0xE9;
    *(int *)(n + 1) = (int)((uintptr_t)fn - ((uintptr_t)at + 5));
    InterlockedCompareExchange64((volatile LONGLONG *)at, now, was);
    VirtualProtect(at, 8, old, &old);
    return 1;
}

static void set_byte(unsigned va, unsigned char v)
{
    unsigned char *p = (unsigned char *)A(va);
    DWORD old;
    if (VirtualProtect(p, 1, PAGE_EXECUTE_READWRITE, &old)) {
        *p = v;
        VirtualProtect(p, 1, old, &old);
    }
}

static void save_palette(void)
{
    char ini[MAX_PATH];
    _snprintf(ini, sizeof ini, "%sr1-mod.ini", g_dir);
    WritePrivateProfileStringA("r1-mod", "text_colors", g_palette == PALETTE_GAME ? NULL : g_palette_names[g_palette],
                               ini);
}

static void load_palette(void)
{
    char ini[MAX_PATH], text[16];
    int i;
    _snprintf(ini, sizeof ini, "%sr1-mod.ini", g_dir);
    GetPrivateProfileStringA("r1-mod", "text_colors", "game", text, sizeof text, ini);
    for (i = 0; i < 3; i++)
        if (!_stricmp(text, g_palette_names[i]))
            g_palette = i;
}

/* cx_textcolors [game|iw4x|iw4] / server <r g b> / show [0|1] */
static void __cdecl cmd_cx_textcolors(void)
{
    const char *a = Cmd_Argc() >= 2 ? Cmd_Argv(1) : "";
    unsigned c;
    int i;
    if (!_stricmp(a, "server")) {
        if (Cmd_Argc() >= 5) {
            char rgb[96];
            _snprintf(rgb, sizeof rgb, "%s %s %s", Cmd_Argv(2), Cmd_Argv(3), Cmd_Argv(4));
            rgb[sizeof rgb - 1] = 0;
            textcolor_set_custom(rgb);
        }
    } else if (!_stricmp(a, "show")) {
        g_show_sample = Cmd_Argc() >= 3 ? atoi(Cmd_Argv(2)) != 0 : !g_show_sample;
        out("colour sample above the banner %s\n", g_show_sample ? "on" : "off");
        return;
    } else if (a[0]) {
        for (i = 0; i < 3; i++)
            if (!_stricmp(a, g_palette_names[i]))
                break;
        if (i == 3) {
            out("usage: cx_textcolors [game|iw4x|iw4] | server <r g b> (0..1) | show [0|1]\n");
            return;
        }
        InterlockedExchange(&g_palette, i);
        save_palette();
    }
    c = (unsigned)g_custom_rgba;
    out("text colours: %s; ^0..^7 palette %s (game = the build's own, iw4x = IW4x cg_newColors, iw4 = IW4's)\n"
        "^; and ^< (server colour) = %u %u %u; ^: rainbow; ^= .. ^K IW4x's extra colours%s\n",
        g_installed ? "on" : "off (see the log)", g_palette_names[g_palette], c & 0xFF, c >> 8 & 0xFF, c >> 16 & 0xFF,
        g_tc == &g_319 ? "; ^a the game's gold" : "");
}

void textcolor_register(void)
{
    const struct tc_build *b = g_engine && g_engine->build == BUILD_RETAIL_319 ? &g_319 : &g_qa;
    unsigned char *fn = (unsigned char *)A(b->color_fn);
    size_t i;
    g_tc = b;
    load_palette();
    command_add("cx_textcolors", cmd_cx_textcolors);
    hook_scaleform_text();
    for (i = 0; b->sites[i]; i++)
        if (*(unsigned char *)A(b->sites[i]) != '9') {
            out("r1-mod: text colours off on %s (byte at 0x%x is not '9')\n", b->label, b->sites[i]);
            return;
        }
    if (memcmp(fn, b->color_fn_head, sizeof b->color_fn_head)) {
        out("r1-mod: text colours off on %s (colour function not recognised)\n", b->label);
        return;
    }
    if (b == &g_qa) {
        if (*(unsigned char *)A(QA_COLOR_INDEX_RANGE) != 10) {
            out("r1-mod: text colours off on QA (ColorIndex not recognised)\n");
            return;
        }
    } else {
        static const unsigned char head[8] = {0x55, 0x8B, 0xEC, 0x8A, 0x45, 0x08, 0x8D, 0x48};
        if (memcmp((void *)A(b->color_index), head, sizeof head)) {
            out("r1-mod: text colours off on 3.19 (ColorIndex not recognised)\n");
            return;
        }
    }
    /* colour first, so a new code that gets through the checks always has its colour */
    if (!jump_8(fn, (void *)text_color))
        return;
    if (b == &g_qa)
        set_byte(QA_COLOR_INDEX_RANGE, COLOR_LAST - '0' + 1);
    else if (!jump_8((unsigned char *)A(b->color_index), (void *)color_index_319))
        return;
    for (i = 0; b->sites[i]; i++)
        set_byte(b->sites[i], COLOR_LAST);
    FlushInstructionCache(GetCurrentProcess(), NULL, 0);
    g_installed = 1;
    out("r1-mod: IW4x text colours ^0..^K on %s (palette %s; cx_textcolors)\n", b->label, g_palette_names[g_palette]);
}
