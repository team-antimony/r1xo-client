/* ---- DevGui, engine side: rendering dvars, the sun and a day cycle, 3.19 only ----
 * The panel (overlay.cpp, F8 / cx_devgui) runs on the render thread. It only reads dvars and queues its changes; this
 * file applies them on the main thread, from render.c's 2D hook, through the engine's own setter:
 * Dvar_SetVariant 0x76EDF0 (dvar, value[4], source), with source 0 so the dvar's cheat flag (4) is not checked twice.
 * The panel checks cheats itself (see devgui_allowed).
 *
 * Rules. In a match every change needs a server that allows cheats (sv_cheats 1): lighting can be used to see into
 * dark corners, so it is an aid like debug collision. In the lobby the menu backdrop can be changed freely. Before a
 * dvar is first changed, its value is kept; when changes stop being allowed (cheats off, another server, leaving the
 * match) every changed dvar gets its kept value back and the sun overrides are cleared.
 *
 * The sun (IDA 2026-11-19). 3.19 keeps MW3's script sun overrides in the renderer:
 *   R_SetSunlight 0xBF8DB0 (const float *rgb)       word 0x11C4099 = 1, colour 0x11C40A0
 *   R_ResetSunlight 0xBF8E40 ()                      word 0x11C4099 = 0
 *   R_SetSunDirection 0xBF8E50 (const float *dir)   word 0x11C409B = 1, direction 0x11C40C0
 *   R_ResetSunDirection 0xBF8EE0 ()                  low byte of 0x11C409B = 0
 * 0x50B2F0 applies them each frame to the primary light that lights the view (the light grid entry's primary light
 * index, byte +18 of refdef +0xA4) in the refdef's copy of the primary lights (refdef +0x374, 64 bytes each: colour +4,
 * direction +16) and stores the direction used in the front-end data (*(0x11C4700) + 0x43234), which the sun shadow
 * (0xC08950) reads. So the direction moves the sun shadows and the specular; the light maps and the light grid are
 * baked and stay as they are, which is why the day cycle also scales the light grid (r_lightGridIntensity).
 * The original direction is read back from the front-end data while no override is on. The original colour is read
 * from the refdef's light when that light's direction matches it; otherwise white is used (cx_devgui says which). */
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"
#include "component/overlay.h"
#include <math.h>

#define CONNSTATE_ACTIVE 10
#define CG_XOR           0xFBB2C97Au
#define A319_CG_TABLE    0x1C1D188u
#define A319_CG_KEY      0x82C3B58u
#define A319_REFDEF      0xB7E7Cu
#define A319_CM          0x77E1C00u
#define CM_CHECKSUM      0xE8

#define A319_SET_SUNLIGHT     0xBF8DB0u
#define A319_RESET_SUNLIGHT   0xBF8E40u
#define A319_SET_SUN_DIR      0xBF8E50u
#define A319_RESET_SUN_DIR    0xBF8EE0u
#define A319_SUN_FLAGS        0x11C4099u /* byte: colour override on; +2: direction override on */
#define A319_FRONTEND         0x11C4700u /* pointer; +0x43234 the sun direction used this frame */
#define FRONTEND_SUN_DIR      0x43234
#define REFDEF_GRID_ENTRY     0xA4
#define REFDEF_LIGHTS         0x374
#define LIGHT_SIZE            64

#define DV_FLAGS   0x04
#define DV_TYPE    0x08
#define DV_MOD     0x09
#define DV_CURRENT 0x0C
#define DV_RESET   0x2C
#define DV_DOMAIN  0x3C
#define DVAR_CHEAT 0x4

typedef void(__cdecl *set_variant_fn)(void *dvar, unsigned v0, unsigned v1, unsigned v2, unsigned v3, unsigned source);
typedef void(__cdecl *sun_vec_fn)(const float *v);
typedef void(__cdecl *sun_reset_fn)(void);

/* The rows. Names: the engine registers most of these under numbers; the label is IW4's name for the same dvar
 * (tools/data/dvars319.tsv, matched by registration order), with the number the engine uses. ptr is the global that
 * holds the dvar pointer. */
