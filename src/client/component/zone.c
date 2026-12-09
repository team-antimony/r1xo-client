/* ---- cx_zone: load a fastfile by name and look into the asset table, 3.19 only ----
 * For trying zones built outside the game (Atlas' --buildzone, map ports): the zone is read the way the game reads
 * its own, <game>\client_shipRetail\<language>\<name>.ff, through DB_LoadXAssets 0x49E160 with alloc flags 16, the
 * menu backdrop's (menu_scene.c), so it is freed again before a match starts and with the next frontend list.
 *   cx_zone load <name>       queue the zone (asynchronous, like every zone the frontend loads)
 *   cx_zone loaded <name>     whether a zone of that name is loaded (0x49F180)
 *   cx_zone raw <name>        whether a raw file of that name is in the asset table, and its sizes
 *   cx_zone asset <type> <name>  the same for any asset type (5 material, 27 localize, 36 rawfile, ...)
 * The lookups never wait for a load (DB_XAssetExists 0x49CDA0, as emoji.c uses it). */
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"

#define A319_LOAD_XASSETS  0x49E160u /* cdecl (XZoneInfo *list, int count, int sync) */
#define A319_ZONE_LOADED   0x49F180u /* cdecl bool (const char *zone) */
#define A319_XASSET_EXISTS 0x49CDA0u /* cdecl BOOL (int type, const char *name), no waiting */
#define A319_FIND_ASSET    0x49CF30u /* cdecl void *(type, name, wait) */
#define ZONE_FLAGS         16
#define ASSET_RAWFILE      36

struct zone_info {
    const char *name;
    int alloc_flags;
    int free_flags;
};

static char g_names[8][64]; /* the list entry's name must outlive the asynchronous load */
static int g_next;

