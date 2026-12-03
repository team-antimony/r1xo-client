/* ---- GSC mods on the local server ----
 * GSC runs only on the native server, which compiles every script from the first of its source roots that has the
 * file: codol_scriptMods (the mod folders, below), then codol_scriptNativeOverlay, codol_scriptOverlay and
 * codol_scriptPath (codol_script_source.c). A mod is a folder of GSC under [r1-mod] mods_dir (default <dll dir>\mods),
 * laid out like the script set it replaces (a mod holding maps\mp\gametypes\war.gsc replaces Team Deathmatch).
 *
 * A server with script mods (codol_scriptMods, codoMP_319 and r1-server since 2026-11-21) layers them: cx_mod puts the
 * folders of the chosen mods, first one first, into codol_scriptMods and their init scripts into codol_scriptModInit,
 * and the native overlay, the user overlay and r1-server's own scripts stay beneath. Optional mods\<name>\mod.ini:
 *   [mod]
 *   init=maps/mp/gametypes/_azza      script started after r1-server's own start scripts (init() or path::function)
 *   requires=r1dbg other              mods this one needs: loaded with it, after it in the search order
 *   uses=ternary replacefunc          script features the mod uses; refused when the server's codol_scriptDialect lacks one
 * An older server binary has only the native overlay: cx_mod then replaces that one root with the mod's folder (one mod,
 * no init scripts: a mod that has them is refused) and remembers the old overlay in r1-mod.ini (mod_base_overlay).
 *
 * Before it touches the server, cx_mod asks the server whether it can see each folder (codol_scriptmodcheck), so a mod
 * that is only on this PC's disk never reaches a restart. It then sets the dvars, restarts the map (SV_LoadLevel
 * recompiles every script) and reads back what the server loaded (codol_scriptModsLoaded). A script that does not compile
 * stops the server's level load and the server stops answering (there is no recovery in that process). The QA client does not follow a reload: the
 * server sends it the new gamestate and it drops back to the lobby (seen 2026-11-03), so in a match cx_mod disconnects
 * first and rejoins with cx_match once the server has a new sv_serverid.
 * Optional mods\<name>\mod.cfg: server commands sent before the restart. mods\<name>\client_off.cfg: client console
 * lines run when that mod goes away, whether the GSC part (cx_mod) or the client files (cx_clientmod, r1_clientMod)
 * were unloaded (client dvars set with setClientDvar stay set otherwise). A mod folder that also holds client files
 * (images, models, sound, ui, zone) is loaded on the client too: cx_mod <name> runs cx_clientmod <name>.
 *
 * cx_mod                  list the mods and show which ones the server runs
 * cx_mod <name>           run that mod (and what it requires) alone
 * cx_mod add <name>       add a mod in front of the running ones
 * cx_mod remove <name>    take one out
 * cx_mod off              back to the server's own scripts */
#include "std_include.h"
#include <ctype.h>
#include "game/game.h"
#include "component/components.h"
#include "cfgpath.h"

#define VA_CONNSTATE    0x1A2E7ECu  /* QA g_connState: 0 lobby, 1..8 connecting and loading, 9 in a match (0x4FA590) */
#define VA319_CONNSTATE 0x76446B0u  /* 3.19: 0 lobby, 10 in a match */
#define MAX_CHAIN       8
#define SEP             "|"         /* between mod folders in codol_scriptMods ('|' is not valid in a Windows path) */

static volatile LONG g_mod_busy;

static int is_319(void)
{
    return g_engine && g_engine->build == BUILD_RETAIL_319;
}

