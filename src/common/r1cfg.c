/* r1xo config registry: see r1cfg.h. Compiled into r1xo.exe and r1xo.dll. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "r1cfg.h"

extern char g_dir[MAX_PATH];

struct alias {
    const char *key;            /* the old / call-site name */
    const char *canon;          /* the area_setting key in [r1xo] */
    const char *legacy_section; /* "r1-mod" or "launcher" */
};

/* Old name -> schema key. Anything not listed is already canonical (or a per-profile/mod extra)
 * and is stored as written. */
static const struct alias ALIASES[] = {
    /* player_ */
    {"name", "player_name", "r1-mod"},
    /* game_ */
    {"game_dir_319", "game_dir", "r1-mod"},
    {"game_exe_319", "game_exe", "r1-mod"},
    {"extra_args_319", "game_args", "r1-mod"},
    {"game_server_319", "game_server", "r1-mod"},
    {"zm_game_server_319", "game_zm_server", "r1-mod"},
    {"shared_game_server_319", "game_shared_server", "r1-mod"},
    {"custom_game_port", "game_custom_port", "r1-mod"},
    {"custom_game_idle", "game_custom_idle", "r1-mod"},
    {"skip_intro", "game_skip_intro", "r1-mod"},
    {"atlas", "game_atlas", "r1-mod"},
    /* backend_ */
    {"backend_cmd_319", "backend_cmd", "r1-mod"},
    {"start_backend", "backend_start", "r1-mod"},
    {"backend_port", "backend_control_port", "r1-mod"},
    /* text_ */
    {"english", "text_english", "r1-mod"},
    {"playlist_english", "text_playlist_english", "r1-mod"},
    {"localization", "text_files", "r1-mod"},
    /* chat_ */
    {"show_voice_bar", "chat_voice_bar", "r1-mod"},
    /* menu_ */
    {"lobby_gametype_zone", "menu_lobby_gametype_zone", "r1-mod"},
    /* ui_ */
    {"hud_scale", "ui_hud_scale", "r1-mod"},
    {"hud_corner", "ui_hud_corner", "r1-mod"},
    {"hud_on_scores", "ui_hud_on_scores", "r1-mod"},
    {"draw_fps", "ui_draw_fps", "r1-mod"},
    {"draw_ping", "ui_draw_ping", "r1-mod"},
    {"draw_speed", "ui_draw_speed", "r1-mod"},
    {"draw_camera", "ui_draw_camera", "r1-mod"},
    {"draw_version", "ui_draw_version", "r1-mod"},
    {"cgaz", "ui_cgaz", "r1-mod"},
    {"cgaz_speed", "ui_cgaz_speed", "r1-mod"},
    {"cgaz_min_speed", "ui_cgaz_min_speed", "r1-mod"},
    {"cgaz_y", "ui_cgaz_y", "r1-mod"},
    {"cgaz_height", "ui_cgaz_height", "r1-mod"},
    {"cgaz_alpha", "ui_cgaz_alpha", "r1-mod"},
    {"compass", "ui_compass", "r1-mod"},
    {"compass_y", "ui_compass_y", "r1-mod"},
    {"compass_height", "ui_compass_height", "r1-mod"},
    /* input_ */
    {"console_key", "input_console_key", "r1-mod"},
    {"browser_key", "input_browser_key", "r1-mod"},
    {"stats_key", "input_stats_key", "r1-mod"},
    {"devgui_key", "input_devgui_key", "r1-mod"},
    {"raw_input", "input_raw", "r1-mod"},
    {"gamepad", "input_gamepad", "r1-mod"},
    {"chat_keys_default", "input_chat_keys_default", "r1-mod"},
    /* camera_ */
    {"third_person", "camera_third_person", "r1-mod"},
    {"third_person_range", "camera_third_person_range", "r1-mod"},
    {"third_person_angle", "camera_third_person_angle", "r1-mod"},
    {"yaw_speed", "camera_yaw_speed", "r1-mod"},
    {"pitch_speed", "camera_pitch_speed", "r1-mod"},
    /* net_ */
    {"master", "net_master", "r1-mod"},
    {"private_server", "net_private_server", "r1-mod"},
    {"private_bind", "net_private_bind", "r1-mod"},
    {"private_port", "net_private_port", "r1-mod"},
    {"rcon_address", "net_rcon_address", "r1-mod"},
    {"rcon_password", "net_rcon_password", "r1-mod"},
    {"join_password", "net_join_password", "r1-mod"},
    {"room_wait", "net_room_wait", "r1-mod"},
    {"auto_start", "net_auto_start", "r1-mod"},
    {"max_packets", "net_max_packets", "r1-mod"},
    {"cs_accept_netconst", "net_accept_netconst", "r1-mod"},
    /* client_ */
    {"disable_cef", "client_disable_cef", "r1-mod"},
    {"overlay319", "client_overlay", "r1-mod"},
    {"multi_instance", "client_multi_instance", "r1-mod"},
    {"background", "client_background", "r1-mod"},
    {"max_fps", "client_max_fps", "r1-mod"},
    {"fps_pacing", "client_fps_pacing", "r1-mod"},
    /* mod_ */
    {"client_mod", "mod_client", "r1-mod"},
    {"mods_dir", "mod_dir", "r1-mod"},
    {"usermaps_dir", "mod_usermaps_dir", "r1-mod"},
    {"unsigned_zones", "mod_unsigned_zones", "r1-mod"},
    /* debug_ */
    {"crash_dumps", "debug_crash_dumps", "r1-mod"},
    {"crash_recovery", "debug_crash_recovery", "r1-mod"},
    {"log_verbose", "debug_log_verbose", "r1-mod"},
    {"path", "debug_path", "r1-mod"},
    {"path_time", "debug_path_time", "r1-mod"},
    {"path_speed", "debug_path_speed", "r1-mod"},
    {"pump_fix", "debug_pump_fix", "r1-mod"},
    {"pump_cap", "debug_pump_cap", "r1-mod"},
    {"collision", "debug_collision", "r1-mod"},
    {"collision_max", "debug_collision_max", "r1-mod"},
    {"collision_dist", "debug_collision_dist", "r1-mod"},
    {"collision_alpha", "debug_collision_alpha", "r1-mod"},
    {"collision_filter", "debug_collision_filter", "r1-mod"},
    {"collision_index", "debug_collision_index", "r1-mod"},
    /* launcher_ */
    {"profile", "launcher_profile", "launcher"},
    {"account", "launcher_account", "launcher"},
    {"account_from", "launcher_account_from", "launcher"},
    {"skin", "launcher_skin", "launcher"},
    {"theme_pony", "launcher_theme_pony", "launcher"},
    {"close_on_launch", "launcher_close_on_launch", "launcher"},
};

