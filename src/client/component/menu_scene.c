/* ---- 3.19 menu backdrop: another map's world behind the frontend ----
 * The frontend's 3D scene is a real map, mp_ui_viewer, whose world sits in ui_mp.ff (no zone of its own). The
 * viewer (sub_616F60 / sub_456510) loads maps/mp/mp_ui_viewer.d3dbsp as a local world, spawns the map's entities
 * and puts the camera and the characters on script_origins found by targetname (team_camera_urb, s1_place1..9,
 * weapon_pos, ..., see mp/cameraPosTable.csv). Asset-wise:
 *  - gfx_map (21), com_map (16), glass_map (17), fx_map (20) are singletons: their "pool" is one static struct
 *    and the alloc handler (table 0xE5C280) returns it, so a map zone loaded after ui_mp overwrites them in place.
 *    The viewer's lookup of "maps/mp/mp_ui_viewer.d3dbsp" then finds the other map's render world and lights.
 *  - col_map_mp (15) and map_ents (19) have pools of 2, so the viewer keeps its own clipmap and entity string.
 * r1-mod.ini [r1-mod] menu_scene=<map> appends that map's zone to the ui_mp load list (sub_4FCD50, after
 * localized_ui_mp, same alloc flags, so it is unloaded and reloaded with the frontend), and rewrites the viewer's
 * entity string when CM_LoadMap (sub_662D90) fetches the clipmap: the script_origins form a few "stations" a
 * thousand or more units apart, and each station is moved rigidly so that its camera stands on one spot of the new
 * map, looking the way that spot faces. The spot is a spawn of the new map (menu_scene_spot=<classname> <index>,
 * default mp_tdm_spawn 0) or menu_scene_pos=<x> <y> <z> <yaw>. cx_menuscene lists the new map's spawns.
 * Installed from DllMain (memory patches only): the ui_mp list is built during start-up.
 *
 * The same ui_mp list also gets common_gametype_mp (with its patch_ / localized_ zones, as the match loader
 * sub_49E540 names them), whether or not menu_scene is set; lobby_gametype_zone=0 in r1-mod.ini leaves it out. The
 * client numbers weapons itself, in net-const order: 1135 from common_mp, 88 more from common_gametype_mp, then
 * composed guns ("*a ...") from the next index (sub_42F3E0 -> sub_42F1E0). A match started from a room preloads the
 * gametype zone (sub_49E600), so composed guns start at 1224, and codoMP_319 numbers them that way. A join from the
 * server browser (StartGame pushed by the backend) preloads nothing, so the client counted from 1136 and every
 * composed gun the server already had ended the join with "181 <name> <client index> <server slot>". With the zone
 * in the frontend both paths count the same. No duplicate: the frontend start (sub_4FE740) and the match loader
 * (sub_49E600) free flags 0x1E / 6 before loading, and sub_49E540 skips a zone that is still loaded (sub_49F180). */
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"
#include "utils/hook.h"
#include <math.h>

#define VA_UI_ZONE_SITE  0x4FCE4Fu /* sub_4FCD50: call DB_LoadXAssets(list, count, sync) with the ui_mp zones */
#define VA_LOAD_XASSETS  0x49E160u /* cdecl (XZoneInfo *list, int count, int sync) */
#define VA_CM_SITE1      0x662E10u /* sub_662D90 (CM_LoadMap): clipMap = DB_FindXAssetHeader(15, name), override path */
#define VA_CM_SITE2      0x662E47u /* the same, normal path */
#define VA_FIND_HEADER   0x49D3B0u /* cdecl void *(type, name) = sub_49CF30(type, name, 1) */
#define VA_FIND_ASSET    0x49CF30u /* cdecl void *(type, name, wait); wait 0: NULL when the asset is not loaded */
#define VA_FIND_ENTRY    0x49CA70u /* cdecl entry (type, name): the asset table lookup, 11 callers */
#define CLIPMAP_MAPENTS  0x98      /* clipMap_t: MapEnts * (cm global 0x77E1C00 + 0x98 = dword_77E1C98) */
#define ASSET_CLIPMAP    15
#define ASSET_MAPENTS    19
#define VIEWER_NAME      "mp_ui_viewer"
#define STATION_GAP      600.0f    /* origins closer than this (x/y) belong to one station */
#define MAX_ENTS         256
#define MAX_KV           24

struct zone_info {
    const char *name;
    int alloc_flags;
    int free_flags;
};

struct map_ents { /* as IW4 */
    const char *name;
    char *entity_string;
    int num_entity_chars;
};

struct ent {
    int n;
    char key[MAX_KV][32];
    char val[MAX_KV][96];
    float origin[3], yaw;
    int has_origin, station;
};

typedef int(__cdecl *load_fn)(struct zone_info *list, int count, int sync);
typedef void *(__cdecl *find_fn)(int type, const char *name);
typedef void *(__cdecl *find3_fn)(int type, const char *name, int wait);

static char g_map[64], g_spot_class[64] = "mp_tdm_spawn", g_pos[96];
static int g_spot_index;
typedef int(__cdecl *entry_fn)(int type, const char *name);
static entry_fn g_orig_entry;
static char g_map_path[96];
static const unsigned g_entry_sites[] = {0x467E85u, 0x49CDBBu, 0x49CE01u, 0x49CEE2u, 0x49CFB4u, 0x49CFFAu,
                                         0x5EB122u, 0x5F1D60u, 0x5F2C90u, 0x6003F8u, 0x732882u};
static load_fn g_orig_load;
static int g_use_vision = 1, g_vision_patched; /* menu_scene_vision=0 keeps the studio look */
static int g_use_fx = 1;            /* menu_scene_fx=0: no ambient effects */
static int g_use_dof;               /* menu_scene_dof=1: keep the viewer's depth of field on custom backdrops */
static unsigned g_pool_mb = 512;    /* menu_scene_pool_mb: zone memory reservation (stock 256) */
static int g_trace;                 /* menu_scene_trace: log the menu's entity lookups */
static float g_camz;
static float g_vis_bright = -100.0f, g_vis_contrast = -100.0f; /* menu_scene_brightness / _contrast; -100 = map's */
static float g_cam_fov = 65.0f;    /* menu_scene_fov: field of view with the exact camera (0 = the menu's own) */
static float g_cam[5];             /* menu_scene_cam: eye x y z, pitch, yaw */
static int g_cam_valid;
static unsigned g_cam_modes = 1u << 1; /* menu_scene_cam_modes: viewer modes that get the exact camera */
static int g_cam_mode_seen = -1;
static int g_fx_max = 64;          /* menu_scene_fx_max: effects kept, nearest the camera first */
static float g_lobby_dist = 150.0f; /* menu_scene_lobby_dist: main-lobby character, units ahead of the spot */                /* menu_scene_camz: added to every camera's height (units; negative = lower) */
static int g_fx_wait;
static volatile LONG g_fx_pending;  /* the viewer (re)started: the frame hook plays the effects a bit later */
static find_fn g_orig_find;
static struct zone_info g_list[224]; /* sub_4FCD50 builds its list in 643 dwords (214 entries) */
static volatile LONG g_zone_loads;
static char *g_ents_buf;
static volatile LONG g_dirty; /* the spot changed while the viewer was not running */
static struct ent g_ents[MAX_ENTS];

/* ---- entity strings ---- */

static const char *kv_get(const struct ent *e, const char *key)
{
    int i;
    for (i = 0; i < e->n; i++)
        if (_stricmp(e->key[i], key) == 0)
            return e->val[i];
    return NULL;
}

static void kv_set(struct ent *e, const char *key, const char *val)
{
    int i;
    for (i = 0; i < e->n; i++)
        if (_stricmp(e->key[i], key) == 0)
            break;
    if (i == e->n) {
        if (e->n == MAX_KV)
            return;
        strncpy(e->key[e->n], key, sizeof e->key[0] - 1);
        e->n++;
    }
    strncpy(e->val[i], val, sizeof e->val[0] - 1);
    e->val[i][sizeof e->val[0] - 1] = 0;
}

/* one "{ "k" "v" ... }" block at *s into e; advances *s; 0 at the end of the string */
static int parse_one(const char **sp, struct ent *e)
{
    const char *s = *sp ? strchr(*sp, '{') : NULL;
    if (!s)
        return 0;
    memset(e, 0, sizeof *e);
    s++;
    for (;;) {
        const char *k0, *k1, *v0, *v1;
        while (*s && *s != '"' && *s != '}')
            s++;
        if (*s != '"')
            break;
        k0 = s + 1;
        k1 = strchr(k0, '"');
        v0 = k1 ? strchr(k1 + 1, '"') : NULL;
        v1 = v0 ? strchr(v0 + 1, '"') : NULL;
        if (!v1)
            return 0;
        v0++;
        if (e->n < MAX_KV) {
            _snprintf(e->key[e->n], sizeof e->key[0] - 1, "%.*s", (int)(k1 - k0), k0);
            _snprintf(e->val[e->n], sizeof e->val[0] - 1, "%.*s", (int)(v1 - v0), v0);
            e->n++;
        }
        s = v1 + 1;
    }
    if (*s == '}')
        s++;
    *sp = s;
    {
        const char *o = kv_get(e, "origin"), *a = kv_get(e, "angles");
        float pitch = 0, yaw = 0;
        e->has_origin = o && sscanf(o, "%f %f %f", &e->origin[0], &e->origin[1], &e->origin[2]) == 3;
        if (a)
            sscanf(a, "%f %f", &pitch, &yaw);
        e->yaw = yaw;
    }
    return 1;
}

static int parse_ents(const char *s, struct ent *ents, int max)
{
    int count = 0;
    while (count < max && parse_one(&s, &ents[count]))
        count++;
    return count;
}

/* the menu_scene map's entity string, or NULL when its zone is not loaded */
static const char *target_ents(void)
{
    char path[128];
    struct map_ents *me;
    if (!g_map[0])
        return NULL;
    _snprintf(path, sizeof path, "maps/mp/%s.d3dbsp", g_map);
    /* wait 0: blocks while zones are still loading (event 0x7887040), then NULL on a miss; only wait != 0 makes
     * a default asset (sub_49CC70, fatal for map types). Waiting matters: the menu_scene zone loads
     * asynchronously and must be in before the viewer builds its world. */
    me = (struct map_ents *)((find3_fn)A(VA_FIND_ASSET))(ASSET_MAPENTS, path, 0);
    return me ? me->entity_string : NULL;
}