static const struct devgui_dvar g_rows[] = {
    /* light grid: the baked light on models and the player */
    {"Light grid", "r_lightGridUseTweakedValues", 0xE898ACu},
    {"Light grid", "r_lightGridIntensity", 0xE89948u},
    {"Light grid", "r_lightGridContrast", 0xE899F8u},
    {"Light grid", "r_showLightGrid", 0xE89B70u},
    /* the primary (sun) light's strength in the shaders */
    {"Primary light", "r_primaryLightUseTweaks", 0xE89A84u},
    {"Primary light", "r_primaryLightTweakDiffuseStrength", 0xE8985Cu},
    {"Primary light", "r_primaryLightTweakSpecularStrength", 0xE89A68u},
    {"Primary light", "primary light tint (2926)", 0xE8986Cu},
    /* MW3's hero lighting (the player's own model and weapon): 529 turns the three tweaks on */
    {"Hero lighting", "r_heroLighting", 0xE89A14u},
    {"Hero lighting", "hero lighting tweaks (529)", 0xE89AE4u},
    {"Hero lighting", "hero diffuse (530)", 0xE89984u},
    {"Hero lighting", "hero specular (531)", 0xE899ACu},
    {"Hero lighting", "hero tint (2924)", 0xE89934u},
    /* surfaces */
    {"Surfaces", "r_specularColorScale", 0xE89888u},
    {"Surfaces", "r_envMapOverride", 0xE89B04u},
    {"Surfaces", "r_envMapMinIntensity", 0xE89BA4u},
    {"Surfaces", "r_envMapMaxIntensity", 0xE89820u},
    {"Surfaces", "r_envMapExponent", 0xE89AA8u},
    {"Surfaces", "r_envMapSunIntensity", 0xE89B28u},
    {"Surfaces", "r_specular", 0xE89850u},
    {"Surfaces", "r_colorMap", 0xE89AC8u},
    {"Surfaces", "r_specularMap", 0xE899E4u},
    {"Surfaces", "r_normalMap", 0xE89B40u},
    {"Surfaces", "r_lightMap", 0xE89A04u},
    {"Surfaces", "r_detail", 0xE89A00u},
    {"Surfaces", "r_fullbright", 0xE899A8u},
    {"Surfaces", "r_debugShader", 0xE89958u},
    /* shadows */
    {"Shadows", "sm_enable", 0xE89A48u},
    {"Shadows", "sm_sunEnable", 0xE89840u},
    {"Shadows", "sm_spotEnable", 0x2FAF0E8u},
    {"Shadows", "sm_sunShadowScale", 0xE89B90u},
    {"Shadows", "sm_sunSampleSizeNear", 0xE89A74u},
    {"Shadows", "sm_qualitySpotShadow", 0xE89B58u},
    /* film (colour grading) */
    {"Film", "r_filmUseTweaks", 0xE8989Cu},
    {"Film", "r_filmTweakEnable", 0xE89A28u},
    {"Film", "r_filmTweakContrast", 0xE899BCu},
    {"Film", "r_filmTweakBrightness", 0xE89B18u},
    {"Film", "r_filmTweakDesaturation", 0xE899C0u},
    {"Film", "r_filmTweakDesaturationDark", 0xE898E4u},
    {"Film", "r_filmTweakInvert", 0xE899ECu},
    {"Film", "r_filmAltShader", 0xE89A4Cu},
    {"Film", "r_contrast", 0xE89910u},
    {"Film", "r_brightness", 0xE89944u},
    {"Film", "r_desaturation", 0xE89834u},
    /* glow (bloom) */
    {"Glow", "r_glow", 0xE89A10u},
    {"Glow", "r_glowUseTweaks", 0xE898E8u},
    {"Glow", "r_glowTweakEnable", 0xE89AA4u},
    {"Glow", "r_glowTweakRadius0", 0xE89B8Cu},
    {"Glow", "r_glowTweakBloomIntensity0", 0xE89A30u},
    {"Glow", "r_glowTweakBloomCutoff", 0xE89A18u},
    {"Glow", "r_glowTweakBloomDesaturation", 0xE898D0u},
    /* depth of field */
    {"Depth of field", "r_dof_enable", 0xE89A58u},
    {"Depth of field", "r_dof_tweak", 0xE89AE8u},
    {"Depth of field", "r_dof_nearStart", 0xE89AF4u},
    {"Depth of field", "r_dof_nearEnd", 0xE89830u},
    {"Depth of field", "r_dof_nearBlur", 0xE89AACu},
    {"Depth of field", "r_dof_farStart", 0xE89874u},
    {"Depth of field", "r_dof_farEnd", 0xE89B6Cu},
    {"Depth of field", "r_dof_farBlur", 0xE89B80u},
    {"Depth of field", "r_dof_viewModelStart", 0xE89964u},
    {"Depth of field", "r_dof_viewModelEnd", 0xE89968u},
    {"Depth of field", "r_dof_bias", 0xE89AB8u},
    {"Depth of field", "r_blur", 0xE89ACCu},
    /* sun sprite and flare (the sky's sun picture, not its light) */
    {"Sun flare", "r_drawSun", 0xE898F8u},
    {"Sun flare", "r_sun_from_dvars", 0xE89B10u},
    {"Sun flare", "r_sun_fx_position", 0x11C467Cu},
    {"Sun flare", "r_sunsprite_size", 0x11C46CCu},
    {"Sun flare", "r_sunflare_min_size", 0x11C466Cu},
    {"Sun flare", "r_sunflare_max_size", 0x11C46BCu},
    {"Sun flare", "r_sunflare_min_angle", 0x11C46B8u},
    {"Sun flare", "r_sunflare_max_angle", 0x11C46A8u},
    {"Sun flare", "r_sunflare_max_alpha", 0x11C46A0u},
    {"Sun flare", "r_sunblind_max_darken", 0x11C46A4u},
    {"Sun flare", "r_sunglare_max_lighten", 0x11C46D0u},
    /* world */
    {"World", "r_fog", 0xE89B9Cu},
    {"World", "r_zfar", 0xE8987Cu},
    {"World", "r_outdoor", 0xE89B00u},
    {"World", "r_drawDecals", 0xE89B0Cu},
    {"World", "r_drawWater", 0xE89ABCu},
    {"World", "r_distortion", 0xE89894u},
    {"World", "r_lodBiasRigid", 0xE89A5Cu},
    {"World", "r_lodBiasSkinned", 0xE8993Cu},
};
#define NROWS ((int)(sizeof g_rows / sizeof g_rows[0]))

