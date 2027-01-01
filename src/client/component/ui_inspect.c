/* ---- cx_uitree / cx_uifind: passive live GFx display-tree inspection, 3.19 only ----
 * Reads the running frontend movie (codo.gfx) from inside the game process without calling engine
 * methods, sending input or writing game memory. Used to verify UI theming/layout in the live client:
 * named nodes, TextField strings, native visible bits, alpha, composed 2D stage geometry (twips) and
 * text bounds mapped through the movie viewport to AS3 pixels / event pixels / client pixels.
 *
 * Exact-image gate (build 1649370, same unpacked image as cod319_1649370_unpacked.exe, base 0x400000):
 * every VA below is probed against the loaded image before any pointer is followed; a mismatch aborts
 * with no reads past the contract. Offsets traced from the retail decompilation (see docs/CLIENT.md):
 *   Movie global 0xC77BB98 -> movie. movie+0x0C = movie root; *(root+8) = movie backlink.
 *   root vtable+0xC8 = 0xA47C70 (GetVariable). movie+0x28 = Stage display; *(root+0xBC) = Stage.
 *   movie vtable+0x34 = 0x82FFB0 (GetViewport, 52 bytes at movie+0x50);
 *   movie vtable+0x8C = 0x832C40 (viewport matrix, 32 bytes at movie+0xC0).
 *
 * DisplayObject (sub_9C5410 family):
 *   +0x00 vtable; +0x20 parent; +0x2C render-node handle; +0x38 direct matrix; +0x3E u16 flags
 *   (0x100 named, 0x200 container, 0x4000 visible); +0x44 name handle; +0x4C geometry; +0x7C child
 *   descriptor {array u32, count u32} (sub_89D010, 12-byte entries, child pointer at entry+0); +0x80
 *   TextField view pointer.
 *   vtable+0x08 = 0x889A30 matrix getter; +0xEC = 0x889570 visible getter (flags bit 0x4000);
 *   +0x144 = 0xACC7B0 text type getter (returns 4 = TextField); +0xF4 = 0x915A60 text bounds getter.
 *   Name: handle+8 -> interned string node {chars u32 at 0, refcount at +12, length at +20}, UTF-8
 *   (sub_88DDE0 / sub_8877D0).
 *   Text: view = *(display+0x80); styled = *(view+8); descriptor at styled+12 {array, count};
 *   paragraphs are {chars u32, UTF-16LE units u32}; bounds rect (4 floats) at view+0x80, dirty flags
 *   at view+0x10B (sub_86D930, sub_914280, sub_96A500).
 *   Alpha: render handle paged: page = handle & ~0xFFF, offset = handle - page - 28 (28-byte
 *   entries), table = *(page+0x10), data = *(table + 20 + (offset/28)*4); color transform 32 bytes
 *   at data+0x50: float[3] = alpha multiplier, float[7] = alpha offset (sub_889970); handle 0 uses
 *   the identity transform at 0xE172C0.
 *   Geometry: geometry+48 if +0x4C, else direct if +0x38, else render data+16, else identity matrix
 *   at 0xE77470; 8 floats 2x4 row-major [a b 0 tx c d 0 ty] (sub_889A30 / sub_880CE0); render node
 *   flags u16 at data+6 bit 0x200 means a 3D transform (rejected). Translation is in twips
 *   (20 twips = 1 AS3 pixel); matrices compose parent * local.
 *
 * Invariants: bounded reads (bytes/chars/nodes/depth/children/paragraphs), descriptor and payload
 * rereads reject observed changes, a failed field is null plus an issue entry (never an empty value),
 * and structure/text completeness are derived from the issue classes. This is a sequential sample on
 * the game thread, not a stopped-process atomic snapshot. Native visible is not pixel visibility;
 * clipping and occlusion remain unknown. */
#include "std_include.h"
#include <float.h>
#include <math.h>
#include "game/game.h"
#include "component/components.h"

#define UI_MOVIE_GLOBAL           0xC77BB98u /* GFx::Movie * (codo.gfx frontend) */
#define UI_MOVIE_ROOT_GETVAR      0xA47C70u  /* root vtable+0xC8: MovieClip GetVariable */
#define UI_VISIBLE_GETTER         0x889570u  /* display vtable+0xEC */
#define UI_TEXT_TYPE_GETTER       0xACC7B0u  /* display vtable+0x144 (named only): returns 4 */
#define UI_MATRIX_GETTER          0x889A30u  /* display vtable+0x08 */
#define UI_TEXT_BOUNDS_GETTER     0x915A60u  /* display vtable+0xF4 */
#define UI_VIEWPORT_GETTER        0x82FFB0u  /* movie vtable+0x34 */
#define UI_VIEWPORT_MATRIX_GETTER 0x832C40u  /* movie vtable+0x8C */
#define UI_ALPHA_IDENTITY         0xE172C0u  /* 8 floats: 1,1,1,1,0,0,0,0 */
#define UI_MATRIX_IDENTITY        0xE77470u  /* 8 floats: 1,0,0,0,0,1,0,0 */

#define UI_MAX_NODES       20000u
#define UI_MAX_DEPTH       80u
#define UI_MAX_BYTES       (32u * 1024u * 1024u)
#define UI_MAX_CHARS       (1024u * 1024u)
#define UI_MAX_FIELD_CHARS 16384u
#define UI_MAX_CHILDREN    8192u
#define UI_MAX_PARAGRAPHS  1024u
#define UI_MAX_ISSUES      512u
#define UI_JSON_MAX        (64u * 1024u * 1024u)
#define UI_SEEN_CAP        65536u
#define UI_PATH_MAX        1024u

#define UI_MODE_JSON 0
#define UI_MODE_FIND 1

/* Exact-image contract: bytes read from our cod319_1649370_unpacked.exe (sha256 55f067ac...3ffd)
 * at the decompiled functions/data the traversal depends on. Any mismatch disables the commands. */
static const unsigned char g_probe_displayobject[] = {
    0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x08, 0x8B, 0x40, 0x14, 0x8B, 0x48, 0x3C, 0x83, 0xE9, 0x18, 0x83,
    0xF9, 0x0C, 0x73, 0x14, 0x8B, 0x50, 0x38, 0xC1, 0xEA, 0x05, 0xF6, 0xD2, 0xF6, 0xC2, 0x01, 0x74,
    0x07, 0xB8, 0x01, 0x00, 0x00, 0x00, 0x5D, 0xC3, 0x33, 0xC0, 0x5D, 0xC3};
static const unsigned char g_probe_childlist[] = {
    0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x08, 0x3B, 0x81, 0x80, 0x00, 0x00, 0x00, 0x72, 0x06, 0x33, 0xC0,
    0x5D, 0xC2, 0x04, 0x00, 0x8B, 0x49, 0x7C, 0x8D, 0x04, 0x40, 0x8B, 0x04, 0x81, 0x5D, 0xC2, 0x04,
    0x00};
static const unsigned char g_probe_name[] = {
    0x55, 0x8B, 0xEC, 0x56, 0x8B, 0xF1, 0x8B, 0x46, 0x44, 0x85, 0xC0, 0x75, 0x09, 0xE8, 0x2E, 0xEC,
    0xFF, 0xFF, 0x85, 0xC0, 0x74, 0x10, 0x8B, 0x48, 0x08, 0x8B, 0x45, 0x08, 0xFF, 0x41, 0x0C, 0x89};
static const unsigned char g_probe_text[] = {
    0x55, 0x8B, 0xEC, 0x51, 0x8B, 0x49, 0x4C, 0x56, 0x57, 0x6A, 0x00, 0x8D, 0x45, 0xFC, 0x50, 0xE8,
    0x6C, 0x9D, 0xFA, 0xFF, 0x8B, 0x30, 0xFF, 0x46, 0x0C, 0x8B, 0x7D, 0x08, 0x8B, 0x0F, 0xFF, 0x49};
static const unsigned char g_probe_visible[] = {
    0x0F, 0xB7, 0x41, 0x3E, 0xC1, 0xE8, 0x0E, 0x83, 0xE0, 0x01, 0xC3};
static const unsigned char g_probe_text_type[] = {
    0xB8, 0x04, 0x00, 0x00, 0x00, 0xC3};
static const unsigned char g_probe_matrix[] = {
    0x8B, 0x41, 0x4C, 0x85, 0xC0, 0x75, 0x42, 0x8B, 0x41, 0x38, 0x85, 0xC0, 0x75, 0x3E, 0x8B, 0x41,
    0x2C, 0x85, 0xC0, 0x74, 0x2E, 0x8B, 0xC8, 0x81, 0xE1, 0x00, 0xF0, 0xFF, 0xFF, 0x2B, 0xC1, 0x8B,
    0x49, 0x10, 0x56, 0x8D, 0x70, 0xE4, 0xB8, 0x93, 0x24, 0x49, 0x92, 0xF7, 0xEE, 0x03, 0xD6, 0xC1,
    0xFA, 0x04, 0x8B, 0xC2, 0xC1, 0xE8, 0x1F, 0x03, 0xC2, 0x8B, 0x4C, 0x81, 0x14, 0x5E, 0xE9, 0x6D,
    0x72, 0xFF, 0xFF, 0xB8, 0x70, 0x74, 0xE7, 0x00, 0xC3, 0x83, 0xC0, 0x30, 0xC3};
static const unsigned char g_probe_alpha[] = {
    0x8B, 0x41, 0x2C, 0x85, 0xC0, 0x74, 0x36, 0x8B, 0xC8, 0x81, 0xE1, 0x00, 0xF0, 0xFF, 0xFF, 0x2B,
    0xC1, 0x8B, 0x49, 0x10, 0x56, 0x8D, 0x70, 0xE4, 0xB8, 0x93, 0x24, 0x49, 0x92, 0xF7, 0xEE, 0x03,
    0xD6, 0xC1, 0xFA, 0x04, 0x8B, 0xC2, 0xC1, 0xE8, 0x1F, 0x03, 0xC2, 0x8B, 0x44, 0x81, 0x14, 0x83,
    0xC0, 0x50, 0x5E, 0xD9, 0x40, 0x0C, 0xDC, 0x0D, 0x08, 0x7C, 0xDE, 0x00, 0xC3, 0xB8, 0xC0, 0x72,
    0xE1, 0x00, 0xD9, 0x40, 0x0C, 0xDC, 0x0D, 0x08, 0x7C, 0xDE, 0x00, 0xC3};
static const unsigned char g_probe_root_getvar[] = {
    0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x18, 0x53, 0x56, 0x57, 0x33, 0xDB, 0x53, 0x8D, 0x45, 0xFC, 0x53,
    0x50, 0x8B, 0xF9, 0x89, 0x5D, 0xE8, 0x89, 0x5D};
static const unsigned char g_probe_viewport[] = {
    0x55, 0x8B, 0xEC, 0x56, 0x57, 0x8B, 0x7D, 0x08, 0x8D, 0x71, 0x50, 0xB9, 0x0D, 0x00, 0x00, 0x00,
    0xF3, 0xA5, 0x5F, 0x5E, 0x5D, 0xC2, 0x04, 0x00};
