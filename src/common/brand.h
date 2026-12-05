/* Central branding definitions shared by the client DLL, launcher, and helpers.
 * Update these macros to rebrand every user-facing title, banner, and log prefix in one place.
 *
 * Binaries are r1xo.dll / r1xo.exe. Settings live in r1xo.ini [r1xo] (r1cfg.h, schema 1); the old r1-mod.ini /
 * [r1-mod] / [launcher] names stay readable for one release. Logs, data files, R1MOD_* env vars and the wire keys
 * r1_compat / r1_version / r1_wfirst are compatibility identifiers and keep their names. */
#ifndef R1_BRAND_H
#define R1_BRAND_H

#define BRAND_NAME            "r1xo"
#define BRAND_NAME_UPPER      "R1XO"
#define BRAND_GAME_SUBTITLE   "Call of Duty Online"

#define BRAND_LOG_PREFIX      BRAND_NAME ": "
#define BRAND_LAUNCHER_TITLE  BRAND_NAME " launcher"
#define BRAND_GAME_TITLE_W    L"r1xo - Call of Duty Online"
#define BRAND_BANNER_PREFIX   BRAND_NAME " MP"
#define BRAND_STATS_TITLE     BRAND_NAME " stats (F7)"
#define BRAND_DEVGUI_TITLE    BRAND_NAME " DevGui (F8)"
#define BRAND_ASSET_DIR       "branding\\" BRAND_NAME "\\"

/* Default server list master (UDP). Override at runtime via [r1xo] master= in r1xo.ini.
 * To point all r1xo builds at a public master once VPS + DNS are live, update R1_DEFAULT_MASTER here. */
#define R1_DEFAULT_MASTER      "master.imaginary.network:20810"
#define R1_DEFAULT_MASTER_PORT 20810

#endif
