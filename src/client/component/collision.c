/* ---- debug collision: the map's clip brushes drawn over the view, 3.19 only, cheats only ----
 * Every brush of the loaded collision map within reach is rebuilt into its faces; the faces turned towards the camera
 * are projected to the screen and handed to the overlay (overlay.cpp), which draws them with Dear ImGui on the render
 * thread. There is no depth test: walls do not hide the brushes behind them (an x-ray view), which is what you want
 * for clips. Drawn only while the server allows cheats (sv_cheats 1, e.g. after cx_devmap): seeing the invisible
 * clip is an edge in play. The idea follows the game's own "show collision" debug view and iw4/iw3 tools; the code is
 * r1-mod's own.
 *
 * Why not the 2D command queue (the first version): the render command buffer is 0x18000 bytes (dword 0x11D2940,
 * set in 0xBE5DE0) less a 0x2000 reserve, about 2000 quads for the whole 2D frame. Hundreds of brushes overflowed it,
 * the commands that no longer fitted were dropped, and which ones depended on where you stood: flicker.
 *
 * Frame sync. The render thread draws a frame after the main thread queued it (r_smp_backend), so the camera is saved
 * per frame and picked up in step: the main thread's 2D hook (render.c) queues one marker command (type 31, 0xBEC880)
 * per frame, and collision_frame() saves one snapshot per call in a ring. The marker's handler, entry 31 of the
 * command table 0xD64120 (0xBDFE10), is replaced by a wrapper that takes the next snapshot, so the n-th marker the
 * render thread runs gets the n-th snapshot, exactly the frame's own camera. A drop or a missed frame is caught by
 * the sequence number stored in each snapshot (the newest one is taken).
 *
 * Dvars (registered by `cx_collision install`, queued at start; saved in r1-mod.ini):
 *   r1_drawCollision       0 off, 1 faces and edges, 2 edges only, 3 faces only
 *   r1_drawCollisionFilter words: a brush is drawn when a face material name contains one, or its contents have the
 *                          kind a word names: player missile shot vehicle item water sky nosight solid.
 *                          Default "clip player missile shot vehicle"; "" draws every brush
 *   r1_drawCollisionDist   only brushes whose bounds come this close (units), default 1500
 *   r1_drawCollisionMax    at most this many brushes, nearest first, default 1000
 *   r1_drawCollisionAlpha  face opacity (edges are drawn at 2.5 times it)
 *   r1_drawCollisionIndex  brush numbers and ranges ("12 40-55"): only those brushes; "" = no limit. The numbers come
 *                          from cx_collision near / aim and the DevGui's collision tab
 * cx_collision            settings, hook state, the contents kinds and materials the map's brushes use
 * cx_collision near [n]   the n brushes nearest the camera (number, distance, kinds, a material)
 * cx_collision aim        the brush the view ray meets first
 * The path trail (path.c, r1_drawPath) is drawn with the same scene and frame sync.
 *
 * 3.19 (IDA 2026-11-18): CM_LoadMap 0x662D90 copies the clipMap asset into the global cm 0x77E1C00 (QA / MW3 form,
 * checksum +0xE8). A ClipInfo is inline at +8: numMaterials +0x10, materials +0x14 (12 bytes: name, surfaceFlags,
 * contents), numBrushes (u16) +0x38, brushes +0x3C (36 bytes, x9 x4 at 0x7A61D9), brushBounds +0x40 (24 bytes: centre,
 * half size), brushContents +0x44 (u32 each, read at 0x7A63A3). A brush: numsides u16 +0, sides +4 (8 bytes: cplane *,
 * materialNum u16 at +4), axialMaterialNum[2][3] u16 +12 (mins faces, then maxs faces); the six axial planes come
 * from the bounds. cplane: normal[3], dist (r1-server codol_collision_stream.c).
 * Camera: the refdef at cg + 0xB7E7C (x, y, w, h, tanHalfFovX/Y, vieworg +0x20, viewaxis +0x2C) as hudinfo.c. */
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"
#include "component/overlay.h"
#include <math.h>

#define CONNSTATE_ACTIVE 10
#define CG_XOR           0xFBB2C97Au
#define DVAR_VALUE       0x0C

#define A319_CM          0x77E1C00u
#define A319_CG_TABLE    0x1C1D188u
#define A319_CG_KEY      0x82C3B58u
#define A319_REFDEF      0xB7E7Cu
#define A319_CMD_TABLE   0xD64120u /* render command handlers by type */
#define A319_MARKER_FN   0xBDFE10u /* handler of type 31, the frame marker */
#define MARKER_TYPE      31

#define CM_NUM_MATERIALS 0x10
#define CM_MATERIALS     0x14
#define CM_NUM_BRUSHES   0x38
#define CM_BRUSHES       0x3C
#define CM_BOUNDS        0x40
#define CM_CONTENTS      0x44
#define CM_CHECKSUM      0xE8
#define BRUSH_SIZE       36
#define SIDE_SIZE        8
#define MATERIAL_SIZE    12

#define CONTENTS_SOLID       0x1
#define CONTENTS_WATER       0x20
#define CONTENTS_MISSILECLIP 0x80
#define CONTENTS_VEHICLECLIP 0x200
#define CONTENTS_ITEMCLIP    0x400
#define CONTENTS_SKY         0x800
#define CONTENTS_AI_NOSIGHT  0x1000
#define CONTENTS_CLIPSHOT    0x2000
#define CONTENTS_PLAYERCLIP  0x10000

#define MAX_PLANES  128 /* per brush: 6 axial + sides */
#define MAX_POINTS  64  /* per face */
#define NEAR_Z      2.0f
#define MAX_POLY    24000
#define MAX_VERT    160000
#define RING        8

typedef unsigned char *(__cdecl *reg_int_fn)(const char *, int, int, int, int, const char *);
typedef unsigned char *(__cdecl *reg_float_fn)(const char *, float, float, float, int, const char *);
typedef unsigned char *(__cdecl *reg_string_fn)(const char *, const char *, int, const char *);