static const unsigned char g_probe_text_bounds[] = {
    0x55, 0x8B, 0xEC, 0x8B, 0x89, 0x80, 0x00, 0x00, 0x00, 0x56, 0x8B, 0x75, 0x08, 0x57, 0x8B, 0x7D,
    0x0C, 0xE8, 0xBA, 0x7E, 0xF5, 0xFF, 0x50, 0x56};
static const unsigned char g_probe_bounds_view[] = {
    0x56, 0x8B, 0xF1, 0xF6, 0x86, 0x0B, 0x01, 0x00, 0x00, 0x03, 0x74, 0x0C, 0xE8, 0xEF, 0x6E, 0x00,
    0x00, 0x80, 0xA6, 0x0B, 0x01, 0x00, 0x00, 0xFC, 0x8D, 0x86, 0x80, 0x00, 0x00, 0x00, 0x5E, 0xC3};
static const unsigned char g_probe_render_offset[] = {
    0x8D, 0x41, 0x10, 0xC3};
static const unsigned char g_probe_viewport_matrix[] = {
    0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x10, 0x53, 0x8B, 0xD9, 0x8B, 0x03, 0x8B, 0x90, 0xA4, 0x00, 0x00};
static const unsigned char g_probe_text_intern[] = {
    0x55, 0x8B, 0xEC, 0x56, 0x57, 0x8B, 0xF1, 0xE8, 0x24, 0xB4, 0xF7, 0xFF, 0x80, 0x7D, 0x0C, 0x00,
    0x8B, 0xF8, 0x74, 0x71, 0x8A, 0x46, 0x41, 0x84};
