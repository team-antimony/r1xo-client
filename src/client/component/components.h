/* Interfaces between the r1-mod client components. main.c installs them in a fixed order
 * (see main_thread); each component registers its own console commands. */
#ifndef R1_COMPONENTS_H
#define R1_COMPONENTS_H

#include "std_include.h"

/* command.c: commands registered into the game's own command lists */
typedef void(__cdecl *command_fn)(void);
void command_add(const char *name, command_fn fn);
void command_register_all(void);       /* links every added command into the engine's command lists */
int command_engine_count(void);        /* commands in the engine list (g_engine->cmd_head) */

/* console.c: log, console window, line runner, game message mirror */
void out(const char *fmt, ...);
void console_open_log(void);
void console_open_window(void);
void console_register(void);
void console_run_line(char *line, int echo);
int console_install_gamemsg_hooks(void); /* number of call sites hooked */
int console_gamemsg_site_count(void);
DWORD WINAPI console_input_thread(LPVOID unused);
DWORD WINAPI console_file_thread(LPVOID unused);

/* hudinfo.c: r1_drawFps / r1_drawNet / r1_drawSpeed / r1_drawCamera text in a corner (cx_drawfps, cx_drawping,
 * cx_camera, cx_hudinfo; saved in r1-mod.ini) */
void hudinfo_draw(uintptr_t draw_text, int font, const float *sc, int connstate, int banner_lines,
                  int banner_top);                                   /* main thread, every frame */
float hudinfo_text_width(const char *text, int font);                /* R_TextWidth, font units; 0 on failure */
void hudinfo_packet_in(const unsigned *from, const void *data, int size); /* each game packet received */
void hudinfo_packet_out(const void *data, int size);                     /* each game packet sent */
void hudinfo_register(void);
void hudinfo_start(void);                                            /* queues the dvars' install on the game thread */
/* thirdperson.c: cx_thirdperson (cg_thirdPerson while the server allows cheats) */
void thirdperson_frame(int connstate);      /* main thread, every frame */
/* checksum.c: cx_weappredict follows the server's codol_319NativeWeapons once the gamestate is in */
void weappredict_frame(int connstate);      /* main thread, every frame */
void thirdperson_register(void);
/* binds.c: cx_bind / cx_unbind / cx_binds, any command on a key (r1-mod_binds.txt) */
void binds_register(void);
/* rawmouse.c: cx_rawinput, the mouse's raw counts for the game's mouse move (raw_input in r1-mod.ini) */
void rawmouse_register(void);

/* crashdump.c: minidumps of crashes and recovery to the menu (crash_dumps / crash_recovery in r1-mod.ini) */
void crashdump_install(void);           /* once the build is known */
void crashdump_register(void);          /* cx_crashtest */

/* trace.c: cx_trace (Com_sprintf output) */
int trace_install(void);
void trace_register(void);

/* render.c: version banner (2D frame) and the overlay's end-of-frame hook */
int render_install_frame_hook(void);
int render_install_endframe_hook(void);
void render_start_overlay(void); /* overlay_start with the running build's engine globals */
void render_register(void);

/* name.c: player name */
void name_register(void);
DWORD WINAPI name_thread_319(LPVOID unused); /* 3.19: applies r1-mod.ini name= to dw_username */
DWORD WINAPI name_thread(LPVOID unused);

/* direct_connect.c: connect <ip>[:port] over plain UDP */
int direct_connect_install(void);
void direct_connect_register(void);
int parse_target(const char *arg, unsigned *ip, unsigned short *port);

/* redirects.c: loopback STUN/connect redirects; returns 1 = connect, 2 = STUN table */
int redirects_install(void);
void redirects_report(int installed_at_load);

/* scaleform.c: UI files (Scaleform movies) from <dll dir>\ui\ before the zones */
int scaleform_install(void);
void scaleform_report(int installed_at_load);

/* fxguard.c (3.19): a missing effect definition is skipped instead of crashing (0x4DAE7D) */
int fxguard_install_319(void);              /* call sites hooked (18 when recognised) */

/* menu_scene.c (3.19): r1-mod.ini menu_scene=<map> puts that map's world behind the frontend (DllMain) */
int menu_scene_install_319(void);          /* call sites hooked (3 when recognised, 0 when menu_scene is unset) */
void menu_scene_report(int sites);
void menu_scene_register(void);
void menu_scene_frame(void);               /* main thread, each frame: the map's ambient effects in the menu */

/* steam.c (3.19): r1-mod.ini steam=1, Steam friends see "Playing r1-mod" (temporary non-Steam shortcut) */
void steam_start(void);                    /* reads the ini, starts the Steam thread */
void steam_register(void);

/* discord.c (3.19): r1-mod.ini discord=1 + discord_app_id=, Discord rich presence over its local IPC pipe */
void discord_start(void);                  /* reads the ini, starts the Discord thread */
void discord_register(void);

/* fsmod.c: client mods, <mods_dir>\<client_mod> on top of the file system's search paths (DllMain) */
int fsmod_install(void);                   /* call sites hooked (2 when recognised) */
int fsmod_install_319(void);               /* 3.19: call sites hooked (4 when recognised) */
void fsmod_report(int sites);
const char *fsmod_dir(void);               /* the loaded client mod's folder, NULL when none */
void fsmod_register(void);
void fsmod_start(void);                    /* queues the r1_clientMod dvar registration on the game thread */
void fsmod_keep(void);                     /* timescale guard: follow the server's r1_clientMod */