static const struct alias *lookup(const char *key)
{
    size_t i;
    if (!key)
        return NULL;
    for (i = 0; i < sizeof ALIASES / sizeof ALIASES[0]; i++)
        if (!strcmp(ALIASES[i].key, key) || !strcmp(ALIASES[i].canon, key))
            return &ALIASES[i];
    return NULL;
}

const char *r1cfg_canonical(const char *key)
{
    const struct alias *a = lookup(key);
    return a ? a->canon : key;
}

static void dir_path(char *out, DWORD n, const char *name)
{
    _snprintf(out, n, "%s%s", g_dir, name);
    out[n - 1] = 0;
}

void r1cfg_write_path(char *out, DWORD n)
{
    dir_path(out, n, R1CFG_FILE);
}

void r1cfg_ini_path(char *out, DWORD n)
{
    char p[MAX_PATH];
    dir_path(p, sizeof p, R1CFG_FILE);
    if (GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES) {
        _snprintf(out, n, "%s", p);
    } else {
        dir_path(out, n, R1CFG_LEGACY_FILE);
    }
    out[n - 1] = 0;
}

/* 1 when the key exists (an empty value counts); 0 when the sentinel came back */
static int read_kv(const char *file, const char *section, const char *key, char *out, DWORD n)
{
    if (!file || GetFileAttributesA(file) == INVALID_FILE_ATTRIBUTES)
        return 0;
    GetPrivateProfileStringA(section, key, "\x01", out, n, file);
    if (out[0] == 1 && out[1] == 0) {
        out[0] = 0;
        return 0;
    }
    return 1;
}