static const unsigned char g_probe_alpha_identity[] = {
    0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x80, 0x3F,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
static const unsigned char g_probe_matrix_identity[] = {
    0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

static const struct {
    unsigned va;
    const unsigned char *bytes;
    unsigned len;
} g_ui_probes[] = {
    {0x9C5410u, g_probe_displayobject, sizeof g_probe_displayobject},
    {0x89D010u, g_probe_childlist, sizeof g_probe_childlist},
    {0x88DDE0u, g_probe_name, sizeof g_probe_name},
    {0x96A500u, g_probe_text, sizeof g_probe_text},
    {0x889570u, g_probe_visible, sizeof g_probe_visible},
    {0xACC7B0u, g_probe_text_type, sizeof g_probe_text_type},
    {0x889A30u, g_probe_matrix, sizeof g_probe_matrix},
    {0x889970u, g_probe_alpha, sizeof g_probe_alpha},
    {0xA47C70u, g_probe_root_getvar, sizeof g_probe_root_getvar},
    {0x82FFB0u, g_probe_viewport, sizeof g_probe_viewport},
    {0x915A60u, g_probe_text_bounds, sizeof g_probe_text_bounds},
    {0x86D930u, g_probe_bounds_view, sizeof g_probe_bounds_view},
    {0x880CE0u, g_probe_render_offset, sizeof g_probe_render_offset},
    {0x832C40u, g_probe_viewport_matrix, sizeof g_probe_viewport_matrix},
    {0x914280u, g_probe_text_intern, sizeof g_probe_text_intern},
    {0xE172C0u, g_probe_alpha_identity, sizeof g_probe_alpha_identity},
    {0xE77470u, g_probe_matrix_identity, sizeof g_probe_matrix_identity},
};

/* menu dvars whose live values identify the active theme and menu switches */
static const char *const g_ui_dvars[] = {
    "ui_theme", "ui_unlock_allplaylists", "ui_enable_supply_drops", "ui_enable_crafting",
    "ui_lockESports", "dw_lockGlobalChat", "ui_lockCPCounter", "ui_lockCPCharger",
    "ui_lock_in_game_complaints", "ui_scaleform_log", "ui_enable_hudkit"};
#define UI_DVAR_COUNT (sizeof g_ui_dvars / sizeof g_ui_dvars[0])

struct ui_buf {
    char *p;
    size_t len, cap;
    int oom;
};

struct ui_issue {
    unsigned address;
    const char *field;
    const char *reason;
};

struct ui_ctx {
    int mode;
    int visible_only;
    const char *substr;
    struct ui_buf out;
    struct ui_issue issues[UI_MAX_ISSUES];
    unsigned issue_count;
    int issues_truncated;
    unsigned bytes_read, chars_read, node_count, hidden_pruned, matches, matches_printed;
    unsigned *seen;
    char path[UI_PATH_MAX];
    size_t path_len;
    const char *reason; /* reason of the last failed read/check */
    /* exact-image gate */
    int gate_ok;
    char gate_reason[96];
    int probes_verified, probes_total;
    /* viewport */
    int viewport_observed;
    const char *viewport_reason;
    float vp_matrix[8];
    unsigned vp_words[13];
    unsigned char vp_raw[52];
    unsigned char vmx_raw[32];
    unsigned char mvtable_raw[4];
    int client_observed, client_w, client_h, client_matches;
    /* root chain */
    unsigned movie, movie_root, native_root;
    int root_observed;
    /* state */
    int connstate_ok;
    int connstate;
    unsigned dvar_registered[UI_DVAR_COUNT];
    int dvar_value[UI_DVAR_COUNT];
};

static struct ui_ctx g_ui_ctx;

/* ---- small helpers ---- */

static int ui_hw_read(uintptr_t addr, void *dst, size_t n)
{
    __try {
        memcpy(dst, (const void *)addr, n);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

static unsigned ui_rd32(const unsigned char *p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8) | ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24);
}

static unsigned ui_rd16(const unsigned char *p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8);
}

static float ui_rdf32(const unsigned char *p)
{
    float f;
    memcpy(&f, p, 4);
    return f;
}

static int ui_finite(float f)
{
    return _finite((double)f) != 0;
}

/* ---- output buffer & JSON emit ---- */

static int ui_buf_reserve(struct ui_buf *b, size_t extra)
{
    size_t need, cap;
    char *q;
    if (b->oom)
        return 0;
    need = b->len + extra + 1;
    if (need < b->len || need > UI_JSON_MAX) {
        b->oom = 1;
        return 0;
    }
    if (need <= b->cap)
        return 1;
    cap = b->cap ? b->cap : 65536u;
    while (cap < need) {
        if (cap > UI_JSON_MAX / 2u) {
            cap = UI_JSON_MAX;
            break;
        }
        cap *= 2u;
    }
    if (cap < need) {
        b->oom = 1;
        return 0;
    }
    q = (char *)realloc(b->p, cap);
    if (!q) {
        b->oom = 1;
        return 0;
    }
    b->p = q;
    b->cap = cap;
    return 1;
}

static void ui_buf_add(struct ui_buf *b, const char *s, size_t n)
{
    if (b->oom || !ui_buf_reserve(b, n))
        return;
    memcpy(b->p + b->len, s, n);
    b->len += n;
    b->p[b->len] = 0;
}

static void ui_buf_str(struct ui_buf *b, const char *s)
{
    ui_buf_add(b, s, strlen(s));
}

static void ui_buf_ch(struct ui_buf *b, char ch)
{
    ui_buf_add(b, &ch, 1);
}

static void ui_buf_fmt(struct ui_buf *b, const char *fmt, ...)
{
    char tmp[256];
    va_list ap;
    int n;
    va_start(ap, fmt);
    n = _vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (n < 0)
        n = (int)sizeof tmp - 1;
    if ((size_t)n >= sizeof tmp)
        n = (int)sizeof tmp - 1;
    tmp[n] = 0;
    ui_buf_add(b, tmp, (size_t)n);
}

static void ui_jstr(struct ui_ctx *c, const char *s, size_t n)
{
    static const char hex[] = "0123456789abcdef";
    struct ui_buf *b = &c->out;
    size_t i;
    if (!s) {
        ui_buf_str(b, "null");
        return;
    }
    ui_buf_ch(b, '"');
    for (i = 0; i < n; i++) {
        unsigned char ch = (unsigned char)s[i];
        if (ch == '"') {
            ui_buf_str(b, "\\\"");
        } else if (ch == '\\') {
            ui_buf_str(b, "\\\\");
        } else if (ch == '\b') {
            ui_buf_str(b, "\\b");
        } else if (ch == '\f') {
            ui_buf_str(b, "\\f");
        } else if (ch == '\n') {
            ui_buf_str(b, "\\n");
        } else if (ch == '\r') {
            ui_buf_str(b, "\\r");
        } else if (ch == '\t') {
            ui_buf_str(b, "\\t");
        } else if (ch < 0x20) {
            char e[6];
            e[0] = '\\';
            e[1] = 'u';
            e[2] = '0';
            e[3] = '0';
            e[4] = hex[ch >> 4];
            e[5] = hex[ch & 15];
            ui_buf_add(b, e, 6);
        } else {
            ui_buf_ch(b, (char)ch);
        }
    }
    ui_buf_ch(b, '"');
}

static void ui_jbool(struct ui_ctx *c, int v)
{
    ui_buf_str(&c->out, v ? "true" : "false");
}

static void ui_jfloat(struct ui_ctx *c, float f)
{
    if (!ui_finite(f)) {
        ui_buf_str(&c->out, "null");
        return;
    }
    ui_buf_fmt(&c->out, "%.9g", (double)f);
}

static void ui_jfloats(struct ui_ctx *c, const float *v, int n)
{
    int i;
    if (!v) {
        ui_buf_str(&c->out, "null");
        return;
    }
    ui_buf_ch(&c->out, '[');
    for (i = 0; i < n; i++) {
        if (i)
            ui_buf_ch(&c->out, ',');
        ui_jfloat(c, v[i]);
    }
    ui_buf_ch(&c->out, ']');
}

/* ---- guarded reads & issues ---- */

static void ui_issue(struct ui_ctx *c, unsigned address, const char *field, const char *reason)
{
    if (c->issue_count < UI_MAX_ISSUES) {
        c->issues[c->issue_count].address = address;
        c->issues[c->issue_count].field = field;
        c->issues[c->issue_count].reason = reason;
        c->issue_count++;
    } else {
        c->issues_truncated = 1;
    }
}

static int ui_get(struct ui_ctx *c, uintptr_t addr, void *dst, size_t n)
{
    if (addr < 0x10000u || n == 0 || addr + n < addr || addr + n > 0xFFFF0000u) {
        c->reason = "invalid_address";
        return 0;
    }
    if (c->bytes_read + (unsigned)n > UI_MAX_BYTES) {
        c->reason = "max_bytes";
        return 0;
    }
    if (!ui_hw_read(addr, dst, n)) {
        c->reason = "read_failed";
        return 0;
    }
    c->bytes_read += (unsigned)n;
    return 1;
}

static int ui_rd32_at(struct ui_ctx *c, uintptr_t addr, unsigned *out)
{
    unsigned char raw[4];
    if (!ui_get(c, addr, raw, 4))
        return 0;
    *out = ui_rd32(raw);
    return 1;
}

static int ui_same(struct ui_ctx *c, uintptr_t addr, const void *raw, size_t n)
{
    unsigned char tmp[512];
    const unsigned char *want = (const unsigned char *)raw;
    size_t off = 0;
    while (off < n) {
        size_t chunk = n - off < sizeof tmp ? n - off : sizeof tmp;
        if (!ui_get(c, addr + off, tmp, chunk))
            return 0;
        if (memcmp(tmp, want + off, chunk) != 0) {
            c->reason = "changed_during_read";
            return 0;
        }
        off += chunk;
    }
    return 1;
}

/* ---- text helpers ---- */

static int ui_utf8_valid(const unsigned char *s, size_t n)
{
    size_t i = 0;
    while (i < n) {
        unsigned ch = s[i], need, cp, min, k;
        if (ch < 0x80) {
            i++;
            continue;
        }
        if (ch >= 0xC2 && ch <= 0xDF) {
            need = 1;
            cp = ch & 0x1F;
            min = 0x80;
        } else if (ch >= 0xE0 && ch <= 0xEF) {
            need = 2;
            cp = ch & 0x0F;
            min = 0x800;
        } else if (ch >= 0xF0 && ch <= 0xF4) {
            need = 3;
            cp = ch & 0x07;
            min = 0x10000;
        } else {
            return 0;
        }
        if (n - i - 1 < need)
            return 0;
        for (k = 1; k <= need; k++) {
            unsigned b = s[i + k];
            if ((b & 0xC0) != 0x80)
                return 0;
            cp = (cp << 6) | (b & 0x3F);
        }
        if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
            return 0;
        i += need + 1;
    }
    return 1;
}

static int ui_utf16le_to_utf8(const unsigned char *raw, size_t units, char **out, size_t *out_len, const char **why)
{
    char *buf = (char *)malloc(units * 3 + 4);
    size_t n = 0, i = 0;
    if (!buf) {
        *why = "out_of_memory";
        return 0;
    }
    while (i < units) {
        unsigned u = ui_rd16(raw + i * 2), cp;
        i++;
        if (u >= 0xD800u && u <= 0xDBFFu) {
            unsigned lo;
            if (i >= units) {
                free(buf);
                *why = "invalid_text_encoding";
                return 0;
            }
            lo = ui_rd16(raw + i * 2);
            i++;
            if (lo < 0xDC00u || lo > 0xDFFFu) {
                free(buf);
                *why = "invalid_text_encoding";
                return 0;
            }
            cp = 0x10000u + ((u - 0xD800u) << 10) + (lo - 0xDC00u);
        } else if (u >= 0xDC00u && u <= 0xDFFFu) {
            free(buf);
            *why = "invalid_text_encoding";
            return 0;
        } else {
            cp = u;
        }
        if (cp < 0x80) {
            buf[n++] = (char)cp;
        } else if (cp < 0x800) {
            buf[n++] = (char)(0xC0u | (cp >> 6));
            buf[n++] = (char)(0x80u | (cp & 0x3Fu));
        } else if (cp < 0x10000u) {
            buf[n++] = (char)(0xE0u | (cp >> 12));
            buf[n++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            buf[n++] = (char)(0x80u | (cp & 0x3Fu));
        } else {
            buf[n++] = (char)(0xF0u | (cp >> 18));
            buf[n++] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
            buf[n++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            buf[n++] = (char)(0x80u | (cp & 0x3Fu));
        }
    }
    buf[n] = 0;
    *out = buf;
    *out_len = n;
    return 1;
}

/* ---- structure readers ---- */

static int ui_read_name(struct ui_ctx *c, unsigned handle, char **out, size_t *out_len)
{
    unsigned char head[24];
    unsigned node, chars, units, again;
    char *raw;
    if (!handle) {
        c->reason = "name_not_materialized";
        return 0;
    }
    if (!ui_rd32_at(c, (uintptr_t)handle + 8, &node))
        return 0;
    if (!ui_get(c, node, head, 24))
        return 0;
    chars = ui_rd32(head);
    units = ui_rd32(head + 20);
    if (units > UI_MAX_FIELD_CHARS) {
        c->reason = "max_field_chars";
        return 0;
    }
    raw = (char *)malloc((size_t)units + 1);
    if (!raw) {
        c->reason = "out_of_memory";
        return 0;
    }
    if (units && !ui_get(c, chars, raw, units)) {
        free(raw);
        return 0;
    }
    raw[units] = 0;
    if (!ui_utf8_valid((const unsigned char *)raw, units)) {
        free(raw);
        c->reason = "invalid_text_encoding";
        return 0;
    }
    if (units && !ui_same(c, chars, raw, units)) {
        free(raw);
        return 0;
    }
    if (!ui_same(c, node, head, 4) || !ui_same(c, node + 20, head + 20, 4)) {
        free(raw);
        return 0;
    }
    if (!ui_rd32_at(c, (uintptr_t)handle + 8, &again) || again != node) {
        free(raw);
        c->reason = "changed_during_read";
        return 0;
    }
    *out = raw;
    *out_len = units;
    return 1;
}

static int ui_read_alpha_once(struct ui_ctx *c, unsigned display, float *mul, float *off)
{
    unsigned char hraw[4], tabraw[4], slotraw[4], traw[32];
    unsigned handle, page, table, slot, data;
    int32_t rel;
    unsigned __int64 s64;
    float t[8];
    int i;
    if (!ui_get(c, (uintptr_t)display + 0x2C, hraw, 4))
        return 0;
    handle = ui_rd32(hraw);
    if (!handle) {
        if (!ui_get(c, A(UI_ALPHA_IDENTITY), traw, 32))
            return 0;
    } else {
        page = handle & 0xFFFFF000u;
        rel = (int32_t)(handle - page) - 28;
        if (rel < 0 || (rel % 28) != 0) {
            c->reason = "invalid_render_node_handle";
            return 0;
        }
        if (!ui_get(c, (uintptr_t)page + 0x10, tabraw, 4))
            return 0;
        table = ui_rd32(tabraw);
        s64 = (unsigned __int64)table + 20u + (unsigned)(rel / 28) * 4u;
        if (s64 >= 0xFFFF0000u) {
            c->reason = "invalid_address";
            return 0;
        }
        slot = (unsigned)s64;
        if (!ui_get(c, slot, slotraw, 4))
            return 0;
        data = ui_rd32(slotraw);
        if (data > 0xFFFF0000u - 0x70u) {
            c->reason = "invalid_address";
            return 0;
        }
        if (!ui_get(c, (uintptr_t)data + 0x50, traw, 32))
            return 0;
        if (!ui_same(c, (uintptr_t)data + 0x50, traw, 32) || !ui_same(c, slot, slotraw, 4) ||
            !ui_same(c, (uintptr_t)page + 0x10, tabraw, 4))
            return 0;
    }
    if (!ui_same(c, (uintptr_t)display + 0x2C, hraw, 4))
        return 0;
    for (i = 0; i < 8; i++) {
        t[i] = ui_rdf32(traw + i * 4);
        if (!ui_finite(t[i])) {
            c->reason = "invalid_color_transform";
            return 0;
        }
    }
    *mul = t[3];
    *off = t[7];
    return 1;
}

static int ui_read_alpha(struct ui_ctx *c, unsigned display, float *mul, float *off)
{
    int attempt;
    for (attempt = 0; attempt < 3; attempt++) {
        if (ui_read_alpha_once(c, display, mul, off))
            return 1;
        if (strcmp(c->reason, "changed_during_read") != 0 || attempt == 2)
            return 0;
    }
    return 0;
}

static int ui_compose2d(const float *p, const float *m, float *out)
{
    float r[8];
    int i;
    r[0] = p[0] * m[0] + p[1] * m[4];
    r[1] = p[0] * m[1] + p[1] * m[5];
    r[2] = 0.0f;
    r[3] = p[0] * m[3] + p[1] * m[7] + p[3];
    r[4] = p[4] * m[0] + p[5] * m[4];
    r[5] = p[4] * m[1] + p[5] * m[5];
    r[6] = 0.0f;
    r[7] = p[4] * m[3] + p[5] * m[7] + p[7];
    for (i = 0; i < 8; i++) {
        if (!ui_finite(r[i]))
            return 0;
    }
    memcpy(out, r, sizeof r);
    return 1;
}

static int ui_transform_rect(const float *m, const float *rect, float *out)
{
    float xs[4], ys[4], px[4], py[4], x1, y1, x2, y2;
    int i;
    px[0] = rect[0];
    py[0] = rect[1];
    px[1] = rect[2];
    py[1] = rect[1];
    px[2] = rect[2];
    py[2] = rect[3];
    px[3] = rect[0];
    py[3] = rect[3];
    for (i = 0; i < 4; i++) {
        xs[i] = m[0] * px[i] + m[1] * py[i] + m[3];
        ys[i] = m[4] * px[i] + m[5] * py[i] + m[7];
        if (!ui_finite(xs[i]) || !ui_finite(ys[i]))
            return 0;
    }
    x1 = x2 = xs[0];
    y1 = y2 = ys[0];
    for (i = 1; i < 4; i++) {
        if (xs[i] < x1)
            x1 = xs[i];
        if (xs[i] > x2)
            x2 = xs[i];
        if (ys[i] < y1)
            y1 = ys[i];
        if (ys[i] > y2)
            y2 = ys[i];
    }
    out[0] = x1;
    out[1] = y1;
    out[2] = x2;
    out[3] = y2;
    return 1;
}

static int ui_read_geometry_once(struct ui_ctx *c, unsigned display, unsigned vtable, unsigned expected_parent,
                                 int parent_valid, const float *parent_m, float *local, float *world)
{
    unsigned char praw[4], draw[4], graw[4], hraw[4], tabraw[4], slotraw[4], mraw[32], render[48];
    unsigned getter, parent, handle, direct, geometry, page, table, slot, data = 0, matrix_addr;
    int32_t rel;
    int have_render = 0;
    unsigned __int64 s64;
    float m[8];
    int i;

    if (!ui_rd32_at(c, (uintptr_t)vtable + 8, &getter))
        return 0;
    if (getter != (unsigned)A(UI_MATRIX_GETTER)) {
        c->reason = "unsupported_matrix_getter";
        return 0;
    }
    if (!ui_get(c, (uintptr_t)display + 0x20, praw, 4))
        return 0;
    parent = ui_rd32(praw);
    if (parent != expected_parent) {
        c->reason = "native_parent_mismatch";
        return 0;
    }
    if (!ui_get(c, (uintptr_t)display + 0x2C, hraw, 4) || !ui_get(c, (uintptr_t)display + 0x38, draw, 4) ||
        !ui_get(c, (uintptr_t)display + 0x4C, graw, 4))
        return 0;
    handle = ui_rd32(hraw);
    direct = ui_rd32(draw);
    geometry = ui_rd32(graw);
    if (handle) {
        page = handle & 0xFFFFF000u;
        rel = (int32_t)(handle - page) - 28;
        if (rel < 0 || (rel % 28) != 0) {
            c->reason = "invalid_render_node_handle";
            return 0;
        }
        if (!ui_get(c, (uintptr_t)page + 0x10, tabraw, 4))
            return 0;
        table = ui_rd32(tabraw);
        s64 = (unsigned __int64)table + 20u + (unsigned)(rel / 28) * 4u;
        if (s64 >= 0xFFFF0000u) {
            c->reason = "invalid_address";
            return 0;
        }
        slot = (unsigned)s64;
        if (!ui_get(c, slot, slotraw, 4))
            return 0;
        data = ui_rd32(slotraw);
        if (data > 0xFFFF0000u - 48u) {
            c->reason = "invalid_address";
            return 0;
        }
        if (!ui_get(c, (uintptr_t)data, render, 48))
            return 0;
        if (ui_rd16(render + 6) & 0x200u) {
            c->reason = "three_dimensional_transform";
            return 0;
        }
        have_render = 1;
    }
    if (geometry) {
        if (geometry > 0xFFFF0000u - 80u) {
            c->reason = "invalid_address";
            return 0;
        }
        matrix_addr = geometry + 48;
    } else if (direct) {
        matrix_addr = direct;
    } else if (have_render) {
        matrix_addr = data + 16;
    } else {
        matrix_addr = (unsigned)A(UI_MATRIX_IDENTITY);
    }
    if (!ui_get(c, matrix_addr, mraw, 32))
        return 0;
    for (i = 0; i < 8; i++) {
        m[i] = ui_rdf32(mraw + i * 4);
        if (!ui_finite(m[i])) {
            c->reason = "invalid_2d_matrix";
            return 0;
        }
    }
    if (m[2] != 0.0f || m[6] != 0.0f) {
        c->reason = "invalid_2d_matrix";
        return 0;
    }
    if (!ui_same(c, matrix_addr, mraw, 32))
        return 0;
    if (have_render) {
        if (!ui_same(c, (uintptr_t)data + 6, render + 6, 2) || !ui_same(c, slot, slotraw, 4) ||
            !ui_same(c, (uintptr_t)page + 0x10, tabraw, 4))
            return 0;
    }
    if (!ui_same(c, (uintptr_t)display + 0x4C, graw, 4) || !ui_same(c, (uintptr_t)display + 0x38, draw, 4) ||
        !ui_same(c, (uintptr_t)display + 0x2C, hraw, 4) || !ui_same(c, (uintptr_t)display + 0x20, praw, 4))
        return 0;
    if (!parent_valid) {
        c->reason = "ancestor_geometry_unavailable";
        return 0;
    }
    memcpy(local, m, sizeof m);
    if (!ui_compose2d(parent_m, m, world)) {
        c->reason = "invalid_composed_matrix";
        return 0;
    }
    return 1;
}

static int ui_read_geometry(struct ui_ctx *c, unsigned display, unsigned vtable, unsigned expected_parent,
                            int parent_valid, const float *parent_m, float *local, float *world)
{
    int attempt;
    for (attempt = 0; attempt < 3; attempt++) {
        if (ui_read_geometry_once(c, display, vtable, expected_parent, parent_valid, parent_m, local, world))
            return 1;
        if (strcmp(c->reason, "changed_during_read") != 0 || attempt == 2)
            return 0;
    }
    return 0;
}

static int ui_read_text_bounds(struct ui_ctx *c, unsigned display, unsigned vtable, float *rect)
{
    unsigned getter, view;
    unsigned char vraw[4], dirty[1], rraw[16];
    int i;
    if (!ui_rd32_at(c, (uintptr_t)vtable + 0xF4, &getter))
        return 0;
    if (getter != (unsigned)A(UI_TEXT_BOUNDS_GETTER)) {
        c->reason = "unsupported_text_bounds_getter";
        return 0;
    }
    if (!ui_get(c, (uintptr_t)display + 0x80, vraw, 4))
        return 0;
    view = ui_rd32(vraw);
    if (!ui_get(c, (uintptr_t)view + 0x10B, dirty, 1))
        return 0;
    if (dirty[0] & 3) {
        c->reason = "text_bounds_dirty";
        return 0;
    }
    if (!ui_get(c, (uintptr_t)view + 0x80, rraw, 16))
        return 0;
    for (i = 0; i < 4; i++) {
        rect[i] = ui_rdf32(rraw + i * 4);
        if (!ui_finite(rect[i])) {
            c->reason = "invalid_text_bounds";
            return 0;
        }
    }
    if (rect[0] > rect[2] || rect[1] > rect[3]) {
        c->reason = "invalid_text_bounds";
        return 0;
    }
    if (!ui_same(c, (uintptr_t)view + 0x80, rraw, 16) || !ui_same(c, (uintptr_t)view + 0x10B, dirty, 1) ||
        !ui_same(c, (uintptr_t)display + 0x80, vraw, 4))
        return 0;
    return 1;
}

static int ui_read_text(struct ui_ctx *c, unsigned display, char **out, size_t *out_len)
{
    unsigned char viewraw[4], styledraw[4], desc[8];
    unsigned view, styled, array, count, i, total_units = 0;
    unsigned char *ptrs = NULL;
    char *acc = NULL;
    size_t acc_len = 0;
    if (!ui_get(c, (uintptr_t)display + 0x80, viewraw, 4))
        return 0;
    view = ui_rd32(viewraw);
    if (!ui_get(c, (uintptr_t)view + 8, styledraw, 4))
        return 0;
    styled = ui_rd32(styledraw);
    if (!ui_get(c, (uintptr_t)styled + 12, desc, 8))
        return 0;
    array = ui_rd32(desc);
    count = ui_rd32(desc + 4);
    if (count > UI_MAX_PARAGRAPHS) {
        c->reason = "max_paragraphs";
        return 0;
    }
    if (count) {
        ptrs = (unsigned char *)malloc((size_t)count * 4);
        if (!ptrs) {
            c->reason = "out_of_memory";
            return 0;
        }
        if (!ui_get(c, array, ptrs, (size_t)count * 4)) {
            free(ptrs);
            return 0;
        }
    }
    acc = (char *)malloc((size_t)UI_MAX_FIELD_CHARS * 3 + 1);
    if (!acc) {
        free(ptrs);
        c->reason = "out_of_memory";
        return 0;
    }
    for (i = 0; i < count; i++) {
        unsigned para = ui_rd32(ptrs + i * 4);
        unsigned char entry[8];
        unsigned chars, units, use_units;
        if (!ui_get(c, para, entry, 8))
            goto fail;
        chars = ui_rd32(entry);
        units = ui_rd32(entry + 4);
        if (units > UI_MAX_FIELD_CHARS || total_units > UI_MAX_FIELD_CHARS - units) {
            c->reason = "max_field_chars";
            goto fail;
        }
        total_units += units;
        if (c->chars_read + units > UI_MAX_CHARS) {
            c->reason = "max_chars";
            goto fail;
        }
        c->chars_read += units;
        use_units = units;
        if (units) {
            unsigned char *raw = (unsigned char *)malloc((size_t)units * 2);
            if (!raw) {
                c->reason = "out_of_memory";
                goto fail;
            }
            if (!ui_get(c, chars, raw, (size_t)units * 2) || !ui_same(c, chars, raw, (size_t)units * 2)) {
                free(raw);
                goto fail;
            }
            if (raw[(use_units - 1) * 2] == 0 && raw[(use_units - 1) * 2 + 1] == 0)
                use_units--;
            {
                char *u8 = NULL;
                size_t u8len = 0;
                const char *why = NULL;
                if (!ui_utf16le_to_utf8(raw, use_units, &u8, &u8len, &why)) {
                    free(raw);
                    c->reason = why;
                    goto fail;
                }
                if (acc_len + u8len > (size_t)UI_MAX_FIELD_CHARS * 3) {
                    free(u8);
                    free(raw);
                    c->reason = "max_chars";
                    goto fail;
                }
                memcpy(acc + acc_len, u8, u8len);
                acc_len += u8len;
                free(u8);
            }
            free(raw);
        }
        if (!ui_same(c, para, entry, 8))
            goto fail;
    }
    if (ptrs && !ui_same(c, array, ptrs, (size_t)count * 4))
        goto fail;
    if (!ui_same(c, (uintptr_t)styled + 12, desc, 8) || !ui_same(c, (uintptr_t)view + 8, styledraw, 4) ||
        !ui_same(c, (uintptr_t)display + 0x80, viewraw, 4))
        goto fail;
    free(ptrs);
    acc[acc_len] = 0;
    *out = acc;
    *out_len = acc_len;
    return 1;
fail:
    free(ptrs);
    free(acc);
    *out = NULL;
    *out_len = 0;
    return 0;
}

/* ---- viewport & state ---- */

static void ui_read_viewport_init(struct ui_ctx *c, unsigned movie)
{
    unsigned char raw4[4];
    unsigned mvtable, getter1, getter2, w, h, i;
    float det;
    int j;
    HWND hwnd;
    RECT rc;

    c->viewport_observed = 0;
    c->viewport_reason = "movie_unavailable";
    if (!movie)
        return;
    if (!ui_get(c, movie, c->mvtable_raw, 4)) {
        c->viewport_reason = c->reason;
        return;
    }
    mvtable = ui_rd32(c->mvtable_raw);
    if (!ui_rd32_at(c, (uintptr_t)mvtable + 0x34, &getter1) ||
        !ui_rd32_at(c, (uintptr_t)mvtable + 0x8C, &getter2) || getter1 != (unsigned)A(UI_VIEWPORT_GETTER) ||
        getter2 != (unsigned)A(UI_VIEWPORT_MATRIX_GETTER)) {
        c->viewport_reason = "unsupported_movie_viewport";
        return;
    }
    if (!ui_get(c, (uintptr_t)movie + 0x50, c->vp_raw, 52) || !ui_get(c, (uintptr_t)movie + 0xC0, c->vmx_raw, 32)) {
        c->viewport_reason = c->reason;
        return;
    }
    for (i = 0; i < 13; i++)
        c->vp_words[i] = ui_rd32(c->vp_raw + i * 4);
    for (j = 0; j < 8; j++) {
        c->vp_matrix[j] = ui_rdf32(c->vmx_raw + j * 4);
        if (!ui_finite(c->vp_matrix[j])) {
            c->viewport_reason = "invalid_viewport_matrix";
            return;
        }
    }
    if (c->vp_matrix[2] != 0.0f || c->vp_matrix[6] != 0.0f) {
        c->viewport_reason = "invalid_viewport_matrix";
        return;
    }
    det = c->vp_matrix[0] * c->vp_matrix[5] - c->vp_matrix[1] * c->vp_matrix[4];
    if (fabsf(det) < 1e-12f) {
        c->viewport_reason = "singular_viewport_matrix";
        return;
    }
    w = c->vp_words[0];
    h = c->vp_words[1];
    if (!(w > 0 && w <= 32768 && h > 0 && h <= 32768 && c->vp_words[4] > 0 && c->vp_words[4] <= w &&
          c->vp_words[5] > 0 && c->vp_words[5] <= h && c->vp_words[2] + c->vp_words[4] <= w &&
          c->vp_words[3] + c->vp_words[5] <= h)) {
        c->viewport_reason = "invalid_viewport_dimensions";
        return;
    }
    /* client rectangle is compared against the viewport buffer size; dimensions only, never the origin */
    c->client_observed = 0;
    c->client_matches = 0;
    if (ui_hw_read(A(EA319_HWND), raw4, 4)) {
        hwnd = (HWND)(uintptr_t)ui_rd32(raw4);
        if (hwnd && GetClientRect(hwnd, &rc) && rc.right > rc.left && rc.bottom > rc.top) {
            c->client_observed = 1;
            c->client_w = (int)(rc.right - rc.left);
            c->client_h = (int)(rc.bottom - rc.top);
            c->client_matches = ((unsigned)c->client_w == w && (unsigned)c->client_h == h);
        }
    }
    c->viewport_observed = 1;
    c->viewport_reason = NULL;
}

static void ui_read_state(struct ui_ctx *c)
{
    unsigned i;
    unsigned char raw[4];
    c->connstate_ok = 0;
    c->connstate = 0;
    if (ui_hw_read(A(EA319_CONNSTATE), raw, 4)) {
        c->connstate_ok = 1;
        c->connstate = (int)ui_rd32(raw);
    }
    for (i = 0; i < UI_DVAR_COUNT; i++) {
        c->dvar_registered[i] = 0;
        c->dvar_value[i] = 0;
        __try {
            unsigned char *d = Dvar_FindVar(g_ui_dvars[i]);
            if (d) {
                c->dvar_registered[i] = 1;
                c->dvar_value[i] = *(const int *)(d + 0x0C);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            c->dvar_registered[i] = 0;
        }
    }
}

/* ---- issues serialization & completeness ---- */

static int ui_issue_has_field(struct ui_ctx *c, const char *field)
{
    unsigned i;
    for (i = 0; i < c->issue_count; i++)
        if (strcmp(c->issues[i].field, field) == 0)
            return 1;
    return 0;
}

static int ui_was_truncated(struct ui_ctx *c)
{
    unsigned i;
    if (c->issues_truncated)
        return 1;
    for (i = 0; i < c->issue_count; i++)
        if (strncmp(c->issues[i].reason, "max_", 4) == 0)
            return 1;
    return 0;
}

/* ---- tree walk ---- */

struct ui_node {
    unsigned address, vtable, flags, kind, handle;
    int named;
    int visible_known, visible, eff_visible;
    int alpha_known, eff_alpha_known, render_candidate;
    float alpha, alpha_offset, eff_alpha, eff_alpha_offset;
    int name_ok, text_ok; /* 0 n/a, 1 observed, -1 unavailable */
    char *name, *text;
    size_t name_len, text_len;
    int geom_ok;
    float m_local[8], m_world[8];
    int tb_ok, tb_event_ok, tb_client_ok;
    float tb_local[4], tb_stage[4], tb_px[4], tb_event[4], tb_client[4];
    int has_child_count, child_count;
};

static const char *ui_kind_name(unsigned kind)
{
    return kind == 2 ? "text_field" : kind == 1 ? "container" : "display_object";
}

static const char *ui_tri_json(int v)
{
    return v == -1 ? "null" : v ? "true" : "false";
}

static void ui_emit_stub(struct ui_ctx *c, unsigned address, unsigned index)
{
    struct ui_buf *b = &c->out;
    ui_buf_str(b, "{\"address\":");
    ui_buf_fmt(b, "%u,\"index\":%u,\"path\":", address, index);
    ui_jstr(c, c->path, c->path_len);
    ui_buf_str(b, ",\"status\":\"unavailable\",\"name\":null,\"name_status\":\"unavailable\",\"text\":null,"
                  "\"text_status\":\"unavailable\",\"visible\":null,\"effective_visible\":null,\"alpha\":null,"
                  "\"alpha_offset\":null,\"effective_alpha\":null,\"effective_alpha_offset\":null,"
                  "\"render_candidate\":null,\"local_matrix_2d\":null,\"stage_matrix_2d\":null,"
                  "\"text_bounds_local_twips\":null,\"text_bounds_stage_twips\":null,"
                  "\"text_bounds_as3_global_pixels\":null,\"text_bounds_native_event_pixels\":null,"
                  "\"text_bounds_client_pixels\":null,\"child_count\":null,\"children\":null,"
                  "\"children_complete\":false}");
}

static void ui_emit_node_fields(struct ui_ctx *c, const struct ui_node *n)
{
    struct ui_buf *b = &c->out;
    ui_buf_str(b, ",\"vtable\":");
    ui_buf_fmt(b, "%u,\"native_flags\":%u,\"kind\":\"%s\",\"status\":\"observed\",\"name\":", n->vtable, n->flags,
               ui_kind_name(n->kind));
    if (n->name_ok == 1)
        ui_jstr(c, n->name, n->name_len);
    else
        ui_buf_str(b, "null");
    ui_buf_str(b, ",\"name_status\":\"");
    ui_buf_str(b, n->name_ok == 1 ? "observed" : n->name_ok == 0 ? "not_applicable" : "unavailable");
    ui_buf_str(b, "\",\"text\":");
    if (n->text_ok == 1)
        ui_jstr(c, n->text, n->text_len);
    else
        ui_buf_str(b, "null");
    ui_buf_str(b, ",\"text_status\":\"");
    ui_buf_str(b, n->text_ok == 1 ? "observed" : n->text_ok == 0 ? "not_applicable" : "unavailable");
    ui_buf_str(b, "\",\"visible\":");
    ui_buf_str(b, n->visible_known ? (n->visible ? "true" : "false") : "null");
    ui_buf_str(b, ",\"effective_visible\":");
    ui_buf_str(b, ui_tri_json(n->eff_visible));
    ui_buf_str(b, ",\"alpha\":");
    if (n->alpha_known)
        ui_jfloat(c, n->alpha);
    else
        ui_buf_str(b, "null");
    ui_buf_str(b, ",\"alpha_offset\":");
    if (n->alpha_known)
        ui_jfloat(c, n->alpha_offset);
    else
        ui_buf_str(b, "null");
    ui_buf_str(b, ",\"effective_alpha\":");
    if (n->eff_alpha_known)
        ui_jfloat(c, n->eff_alpha);
    else
        ui_buf_str(b, "null");
    ui_buf_str(b, ",\"effective_alpha_offset\":");
    if (n->eff_alpha_known)
        ui_jfloat(c, n->eff_alpha_offset);
    else
        ui_buf_str(b, "null");
    ui_buf_str(b, ",\"render_candidate\":");
    ui_buf_str(b, ui_tri_json(n->render_candidate));
    ui_buf_str(b, ",\"local_matrix_2d\":");
    ui_jfloats(c, n->geom_ok ? n->m_local : NULL, 8);
    ui_buf_str(b, ",\"stage_matrix_2d\":");
    ui_jfloats(c, n->geom_ok ? n->m_world : NULL, 8);
    ui_buf_str(b, ",\"text_bounds_local_twips\":");
    ui_jfloats(c, n->tb_ok ? n->tb_local : NULL, 4);
    ui_buf_str(b, ",\"text_bounds_stage_twips\":");
    ui_jfloats(c, n->tb_ok && n->geom_ok ? n->tb_stage : NULL, 4);
    ui_buf_str(b, ",\"text_bounds_as3_global_pixels\":");
    ui_jfloats(c, n->tb_ok && n->geom_ok ? n->tb_px : NULL, 4);
    ui_buf_str(b, ",\"text_bounds_native_event_pixels\":");
    ui_jfloats(c, n->tb_event_ok ? n->tb_event : NULL, 4);
    ui_buf_str(b, ",\"text_bounds_client_pixels\":");
    ui_jfloats(c, n->tb_client_ok ? n->tb_client : NULL, 4);
    ui_buf_str(b, ",\"child_count\":");
    if (n->has_child_count)
        ui_buf_fmt(b, "%d", n->child_count);
    else
        ui_buf_str(b, "null");
    ui_buf_str(b, ",\"children\":");
}

static int ui_contains_ci(const char *hay, size_t hlen, const char *needle)
{
    size_t nlen = strlen(needle), i, j;
    if (!nlen)
        return 1;
    if (nlen > hlen)
        return 0;
    for (i = 0; i + nlen <= hlen; i++) {
        for (j = 0; j < nlen; j++) {
            unsigned a = (unsigned char)hay[i + j], b = (unsigned char)needle[j];
            if (a >= 'A' && a <= 'Z')
                a += 32;
            if (b >= 'A' && b <= 'Z')
                b += 32;
            if (a != b)
                break;
        }
        if (j == nlen)
            return 1;
    }
    return 0;
}

static void ui_print_match(struct ui_ctx *c, const struct ui_node *n)
{
    char textbuf[161], namebuf[81];
    size_t i, tn = 0, nn = 0;
    if (n->name && n->name_len) {
        for (i = 0; i < n->name_len && nn < sizeof namebuf - 1; i++) {
            unsigned char ch = (unsigned char)n->name[i];
            namebuf[nn++] = (ch < 0x20) ? ' ' : (char)ch;
        }
    }
    namebuf[nn] = 0;
    if (n->text && n->text_len) {
        for (i = 0; i < n->text_len && tn < sizeof textbuf - 1; i++) {
            unsigned char ch = (unsigned char)n->text[i];
            textbuf[tn++] = (ch < 0x20) ? ' ' : (char)ch;
        }
    }
    textbuf[tn] = 0;
    c->matches++;
    if (c->matches_printed >= 200)
        return;
    c->matches_printed++;
    out("cx_uifind: #%u path=%s kind=%s name=\"%s\" text=\"%s\" visible=%s eff_visible=%s render=%s "
        "bounds_px=%s\n",
        c->matches, c->path, ui_kind_name(n->kind), namebuf, textbuf,
        n->visible_known ? (n->visible ? "true" : "false") : "null", ui_tri_json(n->eff_visible),
        ui_tri_json(n->render_candidate), n->tb_ok && n->geom_ok ? "set" : "null");
}

static int ui_node(struct ui_ctx *c, unsigned address, unsigned depth, int parent_visible, unsigned index,
                   int parent_alpha_valid, float parent_alpha_mul, float parent_alpha_off,
                   const float *parent_matrix, int parent_matrix_valid, unsigned expected_parent)
{
    struct ui_node n;
    struct ui_buf *b = &c->out;
    unsigned char vtable_raw[4], flags_raw[2], handle_raw[4], desc[8];
    unsigned getter, vtable, flags, handle = 0, type_getter = 0, child_array = 0, child_count = 0, child_i;
    unsigned emitted_children = 0;
    unsigned char *entries = NULL;
    size_t mark = 0;
    int text_field, container, named;
    int prune = 0;

    if (c->node_count >= UI_MAX_NODES) {
        ui_issue(c, address, "node", "max_nodes");
        if (c->mode == UI_MODE_JSON) {
            mark = b->len;
            ui_emit_stub(c, address, index);
        }
        return 0;
    }
    if (depth > UI_MAX_DEPTH) {
        ui_issue(c, address, "node", "max_depth");
        if (c->mode == UI_MODE_JSON)
            ui_emit_stub(c, address, index);
        return 0;
    }
    {
        unsigned h = (address * 2654435761u) >> 16, probe = 0;
        int cycle = 0;
        while (probe < UI_SEEN_CAP) {
            unsigned slot = (h + probe) & (UI_SEEN_CAP - 1);
            unsigned v = c->seen[slot];
            if (!v) {
                c->seen[slot] = address;
                break;
            }
            if (v == address) {
                cycle = 1;
                break;
            }
            probe++;
        }
        if (cycle) {
            ui_issue(c, address, "node", "cycle_or_repeated_pointer");
            if (c->mode == UI_MODE_JSON)
                ui_emit_stub(c, address, index);
            return 0;
        }
    }
    c->node_count++;
    if (c->mode == UI_MODE_JSON)
        mark = b->len;

    memset(&n, 0, sizeof n);
    n.address = address;
    n.eff_visible = -1;
    n.render_candidate = -1;
    n.name_ok = 0;
    n.text_ok = 0;

    /* descriptor level: a failure here replaces the whole node with a stub */
    if (!ui_get(c, address, vtable_raw, 4) || !ui_get(c, (uintptr_t)address + 0x3E, flags_raw, 2))
        goto node_fail;
    vtable = ui_rd32(vtable_raw);
    flags = ui_rd16(flags_raw);
    n.vtable = vtable;
    n.flags = flags;
    if (!ui_rd32_at(c, (uintptr_t)vtable + 0xEC, &getter))
        goto node_fail;
    named = (flags & 0x100u) != 0;
    n.named = named;
    if (named) {
        if (!ui_get(c, (uintptr_t)address + 0x44, handle_raw, 4))
            goto node_fail;
        handle = ui_rd32(handle_raw);
        n.handle = handle;
        if (!ui_rd32_at(c, (uintptr_t)vtable + 0x144, &type_getter))
            goto node_fail;
    }
    container = (flags & 0x200u) != 0;
    text_field = named && type_getter == (unsigned)A(UI_TEXT_TYPE_GETTER);
    if ((text_field && container) || (container && !named)) {
        c->reason = "inconsistent_native_type";
        goto node_fail;
    }
    n.kind = text_field ? 2u : container ? 1u : 0u;

    if (getter == (unsigned)A(UI_VISIBLE_GETTER)) {
        n.visible_known = 1;
        n.visible = (flags & 0x4000u) != 0;
        if (parent_visible == 0)
            n.eff_visible = 0;
        else if (parent_visible == 1)
            n.eff_visible = n.visible ? 1 : 0;
        else
            n.eff_visible = -1;
    } else {
        ui_issue(c, address, "visible", "unsupported_visible_getter");
    }

    /* alpha */
    if (ui_read_alpha(c, address, &n.alpha, &n.alpha_offset)) {
        n.alpha_known = 1;
        if (parent_alpha_valid) {
            n.eff_alpha = n.alpha * parent_alpha_mul;
            n.eff_alpha_offset = n.alpha_offset * parent_alpha_mul + parent_alpha_off;
            if (!ui_finite(n.eff_alpha) || !ui_finite(n.eff_alpha_offset))
                ui_issue(c, address, "alpha", "invalid_composed_alpha");
            else
                n.eff_alpha_known = 1;
        }
    } else {
        ui_issue(c, address, "alpha", c->reason ? c->reason : "alpha_unavailable");
    }
    if (n.eff_visible == 0 || (n.eff_alpha_known && n.eff_alpha == 0.0f && n.eff_alpha_offset == 0.0f))
        n.render_candidate = 0;
    else if (n.eff_visible == 1 && n.eff_alpha_known)
        n.render_candidate = 1;

    /* name */
    if (named) {
        if (ui_read_name(c, handle, &n.name, &n.name_len)) {
            n.name_ok = 1;
        } else {
            n.name_ok = -1;
            ui_issue(c, address, "name", c->reason ? c->reason : "name_unavailable");
        }
    }

    /* visible-only prune: preserve unknown descendants explicitly; never a complete full tree */
    prune = c->visible_only && n.eff_visible == 0 && c->mode == UI_MODE_JSON;
    if (prune) {
        if (text_field)
            n.text_ok = -1; /* hidden subtree not sampled */
        ui_buf_str(b, "{\"address\":");
        ui_buf_fmt(b, "%u,\"index\":%u,\"path\":", address, index);
        ui_jstr(c, c->path, c->path_len);
        ui_emit_node_fields(c, &n);
        ui_buf_str(b, "null,\"children_complete\":false,\"hidden_subtree_not_sampled\":true}");
        c->hidden_pruned++;
        if (!ui_same(c, address, vtable_raw, 4) || !ui_same(c, (uintptr_t)address + 0x3E, flags_raw, 2) ||
            (named && !ui_same(c, (uintptr_t)address + 0x44, handle_raw, 4))) {
            b->len = mark;
            ui_emit_stub(c, address, index);
            ui_issue(c, address, "node", "changed_during_read");
            free(n.name);
            return 0;
        }
        free(n.name);
        return 1;
    }

    /* geometry */
    if (ui_read_geometry(c, address, vtable, expected_parent, parent_matrix_valid, parent_matrix, n.m_local,
                         n.m_world)) {
        n.geom_ok = 1;
    } else {
        ui_issue(c, address, "geometry", c->reason ? c->reason : "geometry_unavailable");
    }

    /* text & bounds */
    if (text_field) {
        if (ui_read_text(c, address, &n.text, &n.text_len))
            n.text_ok = 1;
        else {
            n.text_ok = -1;
            ui_issue(c, address, "text", c->reason ? c->reason : "text_unavailable");
        }
        if (ui_read_text_bounds(c, address, vtable, n.tb_local)) {
            n.tb_ok = 1;
            if (n.geom_ok) {
                if (ui_transform_rect(n.m_world, n.tb_local, n.tb_stage)) {
                    n.tb_px[0] = n.tb_stage[0] / 20.0f;
                    n.tb_px[1] = n.tb_stage[1] / 20.0f;
                    n.tb_px[2] = n.tb_stage[2] / 20.0f;
                    n.tb_px[3] = n.tb_stage[3] / 20.0f;
                    if (c->viewport_observed && c->mode == UI_MODE_JSON) {
                        float vp_world[8];
                        if (ui_compose2d(c->vp_matrix, n.m_world, vp_world) &&
                            ui_transform_rect(vp_world, n.tb_local, n.tb_event)) {
                            n.tb_event_ok = 1;
                            if (c->client_matches) {
                                memcpy(n.tb_client, n.tb_event, sizeof n.tb_event);
                                n.tb_client_ok = 1;
                            }
                        }
                    }
                } else {
                    ui_issue(c, address, "text_bounds", "invalid_transformed_bounds");
                }
            }
        } else {
            ui_issue(c, address, "text_bounds", c->reason ? c->reason : "text_bounds_unavailable");
        }
    }

    /* children descriptor read before emission so child_count is exact */
    if (container) {
        if (!ui_get(c, (uintptr_t)address + 0x7C, desc, 8))
            goto node_fail;
        child_array = ui_rd32(desc);
        child_count = ui_rd32(desc + 4);
        n.has_child_count = 1;
        n.child_count = (int)child_count;
        if (child_count > UI_MAX_CHILDREN) {
            c->reason = "max_children";
            goto node_fail;
        }
        if (child_count) {
            entries = (unsigned char *)malloc((size_t)child_count * 12);
            if (!entries) {
                c->reason = "out_of_memory";
                goto node_fail;
            }
            if (!ui_get(c, child_array, entries, (size_t)child_count * 12)) {
                free(entries);
                entries = NULL;
                goto node_fail;
            }
        }
    }

    if (c->mode == UI_MODE_JSON) {
        ui_buf_str(b, "{\"address\":");
        ui_buf_fmt(b, "%u,\"index\":%u,\"path\":", address, index);
        ui_jstr(c, c->path, c->path_len);
        ui_emit_node_fields(c, &n);
        ui_buf_ch(b, '[');
    }

    if (container) {
        for (child_i = 0; child_i < child_count; child_i++) {
            unsigned child_addr;
            if (c->node_count >= UI_MAX_NODES || depth >= UI_MAX_DEPTH) {
                ui_issue(c, address, "children", c->node_count >= UI_MAX_NODES ? "max_nodes" : "max_depth");
                break;
            }
            child_addr = ui_rd32(entries + child_i * 12);
            if (c->mode == UI_MODE_JSON && emitted_children)
                ui_buf_ch(b, ',');
            emitted_children++;
            {
                size_t saved_len = c->path_len;
                size_t need;
                int sl;
                char suffix[24];
                sl = _snprintf(suffix, sizeof suffix, ".%u", child_i);
                if (sl < 0)
                    sl = 0;
                need = (size_t)sl;
                if (c->path_len + need >= UI_PATH_MAX - 1)
                    need = UI_PATH_MAX - 1 - c->path_len;
                memcpy(c->path + c->path_len, suffix, need);
                c->path_len += need;
                c->path[c->path_len] = 0;
                (void)ui_node(c, child_addr, depth + 1, n.eff_visible, child_i, n.eff_alpha_known,
                              n.eff_alpha, n.eff_alpha_offset, n.geom_ok ? n.m_world : NULL, n.geom_ok,
                              address);
                c->path_len = saved_len;
                c->path[c->path_len] = 0;
            }
        }
        /* reject any replaced/removed/reordered child before publishing */
        if (entries && !ui_same(c, child_array, entries, (size_t)child_count * 12)) {
            free(entries);
            entries = NULL;
            goto node_fail_emitted;
        }
        if (!ui_same(c, (uintptr_t)address + 0x7C, desc, 8)) {
            free(entries);
            entries = NULL;
            goto node_fail_emitted;
        }
        free(entries);
        entries = NULL;
    }

    /* final descriptor stability */
    if (!ui_same(c, address, vtable_raw, 4) || !ui_same(c, (uintptr_t)address + 0x3E, flags_raw, 2) ||
        (named && !ui_same(c, (uintptr_t)address + 0x44, handle_raw, 4))) {
        if (c->mode == UI_MODE_JSON) {
            b->len = mark;
            ui_emit_stub(c, address, index);
        }
        ui_issue(c, address, "node", "changed_during_read");
        free(n.name);
        free(n.text);
        return 0;
    }

    if (c->mode == UI_MODE_JSON) {
        ui_buf_ch(b, ']');
        ui_buf_fmt(b, ",\"children_complete\":%s}", emitted_children == child_count ? "true" : "false");
    } else {
        if (n.name_ok == 1 || n.text_ok == 1) {
            int hit = 0;
            if (n.name_ok == 1 && ui_contains_ci(n.name, n.name_len, c->substr))
                hit = 1;
            if (n.text_ok == 1 && ui_contains_ci(n.text, n.text_len, c->substr))
                hit = 1;
            if (hit)
                ui_print_match(c, &n);
        }
    }
    free(n.name);
    free(n.text);
    return 1;

node_fail:
    ui_issue(c, address, "node", c->reason ? c->reason : "node_unavailable");
    if (c->mode == UI_MODE_JSON) {
        b->len = mark;
        ui_emit_stub(c, address, index);
    }
    free(entries);
    free(n.name);
    free(n.text);
    return 0;

node_fail_emitted:
    ui_issue(c, address, "node", c->reason ? c->reason : "changed_during_read");
    if (c->mode == UI_MODE_JSON) {
        b->len = mark;
        ui_emit_stub(c, address, index);
    }
    free(entries);
    free(n.name);
    free(n.text);
    return 0;
}

/* ---- top-level capture ---- */

static int ui_gate(struct ui_ctx *c)
{
    unsigned char hdr[64], pe[56];
    unsigned base = (unsigned)A(IDA_BASE), e_lfanew, i;
    unsigned char probe_buf[128];

    c->probes_total = (int)(sizeof g_ui_probes / sizeof g_ui_probes[0]);
    c->probes_verified = 0;
    for (i = 0; i < sizeof g_ui_probes / sizeof g_ui_probes[0]; i++) {
        unsigned len = g_ui_probes[i].len;
        if (len > sizeof probe_buf)
            len = sizeof probe_buf;
        if (!ui_hw_read(A(g_ui_probes[i].va), probe_buf, len) || memcmp(probe_buf, g_ui_probes[i].bytes, len) != 0) {
            _snprintf(c->gate_reason, sizeof c->gate_reason, "image probe mismatch at 0x%08X", g_ui_probes[i].va);
            c->gate_reason[sizeof c->gate_reason - 1] = 0;
            return 0;
        }
        c->probes_verified++;
    }
    if (!ui_hw_read(base, hdr, 64) || hdr[0] != 'M' || hdr[1] != 'Z') {
        _snprintf(c->gate_reason, sizeof c->gate_reason, "module header unreadable at 0x%08X", base);
        c->gate_reason[sizeof c->gate_reason - 1] = 0;
        return 0;
    }
    e_lfanew = ui_rd32(hdr + 60);
    if (e_lfanew < 64 || e_lfanew > 1024 * 1024 || !ui_hw_read(base + e_lfanew, pe, 56) || pe[0] != 'P' ||
        pe[1] != 'E' || pe[2] != 0 || pe[3] != 0) {
        _snprintf(c->gate_reason, sizeof c->gate_reason, "PE header invalid at 0x%08X", base);
        c->gate_reason[sizeof c->gate_reason - 1] = 0;
        return 0;
    }
    if (ui_rd16(pe + 4) != 0x14C || ui_rd16(pe + 24) != 0x10B || ui_rd32(pe + 24 + 28) != IDA_BASE) {
        _snprintf(c->gate_reason, sizeof c->gate_reason, "PE architecture or preferred image base mismatch");
        c->gate_reason[sizeof c->gate_reason - 1] = 0;
        return 0;
    }
    c->gate_ok = 1;
    return 1;
}

static void ui_emit_header(struct ui_ctx *c)
{
    struct ui_buf *b = &c->out;
    unsigned i;
    ui_buf_str(b, "{\"schema\":1,\"tool\":\"r1xo-ui-inspect\",\"build\":1649370,\"variant\":\"retail_319\","
                  "\"image_gate\":{\"ok\":true,\"pe_header\":true,\"probes_verified\":");
    ui_buf_fmt(b, "%d,\"probes_total\":%d},", c->probes_verified, c->probes_total);
    ui_buf_str(b, "\"method\":\"in_process_read_only\",\"atomic\":false,"
                  "\"visibility_semantics\":\"native_visible_bit_and_ancestors_not_pixel_visibility\","
                  "\"render_candidate_semantics\":\"visible_bits_and_nonzero_alpha_only_clipping_occlusion_position_unmeasured\","
                  "\"geometry_semantics\":\"2d_parent_composition_translation_in_twips_20_per_as3_pixel\","
                  "\"alpha_semantics\":\"color_transform_multiplier_and_offset_composed_with_ancestors\",");
    ui_buf_str(b, "\"state\":{\"connstate\":");
    if (c->connstate_ok)
        ui_buf_fmt(b, "%d", c->connstate);
    else
        ui_buf_str(b, "null");
    ui_buf_str(b, ",\"dvars\":[");
    for (i = 0; i < UI_DVAR_COUNT; i++) {
        if (i)
            ui_buf_ch(b, ',');
        ui_buf_str(b, "{\"name\":\"");
        ui_buf_str(b, g_ui_dvars[i]);
        ui_buf_str(b, "\",\"registered\":");
        ui_jbool(c, c->dvar_registered[i] != 0);
        ui_buf_str(b, ",\"value\":");
        if (c->dvar_registered[i])
            ui_buf_fmt(b, "%d", c->dvar_value[i]);
        else
            ui_buf_str(b, "null");
        ui_buf_ch(b, '}');
    }
    ui_buf_str(b, "]},\"movie\":");
    if (c->movie) {
        ui_buf_fmt(b, "%u,\"movie_root\":%u,\"native_root\":%u,", c->movie, c->movie_root, c->native_root);
    } else {
        ui_buf_str(b, "null,\"movie_root\":null,\"native_root\":null,");
    }
    ui_buf_str(b, "\"root\":");
}

static void ui_emit_viewport(struct ui_ctx *c)
{
    struct ui_buf *b = &c->out;
    unsigned i;
    ui_buf_str(b, "\"viewport_mapping\":{\"status\":\"");
    ui_buf_str(b, c->viewport_observed ? "observed" : "unavailable");
    ui_buf_str(b, "\",\"reason\":");
    if (c->viewport_observed)
        ui_buf_str(b, "null");
    else if (c->viewport_reason)
        ui_jstr(c, c->viewport_reason, strlen(c->viewport_reason));
    else
        ui_buf_str(b, "null");
    if (!c->viewport_observed) {
        ui_buf_ch(b, '}');
        return;
    }
    ui_buf_str(b, ",\"coordinate_space\":\"native_mouse_event_pixels\",\"stage_twips_to_event_pixels\":");
    ui_jfloats(c, c->vp_matrix, 8);
    ui_buf_str(b, ",\"raw_viewport_words\":[");
    for (i = 0; i < 13; i++) {
        if (i)
            ui_buf_ch(b, ',');
        ui_buf_fmt(b, "%u", c->vp_words[i]);
    }
    ui_buf_str(b, "],\"buffer_size\":[");
    ui_buf_fmt(b, "%u,%u],\"viewport_rect_xywh\":[%u,%u,%u,%u],", c->vp_words[0], c->vp_words[1], c->vp_words[2],
               c->vp_words[3], c->vp_words[4], c->vp_words[5]);
    ui_buf_str(b, "\"observed_client_size\":");
    if (c->client_observed)
        ui_buf_fmt(b, "[%d,%d]", c->client_w, c->client_h);
    else
        ui_buf_str(b, "null");
    ui_buf_str(b, ",\"client_size_verified\":");
    ui_jbool(c, c->client_matches != 0);
    ui_buf_str(b, ",\"stage_twips_to_client_pixels_matrix\":");
    ui_jfloats(c, c->client_matches ? c->vp_matrix : NULL, 8);
    ui_buf_str(b, ",\"screen_mapping\":null}");
}

static int ui_run_capture(struct ui_ctx *c, int visible_only, int find_mode, const char *substr)
{
    unsigned char raw4[4], root_raw[4], root_vtable_raw[4], getter_raw[4], backlink_raw[4], display_raw[4],
        stage_raw[4];
    unsigned movie, movie_root, root_vtable, getter, backlink, display, stage, getter2;
    int i;
    float identity[8] = {1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};
    struct ui_buf *b = &c->out;

    memset(c, 0, sizeof *c);
    c->mode = find_mode ? UI_MODE_FIND : UI_MODE_JSON;
    c->visible_only = visible_only;
    c->substr = substr;
    c->path_len = 0;
    c->path[0] = 0;

    if (!ui_gate(c))
        return 0;
    c->seen = (unsigned *)calloc(UI_SEEN_CAP, sizeof(unsigned));
    if (!c->seen) {
        _snprintf(c->gate_reason, sizeof c->gate_reason, "out of memory");
        c->gate_reason[sizeof c->gate_reason - 1] = 0;
        return 0;
    }
    ui_read_state(c);

    movie = movie_root = root_vtable = getter = backlink = display = stage = 0;
    if (!ui_get(c, A(UI_MOVIE_GLOBAL), raw4, 4)) {
        ui_issue(c, (unsigned)A(UI_MOVIE_GLOBAL), "root", c->reason);
    } else {
        movie = ui_rd32(raw4);
        if (!movie) {
            ui_issue(c, (unsigned)A(UI_MOVIE_GLOBAL), "root", "movie_unavailable");
        } else if (!ui_get(c, (uintptr_t)movie + 12, root_raw, 4)) {
            ui_issue(c, (unsigned)A(UI_MOVIE_GLOBAL), "root", c->reason);
            movie = 0;
        } else {
            movie_root = ui_rd32(root_raw);
            if (!movie_root || !ui_get(c, movie_root, root_vtable_raw, 4)) {
                ui_issue(c, (unsigned)A(UI_MOVIE_GLOBAL), "root", movie_root ? c->reason : "movie_root_unavailable");
                movie = 0;
            } else {
                root_vtable = ui_rd32(root_vtable_raw);
                if (!ui_get(c, (uintptr_t)root_vtable + 0xC8, getter_raw, 4) ||
                    (getter = ui_rd32(getter_raw)) != (unsigned)A(UI_MOVIE_ROOT_GETVAR)) {
                    ui_issue(c, (unsigned)A(UI_MOVIE_GLOBAL), "root", "unsupported_movie_root");
                    movie = 0;
                } else if (!ui_get(c, (uintptr_t)movie_root + 8, backlink_raw, 4) ||
                           ui_rd32(backlink_raw) != movie) {
                    ui_issue(c, (unsigned)A(UI_MOVIE_GLOBAL), "root", "movie_root_backlink_mismatch");
                    movie = 0;
                } else if (!ui_get(c, (uintptr_t)movie + 0x28, display_raw, 4) ||
                           !ui_get(c, (uintptr_t)movie_root + 0xBC, stage_raw, 4)) {
                    ui_issue(c, (unsigned)A(UI_MOVIE_GLOBAL), "root", c->reason);
                    movie = 0;
                } else {
                    display = ui_rd32(display_raw);
                    stage = ui_rd32(stage_raw);
                    if (!display || stage != display) {
                        ui_issue(c, (unsigned)A(UI_MOVIE_GLOBAL), "root", "movie_stage_mismatch");
                        movie = 0;
                    }
                }
            }
        }
    }
    c->movie = movie;
    c->movie_root = movie ? movie_root : 0;
    c->native_root = movie ? display : 0;

    if (movie) {
        ui_read_viewport_init(c, movie);
    } else {
        c->viewport_observed = 0;
        c->viewport_reason = "movie_unavailable";
    }
    if (!c->viewport_observed)
        ui_issue(c, movie ? movie : (unsigned)A(UI_MOVIE_GLOBAL), "viewport",
                 c->viewport_reason ? c->viewport_reason : "unavailable");

    if (c->mode == UI_MODE_JSON)
        ui_emit_header(c);

    c->root_observed = 0;
    if (movie) {
        c->path[0] = '0';
        c->path[1] = 0;
        c->path_len = 1;
        c->root_observed =
            ui_node(c, display, 0, 1, 0, 1, 1.0f, 0.0f, identity, 1, 0);
    }
    if (c->mode == UI_MODE_JSON && !movie)
        ui_buf_str(b, "null");

    /* final link-chain and viewport stability checks */
    if (movie) {
        int chain_ok = 1;
        if (!ui_same(c, A(UI_MOVIE_GLOBAL), raw4, 4) || ui_rd32(raw4) != movie)
            chain_ok = 0;
        else if (!ui_same(c, (uintptr_t)movie + 12, root_raw, 4) || ui_rd32(root_raw) != movie_root)
            chain_ok = 0;
        else if (!ui_same(c, movie_root, root_vtable_raw, 4))
            chain_ok = 0;
        else if (!ui_same(c, (uintptr_t)root_vtable + 0xC8, getter_raw, 4))
            chain_ok = 0;
        else if (!ui_same(c, (uintptr_t)movie_root + 8, backlink_raw, 4) || ui_rd32(backlink_raw) != movie)
            chain_ok = 0;
        else if (!ui_same(c, (uintptr_t)movie + 0x28, display_raw, 4) || ui_rd32(display_raw) != display)
            chain_ok = 0;
        else if (!ui_same(c, (uintptr_t)movie_root + 0xBC, stage_raw, 4) || ui_rd32(stage_raw) != stage)
            chain_ok = 0;
        if (!chain_ok)
            ui_issue(c, (unsigned)A(UI_MOVIE_GLOBAL), "root", "changed_during_read");
        if (c->viewport_observed) {
            uintptr_t mvtable = ui_rd32(c->mvtable_raw);
            if (!ui_same(c, (uintptr_t)movie + 0x50, c->vp_raw, 52) ||
                !ui_same(c, (uintptr_t)movie + 0xC0, c->vmx_raw, 32) ||
                !ui_same(c, movie, c->mvtable_raw, 4) ||
                !ui_rd32_at(c, mvtable + 0x34, &getter2) || getter2 != (unsigned)A(UI_VIEWPORT_GETTER) ||
                !ui_rd32_at(c, mvtable + 0x8C, &getter2) || getter2 != (unsigned)A(UI_VIEWPORT_MATRIX_GETTER)) {
                c->viewport_observed = 0;
                c->viewport_reason = "changed_during_read";
                ui_issue(c, movie, "viewport", "changed_during_read");
            }
        }
    }

    if (c->mode == UI_MODE_JSON) {
        int struct_ok, text_ok, complete, truncated;
        ui_buf_ch(b, ',');
        ui_emit_viewport(c);
        struct_ok = c->root_observed && !ui_issue_has_field(c, "root") && !ui_issue_has_field(c, "node") &&
                    !ui_issue_has_field(c, "children");
        text_ok = struct_ok && !ui_issue_has_field(c, "text");
        complete = c->root_observed && c->issue_count == 0 && c->hidden_pruned == 0;
        truncated = ui_was_truncated(c);
        ui_buf_str(b, ",\"complete\":");
        ui_jbool(c, complete);
        ui_buf_str(b, ",\"structure_complete\":");
        ui_jbool(c, struct_ok);
        ui_buf_str(b, ",\"text_complete\":");
        ui_jbool(c, text_ok);
        ui_buf_str(b, ",\"capture_scope\":");
        ui_buf_str(b, visible_only ? "\"native_visible_scene\"" : "\"full_display_tree\"");
        ui_buf_str(b, ",\"visible_structure_complete\":");
        ui_jbool(c, struct_ok);
        ui_buf_str(b, ",\"visible_text_complete\":");
        ui_jbool(c, text_ok);
        ui_buf_fmt(b, ",\"hidden_subtrees_not_sampled\":%u,\"truncated\":", c->hidden_pruned);
        ui_jbool(c, truncated);
        ui_buf_str(b, ",\"issues\":[");
        for (i = 0; i < (int)c->issue_count; i++) {
            if (i)
                ui_buf_ch(b, ',');
            ui_buf_fmt(b, "{\"address\":%u,\"field\":\"%s\",\"reason\":", c->issues[i].address,
                       c->issues[i].field);
            ui_jstr(c, c->issues[i].reason, strlen(c->issues[i].reason));
            ui_buf_ch(b, '}');
        }
        ui_buf_str(b, "],\"issues_truncated\":");
        ui_jbool(c, c->issues_truncated);
        ui_buf_fmt(b, ",\"nodes_read\":%u,\"bytes_read\":%u,\"chars_read\":%u,", c->node_count, c->bytes_read,
                   c->chars_read);
        ui_buf_fmt(b, "\"limits\":{\"max_nodes\":%u,\"max_depth\":%u,\"max_bytes\":%u,\"max_chars\":%u,"
                      "\"max_field_chars\":%u,\"max_children\":%u,\"max_paragraphs\":%u}}",
                   UI_MAX_NODES, UI_MAX_DEPTH, UI_MAX_BYTES, UI_MAX_CHARS, UI_MAX_FIELD_CHARS, UI_MAX_CHILDREN,
                   UI_MAX_PARAGRAPHS);
    }
    return 1;
}

static void ui_ctx_free(struct ui_ctx *c)
{
    if (c->out.p)
        free(c->out.p);
    c->out.p = NULL;
    c->out.len = c->out.cap = 0;
    c->out.oom = 0;
    if (c->seen)
        free(c->seen);
    c->seen = NULL;
}

/* ---- file output & commands ---- */

static void ui_full_path(const char *file, char *dst, size_t dstsz)
{
    char home[MAX_PATH];
    if ((file[0] && file[1] == ':' && (file[2] == '\\' || file[2] == '/')) || file[0] == '\\' || file[0] == '/') {
        _snprintf(dst, dstsz, "%s", file);
    } else {
        r1_home_dir(home, sizeof home);
        _snprintf(dst, dstsz, "%s%s", home, file);
    }
    dst[dstsz - 1] = 0;
    {
        char *p;
        for (p = dst; *p; p++)
            if (*p == '/')
                *p = '\\';
    }
}

static int ui_write_file(const char *path, const char *data, size_t len)
{
    char tmp[MAX_PATH + 8];
    FILE *fp;
    int bad;
    if (_snprintf(tmp, sizeof tmp, "%s.tmp", path) < 0)
        return 0;
    tmp[sizeof tmp - 1] = 0;
    fp = fopen(tmp, "wb");
    if (!fp)
        return 0;
    bad = fwrite(data, 1, len, fp) != len;
    if (fclose(fp) != 0)
        bad = 1;
    if (bad) {
        DeleteFileA(tmp);
        return 0;
    }
    if (!MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileA(tmp);
        return 0;
    }
    return 1;
}

static void ui_capture_ok_fields(struct ui_ctx *c, int *struct_ok, int *text_ok)
{
    *struct_ok = c->root_observed && !ui_issue_has_field(c, "root") && !ui_issue_has_field(c, "node") &&
                 !ui_issue_has_field(c, "children");
    *text_ok = *struct_ok && !ui_issue_has_field(c, "text");
}

static void __cdecl cmd_cx_uitree(void)
{
    static struct ui_ctx c;
    char file[MAX_PATH], full[MAX_PATH];
    const char *arg = Cmd_Argc() >= 2 ? Cmd_Argv(1) : NULL;
    int visible_only = 0, ok = 0, struct_ok = 0, text_ok = 0;
    if (arg && !_stricmp(arg, "visible")) {
        visible_only = 1;
        arg = Cmd_Argc() >= 3 ? Cmd_Argv(2) : NULL;
    }
    if (arg && arg[0])
        _snprintf(file, sizeof file, "%s", arg);
    else
        _snprintf(file, sizeof file, "ui-tree.json");
    file[sizeof file - 1] = 0;
    ui_full_path(file, full, sizeof full);
    memset(&c, 0, sizeof c);
    g_fault_expected_tid = GetCurrentThreadId();
    __try {
        ok = ui_run_capture(&c, visible_only, 0, NULL);
    } __finally {
        g_fault_expected_tid = 0;
    }
    if (!ok) {
        out("cx_uitree: %s\n", c.gate_reason[0] ? c.gate_reason : "capture failed");
        ui_ctx_free(&c);
        return;
    }
    if (c.out.oom || !c.out.p) {
        out("cx_uitree: out of memory building tree\n");
        ui_ctx_free(&c);
        return;
    }
    if (!ui_write_file(full, c.out.p, c.out.len)) {
        out("cx_uitree: cannot write %s (error %lu)\n", full, (unsigned long)GetLastError());
        ui_ctx_free(&c);
        return;
    }
    ui_capture_ok_fields(&c, &struct_ok, &text_ok);
    if (c.dvar_registered[0])
        out("cx_uitree: wrote %s (%u bytes), nodes=%u issues=%u structure=%s text=%s pruned=%u viewport=%s "
            "ui_theme=%d\n",
            full, (unsigned)c.out.len, c.node_count, c.issue_count, struct_ok ? "complete" : "incomplete",
            text_ok ? "complete" : "incomplete", c.hidden_pruned, c.viewport_observed ? "observed" : "unavailable",
            c.dvar_value[0]);
    else
        out("cx_uitree: wrote %s (%u bytes), nodes=%u issues=%u structure=%s text=%s pruned=%u viewport=%s "
            "ui_theme=unregistered\n",
            full, (unsigned)c.out.len, c.node_count, c.issue_count, struct_ok ? "complete" : "incomplete",
            text_ok ? "complete" : "incomplete", c.hidden_pruned, c.viewport_observed ? "observed" : "unavailable");
    ui_ctx_free(&c);
}

static void __cdecl cmd_cx_uifind(void)
{
    static struct ui_ctx c;
    int ok = 0, struct_ok = 0, text_ok = 0;
    if (Cmd_Argc() < 2) {
        out("usage: cx_uifind <text>\n");
        return;
    }
    memset(&c, 0, sizeof c);
    g_fault_expected_tid = GetCurrentThreadId();
    __try {
        ok = ui_run_capture(&c, 0, 1, Cmd_Argv(1));
    } __finally {
        g_fault_expected_tid = 0;
    }
    if (!ok) {
        out("cx_uifind: %s\n", c.gate_reason[0] ? c.gate_reason : "capture failed");
        ui_ctx_free(&c);
        return;
    }
    ui_capture_ok_fields(&c, &struct_ok, &text_ok);
    out("cx_uifind: %u match%s for '%s' in %u nodes (issues=%u, structure=%s text=%s)\n", c.matches,
        c.matches == 1 ? "" : "es", Cmd_Argv(1), c.node_count, c.issue_count,
        struct_ok ? "complete" : "incomplete", text_ok ? "complete" : "incomplete");
    ui_ctx_free(&c);
}

void ui_inspect_register(void)
{
    command_add("cx_uitree", cmd_cx_uitree);
    command_add("cx_uifind", cmd_cx_uifind);
}