/* per row: the value before the first change (kept until restored) */
struct kept {
    int changed;
    unsigned value[4];
};
static struct kept g_kept[NROWS];

/* queued changes, render thread -> main thread: one slot per row, so a slider dragged for many frames while the main
 * thread is busy (a load) keeps only its latest value, and a reset is never dropped */
struct req {
    int set;      /* apply v */
    int reset;    /* put back the kept value first */
    unsigned v[4];
};
static SRWLOCK g_lock = SRWLOCK_INIT; /* valid before *_register runs: frames start earlier */
static struct req g_pending[NROWS];
static int g_any_pending, g_reset_all;
static int g_allowed_now, g_connstate;

/* the sun */
static struct devgui_sun g_sun;            /* settings, under g_lock */
static int g_sun_dir_applied, g_sun_col_applied;
static float g_orig_dir[3], g_orig_col[3];
static int g_have_orig, g_orig_col_found;
static unsigned g_map_key;
static DWORD g_cycle_last;
static int g_frames;
static int g_lightgrid_by_cycle;           /* the cycle changed r_lightGridIntensity (row kept) */
static int g_lightgrid_use_by_cycle;       /* ... and turned r_lightGridUseTweakedValues on itself */
static int g_quiet;                        /* frames in a row with no override of ours applied */

static int is_319(void)
{
    return g_engine && g_engine->build == BUILD_RETAIL_319;
}

static unsigned char *row_dvar(int i)
{
    unsigned char *d = NULL;
    __try {
        d = *(unsigned char **)A(g_rows[i].ptr);
        if (d && IsBadReadPtr(d, 0x4C))
            d = NULL;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        d = NULL;
    }
    return d;
}

int devgui_dvar_count(void)
{
    return is_319() ? NROWS : 0;
}

const struct devgui_dvar *devgui_dvar_row(int i)
{
    return i >= 0 && i < NROWS ? &g_rows[i] : NULL;
}

int devgui_allowed(void)
{
    return g_allowed_now;
}

/* render thread: a snapshot of a row's dvar */
int devgui_dvar_read(int i, struct devgui_dvar_state *s)
{
    unsigned char *d;
    memset(s, 0, sizeof *s);
    if (!is_319() || i < 0 || i >= NROWS || !(d = row_dvar(i)))
        return 0;
    __try {
        const char *name = *(const char **)d;
        s->type = d[DV_TYPE];
        s->cheat = (*(const unsigned *)(d + DV_FLAGS) & DVAR_CHEAT) != 0;
        if (name && !IsBadStringPtrA(name, sizeof s->engine_name))
            strncpy(s->engine_name, name, sizeof s->engine_name - 1);
        memcpy(s->raw, d + DV_CURRENT, sizeof s->raw);
        memcpy(s->reset, d + DV_RESET, sizeof s->reset);
        s->min = *(const float *)(d + DV_DOMAIN);
        s->max = *(const float *)(d + DV_DOMAIN + 4);
        if (s->type == 5) { /* int: the domain holds ints */
            s->min = (float)*(const int *)(d + DV_DOMAIN);
            s->max = (float)*(const int *)(d + DV_DOMAIN + 4);
        } else if (s->type == 6) { /* enum: count, strings */
            int n = *(const int *)(d + DV_DOMAIN);
            const char *const *names = *(const char *const *const *)(d + DV_DOMAIN + 4);
            if (n > 0 && n <= 32 && names && !IsBadReadPtr(names, n * sizeof *names)) {
                int k;
                s->enum_count = n;
                for (k = 0; k < n; k++)
                    s->enum_names[k] = names[k] && !IsBadStringPtrA(names[k], 64) ? names[k] : "?";
            }
        }
        s->changed = g_kept[i].changed;
        s->ok = 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        s->ok = 0;
    }
    return s->ok;
}