/* intro.c: start-up logo videos (DllMain; -1 = not asked for, else sites patched) */
int intro_install(void);
void intro_report(int patched);

/* onboarding.c: onboarding skip, default binds, room settings */
int onboarding_install(void);              /* hooks the engine's onboarding check (DllMain) */
int onboarding_install_319(void);          /* 3.19: the onboarding step machine sets its two profile flags */
void onboarding_report(int installed_at_load);
void onboarding_register(void);
DWORD WINAPI onboarding_thread(LPVOID unused);

/* playerdata.c: persistent playerdata */
unsigned char *pd_buf(void);
int pd_get_int(int off);
void pd_set_int(int off, int value);
void pd_release(void);                     /* fallback: load and save from now on */
void pd_profile_ready(void);               /* the engine's profile is in place: apply the file now */
void playerdata_register(void);
DWORD WINAPI playerdata_thread(LPVOID unused);

/* operators.c: cx_operator */
void operators_register(void);

/* unlock.c: every item owned */
void unlock_startup(void);
void unlock_register(void);

/* stats.c: secure stats overlay */
void stats_startup(void);
void stats_profile_ready_319(void); /* 3.19: the profile takes writes (the onboarding step machine ran) */
void stats_register(void);
DWORD WINAPI stats_thread(LPVOID unused);

/* checksum.c: configstring checksum check */
void checksum_startup(void);
void checksum_register(void);
void checksum_install_319(void); /* 3.19: dump the net-const configstring tables when the client builds them */

/* match.c: cx_match */
void match_register(void);
const char *match_last_target(void);       /* "ip port" of the last join, "" before one */

/* fps.c / turn_speed.c: kept dvar values, re-applied by timescale.c */
void fps_load_config(void);
void fps_keep(void);
void fps_register(void);
void turn_speed_load_config(void);
void menu_features_start_319(void); /* 3.19: hide menu buttons with no backend, set the menu theme (ui_theme) */
void turn_speed_keep(void);
void turn_speed_register(void);

/* timescale.c: time scale guard */
DWORD WINAPI timescale_guard(LPVOID unused);
DWORD WINAPI keep_thread_319(LPVOID unused); /* 3.19: fps_keep + turn_speed_keep + movement_keep + legacy_anims_keep */

/* rcon.c: cx_rcon */
int rcon_exec(const char *line, char *reply, size_t reply_size); /* blocking; 1 = the server answered */
void rcon_register(void);
void chat_register(void); /* chat.c: the chat box and message mode send say to the game server in a match */
void compat_register(void);                 /* compat.c: r1_compat in the connect userinfo, cx_compat */
void compat_server_answer(const char *server_compat); /* the server's r1_compat from getinfo ("" = not declared) */
void textcolor_register(void);              /* textcolor.c: IW4x colour codes ^0..^K (both builds), cx_textcolors */
const char *textcolor_sample(void);         /* cx_textcolors show: a line of every code, NULL when off */
void textcolor_set_custom(const char *rgb); /* "r g b" 0..1, the server's sv_customTextColor */

/* weapon_anims.c: bg_weaponSwapStyle, IW4 quick drop/raise clips (set by the server) */
void weapon_anims_register(void);
void weapon_anims_start(void);             /* queues the install on the game thread */
void weapon_anims_keep(void);              /* timescale guard: style 0 again in the lobby */
int weapon_anims_repair_db(void);          /* placeholder clips take the clip one middle word shorter (game thread) */
/* match.c: the value slot of a loaded localized string (LocalizeEntry, asset type 27), NULL when not loaded */
const char **localize_slot(const char *key);
void localize_register(void);              /* localize.c: r1_english.txt over the game's Chinese strings */
void localize_keep(void);                  /* timescale guard: queue a re-apply when the connection state changes */

/* private\src (its own repository, built only when present): the 3.19 bridge */
#ifdef R1_PRIVATE
void private_register(void);
void private_early(void); /* DllMain, memory patches before the game runs */
void private_profile_ready(void); /* the profile is in place (pd_profile_ready) */
void private_profile_before(void); /* just before the saved profile is applied */
#endif

/* mod.c: cx_mod (GSC mods on the local server) */
void mod_register(void);

/* movement.c: iw4x movement dvars in the client's prediction (the server sends their values) */
void movement_register(void);
void movement_start(void);                 /* queues the install on the game thread */
void movement_keep(void);                  /* timescale guard: defaults back in the lobby */

/* legacy_anims.c (3.19): bg_legacyAnims, MW2 weapon behaviour for MW2 guns (the server sends the value) */
void legacy_anims_register(void);
void animclothing_register(void);     /* animclothing.c: a vest's animated piece (dog) in a match, cx_animclothing */
void animclothing_install_319(void);
void legacy_anims_start(void);           /* queues the install on the game thread */
void legacy_anims_keep(void);              /* keep_thread_319: apply / restore, 0 in the lobby */
/* weapon_anims.c: the clip bundles (R1XA), also for 3.19 */
int weapon_anims_load_bundle(const char *file); /* clips built */
void *weapon_anims_bundle_clip(const char *name);

#endif