void r1cfg_get(const char *ini, const char *key, const char *def, char *out, DWORD n)
{
    char newfile[MAX_PATH], oldfile[MAX_PATH];
    const struct alias *a = lookup(key);
    const char *canon = a ? a->canon : key;
    const char *oldkey = a ? a->key : key;
    const char *lsec = a ? a->legacy_section : R1CFG_LEGACY_SECTION;
    (void)ini;

    if (!out || !n)
        return;
    out[0] = 0;
    if (!key || !key[0])
        goto fallback;
    r1cfg_write_path(newfile, sizeof newfile);
    r1cfg_ini_path(oldfile, sizeof oldfile);

    if (read_kv(newfile, R1CFG_SECTION, canon, out, n))
        return;
    if (strcmp(canon, key) && read_kv(newfile, R1CFG_SECTION, key, out, n))
        return;
    if (read_kv(newfile, lsec, oldkey, out, n))
        return;
    if (strcmp(newfile, oldfile) && read_kv(oldfile, lsec, oldkey, out, n))
        return;
    if (strcmp(newfile, oldfile) && strcmp(lsec, R1CFG_LEGACY_SECTION) &&
        read_kv(oldfile, R1CFG_LEGACY_SECTION, oldkey, out, n))
        return;
    /* controller settings/binds: input_<name> / input_bind_<button>, once under [gamepad] */
    if (!a && !strncmp(canon, "input_", 6)) {
        const char *gkey = canon + 6;
        if (read_kv(newfile, "gamepad", gkey, out, n))
            return;
        if (strcmp(newfile, oldfile) && read_kv(oldfile, "gamepad", gkey, out, n))
            return;
    }
fallback:
    _snprintf(out, n, "%s", def ? def : "");
    out[n - 1] = 0;
}

int r1cfg_int(const char *ini, const char *key, int def)
{
    char v[64], d[16];
    _snprintf(d, sizeof d, "%d", def);
    r1cfg_get(ini, key, d, v, sizeof v);
    return atoi(v);
}

void r1cfg_set(const char *ini, const char *key, const char *value)
{
    char newfile[MAX_PATH], oldfile[MAX_PATH];
    const struct alias *a = lookup(key);
    const char *canon = a ? a->canon : key;
    const char *oldkey = a ? a->key : key;
    const char *lsec = a ? a->legacy_section : R1CFG_LEGACY_SECTION;
    (void)ini;

    if (!key || !key[0])
        return;
    r1cfg_migrate();
    r1cfg_write_path(newfile, sizeof newfile);
    if (value) {
        WritePrivateProfileStringA(R1CFG_SECTION, canon, value, newfile);
        return;
    }
    /* deleting: remove every spelling so a legacy value cannot come back */
    WritePrivateProfileStringA(R1CFG_SECTION, canon, NULL, newfile);
    if (strcmp(canon, oldkey))
        WritePrivateProfileStringA(R1CFG_SECTION, oldkey, NULL, newfile);
    WritePrivateProfileStringA(lsec, oldkey, NULL, newfile);
    if (!a && !strncmp(canon, "input_", 6))
        WritePrivateProfileStringA("gamepad", canon + 6, NULL, newfile);
    r1cfg_ini_path(oldfile, sizeof oldfile);
    if (strcmp(oldfile, newfile)) {
        WritePrivateProfileStringA(lsec, oldkey, NULL, oldfile);
        if (!a && !strncmp(canon, "input_", 6))
            WritePrivateProfileStringA("gamepad", canon + 6, NULL, oldfile);
    }
}

/* ---- one-time migration ---- */

