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
 * Installed from DllMain (memory patches only): the ui_mp list is built during start-up. */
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
static int g_fx_wait;
static volatile LONG g_fx_pending;  /* the viewer (re)started: the frame hook plays the effects a bit later */
static find_fn g_orig_find;
static struct zone_info g_list[64];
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
    for (i = 0; i < n; i++) {
        struct ent *e = &g_ents[i];
        float dx, dy, dz, turn, c, s;
        int anchor;
        if (!e->has_origin)
            continue;
        anchor = station_anchor(g_ents, n, e->station);
        /* the viewer's floor is z = 0: keep heights relative to the spot */
        dx = base[i][0] - base[anchor][0];
        dy = base[i][1] - base[anchor][1];
        dz = base[i][2];
        turn = spot_yaw - base[anchor][3];
        c = cosf(turn * 0.01745329252f);
        s = sinf(turn * 0.01745329252f);
        e->origin[0] = spot[0] + dx * c - dy * s;
        e->origin[1] = spot[1] + dx * s + dy * c;
        e->origin[2] = spot[2] + dz;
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
        out("r1-mod: menu_scene %s: no spot (zone not loaded, or no '%s' number %d in its entities); "
            "the viewer keeps its own positions\n",
            g_map, g_spot_class, g_spot_index);
        return;
    }
    n = parse_ents(g_orig_ents, g_ents, MAX_ENTS);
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
    out("r1-mod: menu_scene %s: %d viewer entities in %d stations moved to %s (%.0f %.0f %.0f, yaw %.0f)%s\n", g_map,
        n, stations, what, spot[0], spot[1], spot[2], spot_yaw,
        !live ? "" : moved > 0 ? "; switch a lobby tab to see it" : " for the next time the menu scene starts");
}

/* ---- hooks ---- */