static void queue(int row, int reset, const unsigned *v)
{
    AcquireSRWLockExclusive(&g_lock);
    if (reset) { /* a reset cancels a set still waiting */
        g_pending[row].reset = 1;
        g_pending[row].set = 0;
    } else if (v) {
        g_pending[row].set = 1;
        memcpy(g_pending[row].v, v, sizeof g_pending[row].v);
    }
    g_any_pending = 1;
    ReleaseSRWLockExclusive(&g_lock);
}

void devgui_dvar_set(int i, const unsigned *raw)
{
    if (i >= 0 && i < NROWS && g_allowed_now)
        queue(i, 0, raw);
}

void devgui_dvar_reset(int i)
{
    if (i >= 0 && i < NROWS)
        queue(i, 1, NULL);
}

void devgui_reset_all(void)
{
    AcquireSRWLockExclusive(&g_lock);
    g_reset_all = 1;
    g_sun.dir_on = g_sun.color_on = g_sun.cycle_on = 0;
    ReleaseSRWLockExclusive(&g_lock);
}

void devgui_sun_get(struct devgui_sun *s)
{
    AcquireSRWLockExclusive(&g_lock);
    *s = g_sun;
    s->have_original = g_have_orig;
    s->original_colour_found = g_orig_col_found;
    memcpy(s->orig_dir, g_orig_dir, sizeof s->orig_dir);
    memcpy(s->orig_color, g_orig_col, sizeof s->orig_color);
    ReleaseSRWLockExclusive(&g_lock);
}

void devgui_sun_set(const struct devgui_sun *s)
{
    AcquireSRWLockExclusive(&g_lock);
    g_sun.dir_on = s->dir_on && g_allowed_now;
    g_sun.color_on = s->color_on && g_allowed_now;
    g_sun.cycle_on = s->cycle_on && g_allowed_now;
    g_sun.cycle_run = s->cycle_run;
    g_sun.yaw = s->yaw;
    g_sun.pitch = s->pitch;
    memcpy(g_sun.color, s->color, sizeof g_sun.color);
    g_sun.intensity = s->intensity;
    g_sun.hour = s->hour;
    g_sun.day_minutes = s->day_minutes;
    g_sun.night_ambient = s->night_ambient;
    ReleaseSRWLockExclusive(&g_lock);
}