/* ---- settings ---- */
enum { I_DRAW, I_MAX, I_COUNT };
enum { F_DIST, F_ALPHA, F_COUNT };
static const struct { const char *dvar, *ini; int def, max; const char *desc; } g_ints[I_COUNT] = {
    {"r1_drawCollision", "collision", 0, 3,
     "Debug collision (cheats only): 0 off, 1 faces and edges, 2 edges only, 3 faces only"},
    {"r1_drawCollisionMax", "collision_max", 1000, 5000, "Debug collision: at most this many brushes, nearest first"},
};
static const struct { const char *dvar, *ini; float def, min, max; const char *desc; } g_floats[F_COUNT] = {
    {"r1_drawCollisionDist", "collision_dist", 1500.0f, 64.0f, 20000.0f, "Debug collision: brushes within this distance"},
    {"r1_drawCollisionAlpha", "collision_alpha", 0.25f, 0.02f, 1.0f, "Debug collision: face opacity"},
};
#define FILTER_DVAR    "r1_drawCollisionFilter"
#define FILTER_INI     "collision_filter"
#define FILTER_DEFAULT "clip player missile shot vehicle"
#define INDEX_DVAR     "r1_drawCollisionIndex"
#define INDEX_INI      "collision_index"
static int g_ival[I_COUNT], g_isaved[I_COUNT];
static float g_fval[F_COUNT], g_fsaved[F_COUNT];
static char g_filter[128] = FILTER_DEFAULT, g_filter_saved[128] = FILTER_DEFAULT;
static char g_index[64], g_index_saved[64];
static unsigned char *g_idvar[I_COUNT], *g_fdvar[F_COUNT], *g_sdvar, *g_xdvar;
static int g_installed, g_frames;

static void ini_path(char *ini)
{
    _snprintf(ini, MAX_PATH, "%sr1-mod.ini", g_dir);
    ini[MAX_PATH - 1] = 0;
}