static int conn_state(void)
{
    __try {
        return *(volatile int *)A(is_319() ? VA319_CONNSTATE : VA_CONNSTATE);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

static void ini_path(char *path, size_t n)
{
    _snprintf(path, n, "%sr1-mod.ini", g_dir);
    path[n - 1] = 0;
}

static void mods_dir(char *dir, size_t n)
{
    char ini[MAX_PATH], def[MAX_PATH];
    size_t len;
    ini_path(ini, sizeof ini);
    _snprintf(def, sizeof def, "%smods", g_dir);
    def[sizeof def - 1] = 0;
    GetPrivateProfileStringA("r1-mod", "mods_dir", def, dir, (DWORD)n, ini);
    cfgpath_resolve(g_dir, dir, n);
    len = strlen(dir);
    while (len && (dir[len - 1] == '\\' || dir[len - 1] == '/'))
        dir[--len] = 0;
}

/* value of a dvar from the server's reply: `"name" is: "value^7" default: ...`. 0 when the server did not answer or has
 * no such dvar (an unknown name prints no `is:`) */
static int server_dvar_ex(const char *name, char *value, size_t n, int *answered)
{
    char reply[2048];
    const char *start, *end;
    size_t len;
    if (!rcon_exec(name, reply, sizeof reply)) {
        if (answered)
            *answered = 0;
        return 0;
    }
    if (answered)
        *answered = 1;
    start = strstr(reply, "is:");
    if (!start)
        return 0;
    start += 3;
    while (*start == ' ')
        start++;
    if (*start != '"')
        return 0;
    start++;
    end = strchr(start, '"');
    if (!end)
        return 0;
    len = (size_t)(end - start);
    if (len >= 2 && start[len - 2] == '^' && start[len - 1] == '7')
        len -= 2;
    if (len >= n)
        len = n - 1;
    memcpy(value, start, len);
    value[len] = 0;
    return 1;
}

static int server_dvar(const char *name, char *value, size_t n)
{
    return server_dvar_ex(name, value, n, NULL);
}

/* "<command>" -> the server's whole reply; 0 when it did not answer */
static int server_cmd(const char *line, char *reply, size_t n)
{
    return rcon_exec(line, reply, n);
}

/* set a server dvar; an empty value is a reset to the default (""), because over rcon an empty `set` loses its quotes */
static int server_set(const char *name, const char *value)
{
    char line[2 * MAX_PATH + 64], reply[512];
    if (value[0])
        _snprintf(line, sizeof line, "set %s \"%s\"", name, value);
    else
        _snprintf(line, sizeof line, "reset %s", name);
    line[sizeof line - 1] = 0;
    return rcon_exec(line, reply, sizeof reply);
}

static int is_mod_folder(const char *path)
{
    char maps[MAX_PATH];
    DWORD attr;
    _snprintf(maps, sizeof maps, "%s\\maps", path);
    maps[sizeof maps - 1] = 0;
    attr = GetFileAttributesA(maps);
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
}

static int is_dir(const char *path)
{
    DWORD attr = GetFileAttributesA(path);
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
}

/* a mod name is one folder name, as for cx_clientmod */
static int valid_mod_name(const char *name)
{
    const char *p;
    if (!*name || strlen(name) >= 64)
        return 0;
    for (p = name; *p; p++)
        if (!isalnum((unsigned char)*p) && *p != '_' && *p != '-')
            return 0;
    return 1;
}

/* the mod folder an overlay path names, or NULL when it is not under mods_dir */
static const char *mod_of_overlay(const char *overlay, const char *dir)
{
    size_t len = strlen(dir);
    if (!len || _strnicmp(overlay, dir, len) || (overlay[len] != '\\' && overlay[len] != '/') || !overlay[len + 1])
        return NULL;
    return overlay + len + 1;
}

/* <mod folder>\<file>: one command per line, // comments; to the server over rcon (mod.cfg) or to the client's
 * command buffer (client_off.cfg) */
static void run_mod_cfg(const char *path, const char *file, int on_server)
{
    char cfg[MAX_PATH], line[1024];
    FILE *f;
    _snprintf(cfg, sizeof cfg, "%s\\%s", path, file);
    cfg[sizeof cfg - 1] = 0;
    f = fopen(cfg, "r");
    if (!f)
        return;
    while (fgets(line, sizeof line - 1, f)) { /* room for the "\n" a client line gets */
        char *p = line, reply[512];
        size_t len;
        while (*p == ' ' || *p == '\t')
            p++;
        len = strlen(p);
        while (len && (p[len - 1] == '\n' || p[len - 1] == '\r' || p[len - 1] == ' '))
            p[--len] = 0;
        if (!*p || !strncmp(p, "//", 2))
            continue;
        if (!on_server) {
            strcat(p, "\n");
            Cbuf_AddText(p);
        } else if (rcon_exec(p, reply, sizeof reply)) {
            out("cx_mod: %s\n", p);
        }
    }
    fclose(f);
}

void mod_client_off(const char *folder)
{
    run_mod_cfg(folder, "client_off.cfg", 0);
}

/* ---- mod.ini ---- */
struct manifest {
    char init[160];     /* script started by the server: "path" or "path::function" */
    char requires[256]; /* mod names, separated by spaces or commas */
    char uses[128];     /* script features the mod needs */
};

static void read_manifest(const char *folder, struct manifest *m)
{
    char ini[MAX_PATH], *p;
    _snprintf(ini, sizeof ini, "%s\\mod.ini", folder);
    ini[sizeof ini - 1] = 0;
    GetPrivateProfileStringA("mod", "init", "", m->init, sizeof m->init, ini);
    GetPrivateProfileStringA("mod", "requires", "", m->requires, sizeof m->requires, ini);
    GetPrivateProfileStringA("mod", "uses", "", m->uses, sizeof m->uses, ini);
    /* the init goes into a quoted rcon argument and is split on spaces by the server: one word, no quotes */
    for (p = m->init; *p; p++)
        if (*p == ' ' || *p == '"' || *p == ';' || *p == '\\')
            *p = '/';
}

/* ---- the chain of running mods (names under mods_dir), first = searched first ---- */
struct chain {
    char name[MAX_CHAIN][64];
    int n;
};

static int chain_find(const struct chain *c, const char *name)
{
    int i;
    for (i = 0; i < c->n; i++)
        if (!_stricmp(c->name[i], name))
            return i;
    return -1;
}

static void chain_remove(struct chain *c, const char *name)
{
    int i = chain_find(c, name);
    if (i < 0)
        return;
    for (; i + 1 < c->n; i++)
        memcpy(c->name[i], c->name[i + 1], sizeof c->name[i]);
    c->n--;
}

static int chain_push_back(struct chain *c, const char *name)
{
    if (c->n >= MAX_CHAIN)
        return 0;
    _snprintf(c->name[c->n], sizeof c->name[0], "%s", name);
    c->name[c->n][sizeof c->name[0] - 1] = 0;
    c->n++;
    return 1;
}

static int chain_push_front(struct chain *c, const char *name)
{
    int i;
    if (c->n >= MAX_CHAIN)
        return 0;
    for (i = c->n; i > 0; i--)
        memcpy(c->name[i], c->name[i - 1], sizeof c->name[i]);
    c->n++;
    _snprintf(c->name[0], sizeof c->name[0], "%s", name);
    c->name[0][sizeof c->name[0] - 1] = 0;
    return 1;
}

/* the mods of `list` (codol_scriptMods) that sit under mods_dir */
static void chain_from_list(struct chain *c, const char *list, const char *dir)
{
    char copy[1024], *tok;
    c->n = 0;
    _snprintf(copy, sizeof copy, "%s", list);
    copy[sizeof copy - 1] = 0;
    for (tok = strtok(copy, SEP); tok; tok = strtok(NULL, SEP)) {
        const char *name;
        while (*tok == ' ')
            tok++;
        name = mod_of_overlay(tok, dir);
        if (name && valid_mod_name(name))
            chain_push_back(c, name);
    }
}

/* push the mods `name` requires behind the chain, recursively; 0 with a message when one is missing */
static int add_requires(const char *dir, const char *name, struct chain *c, int depth)
{
    char path[MAX_PATH], text[256], req[MAX_CHAIN][64];
    const char *p;
    struct manifest m;
    int n = 0, i;
    if (depth > 6) {
        out("cx_mod: mod.ini requires nest too deep at %s\n", name);
        return 0;
    }
    _snprintf(path, sizeof path, "%s\\%s", dir, name);
    path[sizeof path - 1] = 0;
    read_manifest(path, &m);
    /* the words of requires, copied out first: the recursion below must not share a tokenizer */
    _snprintf(text, sizeof text, "%s", m.requires);
    text[sizeof text - 1] = 0;
    for (p = text; *p && n < MAX_CHAIN;) {
        size_t len = 0;
        while (*p == ' ' || *p == ',')
            p++;
        while (p[len] && p[len] != ' ' && p[len] != ',')
            len++;
        if (!len)
            break;
        if (len >= sizeof req[0])
            len = sizeof req[0] - 1;
        memcpy(req[n], p, len);
        req[n][len] = 0;
        n++;
        p += len;
        while (*p && *p != ' ' && *p != ',')
            p++;
    }
    for (i = 0; i < n; i++) {
        _snprintf(path, sizeof path, "%s\\%s", dir, req[i]);
        path[sizeof path - 1] = 0;
        if (!valid_mod_name(req[i]) || !is_mod_folder(path)) {
            out("cx_mod: %s requires \"%s\", which is not a mod in %s\n", name, req[i], dir);
            return 0;
        }
        if (chain_find(c, req[i]) >= 0)
            continue;
        if (!chain_push_back(c, req[i])) {
            out("cx_mod: more than %d mods\n", MAX_CHAIN);
            return 0;
        }
        if (!add_requires(dir, req[i], c, depth + 1))
            return 0;
    }
    return 1;
}

/* "a b c" features in `uses`: all must be in the server's dialect */
static int uses_ok(const char *dir, const struct chain *c, const char *dialect, char *missing, size_t n)
{
    int i;
    char pad[200];
    _snprintf(pad, sizeof pad, " %s ", dialect);
    pad[sizeof pad - 1] = 0;
    for (i = 0; i < c->n; i++) {
        char path[MAX_PATH];
        const char *p;
        struct manifest m;
        _snprintf(path, sizeof path, "%s\\%s", dir, c->name[i]);
        path[sizeof path - 1] = 0;
        read_manifest(path, &m);
        for (p = m.uses; *p;) {
            char word[96], tok[64];
            size_t len = 0;
            while (*p == ' ' || *p == ',')
                p++;
            while (p[len] && p[len] != ' ' && p[len] != ',')
                len++;
            if (!len)
                break;
            if (len >= sizeof tok)
                len = sizeof tok - 1;
            memcpy(tok, p, len);
            tok[len] = 0;
            p += len;
            while (*p && *p != ' ' && *p != ',')
                p++;
            _snprintf(word, sizeof word, " %s ", tok);
            word[sizeof word - 1] = 0;
            if (!strstr(pad, word)) {
                _snprintf(missing, n, "%s needs \"%s\"", c->name[i], tok);
                missing[n - 1] = 0;
                return 0;
            }
        }
    }
    return 1;
}

/* does the mod folder hold client files too (then cx_mod loads it on the client as well) */
static int has_client_files(const char *folder)
{
    static const char *const subs[] = {"images", "models", "sound", "ui", "zone"};
    char path[MAX_PATH];
    size_t i;
    for (i = 0; i < sizeof subs / sizeof subs[0]; i++) {
        _snprintf(path, sizeof path, "%s\\%s", folder, subs[i]);
        path[sizeof path - 1] = 0;
        if (is_dir(path))
            return 1;
    }
    return 0;
}

/* what the server runs: its mod dvars, or in the legacy mode its native overlay */
struct server_state {
    char mods[1024];     /* codol_scriptMods */
    char overlay[MAX_PATH]; /* codol_scriptNativeOverlay (legacy: the mod's folder) */
    char dialect[160];
    int layered;         /* 1: the server has codol_scriptMods */
};

static int query_server(struct server_state *st)
{
    int answered = 0, tries;
    st->mods[0] = st->overlay[0] = st->dialect[0] = 0;
    /* a server that answers but has no codol_scriptMods is an older binary; one that does not answer (it may be loading a
     * map) is not, so ask again before falling back to the one-slot mode */
    for (tries = 0; tries < 3 && !answered; tries++)
        st->layered = server_dvar_ex("codol_scriptMods", st->mods, sizeof st->mods, &answered);
    if (!answered)
        return 0;
    if (st->layered) {
        server_dvar("codol_scriptDialect", st->dialect, sizeof st->dialect);
        return 1;
    }
    return server_dvar("codol_scriptNativeOverlay", st->overlay, sizeof st->overlay);
}

static void list_mods(const char *dir, const struct server_state *st)
{
    char pattern[MAX_PATH], path[MAX_PATH];
    struct chain run;
    const char *legacy = NULL;
    WIN32_FIND_DATAA fd;
    HANDLE h;
    int count = 0;
    run.n = 0;
    if (st->layered)
        chain_from_list(&run, st->mods, dir);
    else
        legacy = mod_of_overlay(st->overlay, dir);
    _snprintf(pattern, sizeof pattern, "%s\\*", dir);
    pattern[sizeof pattern - 1] = 0;
    h = FindFirstFileA(pattern, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            struct manifest m;
            int i;
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == '.')
                continue;
            _snprintf(path, sizeof path, "%s\\%s", dir, fd.cFileName);
            path[sizeof path - 1] = 0;
            if (!is_mod_folder(path))
                continue;
            read_manifest(path, &m);
            i = chain_find(&run, fd.cFileName);
            out("  %-22s%s%s%s%s\n", fd.cFileName,
                i >= 0 ? "(running)" : (legacy && !_stricmp(legacy, fd.cFileName) ? "(running)" : ""),
                m.requires[0] ? "  requires " : "", m.requires[0] ? m.requires : "",
                has_client_files(path) ? "  + client files" : "");
            count++;
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    if (!count)
        out("cx_mod: no mods in %s (a mod is a folder with a maps\\ subfolder of GSC)\n", dir);
    if (!st->layered && !legacy)
        out("cx_mod: the server runs its own scripts\n");
    if (st->layered && !run.n)
        out("cx_mod: the server runs its own scripts (it layers mods: cx_mod add <name> stacks them)\n");
    if (!st->layered)
        out("cx_mod: this server binary has no codol_scriptMods: one mod at a time, and no mod.ini init scripts\n");
}

/* the server answered `ok` to codol_scriptmodcheck for this folder */
static int server_sees(const char *folder)
{
    char line[MAX_PATH + 40], reply[512];
    _snprintf(line, sizeof line, "codol_scriptmodcheck %s", folder);
    line[sizeof line - 1] = 0;
    if (!server_cmd(line, reply, sizeof reply))
        return -1;
    return strstr(reply, " ok") != NULL && !strstr(reply, " missing");
}

static void join_roots(char *dst, size_t n, const char *dir, const struct chain *c)
{
    int i;
    dst[0] = 0;
    for (i = 0; i < c->n; i++) {
        size_t len = strlen(dst);
        _snprintf(dst + len, n - len - 1, "%s%s\\%s", i ? SEP : "", dir, c->name[i]);
        dst[n - 1] = 0;
    }
}

/* init scripts, the last (least important, a dependency) mod's first so that what a mod builds on is set up before it */
static void join_inits(char *dst, size_t n, const char *dir, const struct chain *c)
{
    int i;
    dst[0] = 0;
    for (i = c->n - 1; i >= 0; i--) {
        char path[MAX_PATH];
        struct manifest m;
        size_t len = strlen(dst);
        _snprintf(path, sizeof path, "%s\\%s", dir, c->name[i]);
        path[sizeof path - 1] = 0;
        read_manifest(path, &m);
        if (!m.init[0])
            continue;
        _snprintf(dst + len, n - len - 1, "%s%s", len ? " " : "", m.init);
        dst[n - 1] = 0;
    }
}

struct job {
    char verb[16];  /* "", "add", "remove", "off" or "set" */
    char name[64];
};

/* wait for the server to answer with another sv_serverid than `id`; ms elapsed or -1 */
static int wait_new_level(const char *id, int limit_ms)
{
    char new_id[64];
    int waited;
    for (waited = 0; waited < limit_ms; waited += 1000) {
        Sleep(1000);
        if (server_dvar("sv_serverid", new_id, sizeof new_id) && strcmp(new_id, id))
            return waited;
    }
    return -1;
}

static DWORD WINAPI mod_thread(LPVOID param)
{
    struct job *job = (struct job *)param;
    char dir[MAX_PATH], ini[MAX_PATH], path[MAX_PATH], line[MAX_PATH + 64], reply[512], id[64], msg[256];
    char roots[1024], inits[1024], target_note[160], want_client[64], addr[128];
    struct server_state st;
    struct chain cur, next;
    int i, rejoin, restarted, is_local, default_pw, client_changed = 0;

    mods_dir(dir, sizeof dir);
    ini_path(ini, sizeof ini);
    want_client[0] = 0;
    cur.n = next.n = 0;
    is_local = default_pw = 0;
    if (!query_server(&st)) {
        if (!job->verb[0]) {
            out("cx_mod: the server did not answer over rcon (see cx_rcon); mods in %s:\n", dir);
            st.layered = 0;
            st.overlay[0] = 0;
            list_mods(dir, &st);
        } else {
            out("cx_mod: the server did not answer over rcon (see cx_rcon)\n");
        }
        goto done;
    }
    if (!job->verb[0]) {
        list_mods(dir, &st);
        goto done;
    }

    /* -------- legacy server: the native overlay is the one slot -------- */
    if (!st.layered) {
        const char *active = mod_of_overlay(st.overlay, dir);
        char base[MAX_PATH];
        struct manifest m;
        if (!strcmp(job->verb, "add") || !strcmp(job->verb, "remove")) {
            out("cx_mod: this server binary layers no mods (no codol_scriptMods); restart it on a newer build, or use cx_mod <name>\n");
            goto done;
        }
        /* remember the server's own overlay the first time it is replaced */
        if (!active)
            WritePrivateProfileStringA("r1-mod", "mod_base_overlay", st.overlay, ini);
        if (!strcmp(job->verb, "off")) {
            GetPrivateProfileStringA("r1-mod", "mod_base_overlay", "", base, sizeof base, ini);
            if (!base[0] && !server_dvar("codol_scriptOverlay", base, sizeof base)) {
                out("cx_mod: no mod_base_overlay in r1-mod.ini and no codol_scriptOverlay to fall back on\n");
                goto done;
            }
            if (!active && !_stricmp(st.overlay, base)) {
                out("cx_mod: no mod is loaded\n");
                goto done;
            }
        } else {
            _snprintf(base, sizeof base, "%s\\%s", dir, job->name);
            base[sizeof base - 1] = 0;
            if (!valid_mod_name(job->name) || !is_mod_folder(base)) {
                out("cx_mod: no mod \"%s\" in %s\n", job->name, dir);
                goto done;
            }
            read_manifest(base, &m);
            if (m.init[0] || m.requires[0]) {
                out("cx_mod: %s has an init script or requires other mods, which this server binary (no codol_scriptMods) "
                    "cannot start; restart the server on a build that has it\n", job->name);
                goto done;
            }
            run_mod_cfg(base, "mod.cfg", 1);
        }
        /* leaving a mod (off, or for another one): undo what it set on this client */
        if (active && _stricmp(active, job->name)) {
            _snprintf(line, sizeof line, "%s\\%s", dir, active);
            line[sizeof line - 1] = 0;
            run_mod_cfg(line, "client_off.cfg", 0);
        }
        if (strchr(base, ' '))
            out("cx_mod: warning: \"%s\" has a space, which rcon may split\n", base);
        if (!server_set("codol_scriptNativeOverlay", base) ||
            !server_dvar("codol_scriptNativeOverlay", st.overlay, sizeof st.overlay) || _stricmp(st.overlay, base)) {
            out("cx_mod: the server kept \"%s\"; not restarting\n", st.overlay);
            goto done;
        }
        if (strcmp(job->verb, "off"))
            _snprintf(want_client, sizeof want_client, "%s", job->name);
        _snprintf(target_note, sizeof target_note, "%s", strcmp(job->verb, "off") ? job->name : "server scripts");
        if (active)
            chain_push_back(&cur, active); /* the client part of the mod that is leaving goes too */
        goto restart;
    }

    /* -------- layered server -------- */
    chain_from_list(&cur, st.mods, dir);
    next = cur;
    if (!strcmp(job->verb, "off")) {
        next.n = 0;
        if (!cur.n) {
            out("cx_mod: no mod is loaded\n");
            goto done;
        }
    } else {
        _snprintf(path, sizeof path, "%s\\%s", dir, job->name);
        path[sizeof path - 1] = 0;
        if (!valid_mod_name(job->name) || !is_mod_folder(path)) {
            out("cx_mod: no mod \"%s\" in %s\n", job->name, dir);
            goto done;
        }
        if (!strcmp(job->verb, "remove")) {
            if (chain_find(&next, job->name) < 0) {
                out("cx_mod: %s is not running\n", job->name);
                goto done;
            }
            chain_remove(&next, job->name);
        } else {
            if (!strcmp(job->verb, "set"))
                next.n = 0;
            chain_remove(&next, job->name);
            chain_push_front(&next, job->name);
            if (!add_requires(dir, job->name, &next, 0))
                goto done;
        }
        if (!uses_ok(dir, &next, st.dialect, msg, sizeof msg)) {
            out("cx_mod: the server's script compiler lacks a feature: %s (server dialect: %s)\n", msg,
                st.dialect[0] ? st.dialect : "unknown");
            goto done;
        }
    }
    /* the server must see every folder before anything is changed */
    for (i = 0; i < next.n; i++) {
        int seen;
        _snprintf(path, sizeof path, "%s\\%s", dir, next.name[i]);
        path[sizeof path - 1] = 0;
        seen = server_sees(path);
        if (seen < 0) {
            out("cx_mod: the server did not answer over rcon (see cx_rcon)\n");
            goto done;
        }
        if (!seen) {
            rcon_target_info(addr, sizeof addr, &is_local, &default_pw);
            out("cx_mod: the server at %s cannot see %s; a mod must be on the server's own disk at the same path%s\n",
                addr, path, is_local ? "" : " (this server is not on this PC)");
            goto done;
        }
        if (strchr(path, ' '))
            out("cx_mod: warning: \"%s\" has a space, which rcon may split\n", path);
    }
    rcon_target_info(addr, sizeof addr, &is_local, &default_pw);
    if (!is_local && default_pw)
        out("cx_mod: warning: %s is not on this PC and rcon_password is still the built-in default\n", addr);
    /* what changes for the server and the client */
    for (i = 0; i < next.n; i++) {
        if (chain_find(&cur, next.name[i]) < 0) {
            _snprintf(path, sizeof path, "%s\\%s", dir, next.name[i]);
            path[sizeof path - 1] = 0;
            run_mod_cfg(path, "mod.cfg", 1);
        }
    }
    for (i = 0; i < cur.n; i++) {
        if (chain_find(&next, cur.name[i]) < 0) {
            _snprintf(path, sizeof path, "%s\\%s", dir, cur.name[i]);
            path[sizeof path - 1] = 0;
            run_mod_cfg(path, "client_off.cfg", 0);
        }
    }
    join_roots(roots, sizeof roots, dir, &next);
    join_inits(inits, sizeof inits, dir, &next);
    if (!server_set("codol_scriptModInit", inits) || !server_set("codol_scriptMods", roots)) {
        out("cx_mod: the server did not answer over rcon (see cx_rcon)\n");
        goto done;
    }
    {
        char check[1024];
        if (!server_dvar("codol_scriptMods", check, sizeof check) || _stricmp(check, roots)) {
            out("cx_mod: the server kept \"%s\"; not restarting\n", check);
            goto done;
        }
    }
    if (next.n)
        _snprintf(want_client, sizeof want_client, "%s", next.name[0]);
    {
        char names[256];
        names[0] = 0;
        for (i = 0; i < next.n; i++) {
            size_t len = strlen(names);
            _snprintf(names + len, sizeof names - len - 1, "%s%s", i ? " + " : "", next.name[i]);
        }
        _snprintf(target_note, sizeof target_note, "%s", next.n ? names : "server scripts");
    }

restart:
    /* client files: the mod's own folder when it has some; an unloaded mod's client part goes (the dvars are undone above) */
    rejoin = conn_state() > 0;
    if (rejoin) {
        Cbuf_AddText("disconnect\n");
        for (i = 0; conn_state() > 0 && i < 10000; i += 100)
            Sleep(100);
    }
    if (fsmod_current() && (!want_client[0] || _stricmp(fsmod_current(), want_client))) {
        /* leave a client mod this cx_mod chain used (a mod of ours; one the player chose another way stays) */
        char cur_name[64];
        _snprintf(cur_name, sizeof cur_name, "%s", fsmod_current());
        if (chain_find(&cur, cur_name) >= 0)
            client_changed |= fsmod_apply("", 1) == 2;
    }
    if (want_client[0]) {
        _snprintf(path, sizeof path, "%s\\%s", dir, want_client);
        path[sizeof path - 1] = 0;
        if (has_client_files(path) && (!fsmod_current() || _stricmp(fsmod_current(), want_client)))
            client_changed |= fsmod_apply(want_client, 1) == 2;
    }
    if (client_changed)
        Sleep(6000); /* vid_restart */
    if (!server_dvar("sv_serverid", id, sizeof id))
        id[0] = 0;
    out("cx_mod: %s; restarting the map\n", target_note);
    rcon_exec("map_restart", reply, sizeof reply);
    restarted = wait_new_level(id, 60000);
    if (restarted < 0) {
        /* a script that does not compile stops the level load: the server is left without a level and stops answering
         * (a map load in that process crashes it), so there is nothing to roll back from here */
        out("cx_mod: the server did not come back within 60 s. If a script of the mod does not compile, the level load stopped: "
            "look for \"script compile error\" in the server's qconsole.log and restart the server; the mod was set at run time, "
            "so it starts without it%s\n", rejoin ? ". Then rejoin with cx_match" : "");
        goto done;
    }
    if (st.layered) {
        char loaded[512];
        int mismatch = 0;
        loaded[0] = 0;
        server_dvar("codol_scriptModsLoaded", loaded, sizeof loaded);
        for (i = 0; i < next.n; i++) {
            char pad[560], word[96];
            _snprintf(pad, sizeof pad, " %s ", loaded);
            _snprintf(word, sizeof word, " %s ", next.name[i]);
            if (!strstr(pad, word)) {
                out("cx_mod: the server did not load %s (it lists: %s)\n", next.name[i], loaded[0] ? loaded : "none");
                mismatch = 1;
            }
        }
        if (!mismatch)
            out("cx_mod: the server runs %s\n", next.n ? loaded : "its own scripts");
    }
    if (rejoin) {
        Sleep(2000);
        out("cx_mod: rejoining\n");
        Cbuf_AddText("cx_match\n");
    }
done:
    free(job);
    InterlockedExchange(&g_mod_busy, 0);
    return 0;
}

static void __cdecl cmd_cx_mod(void)
{
    HANDLE t;
    struct job *job;
    int argc = Cmd_Argc();
    const char *a1 = argc > 1 ? Cmd_Argv(1) : "";
    job = (struct job *)calloc(1, sizeof *job);
    if (!job)
        return;
    if (argc == 1) {
        /* list */
    } else if (!_stricmp(a1, "off") && argc == 2) {
        strcpy(job->verb, "off");
    } else if ((!_stricmp(a1, "add") || !_stricmp(a1, "remove")) && argc == 3) {
        _snprintf(job->verb, sizeof job->verb, "%s", _stricmp(a1, "add") ? "remove" : "add");
        _snprintf(job->name, sizeof job->name, "%s", Cmd_Argv(2));
    } else if (argc == 2) {
        strcpy(job->verb, "set");
        _snprintf(job->name, sizeof job->name, "%s", a1);
    } else {
        out("usage: cx_mod [<name> | add <name> | remove <name> | off]   (mods are folders in [r1-mod] mods_dir, default <dll dir>\\mods)\n");
        free(job);
        return;
    }
    if (InterlockedExchange(&g_mod_busy, 1)) {
        out("cx_mod: a switch is still running\n");
        free(job);
        return;
    }
    t = CreateThread(NULL, 0, mod_thread, job, 0, NULL);
    if (t) {
        CloseHandle(t);
    } else {
        free(job);
        InterlockedExchange(&g_mod_busy, 0);
    }
}

void mod_register(void)
{
    command_add("cx_mod", cmd_cx_mod);
}