/* the new map's spot: menu_scene_pos, else the index-th entity of class g_spot_class in its entity string */
static int find_spot(float pos[3], float *yaw, char *what, size_t what_size)
{
    static struct ent e;
    const char *str;
    int seen = 0;
    if (g_pos[0] && sscanf(g_pos, "%f %f %f %f", &pos[0], &pos[1], &pos[2], yaw) == 4) {
        _snprintf(what, what_size, "menu_scene_pos");
        return 1;
    }
    str = target_ents();
    while (str && parse_one(&str, &e)) {
        const char *cls = kv_get(&e, "classname");
        if (!cls || _stricmp(cls, g_spot_class) != 0 || !e.has_origin)
            continue;
        if (seen++ == g_spot_index) {
            memcpy(pos, e.origin, sizeof e.origin);
            *yaw = e.yaw;
            _snprintf(what, what_size, "%s %d", g_spot_class, g_spot_index);
            return 1;
        }
    }
    return 0;
}

/* groups ents into stations (single linkage on x/y distance); returns the station count */
static int group_stations(struct ent *ents, int n)
{
    int i, j, stations = 0, changed;
    for (i = 0; i < n; i++)
        ents[i].station = ents[i].has_origin ? i : -1;
    do {
        changed = 0;
        for (i = 0; i < n; i++)
            for (j = i + 1; j < n; j++) {
                float dx, dy;
                if (!ents[i].has_origin || !ents[j].has_origin || ents[i].station == ents[j].station)
                    continue;
                dx = ents[i].origin[0] - ents[j].origin[0];
                dy = ents[i].origin[1] - ents[j].origin[1];
                if (dx * dx + dy * dy < STATION_GAP * STATION_GAP) {
                    int lo = min(ents[i].station, ents[j].station);
                    ents[i].station = ents[j].station = lo;
                    changed = 1;
                }
            }
    } while (changed);
    for (i = 0; i < n; i++)
        if (ents[i].station == i)
            stations++;
    return stations;
}

/* the station's anchor: its first camera script_origin, else its first entity */
static int station_anchor(const struct ent *ents, int n, int station)
{
    int i, first = -1;
    for (i = 0; i < n; i++) {
        const char *tn;
        if (ents[i].station != station)
            continue;
        if (first < 0)
            first = i;
        tn = kv_get(&ents[i], "targetname");
        if (tn && strstr(tn, "camera"))
            return i;
    }
    return first;
}

/* moves the parsed viewer ents (g_ents, n) so every station's anchor stands on spot facing spot_yaw */
/* The viewer map's worldspawn has no sun (suncolor 0 0 0, ambient 0, skylight 0: a studio), and the client reads
 * the sun from the worldspawn of the entity string, so a backdrop map was drawn with a black sun: lit sky, every
 * sunlit surface in shadow (seen 2026-11-18 on mp_fav_tropical). The backdrop map's own worldspawn lighting keys
 * replace the viewer's. -> keys copied. */
static int copy_world_light(struct ent *ents, int n)
{
    static const char *const keys[] = {"sundirection", "suncolor", "sunlight", "sunisprimarylight", "sunradiosity",
                                       "ambient", "_color", "skylight", "skycolor", "diffusefraction", "radiosityscale",
                                       "contrastgain", "bouncefraction", "maxbounces"};
    static struct ent world;
    const char *str = target_ents();
    int i, k, copied = 0;
    while (str && parse_one(&str, &world)) {
        const char *cls = kv_get(&world, "classname");
        if (cls && _stricmp(cls, "worldspawn") == 0)
            break;
        world.n = 0;
    }
    if (!world.n)
        return 0;
    for (i = 0; i < n; i++) {
        const char *cls = kv_get(&ents[i], "classname");
        if (!cls || _stricmp(cls, "worldspawn") != 0)
            continue;
        for (k = 0; k < (int)(sizeof keys / sizeof keys[0]); k++) {
            const char *v = kv_get(&world, keys[k]);
            if (v) {
                kv_set(&ents[i], keys[k], v);
                copied++;
            }
        }
    }
    return copied;
}

/* Per-screen spots (cx_menuscene_save <group>): a group's stations are placed at its own spot and its screens get
 * its own exact camera. Membership is by targetname: a station belongs to the first group whose substring appears
 * in one of its entities. Screens of a group without a spot use the lobby spot (menu_scene_pos / _cam). */
struct scene_group {
    const char *name;
    const char *match[3];
    unsigned modes; /* viewer modes (0xC7341D8 + 8) that get the group's exact camera */
    int has_pos, has_cam;
    float pos[4];   /* floor x y z, yaw */
    float cam[5];   /* eye x y z, pitch, yaw */
};
static struct scene_group g_groups[] = {
    {"room", {"team_camera", NULL, NULL}, 1u << 3},
    {"character", {"player_camera_center", "champion_select", "player_camera_career"}, (1u << 5) | (1u << 6) | (1u << 10) | (1u << 11)},
    {"weapon", {"weapon_", NULL, NULL}, (1u << 2) | (1u << 4)},
    {"item", {"item_", NULL, NULL}, 1u << 7},
    {"reward", {"daily_reward", NULL, NULL}, 1u << 9},
};
#define GROUP_COUNT ((int)(sizeof g_groups / sizeof g_groups[0]))

static struct scene_group *find_group(const char *name)
{
    int i;
    for (i = 0; i < GROUP_COUNT; i++)
        if (name && _stricmp(g_groups[i].name, name) == 0)
            return &g_groups[i];
    return NULL;
}

/* the group a station belongs to, or NULL (the lobby's spot) */
static struct scene_group *station_group(const struct ent *ents, int n, int station)
{
    int g, k, i;
    for (g = 0; g < GROUP_COUNT; g++)
        for (k = 0; k < 3 && g_groups[g].match[k]; k++)
            for (i = 0; i < n; i++) {
                const char *tn = kv_get(&ents[i], "targetname");
                if (ents[i].station == station && tn && strstr(tn, g_groups[g].match[k]))
                    return &g_groups[g];
            }
    return NULL;
}

static int place_stations(int n, const float spot[3], float spot_yaw)
{
    char num[96];
    int i, stations = group_stations(g_ents, n);
    float base[MAX_ENTS][4];
    for (i = 0; i < n; i++) { /* anchors are read before any entity is moved */
        base[i][0] = g_ents[i].origin[0];
        base[i][1] = g_ents[i].origin[1];
        base[i][2] = g_ents[i].origin[2];
        base[i][3] = g_ents[i].yaw;
    }
    /* The main lobby looks up only its character, player_pos_master (trace, 2026-11-18): the camera code puts the
     * camera in front of her, looking back. Her station is anchored on her, not on a camera: she stands
     * menu_scene_lobby_dist ahead of the spot, turned to face it, so the computed camera ends up near the spot
     * looking the spot's way. */
    int master = -1;
    for (i = 0; i < n; i++) {
        const char *tn = kv_get(&g_ents[i], "targetname");
        if (tn && strcmp(tn, "player_pos_master") == 0 && g_ents[i].has_origin) {
            master = i;
            break;
        }
    }
    for (i = 0; i < n; i++) {
        struct ent *e = &g_ents[i];
        float dx, dy, dz, turn, c, s, ox, oy, floor_z = spot[2];
        int anchor;
        const struct scene_group *grp;
        if (!e->has_origin)
            continue;
        anchor = station_anchor(g_ents, n, e->station);
        ox = spot[0];
        oy = spot[1];
        turn = spot_yaw - base[anchor][3];
        grp = station_group(g_ents, n, e->station);
        if (grp && grp->has_pos) {
            ox = grp->pos[0];
            oy = grp->pos[1];
            floor_z = grp->pos[2];
            turn = grp->pos[3] - base[anchor][3];
        }
        if (master >= 0 && e->station == g_ents[master].station) {
            float r = spot_yaw * 0.01745329252f;
            anchor = master;
            ox = spot[0] + cosf(r) * g_lobby_dist;
            oy = spot[1] + sinf(r) * g_lobby_dist;
            turn = spot_yaw + 180.0f - base[master][3];
        }
        /* the viewer's floor is z = 0: keep heights relative to the spot */
        dx = base[i][0] - base[anchor][0];
        dy = base[i][1] - base[anchor][1];
        dz = base[i][2];
        c = cosf(turn * 0.01745329252f);
        s = sinf(turn * 0.01745329252f);
        e->origin[0] = ox + dx * c - dy * s;
        e->origin[1] = oy + dx * s + dy * c;
        e->origin[2] = floor_z + dz;
        if (grp == &g_groups[0]) {
            /* room: the viewer's players stand on its camera (the stock camera orbits 165 units back, which
             * menu_scene turns off), so they move menu_scene_lobby_dist ahead of the spot, turned to face it; the
             * camera entities stay on the spot */
            const char *tn = kv_get(e, "targetname");
            float yaw = (grp->has_pos ? grp->pos[3] : spot_yaw) * 0.01745329252f;
            if (!tn || !strstr(tn, "camera")) {
                float px = e->origin[0] - ox, py = e->origin[1] - oy;
                float c2 = cosf(3.14159265f), s2 = sinf(3.14159265f);
                e->origin[0] = ox + cosf(yaw) * g_lobby_dist + px * c2 - py * s2;
                e->origin[1] = oy + sinf(yaw) * g_lobby_dist + px * s2 + py * c2;
                turn += 180.0f;
            }
        }
        {
            /* menu_scene_camz: cameras only, so the view can sit lower or higher while the characters stay on the
             * floor (the viewer map's cameras are 30..63 above its floor) */
            const char *tn = kv_get(e, "targetname");
            if (tn && strstr(tn, "camera"))
                e->origin[2] += g_camz;
        }
        _snprintf(num, sizeof num, "%.2f %.2f %.2f", e->origin[0], e->origin[1], e->origin[2]);
        kv_set(e, "origin", num);
        if (kv_get(e, "angles")) {
            float pitch = 0, yaw = 0, roll = 0;
            sscanf(kv_get(e, "angles"), "%f %f %f", &pitch, &yaw, &roll);
            e->yaw = fmodf(yaw + turn + 720.0f, 360.0f);
            _snprintf(num, sizeof num, "%g %g %g", pitch, e->yaw, roll);
            kv_set(e, "angles", num);
        }
    }
    return stations;
}