static int asset_exists(int type, const char *name)
{
    __try {
        return ((int(__cdecl *)(int, const char *))A(A319_XASSET_EXISTS))(type, name) != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

static void __cdecl cmd_cx_zone(void)
{
    const char *what = Cmd_Argc() >= 2 ? Cmd_Argv(1) : "";
    if (!g_engine || g_engine->build != BUILD_RETAIL_319) {
        out("cx_zone: 3.19 only\n");
        return;
    }
    if (!strcmp(what, "load") && Cmd_Argc() >= 3) {
        struct zone_info zi;
        char *name = g_names[g_next++ & 7];
        strncpy(name, Cmd_Argv(2), 63);
        name[63] = 0;
        zi.name = name;
        zi.alloc_flags = ZONE_FLAGS;
        zi.free_flags = 0;
        __try {
            ((int(__cdecl *)(struct zone_info *, int, int))A(A319_LOAD_XASSETS))(&zi, 1, 0);
            out("cx_zone: %s queued (alloc flags %d; freed before a match)\n", name, ZONE_FLAGS);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            out("cx_zone: loading %s faulted\n", name);
        }
        return;
    }
    if (!strcmp(what, "loaded") && Cmd_Argc() >= 3) {
        int loaded = -1;
        __try {
            loaded = ((int(__cdecl *)(const char *))A(A319_ZONE_LOADED))(Cmd_Argv(2)) & 0xFF;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        out("cx_zone: %s %s\n", Cmd_Argv(2), loaded > 0 ? "is loaded" : loaded == 0 ? "is not loaded" : "(lookup faulted)");
        return;
    }
    if ((!strcmp(what, "raw") && Cmd_Argc() >= 3) || (!strcmp(what, "asset") && Cmd_Argc() >= 4)) {
        int type = !strcmp(what, "raw") ? ASSET_RAWFILE : atoi(Cmd_Argv(2));
        const char *name = Cmd_Argv(!strcmp(what, "raw") ? 2 : 3);
        int found = asset_exists(type, name);
        if (found > 0 && type == ASSET_RAWFILE) {
            const int *raw = NULL;
            __try {
                raw = ((const int *(__cdecl *)(int, const char *, int))A(A319_FIND_ASSET))(type, name, 0);
                if (raw)
                    out("cx_zone: raw file %s is loaded (compressed %d, length %d)\n", name, raw[1], raw[2]);
                else
                    out("cx_zone: raw file %s exists but has no header\n", name);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                out("cx_zone: raw file %s exists (header unreadable)\n", name);
            }
            return;
        }
        out("cx_zone: %s %d %s %s\n", what, type, name, found > 0 ? "is loaded" : found == 0 ? "is not loaded" : "(lookup faulted)");
        return;
    }
    if (!strcmp(what, "status")) {
        unsigned pending, loaded, qa, qb, done, gate;
        __try {
            pending = *(const unsigned *)A(EA319_ZONE_PENDING);
            loaded  = *(const unsigned *)A(EA319_ZONE_LOADED);
            qa      = *(const unsigned *)A(EA319_RES_QUEUE_A);
            qb      = *(const unsigned *)A(EA319_RES_QUEUE_B);
            done    = *(const unsigned *)A(EA319_ZONE_EVENT_DONE);
            gate    = *(const unsigned *)A(EA319_ZONE_EVENT_GATE);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            out("cx_zone status: read faulted (0x%08X)\n", GetExceptionCode());
            return;
        }
        out("cx_zone status: pending=%u loaded=%u/%d queueA=%u/%d queueB=%u/%d events done=%08X gate=%08X\n",
            pending, loaded, EA319_ZONE_LIMIT, qa, EA319_RES_QUEUE_LIMIT, qb, EA319_RES_QUEUE_LIMIT, done, gate);
        return;
    }
    if (!strcmp(what, "pools")) {
        int i;
        int show_all = Cmd_Argc() >= 3 && !_stricmp(Cmd_Argv(2), "all");
        out("cx_zone pools (3.19.26.22, %d asset types%s):\n", EA319_ASSET_TYPE_COUNT,
            show_all ? ", all" : ", non-zero");
        __try {
            const unsigned *sizes = (const unsigned *)A(EA319_POOL_SIZE);
            const void *const *pools = (const void *const *)A(EA319_XASSET_POOL);
            const char *const *names = (const char *const *)A(EA319_ASSET_NAMES);
            for (i = 0; i < EA319_ASSET_TYPE_COUNT; ++i) {
                unsigned limit = sizes[i];
                const void *pool = pools[i];
                const char *nm = names[i] ? names[i] : "?";
                unsigned free_cnt = 0, used = 0;
                double pct = 0.0;
                if (limit == 0 && !show_all)
                    continue;
                if (pool && limit > 0) {
                    const void *node = *(const void *const *)pool;
                    while (node && free_cnt < limit) {
                        node = *(const void *const *)node;
                        ++free_cnt;
                    }
                    used = limit - free_cnt;
                    pct = (100.0 * (double)used) / (double)limit;
                }
                if (!show_all && used == 0)
                    continue;
                out("  [%2d] %-20s %5u / %5u  (%5.1f%%)  free=%u\n",
                    i, nm, used, limit, pct, limit > used ? limit - used : 0u);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            out("cx_zone pools: read faulted (0x%08X)\n", GetExceptionCode());
        }
        return;
    }
    /* debugging: cx_zone peek <hex address> [dwords]   cx_zone scanf <x> <y> <z>  (addresses of three adjacent floats) */
    if (!strcmp(what, "peek") && Cmd_Argc() >= 3) {
        const unsigned *p = (const unsigned *)(uintptr_t)strtoul(Cmd_Argv(2), NULL, 16);
        int n = Cmd_Argc() >= 4 ? atoi(Cmd_Argv(3)) : 8, i;
        char line[512];
        __try {
            for (i = 0; i < n; i += 8) {
                int k, len = _snprintf(line, sizeof line, "%08X:", (unsigned)(uintptr_t)(p + i));
                for (k = 0; k < 8 && i + k < n; k++)
                    len += _snprintf(line + len, sizeof line - len, " %08X", p[i + k]);
                out("%s\n", line);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            out("cx_zone peek: unreadable\n");
        }
        return;
    }
    if (!strcmp(what, "scanf") && Cmd_Argc() >= 5) {
        float want[3] = {(float)atof(Cmd_Argv(2)), (float)atof(Cmd_Argv(3)), (float)atof(Cmd_Argv(4))};
        unsigned char *a = (unsigned char *)0x10000;
        MEMORY_BASIC_INFORMATION mbi;
        int found = 0;
        while (a < (unsigned char *)0x7FFE0000 && found < 40 && VirtualQuery(a, &mbi, sizeof mbi)) {
            if (mbi.State == MEM_COMMIT && !(mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) && mbi.RegionSize > 12) {
                unsigned char *s = (unsigned char *)mbi.BaseAddress, *e = s + mbi.RegionSize - 12;
                for (; s < e; s += 4)
                    if (!memcmp(s, want, 12)) {
                        out("cx_zone scanf: %08X\n", (unsigned)(uintptr_t)s);
                        found++;
                    }
            }
            a = (unsigned char *)mbi.BaseAddress + mbi.RegionSize;
        }
        out("cx_zone scanf: %d hit(s)\n", found);
        return;
    }
    out("usage: cx_zone status | pools [all] | load <name> | loaded <name> | raw <name> | asset <type> <name>\n");
}

void zone_register(void)
{
    if (g_engine && g_engine->build == BUILD_RETAIL_319)
        command_add("cx_zone", cmd_cx_zone);
}