static int __cdecl ui_zone_load_hook(struct zone_info *list, int count, int sync)
{
    int i, alloc = 2;
    if (!g_map[0] || count <= 0 || count >= (int)(sizeof g_list / sizeof g_list[0]) - 1)
        return g_orig_load(list, count, sync);
    for (i = 0; i < count; i++)
        if (list[i].name && _stricmp(list[i].name, "ui_mp") == 0)
            alloc = list[i].alloc_flags;
    memcpy(g_list, list, count * sizeof *list);
    g_list[count].name = g_map;
    g_list[count].alloc_flags = alloc;
    g_list[count].free_flags = 0;
    InterlockedIncrement(&g_zone_loads);
    return g_orig_load(g_list, count + 1, sync);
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
    if (cm && type == ASSET_CLIPMAP && name && strstr(name, VIEWER_NAME)) {
        struct map_ents *me = *(struct map_ents **)((char *)cm + CLIPMAP_MAPENTS);
        if (!target_ents()) /* also waits until the menu_scene zone is in, before the viewer loads its world */
            out("r1-mod: menu_scene %s: its zone is not loaded (name right?), the menu may show a broken world\n",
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
    char ini[MAX_PATH], spot[96], *slash;
    GetModuleFileNameA(g_self, ini, sizeof ini);
    slash = strrchr(ini, '\\');
    if (!slash)
        return;
    strcpy(slash + 1, "r1-mod.ini");
    GetPrivateProfileStringA("r1-mod", "menu_scene", "", g_map, sizeof g_map, ini);
    GetPrivateProfileStringA("r1-mod", "menu_scene_pos", "", g_pos, sizeof g_pos, ini);
    g_use_vision = GetPrivateProfileIntA("r1-mod", "menu_scene_vision", 1, ini) != 0;
    g_use_fx = GetPrivateProfileIntA("r1-mod", "menu_scene_fx", 1, ini) != 0;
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

/* DllMain, 3.19 only: 0 = off (no menu_scene=), 3 = all three call sites hooked */
int menu_scene_install_319(void)
{
    find_fn orig = NULL;
    entry_fn entry = NULL;
    int sites = 0, entry_sites = 0, i;
    read_config();
    if (!g_map[0])
        return 0;
    _snprintf(g_map_path, sizeof g_map_path - 1, "maps/mp/%s.d3dbsp", g_map);
    for (i = 0; i < (int)(sizeof g_entry_sites / sizeof g_entry_sites[0]); i++)
        entry_sites += patch_call(g_entry_sites[i], VA_FIND_ENTRY, (void *)find_entry_hook, (void **)&entry) != 0;
    g_orig_entry = entry;
    if (entry_sites != (int)(sizeof g_entry_sites / sizeof g_entry_sites[0]))
        return 0; /* without the name fallback the viewer cannot find its world: leave the zone list alone */
    sites += patch_call(VA_UI_ZONE_SITE, VA_LOAD_XASSETS, (void *)ui_zone_load_hook, (void **)&g_orig_load) != 0;
    sites += patch_call(VA_CM_SITE1, VA_FIND_HEADER, (void *)clipmap_lookup_hook, (void **)&orig) != 0;
    sites += patch_call(VA_CM_SITE2, VA_FIND_HEADER, (void *)clipmap_lookup_hook, (void **)&orig) != 0;
    g_orig_find = orig;
    if (sites == 3 && g_use_vision)
        g_vision_patched = patch_viewer_vision();
    return sites;
}

void menu_scene_report(int sites)
{
    if (!g_map[0])
        return;
    if (sites != 3)
        out("r1-mod: menu_scene %s: %d of 3 call sites recognised, the menu keeps its own scene\n", g_map, sites);
    else
        out("r1-mod: menu_scene %s: zone appended to the ui_mp load list (%ld load%s so far), spot %s, vision %s\n",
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

static void spot_changed(void)
{
    if (g_viewer_me && *(volatile int *)A(EA319_CONNSTATE) == 0)
        rewrite_viewer_ents(g_viewer_me, 1);
    else {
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
    if (*(volatile int *)A(EA319_CONNSTATE) != 9)
        out("cx_menuscene_here: not in a match; the values below are probably stale\n");
    dvar = ((void *(__cdecl *)(const char *))A(EA319_DVAR_FIND))("mapname");
    if (dvar)
        map = *(const char **)((char *)dvar + 0x0C);
    set_pos(pos, yaw);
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
static void cmd_save(void)
{
    char ini[MAX_PATH];
    float pos[3], yaw;
    /* in a match without cx_menuscene_here first, saving means "here": the map and spot you are on */
    if (*(volatile int *)A(EA319_CONNSTATE) == 9 && !g_save_map[0])
        cmd_here();
    if (!g_pos[0]) {
        if (!current_spot(pos, &yaw)) {
            out("cx_menuscene_save: no spot to save\n");
            return;
        }
        set_pos(pos, yaw);
    }
    _snprintf(ini, sizeof ini, "%sr1-mod.ini", g_dir);
    WritePrivateProfileStringA("r1-mod", "menu_scene", g_save_map[0] ? g_save_map : g_map, ini);
    WritePrivateProfileStringA("r1-mod", "menu_scene_pos", g_pos, ini);
    out("cx_menuscene_save: menu_scene=%s menu_scene_pos=%s written to %s\n", g_save_map[0] ? g_save_map : g_map,
        g_pos, ini);
}

void menu_scene_register(void)
{
    command_add("cx_menuscene", cmd_cx_menuscene);
    command_add("cx_menuscene_here", cmd_here);
    command_add("cx_menuscene_spot", cmd_spot);
    command_add("cx_menuscene_pos", cmd_pos);
    command_add("cx_menuscene_nudge", cmd_nudge);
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
        out("r1-mod: menu_scene %s: no %s, no ambient effects\n", g_map, !createfx ? "createfx list" : "fx script");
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
    out("r1-mod: menu_scene %s: %d ambient effects (%d without a loaded effect)\n", g_map, g_fx_count, missing);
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
void menu_scene_frame(void)
{
    uintptr_t cg;
    int now, i, started = 0;
    if (!g_use_fx || !g_map[0] || *(volatile int *)A(EA319_CONNSTATE) != 0)
        return;
    __try {
        cg = ((volatile unsigned *)A(VA_CG_TABLE))[*(volatile unsigned *)A(VA_CG_KEY)] ^ CG_XOR;
        now = *(volatile int *)(cg + CG_TIME);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return;
    }
    if (g_fx_pending) {
        if (++g_fx_wait < 30) /* let the viewer's world and FX system settle */
            return;
        InterlockedExchange(&g_fx_pending, 0);
        load_fx_list();
        for (i = 0; i < g_fx_count; i++) {
            struct fx_ent *f = &g_fx[i];
            int start = now + (int)(f->delay * 1000.0f);
            if (f->loop) {
                start = now;
                f->next_msec = now + (int)((f->delay > 0.05f ? f->delay : 1.0f) * 1000.0f);
            }
            started += play_fx(f->def, f->origin, (const float(*)[3])f->axis, start) != NULL;
        }
        if (g_fx_count)
            out("r1-mod: menu_scene %s: %d of %d effects started\n", g_map, started, g_fx_count);
        return;
    }
    for (i = 0; i < g_fx_count; i++) {
        struct fx_ent *f = &g_fx[i];
        if (!f->loop || now - f->next_msec < 0)
            continue;
        play_fx(f->def, f->origin, (const float(*)[3])f->axis, now);
        f->next_msec = now + (int)((f->delay > 0.05f ? f->delay : 1.0f) * 1000.0f);
    }
}