/* the viewer's spawned script_origins (g_entities, 712 bytes each, used flag per slot at 0x32A9F38): their
 * current origin (+0x150) and angles (+0x15C) are what sub_4ED010 hands the camera code, so writing them moves the
 * scene without a respawn; the camera reads them when the lobby changes view (a tab switch). Lobby only. */
#define VA_FIND_ENT_BY_NAME 0x4ECF90u /* cdecl gentity *(const char *targetname): first match */
#define GENT_ORIGIN 0x150
#define GENT_ANGLES 0x15C
static int apply_live(int n)
{
    int i, moved = 0;
    if (*(volatile int *)A(EA319_CONNSTATE) != 0)
        return 0;
    __try {
        for (i = 0; i < n; i++) {
            const char *tn = kv_get(&g_ents[i], "targetname"), *a;
            float *g, pitch = 0, yaw = 0, roll = 0;
            if (!tn || !g_ents[i].has_origin)
                continue;
            g = (float *)((void *(__cdecl *)(const char *))A(VA_FIND_ENT_BY_NAME))(tn);
            if (!g)
                continue;
            memcpy((char *)g + GENT_ORIGIN, g_ents[i].origin, sizeof g_ents[i].origin);
            a = kv_get(&g_ents[i], "angles");
            if (a && sscanf(a, "%f %f %f", &pitch, &yaw, &roll) == 3) {
                float *ang = (float *)((char *)g + GENT_ANGLES);
                ang[0] = pitch;
                ang[1] = yaw;
                ang[2] = roll;
            }
            moved++;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
    return moved;
}

static struct map_ents *g_viewer_me; /* the viewer's MapEnts, its original string kept in g_orig_ents */
static const char *g_orig_ents;

/* (re)builds the viewer entity string from the original for the current spot; live = also move the spawned ents */
static void rewrite_viewer_ents(struct map_ents *me, int live)
{
    float spot[3], spot_yaw = 0;
    char what[96];
    int n, i, stations, moved = 0;
    size_t size = 0, len;
    char *buf, *p;
    if (!me || !me->entity_string)
        return;
    if (me->entity_string != g_ents_buf || g_viewer_me != me) {
        g_viewer_me = me;
        g_orig_ents = me->entity_string;
    }
    if (!find_spot(spot, &spot_yaw, what, sizeof what)) {
        out(BRAND_LOG_PREFIX "menu_scene %s: no spot (zone not loaded, or no '%s' number %d in its entities); "
            "the viewer keeps its own positions\n",
            g_map, g_spot_class, g_spot_index);
        return;
    }
    n = parse_ents(g_orig_ents, g_ents, MAX_ENTS);
    if (!copy_world_light(g_ents, n))
        out(BRAND_LOG_PREFIX "menu_scene %s: no worldspawn in its entities, the menu keeps the viewer's (sunless) light\n",
            g_map);
    stations = place_stations(n, spot, spot_yaw);
    for (i = 0; i < n; i++) {
        int k;
        size += 4;
        for (k = 0; k < g_ents[i].n; k++)
            size += strlen(g_ents[i].key[k]) + strlen(g_ents[i].val[k]) + 6;
    }
    buf = (char *)malloc(size + 1);
    if (!buf)
        return;
    p = buf;
    for (i = 0; i < n; i++) {
        int k;
        p += sprintf(p, "{\n");
        for (k = 0; k < g_ents[i].n; k++)
            p += sprintf(p, "\"%s\" \"%s\"\n", g_ents[i].key[k], g_ents[i].val[k]);
        p += sprintf(p, "}\n");
    }
    len = strlen(me->entity_string);
    /* numEntityChars is IW4's third field; only touched when it holds what that layout says */
    if (me->num_entity_chars == (int)len + 1)
        me->num_entity_chars = (int)(p - buf) + 1;
    /* an older buffer is not freed: the engine's parse position may still point into it */
    g_ents_buf = buf;
    me->entity_string = buf;
    if (live)
        moved = apply_live(n);
    out(BRAND_LOG_PREFIX "menu_scene %s: %d viewer entities in %d stations moved to %s (%.0f %.0f %.0f, yaw %.0f)%s\n", g_map,
        n, stations, what, spot[0], spot[1], spot[2], spot_yaw,
        !live ? "" : moved > 0 ? "; switch a lobby tab to see it" : " for the next time the menu scene starts");
}

/* ---- hooks ---- */

#define VA_ZONE_LOADED 0x49F180u /* cdecl bool (const char *zone): a zone of that name is loaded */
#define GAMETYPE_ZONE  "common_gametype_mp"
static const char *const g_gametype_zones[] = {"patch_" GAMETYPE_ZONE, GAMETYPE_ZONE, "patch_localized_" GAMETYPE_ZONE,
                                               "localized_" GAMETYPE_ZONE};
static int g_gametype_zone = 1;       /* lobby_gametype_zone=0: the frontend loads no gametype zone */
static int g_menu_scene_on;           /* menu_scene's other call sites are hooked, so its map may be appended */
static int g_ui_hooked;
static volatile LONG g_gametype_adds; /* frontend loads that got the gametype zone */
static char g_gametype_note[96];

#define BACKDROP_ZONE_FLAGS 16

static int __cdecl ui_zone_load_hook(struct zone_info *list, int count, int sync)
{
    const int room = (int)(sizeof g_list / sizeof g_list[0]);
    int i, n, alloc = 2;
    if (count <= 0 || count + 1 + 4 > room)
        return g_orig_load(list, count, sync);
    for (i = 0; i < count; i++)
        if (list[i].name && _stricmp(list[i].name, "ui_mp") == 0)
            alloc = list[i].alloc_flags;
    memcpy(g_list, list, count * sizeof *list);
    n = count;
    if (g_menu_scene_on && g_map[0]) {
        /* Not ui_mp's flags: the asset table keeps the OLDER asset when a same-named one comes from a zone with
         * the same flags (sub_49D760), and every map shares names with the viewer studio in ui_mp
         * (*lightmap0_primary, *reflection_probe0..), so the backdrop was lit with the studio's dark lightmaps
         * (2026-11-18). With other flags the newer asset overrides. 16 is freed before a match (0x1A,
         * sub_5BFBB0) and at the start of every frontend list, so the zone still comes and goes with the menu. */
        g_list[n].name = g_map;
        g_list[n].alloc_flags = BACKDROP_ZONE_FLAGS;
        g_list[n].free_flags = 0;
        n++;
        InterlockedIncrement(&g_zone_loads);
    }
    if (g_gametype_zone) {
        int loaded = 0;
        __try {
            loaded = ((int(__cdecl *)(const char *))A(VA_ZONE_LOADED))(GAMETYPE_ZONE) & 0xFF;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            loaded = 1; /* unknown state: leave the list as the game built it */
        }
        if (!loaded) {
            for (i = 0; i < (int)(sizeof g_gametype_zones / sizeof g_gametype_zones[0]); i++) {
                g_list[n].name = g_gametype_zones[i];
                g_list[n].alloc_flags = alloc;
                g_list[n].free_flags = 0;
                n++;
            }
            InterlockedIncrement(&g_gametype_adds);
        } else {
            _snprintf(g_gametype_note, sizeof g_gametype_note - 1, "already loaded at a frontend load");
        }
    }
    if (n == count)
        return g_orig_load(list, count, sync);
    return g_orig_load(g_list, n, sync);
}

/* the frontend zone list hook, shared by menu_scene and the gametype zone; once */
static int hook_ui_zones(void)
{
    if (!g_ui_hooked)
        g_ui_hooked = patch_call(VA_UI_ZONE_SITE, VA_LOAD_XASSETS, (void *)ui_zone_load_hook, (void **)&g_orig_load) != 0;
    return g_ui_hooked;
}

/* The asset table names an entry by the asset's own header (sub_49CA70 compares the name field), so once the
 * menu_scene zone has overwritten a singleton its entry answers to the new map's name only, and the viewer's
 * lookup of "maps/mp/mp_ui_viewer.d3dbsp" would fail; these types have no default asset (WIN_LOAD_ASSET_ERROR).
 * Every caller of the entry lookup goes through this: for the singleton types a miss on the viewer's name is
 * retried with the menu_scene map's. */
static int __cdecl find_entry_hook(int type, const char *name)
{
    int entry = g_orig_entry(type, name);
    if (!entry && g_map_path[0] && name && (type == 16 || type == 17 || type == 20 || type == 21) &&
        strstr(name, VIEWER_NAME))
        entry = g_orig_entry(type, g_map_path);
    return entry;
}

static void *__cdecl clipmap_lookup_hook(int type, const char *name)
{
    void *cm = g_orig_find(type, name);
    out(BRAND_LOG_PREFIX "collision load: clip map %s -> %p\n", name ? name : "?", cm);
    if (cm && type == ASSET_CLIPMAP && name && strstr(name, VIEWER_NAME)) {
        struct map_ents *me = *(struct map_ents **)((char *)cm + CLIPMAP_MAPENTS);
        if (!target_ents()) /* also waits until the menu_scene zone is in, before the viewer loads its world */
            out(BRAND_LOG_PREFIX "menu_scene %s: its zone is not loaded (name right?), the menu may show a broken world\n",
                g_map);
        if (me && (me->entity_string != g_ents_buf || g_dirty)) {
            g_dirty = 0;
            rewrite_viewer_ents(me, 0);
        }
        g_fx_wait = 0;
        InterlockedExchange(&g_fx_pending, 1);
    }
    return cm;
}

static void read_config(void)
{
    char ini[MAX_PATH], spot[96];
    r1_home_dir(ini, sizeof ini);
    if (strlen(ini) + sizeof "r1-mod.ini" > sizeof ini)
        return;
    strcat(ini, "r1-mod.ini");
    GetPrivateProfileStringA("r1-mod", "menu_scene", "", g_map, sizeof g_map, ini);
    GetPrivateProfileStringA("r1-mod", "menu_scene_pos", "", g_pos, sizeof g_pos, ini);
    g_use_vision = GetPrivateProfileIntA("r1-mod", "menu_scene_vision", 1, ini) != 0;
    g_use_fx = GetPrivateProfileIntA("r1-mod", "menu_scene_fx", 1, ini) != 0;
    g_fx_max = GetPrivateProfileIntA("r1-mod", "menu_scene_fx_max", 64, ini);
    if (g_fx_max < 0 || g_fx_max > 512) /* MAX_FX */
        g_fx_max = 64;
    g_use_dof = GetPrivateProfileIntA("r1-mod", "menu_scene_dof", 0, ini) != 0;
    g_pool_mb = (unsigned)GetPrivateProfileIntA("r1-mod", "menu_scene_pool_mb", 512, ini);
    g_trace = GetPrivateProfileIntA("r1-mod", "menu_scene_trace", 0, ini) != 0;
    {
        char camz[128];
        GetPrivateProfileStringA("r1-mod", "menu_scene_camz", "0", camz, sizeof camz, ini);
        g_camz = (float)atof(camz);
        GetPrivateProfileStringA("r1-mod", "menu_scene_lobby_dist", "150", camz, sizeof camz, ini);
        g_lobby_dist = (float)atof(camz);
        {
            int gi;
            char key[64];
            for (gi = 0; gi < GROUP_COUNT; gi++) {
                struct scene_group *g = &g_groups[gi];
                _snprintf(key, sizeof key, "menu_scene_%s_pos", g->name);
                GetPrivateProfileStringA("r1-mod", key, "", camz, sizeof camz, ini);
                g->has_pos = sscanf(camz, "%f %f %f %f", &g->pos[0], &g->pos[1], &g->pos[2], &g->pos[3]) == 4;
                _snprintf(key, sizeof key, "menu_scene_%s_cam", g->name);
                GetPrivateProfileStringA("r1-mod", key, "", camz, sizeof camz, ini);
                g->has_cam = sscanf(camz, "%f %f %f %f %f", &g->cam[0], &g->cam[1], &g->cam[2], &g->cam[3], &g->cam[4]) == 5;
            }
        }
        GetPrivateProfileStringA("r1-mod", "menu_scene_brightness", "", camz, sizeof camz, ini);
        g_vis_bright = camz[0] ? (float)atof(camz) : -100.0f;
        GetPrivateProfileStringA("r1-mod", "menu_scene_contrast", "", camz, sizeof camz, ini);
        g_vis_contrast = camz[0] ? (float)atof(camz) : -100.0f;
        GetPrivateProfileStringA("r1-mod", "menu_scene_fov", "65", camz, sizeof camz, ini);
        g_cam_fov = (float)atof(camz);
        GetPrivateProfileStringA("r1-mod", "menu_scene_cam_modes", "1", camz, sizeof camz, ini);
        {
            char *tok, *ctx = NULL;
            g_cam_modes = 0;
            for (tok = strtok_s(camz, " ,", &ctx); tok; tok = strtok_s(NULL, " ,", &ctx))
                if (atoi(tok) >= 0 && atoi(tok) < 32)
                    g_cam_modes |= 1u << atoi(tok);
        }
        GetPrivateProfileStringA("r1-mod", "menu_scene_cam", "", camz, sizeof camz, ini);
        g_cam_valid = sscanf(camz, "%f %f %f %f %f", &g_cam[0], &g_cam[1], &g_cam[2], &g_cam[3], &g_cam[4]) == 5;
    }
    g_gametype_zone = GetPrivateProfileIntA("r1-mod", "lobby_gametype_zone", 1, ini) != 0;
    GetPrivateProfileStringA("r1-mod", "menu_scene_spot", "", spot, sizeof spot, ini);
    if (spot[0]) {
        char cls[64];
        int index = 0;
        if (sscanf(spot, "%63s %d", cls, &index) >= 1) {
            strcpy(g_spot_class, cls);
            g_spot_index = index;
        }
    }
}

/* The viewer's look: sub_6172E0 copies "ui_viewer" into its vision slot (push 0xDB1720 at 0x6174B1) and loads
 * vision/ui_viewer.vision (studio glow and film tone). The operand is pointed at the menu_scene map's name so its own
 * vision/<map>.vision (in the map zone) is used. The string itself stays: cgame compares mapname with it. */
#define VA_VIEWER_VISION_PUSH 0x6174B1u
#define VA_STR_UI_VIEWER      0xDB1720u
static char g_vision[64];

static int patch_viewer_vision(void)
{
    unsigned char *p = (unsigned char *)A(VA_VIEWER_VISION_PUSH);
    DWORD old;
    if (p[0] != 0x68 || *(unsigned *)(p + 1) != (unsigned)A(VA_STR_UI_VIEWER))
        return 0;
    strncpy(g_vision, g_map, sizeof g_vision - 1);
    if (!VirtualProtect(p + 1, 4, PAGE_EXECUTE_READWRITE, &old))
        return 0;
    *(unsigned *)(p + 1) = (unsigned)(uintptr_t)g_vision;
    VirtualProtect(p + 1, 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 5);
    return 1;
}

/* Zone memory. Zones are carved from one address reservation made at start-up (sub_773300, IW4's PMem: 256 MB,
 * committed as zones need it; sub_773470 past the end -> sub_77C500 "out of memory, probably low disk space",
 * physicalmemory_dynamic_reserved.cpp 434). It is sized for the menu plus one map; a menu_scene keeps a second map
 * next to the menu, and with a big one (mp_overwatch_sh) creating a room ran out (2026-11-18). The reservation is
 * enlarged (menu_scene_pool_mb, default 512; the client is large-address-aware). Only reserved, not committed. */
#define VA_PMEM_RESERVE_SIZE 0x773309u /* push 10000000h (VirtualAlloc dwSize) */
#define VA_PMEM_LIMIT_IMM    0x77335Bu /* mov dword_8168E78, 10000000h */
#define PMEM_STOCK           0x10000000u
/* Scaleform's SysAlloc (CustomSysAlloc, 0xE68F10) accepts an allocation only below `base + 0x10000000` when it
 * maps it back to its 4 MB segment (Free 0x5EAA4B/0x5EAAAB, GetFootprint 0x5EAB50, Clear 0x5EAB00). Enlarging the
 * pool left that bound at 256 MB, so every segment lay above it, Free was rejected and 4 MB segments piled up to the
 * 64-segment cap ("Scaleform memory segments exceeded", live 2026-12-04 while viewing gloves). */
#define VA_SF_POOL_FREE      0x5EAA4Du
#define VA_SF_POOL_FREE2     0x5EAAADu
#define VA_SF_POOL_USED      0x5EAB51u
#define VA_SF_CLEAR_CMP      0x5EAB06u
#define VA_SF_CLEAR_SIZE     0x5EAB18u
#define VA_SF_CLEAR_END      0x5EAB2Eu
static const unsigned g_sf_pool_sites[] = {VA_SF_POOL_FREE, VA_SF_POOL_FREE2, VA_SF_POOL_USED,
                                           VA_SF_CLEAR_CMP, VA_SF_CLEAR_SIZE, VA_SF_CLEAR_END};
static unsigned g_pool_patched;

static int patch_imm32(uintptr_t at, unsigned expect, unsigned value)
{
    DWORD old;
    unsigned *p = (unsigned *)at;
    if (*p != expect || !VirtualProtect(p, 4, PAGE_EXECUTE_READWRITE, &old))
        return 0;
    *p = value;
    VirtualProtect(p, 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 4);
    return 1;
}

static void enlarge_zone_pool(void)
{
    unsigned bytes, i, n = (unsigned)(sizeof g_sf_pool_sites / sizeof g_sf_pool_sites[0]);
    if (g_pool_mb <= 256 || g_pool_mb > 1536)
        return;
    bytes = g_pool_mb << 20;
    if (*(unsigned *)A(VA_PMEM_RESERVE_SIZE) != PMEM_STOCK || *(unsigned *)A(VA_PMEM_LIMIT_IMM) != PMEM_STOCK)
        return;
    for (i = 0; i < n; i++)
        if (*(unsigned *)A(g_sf_pool_sites[i]) != PMEM_STOCK)
            return; /* a bound is not where this build has it: keep the stock size rather than half-patch it */
    g_pool_patched = patch_imm32(A(VA_PMEM_RESERVE_SIZE), PMEM_STOCK, bytes) &&
                     patch_imm32(A(VA_PMEM_LIMIT_IMM), PMEM_STOCK, bytes);
    if (!g_pool_patched)
        return;
    for (i = 0; i < n; i++)
        patch_imm32(A(g_sf_pool_sites[i]), PMEM_STOCK, bytes);
}

/* menu_scene_trace=1: log every entity the menu looks up by targetname (sub_4ECF90, 7 callers: sub_4ED010 for
 * the camera code, the viewer's scene set-up ...) the first time each name is asked for, with where it stands, to
 * see which character / camera spots each lobby screen really uses. */
#define VA_FIND_ENT 0x4ECF90u
static const unsigned g_find_ent_sites[] = {0x4ED011u, 0x4ED068u, 0x620E6Du, 0x75C476u, 0x75C4B5u, 0x75C5B7u, 0x75C5D9u};
typedef void *(__cdecl *find_ent_fn)(const char *name);
static find_ent_fn g_orig_find_ent;
static char g_traced[64][48];
static int g_traced_n;

static void *__cdecl find_ent_hook(const char *name)
{
    void *ent = g_orig_find_ent(name);
    if (g_trace && name && *(volatile int *)A(EA319_CONNSTATE) == 0) {
        int i;
        for (i = 0; i < g_traced_n && strcmp(g_traced[i], name) != 0; i++)
            ;
        if (i == g_traced_n && g_traced_n < 64) {
            strncpy(g_traced[g_traced_n++], name, sizeof g_traced[0] - 1);
            if (ent) {
                const float *o = (const float *)((char *)ent + GENT_ORIGIN), *a = (const float *)((char *)ent + GENT_ANGLES);
                out("menu_scene trace: '%s' at %.0f %.0f %.0f yaw %.0f\n", name, o[0], o[1], o[2], a[1]);
            } else {
                out("menu_scene trace: '%s' not found\n", name);
            }
        }
    }
    return ent;
}

/* cx_menuscene_trace: forget the names logged so far, so the next screen's lookups are logged again */
static void cmd_trace(void)
{
    g_traced_n = 0;
    g_trace = 1;
    out("menu_scene trace: on, list cleared (switch lobby screens to log their lookups)\n");
}

/* DllMain, 3.19 only: 0 = off (no menu_scene=), 3 = all three call sites hooked */
int menu_scene_install_319(void)
{
    find_fn orig = NULL;
    entry_fn entry = NULL;
    int sites = 0, entry_sites = 0, i;
    read_config();
    if (g_map[0] || g_gametype_zone)
        enlarge_zone_pool(); /* both keep more zones loaded with the menu than the stock 256 MB was sized for */
    if (g_gametype_zone)
        hook_ui_zones();
    if (!g_map[0])
        return 0;
    if (g_menu_scene_on)
        return 3;
    _snprintf(g_map_path, sizeof g_map_path - 1, "maps/mp/%s.d3dbsp", g_map);
    for (i = 0; i < (int)(sizeof g_entry_sites / sizeof g_entry_sites[0]); i++)
        entry_sites += patch_call(g_entry_sites[i], VA_FIND_ENTRY, (void *)find_entry_hook, (void **)&entry) != 0;
    g_orig_entry = entry;
    if (entry_sites != (int)(sizeof g_entry_sites / sizeof g_entry_sites[0]))
        return 0; /* without the name fallback the viewer cannot find its world: leave the zone list alone */
    sites += hook_ui_zones();
    sites += patch_call(VA_CM_SITE1, VA_FIND_HEADER, (void *)clipmap_lookup_hook, (void **)&orig) != 0;
    sites += patch_call(VA_CM_SITE2, VA_FIND_HEADER, (void *)clipmap_lookup_hook, (void **)&orig) != 0;
    g_orig_find = orig;
    {
        find_ent_fn fe = NULL;
        int k;
        for (k = 0; k < (int)(sizeof g_find_ent_sites / sizeof g_find_ent_sites[0]); k++)
            patch_call(g_find_ent_sites[k], VA_FIND_ENT, (void *)find_ent_hook, (void **)&fe);
        g_orig_find_ent = fe;
    }
    g_menu_scene_on = sites == 3;
    if (sites == 3 && g_use_vision)
        g_vision_patched = patch_viewer_vision();
    return sites;
}

void menu_scene_report(int sites)
{
    if (!g_gametype_zone)
        out(BRAND_LOG_PREFIX "lobby_gametype_zone=0: the frontend loads no gametype zone (server-browser joins may fail with "
            "181)\n");
    else if (!g_ui_hooked)
        out(BRAND_LOG_PREFIX "frontend zone list not recognised; " GAMETYPE_ZONE " is not preloaded (server-browser joins "
            "may fail with 181)\n");
    else
        out(BRAND_LOG_PREFIX "" GAMETYPE_ZONE " loaded with the frontend (%ld load%s so far%s%s), so composed weapons are "
            "numbered as in a room start\n",
            (long)g_gametype_adds, g_gametype_adds == 1 ? "" : "s", g_gametype_note[0] ? "; " : "", g_gametype_note);
    out(BRAND_LOG_PREFIX "zone memory reservation %s\n", g_pool_patched ? "enlarged to the menu_scene_pool_mb size"
                                                                 : "left at the stock 256 MB");
    if (!g_map[0])
        return;
    if (sites != 3)
        out(BRAND_LOG_PREFIX "menu_scene %s: %d of 3 call sites recognised, the menu keeps its own scene\n", g_map, sites);
    else
        out(BRAND_LOG_PREFIX "menu_scene %s: zone appended to the ui_mp load list (%ld load%s so far), spot %s, vision %s\n",
            g_map, (long)g_zone_loads, g_zone_loads == 1 ? "" : "s", g_pos[0] ? g_pos : g_spot_class,
            g_vision_patched ? g_vision : "ui_viewer");
}

/* cx_menuscene [classname]: the menu_scene map's entities of that class (default: every *spawn* and intermission) */
static void cmd_cx_menuscene(void)
{
    static struct ent e;
    char seen_cls[32][32];
    int seen_count[32], classes = 0;
    const char *filter = Cmd_Argc() > 1 ? Cmd_Argv(1) : NULL, *str;
    int shown = 0;
    if (!g_map[0]) {
        out("menu_scene is not set in r1-mod.ini\n");
        return;
    }
    str = target_ents();
    if (!str) {
        out("maps/mp/%s.d3dbsp: entities not loaded (zone missing?)\n", g_map);
        return;
    }
    while (parse_one(&str, &e)) {
        const char *cls = kv_get(&e, "classname");
        int k, index = 0;
        if (!cls || !e.has_origin)
            continue;
        for (k = 0; k < classes && _stricmp(seen_cls[k], cls) != 0; k++)
            ;
        if (k == classes && classes < 32) {
            strncpy(seen_cls[k], cls, sizeof seen_cls[0] - 1);
            seen_cls[k][sizeof seen_cls[0] - 1] = 0;
            seen_count[k] = 0;
            classes++;
        }
        if (k < 32)
            index = seen_count[k]++;
        if (filter ? _stricmp(cls, filter) != 0 : !(strstr(cls, "spawn") || strstr(cls, "intermission")))
            continue;
        if (shown++ < 200)
            out("%-32s %3d  %8.1f %8.1f %8.1f  yaw %6.1f\n", cls, index, e.origin[0], e.origin[1], e.origin[2], e.yaw);
    }
    out("%d found; menu_scene_spot=<classname> <index> in r1-mod.ini picks one (restart the client)\n", shown);
}

/* ---- picking the spot in game ----
 * The predicted player state is at the start of cg (as on QA): 0x1C1D188[*0x82C3B58] ^ 0xFBB2C97A. 3.19's
 * playerState field table (data\server\r319_ps_fields.json) puts origin at +48 and viewangles at +352 (QA +28 /
 * +332), viewHeightCurrent at +368. */
#define VA_CG_TABLE   0x1C1D188u
#define VA_CG_KEY     0x82C3B58u
#define CG_XOR        0xFBB2C97Au
#define PS_ORIGIN     48
#define PS_VIEWANGLES 352
#define PS_VIEWHEIGHT 368

static char g_save_map[64]; /* the map cx_menuscene_here was used on; written by cx_menuscene_save */

/* The viewer object (byte_C7341D8: +0 initialised, +8 current mode) and its camera set-up for a mode, sub_61F550
 * (esi = viewer, arg = mode; what a lobby tab switch ends in through AS_UIViewerSetMode -> sub_61F400). Calling it
 * after the entities moved puts the camera on the new spot at once. Main thread only (commands run there). */
#define VA_VIEWER          0xC7341D8u
#define VA_VIEWER_SETSCENE 0x61F550u

static int refresh_viewer_camera(void)
{
    unsigned char *viewer = (unsigned char *)A(VA_VIEWER);
    void *fn = (void *)A(VA_VIEWER_SETSCENE);
    int mode;
    __try {
        mode = *(volatile int *)(viewer + 8);
        if (!viewer[0] || mode <= 0)
            return 0;
        __asm {
            push esi
            mov esi, viewer
            push mode
            call fn
            add esp, 4
            pop esi
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    return 1;
}

static void spot_changed(void)
{
    if (g_viewer_me && *(volatile int *)A(EA319_CONNSTATE) == 0) {
        rewrite_viewer_ents(g_viewer_me, 1);
        if (refresh_viewer_camera())
            out("menu_scene: camera moved to %s\n", g_pos[0] ? g_pos : g_spot_class);
    } else {
        InterlockedExchange(&g_dirty, 1);
        out("menu_scene: new spot %s, used the next time the menu scene starts\n", g_pos[0] ? g_pos : g_spot_class);
    }
}

/* the spot in use as x y z yaw, 0 when there is none */
static int current_spot(float pos[3], float *yaw)
{
    char what[96];
    return find_spot(pos, yaw, what, sizeof what);
}

static void set_pos(const float pos[3], float yaw)
{
    float old[3], old_yaw;
    /* a moved spot moves the exact camera with it (nudge / pos), so both stay together */
    if (g_cam_valid && g_pos[0] && sscanf(g_pos, "%f %f %f %f", &old[0], &old[1], &old[2], &old_yaw) == 4) {
        g_cam[0] += pos[0] - old[0];
        g_cam[1] += pos[1] - old[1];
        g_cam[2] += pos[2] - old[2];
        g_cam[4] = fmodf(g_cam[4] + (yaw - old_yaw) + 720.0f, 360.0f);
    }
    _snprintf(g_pos, sizeof g_pos - 1, "%.1f %.1f %.1f %.1f", pos[0], pos[1], pos[2], fmodf(yaw + 720.0f, 360.0f));
}

/* cx_menuscene_here: the camera where you stand (feet), facing where you look; in a match on the map you want */
static void cmd_here(void)
{
    float pos[3], yaw, pitch, height;
    const char *map = NULL;
    void *dvar;
    __try {
        uintptr_t cg = ((volatile unsigned *)A(VA_CG_TABLE))[*(volatile unsigned *)A(VA_CG_KEY)] ^ CG_XOR;
        memcpy(pos, (const void *)(cg + PS_ORIGIN), sizeof pos);
        pitch = *(volatile float *)(cg + PS_VIEWANGLES);
        yaw = *(volatile float *)(cg + PS_VIEWANGLES + 4);
        height = *(volatile float *)(cg + PS_VIEWHEIGHT);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out("cx_menuscene_here: the player state is not readable (in a match?)\n");
        return;
    }
    if (*(volatile int *)A(EA319_CONNSTATE) == 0)
        out("cx_menuscene_here: not in a match; the values below are probably stale\n");
    if (pos[0] == 0.0f && pos[1] == 0.0f && pos[2] == 0.0f) {
        /* no player state yet (a match still loading): saving this wrote "0 0 0 0" on 2026-11-18 */
        out("cx_menuscene_here: no position yet (still loading?); nothing taken\n");
        return;
    }
    dvar = ((void *(__cdecl *)(const char *))A(EA319_DVAR_FIND))("mapname");
    if (dvar)
        map = *(const char **)((char *)dvar + 0x0C);
    set_pos(pos, yaw);
    /* the exact camera: the eye (feet + current view height, so crouch / prone count) and both view angles */
    g_cam[0] = pos[0];
    g_cam[1] = pos[1];
    g_cam[2] = pos[2] + height;
    g_cam[3] = pitch;
    g_cam[4] = fmodf(yaw + 720.0f, 360.0f);
    g_cam_valid = 1;
    if (map && !strncmp(map, "mp_", 3) && strcmp(map, VIEWER_NAME) != 0)
        strncpy(g_save_map, map, sizeof g_save_map - 1);
    out("cx_menuscene_here: %s %s (pitch %.0f, eye height %.0f)%s\n", g_save_map[0] ? g_save_map : g_map, g_pos,
        pitch, height,
        g_save_map[0] && _stricmp(g_save_map, g_map) != 0
            ? "; this map takes over after cx_menuscene_save and a client restart" : "");
    if (!g_save_map[0] || _stricmp(g_save_map, g_map) == 0)
        spot_changed();
}

/* cx_menuscene_spot <classname> [index] */
static void cmd_spot(void)
{
    if (Cmd_Argc() < 2) {
        out("cx_menuscene_spot <classname> [index]   (cx_menuscene lists them)\n");
        return;
    }
    strncpy(g_spot_class, Cmd_Argv(1), sizeof g_spot_class - 1);
    g_spot_index = Cmd_Argc() > 2 ? atoi(Cmd_Argv(2)) : 0;
    g_pos[0] = 0;
    spot_changed();
}

/* cx_menuscene_pos <x> <y> <z> <yaw> */
static void cmd_pos(void)
{
    float pos[3], yaw;
    if (Cmd_Argc() < 5) {
        out("cx_menuscene_pos <x> <y> <z> <yaw>\n");
        return;
    }
    pos[0] = (float)atof(Cmd_Argv(1));
    pos[1] = (float)atof(Cmd_Argv(2));
    pos[2] = (float)atof(Cmd_Argv(3));
    yaw = (float)atof(Cmd_Argv(4));
    set_pos(pos, yaw);
    spot_changed();
}

/* cx_menuscene_nudge <forward> [right] [up] [turn]: units along the view, degrees to the left */
static void cmd_nudge(void)
{
    float pos[3], yaw, fwd, right, up, turn, r;
    if (Cmd_Argc() < 2) {
        out("cx_menuscene_nudge <forward> [right] [up] [turn degrees, + = left]\n");
        return;
    }
    if (!current_spot(pos, &yaw)) {
        out("cx_menuscene_nudge: no spot yet\n");
        return;
    }
    fwd = (float)atof(Cmd_Argv(1));
    right = Cmd_Argc() > 2 ? (float)atof(Cmd_Argv(2)) : 0;
    up = Cmd_Argc() > 3 ? (float)atof(Cmd_Argv(3)) : 0;
    turn = Cmd_Argc() > 4 ? (float)atof(Cmd_Argv(4)) : 0;
    r = yaw * 0.01745329252f;
    pos[0] += fwd * cosf(r) + right * sinf(r);
    pos[1] += fwd * sinf(r) - right * cosf(r);
    pos[2] += up;
    set_pos(pos, yaw + turn);
    spot_changed();
}

/* cx_menuscene_save: menu_scene (the cx_menuscene_here map, if any) and menu_scene_pos into r1-mod.ini */
/* cx_menuscene_camz [units]: the cameras' height offset (negative = lower), characters stay on the floor */
static void cmd_camz(void)
{
    char text[32];
    if (Cmd_Argc() < 2) {
        out("cx_menuscene_camz %g (units added to every menu camera's height; negative = lower)\n", g_camz);
        return;
    }
    g_camz = (float)atof(Cmd_Argv(1));
    _snprintf(text, sizeof text - 1, "%g", g_camz);
    text[sizeof text - 1] = 0;
    {
        char ini[MAX_PATH];
        _snprintf(ini, sizeof ini, "%sr1-mod.ini", g_dir);
        ini_save("menu_scene_camz", text);
    }
    spot_changed();
    out("cx_menuscene_camz %s saved\n", text);
}

/* cx_menuscene_lobbydist [units]: how far ahead of the spot the main-lobby character stands (saved) */
static void cmd_lobbydist(void)
{
    char text[32], ini[MAX_PATH];
    if (Cmd_Argc() < 2) {
        out("cx_menuscene_lobbydist %g\n", g_lobby_dist);
        return;
    }
    g_lobby_dist = (float)atof(Cmd_Argv(1));
    _snprintf(text, sizeof text - 1, "%g", g_lobby_dist);
    text[sizeof text - 1] = 0;
    _snprintf(ini, sizeof ini, "%sr1-mod.ini", g_dir);
    ini_save("menu_scene_lobby_dist", text);
    spot_changed();
}

/* cx_menuscene_save <group> in a match: that screen group's own spot and camera (room, character, weapon, item,
 * reward), saved as menu_scene_<group>_pos / _cam; the lobby spot is left as it is */
static void save_group(struct scene_group *g)
{
    char ini[MAX_PATH], key[64], text[96], keep_pos[sizeof g_pos];
    float keep_cam[5];
    int keep_valid = g_cam_valid;
    memcpy(keep_pos, g_pos, sizeof g_pos);
    memcpy(keep_cam, g_cam, sizeof g_cam);
    g_cam_valid = 0;
    g_pos[0] = 0;
    cmd_here();
    if (!g_cam_valid || sscanf(g_pos, "%f %f %f %f", &g->pos[0], &g->pos[1], &g->pos[2], &g->pos[3]) != 4) {
        out("cx_menuscene_save %s: no position taken (in a match, standing on the spot?)\n", g->name);
    } else {
        memcpy(g->cam, g_cam, sizeof g->cam);
        g->has_pos = g->has_cam = 1;
        _snprintf(ini, sizeof ini, "%sr1-mod.ini", g_dir);
        _snprintf(key, sizeof key, "menu_scene_%s_pos", g->name);
        ini_save(key, g_pos);
        _snprintf(key, sizeof key, "menu_scene_%s_cam", g->name);
        _snprintf(text, sizeof text - 1, "%.1f %.1f %.1f %.1f %.1f", g->cam[0], g->cam[1], g->cam[2], g->cam[3], g->cam[4]);
        text[sizeof text - 1] = 0;
        ini_save(key, text);
        out("cx_menuscene_save %s: pos %s, cam %s written (map %s)\n", g->name, g_pos, text,
            g_save_map[0] ? g_save_map : g_map);
        if (g_save_map[0] && _stricmp(g_save_map, g_map) != 0)
            out("cx_menuscene_save %s: note, this was taken on %s but the menu scene is %s\n", g->name, g_save_map, g_map);
    }
    memcpy(g_pos, keep_pos, sizeof g_pos);
    memcpy(g_cam, keep_cam, sizeof g_cam);
    g_cam_valid = keep_valid;
    spot_changed();
}

static void cmd_save(void)
{
    char ini[MAX_PATH];
    float pos[3], yaw;
    if (Cmd_Argc() > 1 && _stricmp(Cmd_Argv(1), "lobby") != 0) {
        struct scene_group *g = find_group(Cmd_Argv(1));
        if (!g) {
            out("cx_menuscene_save [lobby|room|character|weapon|item|reward]\n");
            return;
        }
        save_group(g);
        return;
    }
    /* in a match, saving always means "here": the map and spot you are on now. (It used to capture only when the
     * connection state was 9 and nothing had been captured yet, so a save on Raid wrote the Dwarf spot the menu
     * scene had started with, 2026-11-18.) */
    if (*(volatile int *)A(EA319_CONNSTATE) != 0) {
        g_save_map[0] = 0;
        cmd_here();
        if (!g_save_map[0]) {
            out("cx_menuscene_save: could not read your position in this match, nothing written\n");
            return;
        }
    }
    if (!g_pos[0]) {
        if (!current_spot(pos, &yaw)) {
            out("cx_menuscene_save: no spot to save\n");
            return;
        }
        set_pos(pos, yaw);
    }
    {
        float x = 0, y = 0, z = 0;
        if (sscanf(g_pos, "%f %f %f", &x, &y, &z) != 3 || (x == 0.0f && y == 0.0f && z == 0.0f)) {
            out("cx_menuscene_save: no valid spot (%s), nothing written\n", g_pos);
            return;
        }
    }
    _snprintf(ini, sizeof ini, "%sr1-mod.ini", g_dir);
    ini_save("menu_scene", g_save_map[0] ? g_save_map : g_map);
    ini_save("menu_scene_pos", g_pos);
    if (g_cam_valid) {
        char cam[96];
        _snprintf(cam, sizeof cam - 1, "%.1f %.1f %.1f %.1f %.1f", g_cam[0], g_cam[1], g_cam[2], g_cam[3], g_cam[4]);
        cam[sizeof cam - 1] = 0;
        ini_save("menu_scene_cam", cam);
        out("cx_menuscene_save: menu_scene_cam=%s (eye x y z, pitch, yaw)\n", cam);
    }
    out("cx_menuscene_save: menu_scene=%s menu_scene_pos=%s written to %s\n", g_save_map[0] ? g_save_map : g_map,
        g_pos, ini);
}

static void cmd_camdvars(void); /* with the camera dvars, further down */
static void cmd_vision(void);

void menu_scene_register(void)
{
    command_add("cx_menuscene", cmd_cx_menuscene);
    command_add("cx_menuscene_here", cmd_here);
    command_add("cx_menuscene_spot", cmd_spot);
    command_add("cx_menuscene_pos", cmd_pos);
    command_add("cx_menuscene_nudge", cmd_nudge);
    command_add("cx_menuscene_camz", cmd_camz);
    command_add("cx_menuscene_trace", cmd_trace);
    command_add("cx_menuscene_lobbydist", cmd_lobbydist);
    command_add("cx_menuscene_camdvars", cmd_camdvars);
    command_add("cx_menuscene_vision", cmd_vision);
    command_add("cx_menuscene_save", cmd_save);
}

/* ---- the map's ambient effects in the menu ----
 * In a match a map's ambient effects come from its scripts: maps/mp/<map>_fx.gsc fills level._effect[id] with
 * loadfx(path), and maps/createfx/<map>_fx.gsc places createOneshotEffect / createLoopEffect entities (origin,
 * angles, fxid, delay). No script runs behind the menu, so both rawfiles are read from the menu_scene zone
 * (DB_GetRawBuffer 0x4A0060: ecx = RawFile, cdecl (buf, size)) and each effect is played with
 * FX_PlayOrientedEffect 0x4DB3D0 (def on the stack, eax = origin, ecx = axis[3][3], esi = start msec; the cg time
 * is cg +0xB7E58, as sub_531A40 uses). One-shot effects loop by themselves; a negative delay starts them that many
 * seconds in the past, as createfx's triggerFx does. Loop effects are re-played every delay seconds. Exploders
 * (scripted glass, explosions) are left out. menu_scene_fx=0 turns this off. */
#define VA_FX_PLAY_ORIENTED 0x4DB3D0u
#define VA_RAW_BUFFER       0x4A0060u
#define ASSET_FX            30
#define ASSET_RAWFILE       36
#define CG_TIME             0xB7E58
#define MAX_FX              512

struct fx_ent {
    void *def;
    float origin[3], axis[3][3], delay;
    int loop, next_msec;
};

static struct fx_ent g_fx[MAX_FX];
static int g_fx_count;

/* a rawfile's text (malloc'd, NUL-terminated), or NULL */
static char *read_rawfile(const char *name)
{
    void *raw = ((find3_fn)A(VA_FIND_ASSET))(ASSET_RAWFILE, name, 0);
    void *fn = (void *)A(VA_RAW_BUFFER);
    char *buf;
    int bytes;
    if (!raw)
        return NULL;
    bytes = *(int *)((char *)raw + 8) + 1;
    if (bytes <= 1 || bytes > 8 * 1024 * 1024 || !(buf = (char *)malloc(bytes)))
        return NULL;
    __asm {
        mov ecx, raw
        push bytes
        push buf
        call fn
        add esp, 8
    }
    buf[bytes - 1] = 0;
    return buf;
}

static void angles_to_axis(const float angles[3], float axis[3][3])
{
    float p = angles[0] * 0.01745329252f, y = angles[1] * 0.01745329252f, r = angles[2] * 0.01745329252f;
    float sp = sinf(p), cp = cosf(p), sy = sinf(y), cy = cosf(y), sr = sinf(r), cr = cosf(r);
    axis[0][0] = cp * cy;
    axis[0][1] = cp * sy;
    axis[0][2] = -sp;
    /* axis[1] is left = -right */
    axis[1][0] = sr * sp * cy - cr * sy;
    axis[1][1] = sr * sp * sy + cr * cy;
    axis[1][2] = sr * cp;
    axis[2][0] = cr * sp * cy + sr * sy;
    axis[2][1] = cr * sp * sy - sr * cy;
    axis[2][2] = cr * cp;
}

/* the first "..." after p, into out */
static const char *quoted(const char *p, char *out, size_t n)
{
    const char *a = strchr(p, '"'), *b = a ? strchr(a + 1, '"') : NULL;
    if (!b)
        return NULL;
    _snprintf(out, n - 1, "%.*s", (int)(b - a - 1), a + 1);
    out[n - 1] = 0;
    return b + 1;
}

/* fxid -> loadfx path, from the map's fx script (level._effect[ "id" ] = loadfx( "path" );) */
static int fx_path(const char *script, const char *fxid, char *path, size_t n)
{
    const char *p = script;
    char id[96];
    while (p && (p = strstr(p, "_effect[")) != NULL) {
        const char *line_end = strchr(p, '\n'), *lf, *q;
        q = quoted(p, id, sizeof id);
        lf = strstr(p, "loadfx");
        p += 8;
        if (!q || !lf || (line_end && lf > line_end) || _stricmp(id, fxid) != 0)
            continue;
        return quoted(lf, path, n) != NULL;
    }
    return 0;
}

static void finish_fx(struct fx_ent *cur, int kind, int have, const char *fxid, const char *script, int *missing)
{
    char path[160];
    if (!have || !kind || !fxid[0] || g_fx_count >= MAX_FX)
        return;
    if (fx_path(script, fxid, path, sizeof path) &&
        (cur->def = ((find3_fn)A(VA_FIND_ASSET))(ASSET_FX, path, 0)) != NULL) {
        cur->loop = kind == 2;
        g_fx[g_fx_count++] = *cur;
    } else {
        (*missing)++;
    }
}

static void load_fx_list(void)
{
    char name[128], *createfx, *script, *line, *next;
    struct fx_ent cur;
    int kind = 0, missing = 0, have = 0;
    char fxid[96] = "";
    g_fx_count = 0;
    _snprintf(name, sizeof name, "maps/createfx/%s_fx.gsc", g_map);
    createfx = read_rawfile(name);
    _snprintf(name, sizeof name, "maps/mp/%s_fx.gsc", g_map);
    script = read_rawfile(name);
    if (!createfx || !script) {
        out(BRAND_LOG_PREFIX "menu_scene %s: no %s, no ambient effects\n", g_map, !createfx ? "createfx list" : "fx script");
        free(createfx);
        free(script);
        return;
    }
    memset(&cur, 0, sizeof cur);
    for (line = createfx; line; line = next) {
        float v[3];
        const char *s;
        next = strchr(line, '\n');
        if (next)
            *next++ = 0;
        if (strstr(line, "ent = ") || strchr(line, '}')) { /* a new entity (or the end): finish the one before */
            finish_fx(&cur, kind, have, fxid, script, &missing);
            memset(&cur, 0, sizeof cur);
            fxid[0] = 0;
            have = 0;
            kind = strstr(line, "createOneshotEffect") ? 1 : strstr(line, "createLoopEffect") ? 2 : 0;
            continue;
        }
        if (!kind)
            continue;
        if ((s = strstr(line, "\"origin\"")) && (s = strchr(s, '(')) &&
            sscanf(s + 1, "%f , %f , %f", &v[0], &v[1], &v[2]) == 3) {
            memcpy(cur.origin, v, sizeof v);
            have = 1;
        } else if ((s = strstr(line, "\"angles\"")) && (s = strchr(s, '(')) &&
                   sscanf(s + 1, "%f , %f , %f", &v[0], &v[1], &v[2]) == 3) {
            angles_to_axis(v, cur.axis);
        } else if ((s = strstr(line, "\"fxid\"")) != NULL) {
            quoted(s + 6, fxid, sizeof fxid);
        } else if ((s = strstr(line, "\"delay\"")) && (s = strchr(s, '=')) != NULL) {
            cur.delay = (float)atof(s + 1);
        }
    }
    free(createfx);
    free(script);
    out(BRAND_LOG_PREFIX "menu_scene %s: %d ambient effects (%d without a loaded effect)\n", g_map, g_fx_count, missing);
}

static int g_fx_next, g_fx_started;

/* keep the menu_scene_fx_max effects nearest the camera (the rest are not seen from the menu) */
static void fx_keep_nearest(void)
{
    float c[3] = {0, 0, 0}, yaw;
    int i, j;
    if (g_cam_valid) {
        c[0] = g_cam[0];
        c[1] = g_cam[1];
        c[2] = g_cam[2];
    } else if (!g_pos[0] || sscanf(g_pos, "%f %f %f %f", &c[0], &c[1], &c[2], &yaw) != 4) {
        if (g_fx_count > g_fx_max)
            g_fx_count = g_fx_max;
        return;
    }
    for (i = 1; i < g_fx_count; i++) { /* insertion sort by distance, at most MAX_FX */
        struct fx_ent key = g_fx[i];
        float dk = (key.origin[0] - c[0]) * (key.origin[0] - c[0]) + (key.origin[1] - c[1]) * (key.origin[1] - c[1]) +
                   (key.origin[2] - c[2]) * (key.origin[2] - c[2]);
        for (j = i - 1; j >= 0; j--) {
            const struct fx_ent *e = &g_fx[j];
            float de = (e->origin[0] - c[0]) * (e->origin[0] - c[0]) + (e->origin[1] - c[1]) * (e->origin[1] - c[1]) +
                       (e->origin[2] - c[2]) * (e->origin[2] - c[2]);
            if (de <= dk)
                break;
            g_fx[j + 1] = g_fx[j];
        }
        g_fx[j + 1] = key;
    }
    if (g_fx_count > g_fx_max)
        g_fx_count = g_fx_max;
}

static void *play_fx(void *def, const float *origin, const float (*axis)[3], int msec)
{
    void *fn = (void *)A(VA_FX_PLAY_ORIENTED), *r = NULL;
    __try {
        __asm {
            push esi
            mov eax, origin
            mov ecx, axis
            mov esi, msec
            push def
            call fn
            add esp, 4
            pop esi
            mov r, eax
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return NULL;
    }
    return r;
}

/* main thread, every frame (render.c's 2D pass) */
/* Depth of field behind the menu. ui_viewer.cfg (run when the viewer starts) sets far blur 1643 = 1 (default 1.8, IW4
 * r_dof_farBlur) and far end 1649 = 1090 (default 7000, r_dof_farEnd): made for the studio, where nothing is farther
 * than ~1000 units. On a real map it smears everything past that. With a menu_scene the far blur is turned off while
 * the lobby shows (menu_scene_dof=1 keeps it), and the viewer's values are put back when a match loads, so a match
 * sees what it always saw. Re-applied every second: the viewer runs its cfg again when it restarts. */
static int g_dof_off, g_dof_tick;

/* The menu camera's own settings: sub_61DB80 writes the camera position and angles into these dvars (pointers at
 * these globals) and the viewer's frame update sub_617750 recomputes the camera whenever one of them is modified.
 * With menu_scene_cam set (from cx_menuscene_here / save: your eye and view angles) they are forced to it every
 * lobby frame, so the menu camera is exactly where you stood, on every screen. Set through "set <name> <value>"
 * (their names are numbers), which marks them modified the way the engine's own setter does. */
static const unsigned g_cam_dvars[5] = {0x330C0ACu, 0x331C5B8u, 0x7570950u, 0x33E69DCu, 0x75061B4u};
static const char *const g_cam_labels[5] = {"x", "y", "z", "pitch", "yaw"};
#define VA_CAM_ORBIT_DIST 0x3504E44u
#define VA_CAM_FOV        0x765E7E4u /* the viewer's field of view (sub_617980: tan(fov / 2)) */

static const char *dvar_name_at(unsigned global, float *value)
{
    __try {
        const char *d = *(const char *const *)A(global);
        if (!d)
            return NULL;
        if (value)
            *value = *(const float *)(d + 0x0C);
        return *(const char *const *)d;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return NULL;
    }
}

static void cam_frame(void)
{
    char cmd[512];
    int i, n = 0, mode;
    if (!g_map[0] || *(volatile int *)A(EA319_CONNSTATE) != 0)
        return;
    /* only the screens listed in menu_scene_cam_modes (viewer mode at 0xC7341D8 + 8: 1 character_loadout = the
     * main lobby, 2 weapon_loadout, 3 team, 4 weapon_details, 5 char_details, ... 10 career): the others keep
     * their own framing around the spot, so their character stays beside the panels */
    mode = *(volatile int *)(A(VA_VIEWER) + 8);
    if (mode != g_cam_mode_seen) {
        g_cam_mode_seen = mode;
        if (g_trace)
            out("menu_scene: viewer mode %d\n", mode);
    }
    if (mode < 0 || mode >= 32)
        return;
    {
        const float *cam = NULL;
        for (i = 0; i < GROUP_COUNT && !cam; i++)
            if (g_groups[i].has_cam && (g_groups[i].modes & (1u << mode)))
                cam = g_groups[i].cam;
        if (!cam && g_cam_valid && (g_cam_modes & (1u << mode)))
            cam = g_cam;
        if (!cam)
            return;
        cmd[0] = 0;
        for (i = 0; i < 5; i++) {
            float v = 0;
            const char *name = dvar_name_at(g_cam_dvars[i], &v);
            if (!name || fabsf(v - cam[i]) < 0.05f)
                continue;
            n += _snprintf(cmd + n, sizeof cmd - n - 2, "set %s %.2f; ", name, cam[i]);
        }
        {
            /* x y z are an orbit pivot: sub_619900 puts the camera at pivot - forward * D, D = dvar 0x3504E44 (from
             * the screen's cameraPosTable row; negative on the main lobby, which put the camera past the character).
             * D = 0 puts the camera on the pivot, i.e. exactly at the saved eye. */
            float v = 0;
            const char *name = dvar_name_at(VA_CAM_ORBIT_DIST, &v);
            if (name && fabsf(v) > 0.05f)
                n += _snprintf(cmd + n, sizeof cmd - n - 2, "set %s 0; ", name);
        }
        if (g_cam_fov > 1.0f) {
            /* the viewer's narrow field of view made the scene look zoomed; the exact camera uses yours */
            float v = 0;
            const char *name = dvar_name_at(VA_CAM_FOV, &v);
            if (name && fabsf(v - g_cam_fov) > 0.05f)
                n += _snprintf(cmd + n, sizeof cmd - n - 2, "set %s %.2f; ", name, g_cam_fov);
        }
    }
    if (n > 0) {
        cmd[n] = '\n';
        cmd[n + 1] = 0;
        Cbuf_AddText(cmd);
    }
}

/* The menu's picture: the vision system does not read the r_film / r_glow dvars (setting them changed nothing,
 * 2026-11-18); each vision file is parsed (sub_46C4D0, key table off_E5D330) into a 148-byte struct and copied into
 * a vision slot at cg + 0x192188 + 148 * slot (sub_46CE80); the viewer uses slot 0. Fields, in IW4's vision key
 * order: 0 glow on, 4..32 bloom, 36 film on (int), 40 / 44 film brightness / contrast (521 / 522), 48 / 52
 * desaturation, 56 invert, 60 / 72 / 84 light / mid / dark tint (vec3), 96 primary-light tweaks on, 100 / 104 their
 * diffuse / specular strength. With menu_scene_brightness / menu_scene_contrast set, the film is forced on with
 * those values every lobby frame (after the vision loads). cx_menuscene_vision prints the slot, or pokes a field. */
#define CG_VISION_SLOT0 0x192188u

static float *vision_slot0(void)
{
    unsigned raw = ((volatile unsigned *)A(VA_CG_TABLE))[*(volatile unsigned *)A(VA_CG_KEY)];
    return raw ? (float *)((raw ^ CG_XOR) + CG_VISION_SLOT0) : NULL;
}

static void vision_frame(void)
{
    float *v;
    if ((g_vis_bright <= -99.0f && g_vis_contrast <= -99.0f) || !g_map[0] ||
        *(volatile int *)A(EA319_CONNSTATE) != 0 || !(v = vision_slot0()))
        return;
    __try {
        *(int *)(v + 9) = 1; /* film on */
        if (g_vis_bright > -99.0f)
            v[10] = g_vis_bright;
        if (g_vis_contrast > -99.0f)
            v[11] = g_vis_contrast;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

/* cx_menuscene_vision                 print the menu's vision slot
 * cx_menuscene_vision <offset> <value> write one float (or int at 0 / 36 / 56 / 96) at that byte offset */
static void cmd_vision(void)
{
    float *v = vision_slot0();
    int i;
    if (!v) {
        out("cx_menuscene_vision: no cgame yet\n");
        return;
    }
    __try {
        if (Cmd_Argc() >= 3) {
            int off = atoi(Cmd_Argv(1));
            if (off < 0 || off > 144 || (off & 3)) {
                out("cx_menuscene_vision: offset 0..144, a multiple of 4\n");
                return;
            }
            if (off == 0 || off == 36 || off == 56 || off == 96)
                *(int *)((char *)v + off) = atoi(Cmd_Argv(2));
            else
                *(float *)((char *)v + off) = (float)atof(Cmd_Argv(2));
        }
        for (i = 0; i < 37; i += 4)
            out("vision +%3d: %8.3f %8.3f %8.3f %8.3f\n", i * 4, v[i], v[i + 1], v[i + 2], v[i + 3]);
        out("vision ints: glow %d, film %d, invert %d, light tweaks %d\n", *(int *)v, *(int *)(v + 9),
            *(int *)(v + 14), *(int *)(v + 24));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out("cx_menuscene_vision: the vision slot is not readable\n");
    }
}

/* cx_menuscene_camdvars: the menu camera dvars, their names and values (and the exact camera, when set) */
static void cmd_camdvars(void)
{
    int i;
    for (i = 0; i < 5; i++) {
        float v = 0;
        const char *name = dvar_name_at(g_cam_dvars[i], &v);
        out("menu camera %-5s dvar %-6s = %.2f%s\n", g_cam_labels[i], name ? name : "?", v,
            g_cam_valid ? "" : "  (no menu_scene_cam: the game's own value)");
    }
    if (g_cam_valid)
        out("menu_scene_cam = %.1f %.1f %.1f, pitch %.1f, yaw %.1f\n", g_cam[0], g_cam[1], g_cam[2], g_cam[3], g_cam[4]);
    {
        float v = 0;
        const char *name = dvar_name_at(VA_CAM_ORBIT_DIST, &v);
        out("menu camera orbit distance dvar %s = %.2f (camera = pivot - forward * this)\n", name ? name : "?", v);
    }
    {
        float v = 0;
        const char *name = dvar_name_at(VA_CAM_FOV, &v);
        out("menu camera field of view dvar %s = %.2f (menu_scene_fov %g)\n", name ? name : "?", v, g_cam_fov);
    }
}

static void dof_frame(void)
{
    int lobby = *(volatile int *)A(EA319_CONNSTATE) == 0;
    if (g_use_dof || !g_map[0])
        return;
    if (!lobby) {
        if (g_dof_off) {
            Cbuf_AddText("set 1641 0; set 1643 1; set 1649 1090; set 1646 10; set 1647 60\n");
            g_dof_off = 0;
        }
        return;
    }
    if (++g_dof_tick < 60)
        return;
    g_dof_tick = 0;
    /* IW4's r_dof group, numbered here: 1641 r_dof_tweak (0 = the camera code's own values, which ignore the rest),
     * 1642 nearBlur, 1643 farBlur, 1644/1645 viewModelStart/End, 1646/1647 nearStart/End, 1648/1649 farStart/End,
     * 1650 bias. Tweak on with no far blur and near blur only within the first unit: a sharp scene (live-checked
     * 2026-11-18 on mp_fav_tropical). */
    Cbuf_AddText("set 1641 1; set 1643 0; set 1649 80000; set 1646 0; set 1647 1\n");
    g_dof_off = 1;
}

void menu_scene_frame(void)
{
    uintptr_t cg;
    unsigned raw;
    int now, i, started = 0;
    dof_frame();
    cam_frame();
    vision_frame();
    if (!g_use_fx || !g_map[0] || *(volatile int *)A(EA319_CONNSTATE) != 0)
        return;
    raw = ((volatile unsigned *)A(VA_CG_TABLE))[*(volatile unsigned *)A(VA_CG_KEY)];
    if (!raw) /* no cgame yet (start-up): reading through it would fault */
        return;
    __try {
        cg = raw ^ CG_XOR;
        now = *(volatile int *)(cg + CG_TIME);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return;
    }
    if (g_fx_pending) {
        if (++g_fx_wait < 30) /* let the viewer's world and FX system settle */
            return;
        InterlockedExchange(&g_fx_pending, 0);
        load_fx_list();
        fx_keep_nearest();
        g_fx_next = 0;
        g_fx_started = 0;
    }
    /* Started a few per frame, pre-warmed at most 2 s: mp_arkaden_sh's 137 effects, each started up to 15 s in the
     * past in one frame, hung the client (2026-11-18). */
    if (g_fx_next < g_fx_count) {
        int burst = 0;
        for (; g_fx_next < g_fx_count && burst < 6; g_fx_next++, burst++) {
            struct fx_ent *f = &g_fx[g_fx_next];
            float delay = f->delay < -2.0f ? -2.0f : f->delay;
            int start = now + (int)(delay * 1000.0f);
            if (f->loop) {
                start = now;
                f->next_msec = now + (int)((f->delay > 0.05f ? f->delay : 1.0f) * 1000.0f);
            }
            g_fx_started += play_fx(f->def, f->origin, (const float(*)[3])f->axis, start) != NULL;
        }
        if (g_fx_next == g_fx_count)
            out(BRAND_LOG_PREFIX "menu_scene %s: %d of %d effects started\n", g_map, g_fx_started, g_fx_count);
        return;
    }
    (void)started;
    for (i = 0; i < g_fx_count; i++) {
        struct fx_ent *f = &g_fx[i];
        if (!f->loop || now - f->next_msec < 0)
            continue;
        play_fx(f->def, f->origin, (const float(*)[3])f->axis, now);
        f->next_msec = now + (int)((f->delay > 0.05f ? f->delay : 1.0f) * 1000.0f);
    }
}