static char *trim(char *s)
{
    char *e;
    while (*s == ' ' || *s == '\t')
        s++;
    e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n'))
        *--e = 0;
    return s;
}

static void migrate_once(void)
{
    char legacy[MAX_PATH], target[MAX_PATH], bak[MAX_PATH];
    unsigned char *buf;
    size_t len = 0;
    char section[64] = R1CFG_LEGACY_SECTION;
    char *line, *next;
    FILE *f;

    dir_path(legacy, sizeof legacy, R1CFG_LEGACY_FILE);
    dir_path(target, sizeof target, R1CFG_FILE);
    if (GetFileAttributesA(target) != INVALID_FILE_ATTRIBUTES)
        return;
    if (GetFileAttributesA(legacy) == INVALID_FILE_ATTRIBUTES)
        return; /* fresh install: the launcher writes its defaults */

    dir_path(bak, sizeof bak, R1CFG_LEGACY_FILE ".bak");
    CopyFileA(legacy, bak, FALSE); /* keep a first backup; an existing one is left alone */

    f = fopen(legacy, "rb");
    if (!f)
        return;
    fseek(f, 0, SEEK_END);
    len = (size_t)ftell(f);
    if (len > 1024 * 1024)
        len = 1024 * 1024;
    fseek(f, 0, SEEK_SET);
    buf = (unsigned char *)malloc(len + 1);
    if (!buf) {
        fclose(f);
        return;
    }
    len = fread(buf, 1, len, f);
    fclose(f);
    buf[len] = 0;

    f = fopen(target, "wb");
    if (!f) {
        free(buf);
        return;
    }
    fputs("; r1xo settings (schema " "1" ")\r\n"
          "; migrated from " R1CFG_LEGACY_FILE "; the original is kept beside this file as " R1CFG_LEGACY_FILE ".bak\r\n"
          "; paths are relative to this file's folder\r\n"
          "[" R1CFG_SECTION "]\r\n"
          "schema=" "1" "\r\n",
          f);
    fclose(f);

    for (line = (char *)buf; line && *line; line = next) {
        char *eq, *end;
        next = strchr(line, '\n');
        if (next)
            next++;
        end = strpbrk(line, "\r\n");
        if (end)
            *end = 0;
        line = trim(line);
        if (!*line || *line == ';' || *line == '#')
            continue;
        if (*line == '[') {
            char *close = strchr(line, ']');
            if (close) {
                *close = 0;
                _snprintf(section, sizeof section, "%s", trim(line + 1));
                section[sizeof section - 1] = 0;
            }
            continue;
        }
        eq = strchr(line, '=');
        if (!eq)
            continue;
        *eq = 0;
        {
            char *k = trim(line), *v = eq + 1;
            char canon[128];
            const char *lsec = section;
            const struct alias *a;
            if (!strcmp(section, R1CFG_LEGACY_SECTION) || !strcmp(section, R1CFG_LAUNCHER_SECTION)) {
                a = lookup(k);
                if (a) {
                    _snprintf(canon, sizeof canon, "%s", a->canon);
                } else if (!strcmp(section, R1CFG_LAUNCHER_SECTION)) {
                    _snprintf(canon, sizeof canon, "launcher_%s", k);
                } else {
                    _snprintf(canon, sizeof canon, "%s", k);
                }
                canon[sizeof canon - 1] = 0;
                lsec = R1CFG_SECTION;
                WritePrivateProfileStringA(lsec, canon, v, target);
            } else if (!strcmp(section, "gamepad")) {
                _snprintf(canon, sizeof canon, "input_%s", k);
                canon[sizeof canon - 1] = 0;
                WritePrivateProfileStringA(R1CFG_SECTION, canon, v, target);
            } else {
                WritePrivateProfileStringA(lsec, k, v, target);
            }
        }
    }
    free(buf);
}

void r1cfg_migrate(void)
{
    static volatile LONG done;
    if (InterlockedCompareExchange(&done, 1, 0) != 0)
        return;
    if (!g_dir[0]) {
        done = 0;
        return;
    }
    migrate_once();
}