static void sync_settings(void)
{
    char ini[MAX_PATH], text[32];
    int i;
    __try {
        for (i = 0; i < I_COUNT; i++)
            if (g_idvar[i]) {
                int v = *(const int *)(g_idvar[i] + DVAR_VALUE);
                g_ival[i] = v < 0 ? 0 : v > g_ints[i].max ? g_ints[i].max : v;
            }
        for (i = 0; i < F_COUNT; i++)
            if (g_fdvar[i]) {
                float v = *(const float *)(g_fdvar[i] + DVAR_VALUE);
                g_fval[i] = v != v || v < g_floats[i].min ? g_floats[i].min : v > g_floats[i].max ? g_floats[i].max : v;
            }
        if (g_sdvar) {
            const char *s = *(const char *const *)(g_sdvar + DVAR_VALUE);
            if (s && !IsBadStringPtrA(s, sizeof g_filter)) {
                strncpy(g_filter, s, sizeof g_filter - 1);
                g_filter[sizeof g_filter - 1] = 0;
            }
        }
        if (g_xdvar) {
            const char *s = *(const char *const *)(g_xdvar + DVAR_VALUE);
            if (s && !IsBadStringPtrA(s, sizeof g_index)) {
                strncpy(g_index, s, sizeof g_index - 1);
                g_index[sizeof g_index - 1] = 0;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    ini_path(ini);
    for (i = 0; i < I_COUNT; i++)
        if (g_ival[i] != g_isaved[i]) {
            g_isaved[i] = g_ival[i];
            _snprintf(text, sizeof text, "%d", g_ival[i]);
            ini_save(g_ints[i].ini, text);
        }
    for (i = 0; i < F_COUNT; i++)
        if (g_fval[i] != g_fsaved[i]) {
            g_fsaved[i] = g_fval[i];
            _snprintf(text, sizeof text, "%g", (double)g_fval[i]);
            ini_save(g_floats[i].ini, text);
        }
    if (strcmp(g_filter, g_filter_saved)) {
        char quoted[160];
        strcpy(g_filter_saved, g_filter);
        _snprintf(quoted, sizeof quoted, "\"%s\"", g_filter); /* keeps an empty filter */
        quoted[sizeof quoted - 1] = 0;
        ini_save(FILTER_INI, quoted);
    }
    if (strcmp(g_index, g_index_saved)) {
        char quoted[80];
        strcpy(g_index_saved, g_index);
        _snprintf(quoted, sizeof quoted, "\"%s\"", g_index);
        quoted[sizeof quoted - 1] = 0;
        ini_save(INDEX_INI, quoted);
    }
}

/* "12 40-55" -> ranges; 0 when there is no limit (empty or nothing readable) */
#define MAX_RANGES 32
static int parse_ranges(const char *text, int (*r)[2])
{
    int n = 0;
    const char *p = text;
    while (*p && n < MAX_RANGES) {
        char *end;
        long a, b;
        while (*p == ' ' || *p == ',' || *p == '#')
            p++;
        if (!*p)
            break;
        a = strtol(p, &end, 10);
        if (end == p) { /* not a number: skip the word */
            while (*p && *p != ' ' && *p != ',')
                p++;
            continue;
        }
        p = end;
        b = a;
        if (*p == '-') {
            const char *q = p + 1;
            b = strtol(q, &end, 10);
            if (end == q)
                b = a;
            p = end;
        }
        if (a > b) {
            long t = a;
            a = b, b = t;
        }
        if (b >= 0) {
            r[n][0] = a < 0 ? 0 : (int)a;
            r[n][1] = (int)b;
            n++;
        }
    }
    return n;
}

static int in_ranges(int index, int (*r)[2], int n)
{
    int i;
    for (i = 0; i < n; i++)
        if (index >= r[i][0] && index <= r[i][1])
            return 1;
    return 0;
}

static int is_319(void)
{
    return g_engine && g_engine->build == BUILD_RETAIL_319;
}

/* ---- the map ---- */
static unsigned char *cm(void)
{
    return (unsigned char *)A(A319_CM);
}

static int brush_count(void)
{
    return *(const unsigned short *)(cm() + CM_NUM_BRUSHES);
}

static unsigned brush_contents(int index)
{
    return ((const unsigned *)*(const unsigned char *const *)(cm() + CM_CONTENTS))[index];
}

static const char *material_name(unsigned index)
{
    const unsigned char *c = cm();
    const char *name;
    if (index >= *(const unsigned *)(c + CM_NUM_MATERIALS))
        return "";
    name = *(const char *const *)(*(const unsigned char *const *)(c + CM_MATERIALS) + MATERIAL_SIZE * index);
    return name ? name : "";
}

/* the material of each of a brush's faces: 6 axial (-x +x -y +y -z +z) then the sides */
static unsigned face_material(const unsigned char *brush, int face)
{
    const unsigned short *axial = (const unsigned short *)(brush + 12); /* [2][3]: mins x y z, maxs x y z */
    if (face < 6)
        return axial[(face & 1) * 3 + face / 2];
    return *(const unsigned short *)(*(const unsigned char *const *)(brush + 4) + SIDE_SIZE * (face - 6) + 4);
}

static const struct { const char *word; unsigned mask; } g_kinds[] = {
    {"player", CONTENTS_PLAYERCLIP}, {"missile", CONTENTS_MISSILECLIP}, {"shot", CONTENTS_CLIPSHOT},
    {"vehicle", CONTENTS_VEHICLECLIP}, {"item", CONTENTS_ITEMCLIP},      {"water", CONTENTS_WATER},
    {"sky", CONTENTS_SKY},           {"nosight", CONTENTS_AI_NOSIGHT},   {"solid", CONTENTS_SOLID},
};

/* a word of the filter in a face material's name, or a contents kind it names ("" = every brush) */
static int brush_matches(const unsigned char *brush, unsigned contents, const char *filter)
{
    int faces = 6 + *(const unsigned short *)brush, f, k;
    char word[64];
    const char *p = filter;
    while (*p == ' ')
        p++;
    if (!*p)
        return 1;
    while (*p) {
        int n = 0;
        while (*p && *p != ' ' && n < (int)sizeof word - 1)
            word[n++] = *p++;
        word[n] = 0;
        while (*p == ' ')
            p++;
        if (!n)
            continue;
        for (k = 0; k < (int)(sizeof g_kinds / sizeof g_kinds[0]); k++)
            if (!_stricmp(word, g_kinds[k].word) && (contents & g_kinds[k].mask))
                return 1;
        for (f = 0; f < faces; f++)
            if (strstr(material_name(face_material(brush, f)), word))
                return 1;
    }
    return 0;
}

/* the colour of a brush by what it blocks: orange player only, blue missiles / bullets, purple both (a full clip),
 * yellow vehicles, light blue water, teal solid world, grey the rest */
static void kind_colour(unsigned c, unsigned char *r, unsigned char *g, unsigned char *b)
{
    unsigned char col[3] = {160, 160, 160};
    if ((c & CONTENTS_PLAYERCLIP) && (c & (CONTENTS_MISSILECLIP | CONTENTS_CLIPSHOT)))
        col[0] = 217, col[1] = 64, col[2] = 217;
    else if (c & CONTENTS_PLAYERCLIP)
        col[0] = 255, col[1] = 140, col[2] = 26;
    else if (c & (CONTENTS_MISSILECLIP | CONTENTS_CLIPSHOT))
        col[0] = 77, col[1] = 128, col[2] = 255;
    else if (c & CONTENTS_VEHICLECLIP)
        col[0] = 242, col[1] = 217, col[2] = 51;
    else if (c & CONTENTS_WATER)
        col[0] = 90, col[1] = 200, col[2] = 255;
    else if (c & CONTENTS_SOLID)
        col[0] = 51, col[1] = 204, col[2] = 204;
    *r = col[0], *g = col[1], *b = col[2];
}

/* ---- faces of a brush, cached per map (render thread only) ---- */
struct face {
    unsigned short count;
    float normal[3], dist;
    float (*pts)[3];
};
struct brush_faces {
    int count; /* 0: not built yet, -1: could not build */
    struct face *faces;
};
static struct brush_faces *g_cache;
static int g_cache_n;
static const void *g_cache_key;
static unsigned g_cache_checksum; /* a new map can reuse the old one's addresses and count */

static void cache_clear(void)
{
    int i, j;
    if (g_cache) {
        for (i = 0; i < g_cache_n; i++) {
            for (j = 0; j < g_cache[i].count; j++)
                free(g_cache[i].faces[j].pts);
            free(g_cache[i].faces);
        }
        free(g_cache);
    }
    g_cache = NULL;
    g_cache_n = 0;
    g_cache_key = NULL;
}

/* a large square on the plane, clipped by every other plane of the brush */
static int build_face(const double planes[][4], int nplanes, int which, double out[][3])
{
    static double a[MAX_POINTS][3], b[MAX_POINTS][3];
    const double *pl = planes[which];
    double up[3] = {0, 0, 0}, right[3], org[3], d, (*src)[3] = a, (*dst)[3] = b, (*t)[3];
    int n = 4, i, j, k, axis = 0;
    for (i = 1; i < 3; i++)
        if (fabs(pl[i]) > fabs(pl[axis]))
            axis = i;
    up[axis == 2 ? 0 : 2] = 1.0;
    d = up[0] * pl[0] + up[1] * pl[1] + up[2] * pl[2];
    for (i = 0; i < 3; i++)
        up[i] -= d * pl[i];
    d = sqrt(up[0] * up[0] + up[1] * up[1] + up[2] * up[2]);
    for (i = 0; i < 3; i++)
        up[i] /= d, org[i] = pl[i] * pl[3];
    right[0] = up[1] * pl[2] - up[2] * pl[1];
    right[1] = up[2] * pl[0] - up[0] * pl[2];
    right[2] = up[0] * pl[1] - up[1] * pl[0];
    for (i = 0; i < 3; i++) {
        const double s = 131072.0;
        a[0][i] = org[i] - right[i] * s + up[i] * s;
        a[1][i] = org[i] + right[i] * s + up[i] * s;
        a[2][i] = org[i] + right[i] * s - up[i] * s;
        a[3][i] = org[i] - right[i] * s - up[i] * s;
    }
    for (j = 0; j < nplanes && n >= 3; j++) {
        const double *c = planes[j];
        double dists[MAX_POINTS + 1];
        int m = 0;
        if (j == which)
            continue;
        for (i = 0; i < n; i++)
            dists[i] = src[i][0] * c[0] + src[i][1] * c[1] + src[i][2] * c[2] - c[3];
        for (i = 0; i < n && m < MAX_POINTS - 1; i++) {
            int i2 = (i + 1) % n;
            if (dists[i] <= 0.01) {
                for (k = 0; k < 3; k++)
                    dst[m][k] = src[i][k];
                m++;
            }
            if ((dists[i] > 0.01) != (dists[i2] > 0.01)) {
                double f = dists[i] / (dists[i] - dists[i2]);
                for (k = 0; k < 3; k++)
                    dst[m][k] = src[i][k] + (src[i2][k] - src[i][k]) * f;
                m++;
            }
        }
        n = m;
        t = src, src = dst, dst = t;
    }
    if (n < 3)
        return 0;
    for (i = 0; i < n; i++)
        for (k = 0; k < 3; k++)
            out[i][k] = src[i][k];
    return n;
}

static const struct brush_faces *brush_faces(int index)
{
    const unsigned char *c = cm(), *brush, *sides;
    const float *bounds;
    struct brush_faces *bf;
    static double planes[MAX_PLANES][4], pts[MAX_POINTS][3];
    struct face tmp[MAX_PLANES];
    int nsides, nplanes, i, n, k, count = 0;
    const void *key = *(const void *const *)(c + CM_BRUSHES);
    unsigned checksum = *(const unsigned *)(c + CM_CHECKSUM);
    if (key != g_cache_key || brush_count() != g_cache_n || checksum != g_cache_checksum) {
        cache_clear();
        g_cache_checksum = checksum;
        g_cache_n = brush_count();
        g_cache = (struct brush_faces *)calloc(g_cache_n ? g_cache_n : 1, sizeof *g_cache);
        g_cache_key = key;
        if (!g_cache)
            return NULL;
    }
    bf = &g_cache[index];
    if (bf->count)
        return bf->count > 0 ? bf : NULL;
    bf->count = -1;
    brush = *(const unsigned char *const *)(c + CM_BRUSHES) + BRUSH_SIZE * index;
    bounds = (const float *)(*(const unsigned char *const *)(c + CM_BOUNDS) + 24 * index);
    nsides = *(const unsigned short *)brush;
    sides = *(const unsigned char *const *)(brush + 4);
    nplanes = 6 + nsides;
    if (nplanes > MAX_PLANES)
        return NULL;
    for (i = 0; i < 3; i++) { /* -x +x -y +y -z +z */
        double *lo = planes[i * 2], *hi = planes[i * 2 + 1];
        lo[0] = lo[1] = lo[2] = hi[0] = hi[1] = hi[2] = 0.0;
        lo[i] = -1.0, lo[3] = -(bounds[i] - bounds[3 + i]);
        hi[i] = 1.0, hi[3] = bounds[i] + bounds[3 + i];
    }
    for (i = 0; i < nsides; i++) {
        const float *pl = *(const float *const *)(sides + SIDE_SIZE * i);
        for (k = 0; k < 4; k++)
            planes[6 + i][k] = pl[k];
    }
    for (i = 0; i < nplanes; i++) {
        n = build_face((const double(*)[4])planes, nplanes, i, pts);
        if (!n)
            continue;
        tmp[count].count = (unsigned short)n;
        for (k = 0; k < 3; k++)
            tmp[count].normal[k] = (float)planes[i][k];
        tmp[count].dist = (float)planes[i][3];
        tmp[count].pts = (float(*)[3])malloc(n * sizeof *tmp[count].pts);
        if (!tmp[count].pts)
            break;
        for (k = 0; k < n; k++)
            tmp[count].pts[k][0] = (float)pts[k][0], tmp[count].pts[k][1] = (float)pts[k][1],
            tmp[count].pts[k][2] = (float)pts[k][2];
        count++;
    }
    if (!count)
        return NULL;
    bf->faces = (struct face *)malloc(count * sizeof *bf->faces);
    if (!bf->faces) {
        for (i = 0; i < count; i++)
            free(tmp[i].pts);
        return NULL;
    }
    memcpy(bf->faces, tmp, count * sizeof *bf->faces);
    bf->count = count;
    return bf;
}

/* ---- the camera snapshot, one per frame ---- */
struct cam {
    float org[3], axis[3][3], tan_x, tan_y, cx, cy, half_w, half_h;
};
struct snap {
    volatile LONG seq; /* written last; 0 while being filled */
    int valid, mode, max;
    float dist, alpha;
    char filter[128], index[64];
    struct cam cam;
    /* the path trail (path.c) */
    int path_mode;
    LONG path_first, path_count;
    float path_time, path_speed, vel[3], org[3];
};
static struct snap g_ring[RING];
static volatile LONG g_produced, g_consumed, g_markers, g_resyncs;
static struct snap g_rt; /* the render thread's copy for the frame being drawn */
static int g_hook_ok;

static int read_cam(struct cam *v)
{
    unsigned key = *(volatile unsigned *)A(A319_CG_KEY);
    const unsigned char *cg, *rd;
    if (key > 64)
        return 0;
    cg = (const unsigned char *)(((volatile unsigned *)A(A319_CG_TABLE))[key] ^ CG_XOR);
    if ((uintptr_t)cg < 0x10000)
        return 0;
    rd = cg + A319_REFDEF;
    v->half_w = *(const int *)(rd + 0x08) * 0.5f;
    v->half_h = *(const int *)(rd + 0x0C) * 0.5f;
    v->cx = *(const int *)(rd + 0x00) + v->half_w;
    v->cy = *(const int *)(rd + 0x04) + v->half_h;
    v->tan_x = *(const float *)(rd + 0x10);
    v->tan_y = *(const float *)(rd + 0x14);
    memcpy(v->org, rd + 0x20, sizeof v->org);
    memcpy(v->axis, rd + 0x2C, sizeof v->axis);
    return v->tan_x > 0.0f && v->tan_y > 0.0f && v->half_w > 0.0f;
}

/* main thread, every frame, from render.c's 2D hook: once per marker command the hook queues */
void collision_frame(int connstate)
{
    struct snap *s;
    LONG seq;
    if (++g_frames % 10 == 0)
        sync_settings();
    if (!g_hook_ok) {
        path_frame(connstate);
        return;
    }
    seq = InterlockedIncrement(&g_produced);
    s = &g_ring[seq % RING];
    s->seq = 0;
    s->valid = 0;
    path_frame(connstate);
    if ((g_ival[I_DRAW] || path_mode()) && is_319() && connstate == CONNSTATE_ACTIVE && game_cheats_allowed()) {
        __try {
            if (read_cam(&s->cam)) {
                s->mode = g_ival[I_DRAW];
                s->max = g_ival[I_MAX];
                s->dist = g_fval[F_DIST];
                s->alpha = g_fval[F_ALPHA];
                strcpy(s->filter, g_filter);
                strcpy(s->index, g_index);
                s->path_mode = path_mode();
                s->path_first = path_first();
                s->path_count = path_count();
                s->path_time = path_time();
                s->path_speed = path_speed();
                path_velocity(s->vel);
                path_origin(s->org);
                s->valid = 1;
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
    MemoryBarrier();
    s->seq = seq;
}

/* render thread: the frame marker is about to run, which is the end of the frame's 2D commands */
static void on_marker(void)
{
    LONG c = InterlockedIncrement(&g_consumed), p;
    const struct snap *s = &g_ring[c % RING];
    InterlockedIncrement(&g_markers);
    if (s->seq != c) { /* out of step (a dropped marker, a frame skipped): take the newest snapshot */
        p = g_produced;
        s = &g_ring[p % RING];
        if (p <= 0 || s->seq != p) {
            g_rt.valid = 0;
            return;
        }
        g_consumed = p;
        InterlockedIncrement(&g_resyncs);
    }
    g_rt = *s;
}

static void(__cdecl *g_orig_marker)(int *);

static void __cdecl marker_hook(int *cmd)
{
    on_marker();
    g_orig_marker(cmd);
}

static int install_marker_hook(void)
{
    void **slot = (void **)A(A319_CMD_TABLE + 4 * MARKER_TYPE);
    DWORD old;
    if (*slot != (void *)A(A319_MARKER_FN)) /* not the build this was made for */
        return 0;
    if (!VirtualProtect(slot, sizeof *slot, PAGE_READWRITE, &old))
        return 0;
    g_orig_marker = (void(__cdecl *)(int *))*slot;
    *slot = (void *)marker_hook;
    VirtualProtect(slot, sizeof *slot, old, &old);
    return 1;
}

/* ---- the scene (render thread) ---- */
static struct coll_poly g_poly[MAX_POLY];
static float g_vert[MAX_VERT][2];
static int g_npoly, g_nvert, g_last_brushes;

struct pick {
    int index;
    float dist2;
};

static int cmp_far_first(const void *a, const void *b)
{
    float d = ((const struct pick *)b)->dist2 - ((const struct pick *)a)->dist2;
    return d > 0.0f ? 1 : d < 0.0f ? -1 : 0;
}

static struct pick *g_picks;
static int g_picks_cap;

/* camera space (forward, left, up) of a world point */
static void to_cam(const struct cam *v, const float *p, float *o)
{
    float d[3] = {p[0] - v->org[0], p[1] - v->org[1], p[2] - v->org[2]};
    int i;
    for (i = 0; i < 3; i++)
        o[i] = d[0] * v->axis[i][0] + d[1] * v->axis[i][1] + d[2] * v->axis[i][2];
}

static float clampf(float f, float lo, float hi)
{
    return f < lo ? lo : f > hi ? hi : f;
}

/* one face into the scene: near-clipped, projected, rejected when wholly off screen */
static void add_face(const struct cam *v, const struct face *f, unsigned fill, unsigned line)
{
    float in[MAX_POINTS][3], clipped[MAX_POINTS + 1][3], x0 = v->cx - v->half_w, x1 = v->cx + v->half_w,
          y0 = v->cy - v->half_h, y1 = v->cy + v->half_h;
    float minx = 1e30f, maxx = -1e30f, miny = 1e30f, maxy = -1e30f;
    int n = f->count, m = 0, i, k;
    if (n > MAX_POINTS)
        n = MAX_POINTS;
    if (g_npoly >= MAX_POLY || g_nvert + MAX_POINTS + 1 > MAX_VERT)
        return;
    for (i = 0; i < n; i++)
        to_cam(v, f->pts[i], in[i]);
    for (i = 0; i < n && m < MAX_POINTS; i++) { /* keep forward >= NEAR_Z */
        const float *a = in[i], *b = in[(i + 1) % n];
        if (a[0] >= NEAR_Z)
            memcpy(clipped[m++], a, sizeof clipped[0]);
        if ((a[0] >= NEAR_Z) != (b[0] >= NEAR_Z)) {
            float t = (NEAR_Z - a[0]) / (b[0] - a[0]);
            for (k = 0; k < 3; k++)
                clipped[m][k] = a[k] + (b[k] - a[k]) * t;
            m++;
        }
    }
    if (m < 3)
        return;
    for (i = 0; i < m; i++) {
        float sx = clampf(v->cx - clipped[i][1] / clipped[i][0] / v->tan_x * v->half_w, -30000.0f, 30000.0f);
        float sy = clampf(v->cy - clipped[i][2] / clipped[i][0] / v->tan_y * v->half_h, -30000.0f, 30000.0f);
        g_vert[g_nvert + i][0] = sx, g_vert[g_nvert + i][1] = sy;
        if (sx < minx) minx = sx;
        if (sx > maxx) maxx = sx;
        if (sy < miny) miny = sy;
        if (sy > maxy) maxy = sy;
    }
    if (maxx < x0 || minx > x1 || maxy < y0 || miny > y1)
        return;
    g_poly[g_npoly].start = (unsigned)g_nvert;
    g_poly[g_npoly].count = (unsigned short)m;
    g_poly[g_npoly].fill = fill;
    g_poly[g_npoly].line = line;
    g_nvert += m;
    g_npoly++;
}

/* one line segment into the scene (a two-point polygon, edge only), near-clipped */
static void add_segment(const struct cam *v, const float *a, const float *b, unsigned line)
{
    float ca[3], cb[3], t;
    int k;
    if (g_npoly >= MAX_POLY || g_nvert + 2 > MAX_VERT)
        return;
    to_cam(v, a, ca);
    to_cam(v, b, cb);
    if (ca[0] < NEAR_Z && cb[0] < NEAR_Z)
        return;
    if (ca[0] < NEAR_Z || cb[0] < NEAR_Z) {
        float *in = ca[0] < NEAR_Z ? ca : cb;
        const float *o = in == ca ? cb : ca;
        t = (NEAR_Z - in[0]) / (o[0] - in[0]);
        for (k = 0; k < 3; k++)
            in[k] = in[k] + (o[k] - in[k]) * t;
    }
    g_vert[g_nvert][0] = clampf(v->cx - ca[1] / ca[0] / v->tan_x * v->half_w, -30000.0f, 30000.0f);
    g_vert[g_nvert][1] = clampf(v->cy - ca[2] / ca[0] / v->tan_y * v->half_h, -30000.0f, 30000.0f);
    g_vert[g_nvert + 1][0] = clampf(v->cx - cb[1] / cb[0] / v->tan_x * v->half_w, -30000.0f, 30000.0f);
    g_vert[g_nvert + 1][1] = clampf(v->cy - cb[2] / cb[0] / v->tan_y * v->half_h, -30000.0f, 30000.0f);
    g_poly[g_npoly].start = (unsigned)g_nvert;
    g_poly[g_npoly].count = 2;
    g_poly[g_npoly].fill = 0;
    g_poly[g_npoly].line = line;
    g_nvert += 2;
    g_npoly++;
}

/* blue (slow) - cyan - green - yellow - red (at full) */
static unsigned speed_colour(float speed, float full)
{
    float t = clampf(speed / full, 0.0f, 1.0f) * 4.0f, r, g, b;
    if (t < 1.0f)
        r = 0.0f, g = t, b = 1.0f;
    else if (t < 2.0f)
        r = 0.0f, g = 1.0f, b = 2.0f - t;
    else if (t < 3.0f)
        r = t - 2.0f, g = 1.0f, b = 0.0f;
    else
        r = 1.0f, g = 4.0f - t, b = 0.0f;
    return (unsigned)(r * 255.0f) | (unsigned)(g * 255.0f) << 8 | (unsigned)(b * 255.0f) << 16 | 0xE6000000u;
}

/* the path trail: past origins, newest last, then the velocity */
static void build_path(const struct snap *s)
{
    LONG n = s->path_count, first = s->path_first, i;
    DWORD newest;
    const struct path_point *prev = NULL;
    if (n - first > PATH_RING - 64)
        first = n - (PATH_RING - 64);
    if ((s->path_mode & 1) && n - first >= 2) {
        newest = path_point_at(n - 1)->time;
        for (i = first; i < n; i++) {
            const struct path_point *p = path_point_at(i);
            if (newest - p->time > (DWORD)(s->path_time * 1000.0f)) /* older than the window */
                continue;
            if (prev) {
                float a[3] = {prev->org[0], prev->org[1], prev->org[2] + 1.0f};
                float b[3] = {p->org[0], p->org[1], p->org[2] + 1.0f};
                add_segment(&s->cam, a, b, speed_colour(p->speed, s->path_speed));
            }
            prev = p;
        }
    }
    if ((s->path_mode & 2) && n > first) {
        float a[3] = {s->org[0], s->org[1], s->org[2] + 2.0f}, b[3], hs; /* from where the player is now */
        int k;
        for (k = 0; k < 3; k++)
            b[k] = a[k] + s->vel[k] * 0.25f;
        add_segment(&s->cam, a, b, 0xF0FFFFFFu);
        hs = sqrtf(s->vel[0] * s->vel[0] + s->vel[1] * s->vel[1]);
        if (hs > 1.0f) { /* the horizontal part alone, coloured by speed */
            float c[3] = {a[0] + s->vel[0] * 0.25f, a[1] + s->vel[1] * 0.25f, a[2]};
            add_segment(&s->cam, a, c, speed_colour(hs, s->path_speed));
        }
    }
}

static void build_scene(const struct snap *s)
{
    const unsigned char *c = cm(), *bounds = *(const unsigned char *const *)(c + CM_BOUNDS);
    const unsigned char *brushes = *(const unsigned char *const *)(c + CM_BRUSHES);
    int n = brush_count(), i, j, picked = 0, nranges;
    int ranges[MAX_RANGES][2];
    float range2 = s->dist * s->dist;
    g_npoly = g_nvert = 0;
    g_last_brushes = 0;
    if (!s->mode || !n || !bounds || !brushes || !*(const unsigned char *const *)(c + CM_CONTENTS))
        return;
    nranges = parse_ranges(s->index, ranges);
    if (n > g_picks_cap) {
        free(g_picks);
        g_picks = (struct pick *)malloc(n * sizeof *g_picks);
        g_picks_cap = g_picks ? n : 0;
        if (!g_picks)
            return;
    }
    for (i = 0; i < n; i++) {
        const float *b = (const float *)(bounds + 24 * i);
        float d2 = 0.0f;
        for (j = 0; j < 3; j++) { /* distance from the camera to the box */
            float e = fabsf(s->cam.org[j] - b[j]) - b[3 + j];
            if (e > 0.0f)
                d2 += e * e;
        }
        if (d2 > range2)
            continue;
        if (nranges && !in_ranges(i, ranges, nranges))
            continue;
        if (!brush_matches(brushes + BRUSH_SIZE * i, brush_contents(i), s->filter))
            continue;
        g_picks[picked].index = i;
        g_picks[picked].dist2 = d2;
        picked++;
    }
    qsort(g_picks, picked, sizeof *g_picks, cmp_far_first);
    if (picked > s->max) /* keep the nearest: they are at the end */
        memmove(g_picks, g_picks + picked - s->max, s->max * sizeof *g_picks), picked = s->max;
    g_last_brushes = picked;
    for (i = 0; i < picked; i++) { /* far to near, so the near brushes lie on top */
        const struct brush_faces *bf = brush_faces(g_picks[i].index);
        unsigned char r, g, b;
        unsigned fill, line;
        if (!bf)
            continue;
        kind_colour(brush_contents(g_picks[i].index), &r, &g, &b);
        fill = s->mode == 2 ? 0 : (unsigned)r | (unsigned)g << 8 | (unsigned)b << 16 |
                                      (unsigned)(clampf(s->alpha, 0.0f, 1.0f) * 255.0f) << 24;
        line = s->mode == 3 ? 0 : (unsigned)r | (unsigned)g << 8 | (unsigned)b << 16 |
                                      (unsigned)(clampf(s->alpha * 2.5f, 0.0f, 1.0f) * 255.0f) << 24;
        for (j = 0; j < bf->count; j++) {
            const struct face *f = &bf->faces[j];
            /* front faces only */
            if (f->normal[0] * s->cam.org[0] + f->normal[1] * s->cam.org[1] + f->normal[2] * s->cam.org[2] -
                    f->dist <= 0.0f)
                continue;
            add_face(&s->cam, f, fill, line);
        }
    }
}

static void build_all(const struct snap *s)
{
    build_scene(s);
    if (s->path_mode)
        build_path(s); /* on top of the brushes */
}

int collision_active(void)
{
    return g_hook_ok && g_rt.valid;
}

void collision_scene(struct coll_scene *out)
{
    out->npoly = 0;
    out->poly = g_poly;
    out->vert = (const float(*)[2])g_vert;
    if (!g_hook_ok || !g_rt.valid)
        return;
    __try {
        build_all(&g_rt);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_npoly = g_nvert = 0; /* the map went away mid-frame */
    }
    out->npoly = g_npoly;
}

/* ---- commands ---- */
struct count {
    unsigned key;
    int brushes;
    unsigned sample; /* a brush index, for a material name */
};

static int cmp_count(const void *a, const void *b)
{
    return ((const struct count *)b)->brushes - ((const struct count *)a)->brushes;
}

static void kind_names(unsigned c, char *text, int size)
{
    int k, n = 0;
    text[0] = 0;
    for (k = 0; k < (int)(sizeof g_kinds / sizeof g_kinds[0]); k++)
        if (c & g_kinds[k].mask)
            n += _snprintf(text + n, size - n - 1, "%s%s", n ? "+" : "", g_kinds[k].word);
    if (!n)
        _snprintf(text, size - 1, "-");
    text[size - 1] = 0;
}

/* the brush lookups name invisible clip: like the drawing, only outside a match or while cheats are allowed */
static int lookups_allowed(void)
{
    int connstate = 0;
    __try {
        connstate = *(volatile const int *)A(EA319_CONNSTATE);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    return connstate != CONNSTATE_ACTIVE || game_cheats_allowed();
}

/* the settings as the DevGui shows them (plain copies, any thread) */
void collision_get_settings(struct coll_settings *s)
{
    s->mode = g_ival[I_DRAW];
    s->max = g_ival[I_MAX];
    s->dist = g_fval[F_DIST];
    s->alpha = g_fval[F_ALPHA];
    s->hook_ok = g_hook_ok;
    s->last_brushes = g_last_brushes;
    memcpy(s->filter, g_filter, sizeof s->filter);
    memcpy(s->index, g_index, sizeof s->index);
    s->filter[sizeof s->filter - 1] = s->index[sizeof s->index - 1] = 0;
    s->path_mode = path_mode();
    s->path_time = path_time();
    s->path_speed = path_speed();
    s->path_points = path_count() - path_first();
}

/* ---- brushes by distance and under the crosshair (any thread; the map is read under __try) ---- */
static void brush_info(int i, float dist, struct coll_brush_info *o)
{
    const unsigned char *brushes = *(const unsigned char *const *)(cm() + CM_BRUSHES);
    o->index = i;
    o->contents = brush_contents(i);
    o->dist = dist;
    kind_names(o->contents, o->kinds, sizeof o->kinds);
    strncpy(o->material, material_name(face_material(brushes + BRUSH_SIZE * i, 0)), sizeof o->material - 1);
    o->material[sizeof o->material - 1] = 0;
}

/* the max brushes nearest the camera, nearest first */
int collision_nearest(struct coll_brush_info *list, int max)
{
    struct cam v;
    int n, i, j, count = 0;
    if (!is_319() || max <= 0 || !lookups_allowed())
        return 0;
    __try {
        const unsigned char *bounds = *(const unsigned char *const *)(cm() + CM_BOUNDS);
        if (!read_cam(&v) || !bounds || !*(const unsigned char *const *)(cm() + CM_CONTENTS))
            return 0;
        n = brush_count();
        for (i = 0; i < n; i++) {
            const float *b = (const float *)(bounds + 24 * i);
            float d2 = 0.0f, d;
            for (j = 0; j < 3; j++) {
                float e = fabsf(v.org[j] - b[j]) - b[3 + j];
                if (e > 0.0f)
                    d2 += e * e;
            }
            d = sqrtf(d2);
            if (count == max && d >= list[count - 1].dist)
                continue;
            j = count < max ? count++ : count - 1; /* insertion into the sorted list */
            while (j > 0 && list[j - 1].dist > d) {
                list[j] = list[j - 1];
                j--;
            }
            list[j].index = i;
            list[j].dist = d;
        }
        for (i = 0; i < count; i++)
            brush_info(list[i].index, list[i].dist, &list[i]);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    return count;
}

/* where the ray org + t dir (t in 0..maxt) enters a brush; -1 when it misses */
static float ray_brush(int index, const float *org, const float *dir, float maxt)
{
    const unsigned char *c = cm(), *brush = *(const unsigned char *const *)(c + CM_BRUSHES) + BRUSH_SIZE * index;
    const float *bounds = (const float *)(*(const unsigned char *const *)(c + CM_BOUNDS) + 24 * index);
    const unsigned char *sides = *(const unsigned char *const *)(brush + 4);
    int nsides = *(const unsigned short *)brush, i;
    float enter = 0.0f, leave = maxt;
    for (i = 0; i < 6 + nsides; i++) {
        float nrm[3] = {0.0f, 0.0f, 0.0f}, dist, denom, start, t;
        if (i < 6) {
            int axis = i / 2;
            if (i & 1)
                nrm[axis] = 1.0f, dist = bounds[axis] + bounds[3 + axis];
            else
                nrm[axis] = -1.0f, dist = -(bounds[axis] - bounds[3 + axis]);
        } else {
            const float *pl = *(const float *const *)(sides + SIDE_SIZE * (i - 6));
            nrm[0] = pl[0], nrm[1] = pl[1], nrm[2] = pl[2], dist = pl[3];
        }
        denom = nrm[0] * dir[0] + nrm[1] * dir[1] + nrm[2] * dir[2];
        start = nrm[0] * org[0] + nrm[1] * org[1] + nrm[2] * org[2] - dist;
        if (denom == 0.0f) {
            if (start > 0.0f)
                return -1.0f;
            continue;
        }
        t = -start / denom;
        if (denom < 0.0f) {
            if (t > enter)
                enter = t;
        } else if (t < leave) {
            leave = t;
        }
        if (enter > leave)
            return -1.0f;
    }
    return enter;
}

/* the brush (passing the draw filters) the view ray meets first within maxt; -1 when none */
static int aim_brush(float maxt, float *hit)
{
    struct cam v;
    int n, i, j, best = -1, nranges;
    int ranges[MAX_RANGES][2];
    float best_t = maxt;
    const unsigned char *bounds = *(const unsigned char *const *)(cm() + CM_BOUNDS);
    const unsigned char *brushes = *(const unsigned char *const *)(cm() + CM_BRUSHES);
    if (!read_cam(&v) || !bounds || !brushes || !*(const unsigned char *const *)(cm() + CM_CONTENTS))
        return -1;
    nranges = parse_ranges(g_index, ranges);
    n = brush_count();
    for (i = 0; i < n; i++) {
        const float *b = (const float *)(bounds + 24 * i);
        float d2 = 0.0f, t;
        for (j = 0; j < 3; j++) { /* quick reject: the box farther than the best hit so far */
            float e = fabsf(v.org[j] - b[j]) - b[3 + j];
            if (e > 0.0f)
                d2 += e * e;
        }
        if (d2 > best_t * best_t)
            continue;
        if ((nranges && !in_ranges(i, ranges, nranges)) ||
            !brush_matches(brushes + BRUSH_SIZE * i, brush_contents(i), g_filter))
            continue;
        t = ray_brush(i, v.org, v.axis[0], best_t);
        if (t >= 0.0f && t < best_t)
            best_t = t, best = i;
    }
    *hit = best_t;
    return best;
}

int collision_aimed(struct coll_brush_info *info)
{
    int i;
    float d;
    if (!is_319() || !lookups_allowed())
        return 0;
    __try {
        i = aim_brush(20000.0f, &d);
        if (i < 0)
            return 0;
        brush_info(i, d, info);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    return 1;
}

/* cx_collision            settings, hook state, the contents kinds and the materials the map's brushes use
 * cx_collision install    register the dvars and hook the frame marker (queued once at start, on the game thread) */
static void __cdecl cmd_cx_collision(void)
{
    int i, j, n, nmat, ncont = 0;
    struct count *mats = NULL, conts[48];
    char names[96];
    if (Cmd_Argc() >= 2 && !strcmp(Cmd_Argv(1), "install")) {
        if (g_installed || !is_319())
            return;
        for (i = 0; i < I_COUNT; i++)
            g_idvar[i] = ((reg_int_fn)A(EA319_DVAR_REGISTER_INT))(g_ints[i].dvar, g_ival[i], 0, g_ints[i].max, 0,
                                                                   g_ints[i].desc);
        for (i = 0; i < F_COUNT; i++)
            g_fdvar[i] = ((reg_float_fn)A(EA319_DVAR_REGISTER_FLOAT))(g_floats[i].dvar, g_fval[i], g_floats[i].min,
                                                                       g_floats[i].max, 0, g_floats[i].desc);
        g_sdvar = ((reg_string_fn)A(EA319_DVAR_REGISTER_STRING))(
            FILTER_DVAR, g_filter, 0,
            "Debug collision: words matched against material names and contents kinds (player missile shot vehicle "
            "item water sky nosight solid); \"\" = every brush");
        g_xdvar = ((reg_string_fn)A(EA319_DVAR_REGISTER_STRING))(
            INDEX_DVAR, g_index, 0, "Debug collision: brush numbers and ranges to draw (\"12 40-55\"); \"\" = no limit");
        g_installed = g_idvar[0] ? 1 : -1;
        return;
    }
    if (!is_319()) {
        out("cx_collision: 3.19 only\n");
        return;
    }
    if (Cmd_Argc() >= 2 && !strcmp(Cmd_Argv(1), "near")) {
        struct coll_brush_info list[64];
        int want = Cmd_Argc() >= 3 ? atoi(Cmd_Argv(2)) : 10, got;
        want = want < 1 ? 1 : want > 64 ? 64 : want;
        got = collision_nearest(list, want);
        if (!got)
            out("cx_collision near: %s\n",
                lookups_allowed() ? "no map or no camera" : "in a match only while the server allows cheats");
        for (i = 0; i < got; i++)
            out("  #%-6d %7.1f  %-28s %s\n", list[i].index, (double)list[i].dist, list[i].kinds, list[i].material);
        return;
    }
    if (Cmd_Argc() >= 2 && !strcmp(Cmd_Argv(1), "aim")) {
        struct coll_brush_info hit;
        if (collision_aimed(&hit))
            out("cx_collision aim: #%d at %.1f units, %s, %s (r1_drawCollisionIndex \"%d\" draws only it)\n", hit.index,
                (double)hit.dist, hit.kinds, hit.material, hit.index);
        else
            out("cx_collision aim: %s\n", lookups_allowed() ? "no brush passing the filters under the crosshair"
                                                              : "in a match only while the server allows cheats");
        return;
    }
    out("r1_drawCollision %d (0 off, 1 faces + edges, 2 edges, 3 faces), filter \"%s\", brushes \"%s\", dist %g, max %d, "
        "alpha %g\n", g_ival[I_DRAW], g_filter, g_index, (double)g_fval[F_DIST], g_ival[I_MAX], (double)g_fval[F_ALPHA]);
    out("it draws only while the server allows cheats (sv_cheats 1, e.g. cx_devmap): %s\n",
        game_cheats_allowed() ? "cheats are on" : "cheats are OFF, so nothing is drawn now");
    out("frame sync: marker hook %s, %ld snapshots made, %ld markers run, %ld resyncs; last frame %d brushes, %d "
        "polygons, %d vertices\n", g_hook_ok ? "installed" : "NOT installed", g_produced, g_markers, g_resyncs,
        g_last_brushes, g_npoly, g_nvert);
    __try {
        const unsigned char *c = cm(), *brushes = *(const unsigned char *const *)(c + CM_BRUSHES);
        n = brush_count();
        nmat = *(const int *)(c + CM_NUM_MATERIALS);
        out("map: %d brushes, %d materials\n", n, nmat);
        if (!n || !brushes || nmat <= 0 || nmat > 4096 || !*(const unsigned char *const *)(c + CM_CONTENTS))
            return;
        for (i = 0; i < n; i++) { /* contents kinds */
            unsigned cn = brush_contents(i);
            for (j = 0; j < ncont && conts[j].key != cn; j++)
                ;
            if (j == ncont) {
                if (ncont == 48)
                    continue;
                conts[ncont].key = cn, conts[ncont].brushes = 0, conts[ncont].sample = i, ncont++;
            }
            conts[j].brushes++;
        }
        qsort(conts, ncont, sizeof *conts, cmp_count);
        out("brush contents (value, kinds, brushes, a material):\n");
        for (i = 0; i < ncont; i++) {
            kind_names(conts[i].key, names, sizeof names);
            out("  0x%08X  %-28s %5d  %s\n", conts[i].key, names, conts[i].brushes,
                material_name(face_material(brushes + BRUSH_SIZE * conts[i].sample, 0)));
        }
        mats = (struct count *)calloc(nmat, sizeof *mats);
        if (!mats)
            return;
        for (i = 0; i < nmat; i++)
            mats[i].key = i;
        for (i = 0; i < n; i++) { /* a brush counts once per material it uses */
            const unsigned char *b = brushes + BRUSH_SIZE * i;
            int faces = 6 + *(const unsigned short *)b;
            for (j = 0; j < faces; j++) {
                unsigned m = face_material(b, j);
                int k, seen = 0;
                for (k = 0; k < j && !seen; k++)
                    seen = face_material(b, k) == m;
                if (!seen && m < (unsigned)nmat)
                    mats[m].brushes++;
            }
        }
        qsort(mats, nmat, sizeof *mats, cmp_count);
        out("materials by brushes using them:\n");
        for (i = 0; i < nmat && i < 40 && mats[i].brushes; i++)
            out("  %5d  %s\n", mats[i].brushes, material_name(mats[i].key));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out("cx_collision: no collision map loaded\n");
    }
    free(mats);
}

void collision_register(void)
{
    char ini[MAX_PATH], text[128];
    int i;
    ini_path(ini);
    for (i = 0; i < I_COUNT; i++) {
        int v = GetPrivateProfileIntA("r1-mod", g_ints[i].ini, g_ints[i].def, ini);
        g_ival[i] = g_isaved[i] = v < 0 ? 0 : v > g_ints[i].max ? g_ints[i].max : v;
    }
    for (i = 0; i < F_COUNT; i++) {
        GetPrivateProfileStringA("r1-mod", g_floats[i].ini, "", text, sizeof text, ini);
        g_fval[i] = text[0] ? (float)atof(text) : g_floats[i].def;
        if (g_fval[i] < g_floats[i].min || g_fval[i] > g_floats[i].max)
            g_fval[i] = g_floats[i].def;
        g_fsaved[i] = g_fval[i];
    }
    if (GetPrivateProfileStringA("r1-mod", FILTER_INI, "\x01", text, sizeof text, ini) && text[0] != 1) {
        strncpy(g_filter, text, sizeof g_filter - 1); /* the profile API strips the quotes */
        g_filter[sizeof g_filter - 1] = 0;
        strcpy(g_filter_saved, g_filter);
    }
    GetPrivateProfileStringA("r1-mod", INDEX_INI, "", text, sizeof text, ini);
    strncpy(g_index, text, sizeof g_index - 1); /* the profile API strips the quotes */
    g_index[sizeof g_index - 1] = 0;
    strcpy(g_index_saved, g_index);
    command_add("cx_collision", cmd_cx_collision);
}

void collision_start(void)
{
    if (!is_319())
        return;
    g_hook_ok = install_marker_hook();
    Cbuf_AddText("cx_collision install\n");
}