/* ---- main thread ---- */
static void apply(int i, const unsigned *v)
{
    unsigned char *d = row_dvar(i);
    if (!d)
        return;
    __try {
        if (!g_kept[i].changed) {
            memcpy(g_kept[i].value, d + DV_CURRENT, sizeof g_kept[i].value);
            g_kept[i].changed = 1;
        }
        ((set_variant_fn)A(EA319_DVAR_SET_VARIANT))(d, v[0], v[1], v[2], v[3], 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        r1_log("devgui: setting %s failed\n", g_rows[i].label);
    }
}

static void restore(int i)
{
    unsigned char *d;
    if (!g_kept[i].changed)
        return;
    g_kept[i].changed = 0;
    if (i >= 0 && (d = row_dvar(i))) {
        __try {
            ((set_variant_fn)A(EA319_DVAR_SET_VARIANT))(d, g_kept[i].value[0], g_kept[i].value[1], g_kept[i].value[2],
                                                        g_kept[i].value[3], 0);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
}

static int row_of(const char *label)
{
    int i;
    for (i = 0; i < NROWS; i++)
        if (!strcmp(g_rows[i].label, label))
            return i;
    return -1;
}

static void sun_reset(void)
{
    __try {
        if (g_sun_dir_applied)
            ((sun_reset_fn)A(A319_RESET_SUN_DIR))();
        if (g_sun_col_applied)
            ((sun_reset_fn)A(A319_RESET_SUNLIGHT))();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    g_sun_dir_applied = g_sun_col_applied = 0;
}

static unsigned char *cg_ptr(void)
{
    unsigned key = *(volatile unsigned *)A(A319_CG_KEY);
    unsigned char *cg;
    if (key > 64)
        return NULL;
    cg = (unsigned char *)(((volatile unsigned *)A(A319_CG_TABLE))[key] ^ CG_XOR);
    return (uintptr_t)cg < 0x10000 ? NULL : cg;
}

/* while no override is on: the sun direction the renderer used last frame, and the colour of that light */
static void capture_original(void)
{
    const unsigned char *fe, *cg, *rd;
    float dir[3], len;
    int k;
    __try {
        if (*(const unsigned char *)A(A319_SUN_FLAGS) || *(const unsigned char *)A(A319_SUN_FLAGS + 2))
            return; /* an override (ours or the server's script) is on */
        fe = *(const unsigned char *const *)A(A319_FRONTEND);
        if (!fe)
            return;
        memcpy(dir, fe + FRONTEND_SUN_DIR, sizeof dir);
        len = sqrtf(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
        if (len < 0.5f || len > 1.5f)
            return;
        memcpy(g_orig_dir, dir, sizeof dir);
        g_have_orig = 1;
        g_orig_col_found = 0;
        cg = cg_ptr();
        if (cg) {
            rd = cg + A319_REFDEF;
            k = *(rd + REFDEF_GRID_ENTRY + 18);
            if (k > 0) {
                const float *light = (const float *)(rd + REFDEF_LIGHTS + LIGHT_SIZE * k);
                if (fabsf(light[4] - dir[0]) < 1e-3f && fabsf(light[5] - dir[1]) < 1e-3f &&
                    fabsf(light[6] - dir[2]) < 1e-3f && light[1] >= 0.0f && light[1] < 64.0f) {
                    g_orig_col[0] = light[1], g_orig_col[1] = light[2], g_orig_col[2] = light[3];
                    g_orig_col_found = 1;
                }
            }
        }
        if (!g_orig_col_found)
            g_orig_col[0] = g_orig_col[1] = g_orig_col[2] = 1.0f;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

static void dir_from_angles(float yaw, float pitch, float *d)
{
    float y = yaw * 3.14159265f / 180.0f, p = pitch * 3.14159265f / 180.0f;
    d[0] = cosf(p) * cosf(y);
    d[1] = cosf(p) * sinf(y);
    d[2] = sinf(p);
}

void devgui_angles_of(const float *d, float *yaw, float *pitch)
{
    *yaw = atan2f(d[1], d[0]) * 180.0f / 3.14159265f;
    *pitch = asinf(d[2] < -1.0f ? -1.0f : d[2] > 1.0f ? 1.0f : d[2]) * 180.0f / 3.14159265f;
}

static float lerpf(float a, float b, float t)
{
    return a + (b - a) * t;
}

static float clamp01(float f)
{
    return f < 0.0f ? 0.0f : f > 1.0f ? 1.0f : f;
}

/* The day cycle: the hour gives the sun's height (0 at 6 and 18, highest at 12 at the map's own sun height) and
 * turns it 180 degrees around the map's own sun yaw from 6 to 18. Its colour goes from the map's own at noon to a
 * warm low sun near the horizon; at night a weak blue moon light comes from the opposite side, and the light grid is
 * scaled down to night_ambient. */
static void cycle(const struct devgui_sun *s, float *dir, float *col, float *ambient)
{
    float base_yaw, base_pitch, h = fmodf(s->hour, 24.0f), day = (h - 6.0f) / 12.0f, el, top;
    float warm[3] = {1.0f, 0.55f, 0.3f}, moon[3] = {0.18f, 0.22f, 0.35f}, t, lum = g_orig_col[0];
    int k;
    for (k = 1; k < 3; k++)
        if (g_orig_col[k] > lum)
            lum = g_orig_col[k];
    if (h < 0.0f)
        h += 24.0f, day = (h - 6.0f) / 12.0f;
    devgui_angles_of(g_orig_dir, &base_yaw, &base_pitch);
    top = base_pitch < 20.0f ? 60.0f : base_pitch;
    if (day >= 0.0f && day <= 1.0f) { /* day: sun above the horizon */
        el = sinf(day * 3.14159265f) * top;
        dir_from_angles(base_yaw - 90.0f + day * 180.0f, el < 2.0f ? 2.0f : el, dir);
        t = clamp01(el / 25.0f); /* 0 at the horizon, 1 from 25 degrees up */
        for (k = 0; k < 3; k++)
            col[k] = lerpf(warm[k] * lum, g_orig_col[k], t) * lerpf(0.55f, 1.0f, t);
        *ambient = lerpf(lerpf(s->night_ambient, 1.0f, 0.6f), 1.0f, t);
    } else { /* night: the moon, opposite */
        float n = day > 1.0f ? (day - 1.0f) : (day + 1.0f); /* 0..1 over the night */
        el = sinf(n * 3.14159265f) * 45.0f;
        dir_from_angles(base_yaw + 90.0f + n * 180.0f, el < 5.0f ? 5.0f : el, dir);
        t = clamp01(el / 20.0f);
        for (k = 0; k < 3; k++)
            col[k] = moon[k] * lerpf(0.4f, 1.0f, t);
        *ambient = s->night_ambient;
    }
    for (k = 0; k < 3; k++)
        col[k] *= s->intensity;
}

static void set_lightgrid(float ambient)
{
    int use = row_of("r_lightGridUseTweakedValues"), inten = row_of("r_lightGridIntensity");
    unsigned v[4] = {0, 0, 0, 0};
    unsigned char *d;
    if (use < 0 || inten < 0 || !(d = row_dvar(inten)))
        return;
    if (*(const float *)(d + DV_CURRENT) == ambient && g_lightgrid_by_cycle)
        return;
    v[0] = 1;
    if (row_dvar(use) && *(row_dvar(use) + DV_CURRENT) != 1) {
        apply(use, v);
        g_lightgrid_use_by_cycle = 1;
    }
    memcpy(&v[0], &ambient, sizeof ambient);
    apply(inten, v);
    g_lightgrid_by_cycle = 1;
}

/* main thread, every frame (render.c) */
void devgui_frame(int connstate)
{
    static struct req q[NROWS];
    struct devgui_sun s;
    int n, i, reset_all, allowed;
    unsigned key = 0;
    if (!is_319())
        return;
    allowed = connstate != CONNSTATE_ACTIVE || game_cheats_allowed();
    __try {
        key = *(const unsigned *)A(A319_CM + CM_CHECKSUM);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    if (!g_any_pending && !g_reset_all && g_have_orig && !g_sun_dir_applied && !g_sun_col_applied &&
        !g_sun.dir_on && !g_sun.color_on && !g_sun.cycle_on && !g_lightgrid_by_cycle &&
        key == g_map_key && allowed == g_allowed_now && connstate == g_connstate)
        return;
    AcquireSRWLockExclusive(&g_lock);
    n = g_any_pending;
    if (n) {
        memcpy(q, g_pending, sizeof q);
        memset(g_pending, 0, sizeof g_pending);
        g_any_pending = 0;
    }
    reset_all = g_reset_all;
    g_reset_all = 0;
    if (!allowed || connstate != g_connstate) { /* cheats went off, or the match changed: everything back */
        if (!allowed && g_allowed_now)
            reset_all = 1;
        if (connstate != g_connstate && (connstate == CONNSTATE_ACTIVE || g_connstate == CONNSTATE_ACTIVE))
            reset_all = 1;
        if (!allowed)
            g_sun.dir_on = g_sun.color_on = g_sun.cycle_on = 0;
    }
    g_allowed_now = allowed;
    g_connstate = connstate;
    s = g_sun;
    ReleaseSRWLockExclusive(&g_lock);

    if (reset_all) {
        for (i = 0; i < NROWS; i++)
            restore(i);
        g_lightgrid_by_cycle = g_lightgrid_use_by_cycle = 0;
        sun_reset();
        n = 0; /* changes queued before the reset are dropped */
        r1_log("devgui: rendering changes put back\n");
    }
    for (i = 0; n && i < NROWS; i++) {
        if (q[i].reset)
            restore(i);
        if (q[i].set && allowed)
            apply(i, q[i].v);
    }

    /* a new map: drop the overrides for a frame so its own sun is read again */
    if (key != g_map_key) {
        g_map_key = key;
        g_have_orig = 0;
        g_quiet = 0;
        sun_reset();
        return;
    }
    /* the renderer uses an override a frame later than it is set, so the map's own sun shows only after a few frames
     * without one; once captured for this map, do not re-capture every frame */
    if (!g_have_orig && !g_sun_dir_applied && !g_sun_col_applied) {
        if (++g_quiet >= 3)
            capture_original();
    } else {
        g_quiet = 0;
    }
    if (!g_have_orig)
        return;

    if (s.cycle_on) {
        float dir[3], col[3], ambient;
        DWORD now = GetTickCount();
        if (s.cycle_run && g_cycle_last && s.day_minutes > 0.0f) {
            float hours = (float)(now - g_cycle_last) / 60000.0f * 24.0f / s.day_minutes;
            AcquireSRWLockExclusive(&g_lock);
            g_sun.hour = fmodf(g_sun.hour + hours, 24.0f);
            s.hour = g_sun.hour;
            ReleaseSRWLockExclusive(&g_lock);
        }
        g_cycle_last = now;
        cycle(&s, dir, col, &ambient);
        __try {
            ((sun_vec_fn)A(A319_SET_SUN_DIR))(dir);
            ((sun_vec_fn)A(A319_SET_SUNLIGHT))(col);
            g_sun_dir_applied = g_sun_col_applied = 1;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        if (++g_frames % 6 == 0) /* the light grid a few times a second is enough */
            set_lightgrid(ambient);
        return;
    }
    g_cycle_last = 0;
    if (g_lightgrid_by_cycle) { /* the cycle was turned off: the light grid back */
        restore(row_of("r_lightGridIntensity"));
        if (g_lightgrid_use_by_cycle)
            restore(row_of("r_lightGridUseTweakedValues"));
        g_lightgrid_by_cycle = g_lightgrid_use_by_cycle = 0;
    }
    __try {
        if (s.dir_on) {
            float dir[3];
            dir_from_angles(s.yaw, s.pitch, dir);
            ((sun_vec_fn)A(A319_SET_SUN_DIR))(dir);
            g_sun_dir_applied = 1;
        } else if (g_sun_dir_applied) {
            ((sun_reset_fn)A(A319_RESET_SUN_DIR))();
            g_sun_dir_applied = 0;
        }
        if (s.color_on) {
            float col[3] = {s.color[0] * s.intensity, s.color[1] * s.intensity, s.color[2] * s.intensity};
            ((sun_vec_fn)A(A319_SET_SUNLIGHT))(col);
            g_sun_col_applied = 1;
        } else if (g_sun_col_applied) {
            ((sun_reset_fn)A(A319_RESET_SUNLIGHT))();
            g_sun_col_applied = 0;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

/* cx_devgui            open or close the panel
 * cx_devgui status     what is changed, the sun, the original sun read from the map
 * cx_devgui reset      every change put back
 * cx_devgui sun <yaw> <pitch> | sun off      the sun direction (degrees)
 * cx_devgui suncolor <r> <g> <b> [intensity] | suncolor off
 * cx_devgui time <hour> [minutes per day] | time off      the day cycle (minutes 0 = stopped)
 * cx_devgui set <dvar> <value ...> | unset <dvar>       a Lighting row by its name or engine number, as the panel does
 * cx_devgui tab <0-3>  opens the panel on Lighting, Sun and time, Collision or Path */
static void __cdecl cmd_cx_devgui(void)
{
    const char *a = Cmd_Argc() >= 2 ? Cmd_Argv(1) : "";
    struct devgui_sun s;
    int i, changed = 0;
    if (!is_319()) {
        out("cx_devgui: 3.19 only\n");
        return;
    }
    devgui_sun_get(&s);
    if (!*a) {
        overlay_toggle_devgui();
        return;
    }
    if (!strcmp(a, "reset")) {
        devgui_reset_all();
        out("cx_devgui: every change is put back\n");
        return;
    }
    if (!strcmp(a, "tab") && Cmd_Argc() >= 3) {
        overlay_devgui_tab(atoi(Cmd_Argv(2)));
        return;
    }
    if (!strcmp(a, "set") || !strcmp(a, "unset")) {
        struct devgui_dvar_state st;
        unsigned raw[4] = {0, 0, 0, 0};
        const char *name = Cmd_Argc() >= 3 ? Cmd_Argv(2) : "";
        int row = -1, k;
        for (i = 0; i < NROWS && row < 0; i++)
            if (!_stricmp(g_rows[i].label, name) || (devgui_dvar_read(i, &st) && !_stricmp(st.engine_name, name)))
                row = i;
        if (row < 0) {
            out("cx_devgui %s: no DevGui dvar \"%s\" (the panel's names, or the engine's number)\n", a, name);
            return;
        }
        if (!strcmp(a, "unset")) {
            devgui_dvar_reset(row);
            out("cx_devgui: %s put back\n", g_rows[row].label);
            return;
        }
        if (!g_allowed_now) {
            out("cx_devgui: in a match this needs a server that allows cheats (sv_cheats 1)\n");
            return;
        }
        if (!devgui_dvar_read(row, &st) || Cmd_Argc() < 4) {
            out("usage: cx_devgui set <dvar> <value ...>\n");
            return;
        }
        if (st.type == 1 || (st.type >= 2 && st.type <= 4) || st.type == 9) {
            int count = st.type == 1 ? 1 : st.type == 9 ? 3 : st.type;
            for (k = 0; k < count && 3 + k < Cmd_Argc(); k++) {
                float f = (float)atof(Cmd_Argv(3 + k));
                memcpy(&raw[k], &f, sizeof f);
            }
        } else if (st.type == 0 || st.type == 5 || st.type == 6) {
            raw[0] = (unsigned)atoi(Cmd_Argv(3));
        } else {
            out("cx_devgui set: %s has a type (%d) the DevGui does not set\n", g_rows[row].label, st.type);
            return;
        }
        devgui_dvar_set(row, raw);
        out("cx_devgui: %s (%s) set\n", g_rows[row].label, st.engine_name);
        return;
    }
    if (!strcmp(a, "sun") || !strcmp(a, "suncolor") || !strcmp(a, "time")) {
        int off = Cmd_Argc() >= 3 && !strcmp(Cmd_Argv(2), "off");
        if (!off && !g_allowed_now) {
            out("cx_devgui: in a match this needs a server that allows cheats (sv_cheats 1)\n");
            return;
        }
        if (!strcmp(a, "sun")) {
            if (!off && Cmd_Argc() < 4) {
                out("usage: cx_devgui sun <yaw> <pitch> | off\n");
                return;
            }
            s.dir_on = !off;
            if (!off)
                s.yaw = (float)atof(Cmd_Argv(2)), s.pitch = (float)atof(Cmd_Argv(3));
        } else if (!strcmp(a, "suncolor")) {
            if (!off && Cmd_Argc() < 5) {
                out("usage: cx_devgui suncolor <r> <g> <b> [intensity] | off\n");
                return;
            }
            s.color_on = !off;
            if (!off) {
                for (i = 0; i < 3; i++)
                    s.color[i] = (float)atof(Cmd_Argv(2 + i));
                s.intensity = Cmd_Argc() >= 6 ? (float)atof(Cmd_Argv(5)) : 1.0f;
            }
        } else {
            if (!off && Cmd_Argc() < 3) {
                out("usage: cx_devgui time <hour 0-24> [minutes per day, 0 = stopped] | off\n");
                return;
            }
            s.cycle_on = !off;
            if (!off) {
                s.hour = (float)atof(Cmd_Argv(2));
                s.day_minutes = Cmd_Argc() >= 4 ? (float)atof(Cmd_Argv(3)) : 0.0f;
                s.cycle_run = s.day_minutes > 0.0f;
                if (s.intensity <= 0.0f)
                    s.intensity = 1.0f;
                if (s.night_ambient <= 0.0f)
                    s.night_ambient = 0.35f;
            }
        }
        devgui_sun_set(&s);
        out("cx_devgui: %s %s\n", a, off ? "off" : "on");
        return;
    }
    /* status */
    out("devgui: changes %s now (%s)\n", g_allowed_now ? "allowed" : "NOT allowed",
        g_connstate == CONNSTATE_ACTIVE ? (g_allowed_now ? "in a match, cheats on" : "in a match, cheats off")
                                        : "not in a match");
    for (i = 0; i < NROWS; i++)
        if (g_kept[i].changed) {
            out("  changed: %s\n", g_rows[i].label);
            changed++;
        }
    if (!changed)
        out("  no dvar changed\n");
    if (g_have_orig) {
        float y, p;
        devgui_angles_of(g_orig_dir, &y, &p);
        out("map sun: direction %.3f %.3f %.3f (yaw %.1f, pitch %.1f), colour %.2f %.2f %.2f (%s)\n",
            (double)g_orig_dir[0], (double)g_orig_dir[1], (double)g_orig_dir[2], (double)y, (double)p,
            (double)g_orig_col[0], (double)g_orig_col[1], (double)g_orig_col[2],
            g_orig_col_found ? "read from the light" : "not found, white used");
    } else {
        out("map sun: not read yet (no map, or an override is on)\n");
    }
    out("sun direction override %s (yaw %.1f pitch %.1f), colour override %s, day cycle %s (hour %.2f, %g min/day)\n",
        s.dir_on ? "on" : "off", (double)s.yaw, (double)s.pitch, s.color_on ? "on" : "off", s.cycle_on ? "on" : "off",
        (double)s.hour, (double)s.day_minutes);
}

void devgui_register(void)
{
    g_sun.intensity = 1.0f;
    g_sun.color[0] = g_sun.color[1] = g_sun.color[2] = 1.0f;
    g_sun.hour = 12.0f;
    g_sun.day_minutes = 10.0f;
    g_sun.night_ambient = 0.35f;
    g_sun.pitch = 45.0f;
    command_add("cx_devgui", cmd_cx_devgui);
}
