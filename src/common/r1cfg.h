/* r1xo config registry (r1xo.ini, [r1xo], schema 1).
 *
 * r1-mod.ini / [r1-mod] / [launcher] are the pre-schema names. Every setting has one canonical
 * area_setting key (game_, player_, backend_, video_, text_, chat_, menu_, ui_, input_, camera_,
 * net_, client_, mod_, discord_, debug_, launcher_); the alias table below maps the old names to it.
 * Readers try the new key first and fall back to the old one, in either file, so a migrated install and
 * an old R1MOD_* config both keep working. Writers always write the new key to r1xo.ini.
 *
 * r1cfg_migrate() runs once: an existing r1-mod.ini is backed up as r1-mod.ini.bak and rewritten as
 * r1xo.ini with [r1-mod]/[launcher] keys moved into [r1xo] under their canonical names. Profiles stay
 * profiles\<name>.ini. */
#pragma once
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

#define R1CFG_FILE "r1xo.ini"
#define R1CFG_LEGACY_FILE "r1-mod.ini"
#define R1CFG_SECTION "r1xo"
#define R1CFG_LEGACY_SECTION "r1-mod"
#define R1CFG_LAUNCHER_SECTION "launcher"
#define R1CFG_SCHEMA 1

/* One-time r1xo.ini creation/migration; safe to call repeatedly and from every process. */
void r1cfg_migrate(void);
/* The file to read: r1xo.ini when it exists, else r1-mod.ini (with a trailing name under g_dir). */
void r1cfg_ini_path(char *out, DWORD n);
/* The file to write (always r1xo.ini). */
void r1cfg_write_path(char *out, DWORD n);
/* The canonical name of a setting (the key itself when it is already canonical or unknown). */
const char *r1cfg_canonical(const char *key);

/* Read: new key, then the old key, then the legacy section/file. Returns def when absent. */
void r1cfg_get(const char *ini, const char *key, const char *def, char *out, DWORD n);
int r1cfg_int(const char *ini, const char *key, int def);
/* Write: [r1xo] canonical in r1xo.ini. value NULL deletes the key (new and old names). */
void r1cfg_set(const char *ini, const char *key, const char *value);

#ifdef __cplusplus
}
#endif
