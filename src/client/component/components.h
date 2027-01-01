/* Interfaces between the r1-mod client components. main.c installs them in a
 * fixed order (see main_thread); each component registers its own console
 * commands. */
#ifndef R1_COMPONENTS_H
#define R1_COMPONENTS_H

#include "std_include.h"
#include "log_format.h"

/* command.c: commands registered into the game's own command lists */
typedef void(__cdecl *command_fn)(void);
void command_add(const char *name, command_fn fn);
void command_register_all(
    void); /* links every added command into the engine's command lists */
int command_engine_count(
    void); /* commands in the engine list (g_engine->cmd_head) */

/* console.c: log, console window, line runner, game message mirror */
void out(const char *fmt, ...);
void log_msg(int level, const char *tag, const char *fmt, ...);
void log_debug(const char *tag, const char *fmt, ...);
void log_info(const char *tag, const char *fmt, ...);
void log_ok(const char *tag, const char *fmt, ...);
void log_warn(const char *tag, const char *fmt, ...);
void log_error(const char *tag, const char *fmt, ...);
int log_is_verbose(void);
void console_log_environment(void);
void log_flush(void); /* r1xo.log and the console window up to date now, on
                         this thread (error and crash paths) */
void ini_save(const char *key,
              const char *value); /* [r1xo] key=value in r1xo.ini, written
                                     by a thread once it settled (500 ms) */
void ini_save_flush(void);        /* write every waiting key now */
int log_error_test_armed(
    void); /* cx_logtest <n> error is under way: the Com_Error hook ends the
              process after its flush */
void console_open_log(void);
/* the folder r1xo.ini, r1xo.log, the data files and r1xo-english.txt live
 * in, with a trailing backslash: the launcher's folder (R1MOD_HOME, set when it
 * injects a staged copy of the DLL), else the DLL's own. Callable from DllMain,
 * before console_open_log sets g_dir. */
void r1_home_dir(char *out, size_t size);
void console_open_window(void);
void console_register(void);
void console_run_line(char *line, int echo);
void console_queue_line(
    const char *line,
    int echo); /* any thread: runs on the game thread, one line per frame */
void console_frame(void); /* game thread, every frame (render.c frame hook) */
int console_install_gamemsg_hooks(void); /* number of call sites hooked */
int console_gamemsg_site_count(void);
DWORD WINAPI console_input_thread(LPVOID unused);
DWORD WINAPI console_file_thread(LPVOID unused);

/* hudinfo.c: r1_drawFps / r1_drawNet / r1_drawSpeed / r1_drawCamera text in a
 * corner (cx_drawfps, cx_drawping, cx_camera, cx_hudinfo; saved in r1xo.ini)
 */
void hudinfo_draw(uintptr_t draw_text, int font, const float *sc, int connstate,
                  int banner_lines); /* main thread, every frame */
void hudinfo_draw_shadowed(uintptr_t draw_text, const char *text, int font,
                           float x, float y, float xs, float ys,
                           const void *color,
                           const float *sc); /* text with a drop shadow (colour
                                                codes stripped in the shadow) */
int hudinfo_version_on(void);     /* r1_drawVersion: the version line */
void hudinfo_set_version(int on); /* cx_version; saved as draw_version */
void hudinfo_packet_in(const unsigned *from, const void *data,
                       int size); /* each game packet received */
void hudinfo_packet_out(const void *data, int size); /* each game packet sent */
void hudinfo_register(void);
void hudinfo_start(void); /* queues the dvars' install on the game thread */
/* binds.c: 1 while a key the game binds to +scores (the scoreboard) is held in
 * the game window */
int binds_scores_held(void);
/* thirdperson.c: the client's copy of sv_cheats. Strafe bar and debug collision
 * draw only while it is 1. */
int game_cheats_allowed(void);
/* collision.c: r1_drawCollision, the collision map's brushes over the view
 * (cx_collision; 3.19 only, cheats only). The main thread saves a camera
 * snapshot per frame; the render thread draws it through the overlay
 * (overlay.h). */
void collision_frame(int connstate); /* main thread, every frame */
void collision_register(void);
void collision_start(void); /* queues the dvars' install and hooks the frame
                               marker on the render thread */
/* path.c: r1_drawPath, the player's trail and velocity, drawn with the
 * collision scene (cx_path; 3.19, cheats only) */
#define PATH_RING 8192
struct path_point {
  float org[3], speed; /* speed: horizontal, units/s */
  DWORD time;          /* GetTickCount */
};
void path_frame(int connstate); /* main thread, every frame (collision_frame) */
int path_mode(void); /* r1_drawPath: 0 off, 1 trail, 2 velocity, 3 both */
float path_time(void);
float path_speed(void);
LONG path_first(
    void); /* the trail is points path_first() .. path_count() - 1 */
LONG path_count(void);
const struct path_point *path_point_at(LONG n);
void path_velocity(float *vel);
void path_origin(float *org); /* this frame's origin (the trail skips points
                                 closer than a unit) */
void path_clear(void);
void path_register(void);
void path_start(void); /* queues the dvars' install on the game thread */
/* devgui.c: the DevGui's engine side (F8 / cx_devgui; 3.19): rendering dvars,
 * the sun, a day cycle */
void devgui_frame(int connstate); /* main thread, every frame */
void devgui_register(void);
/* zone.c: cx_zone, a fastfile loaded by name and asset-table lookups (3.19) */
void zone_register(void);
/* snapshot319.c: cx_snap, the accepted snapshot and playerState (3.19) */
void snapshot319_register(void);
/* cgaz.c: r1_drawCgaz strafe HUD and speed meter under the crosshair
 * (cx_cgaz; 3.19 only; saved in r1xo.ini) */
void cgaz_draw(uintptr_t draw_text, int font, const float *sc,
               int connstate); /* main thread, every frame */
void cgaz_register(void);
void cgaz_start(void); /* queues the dvars' install on the game thread */
/* thirdperson.c: cx_thirdperson (cg_thirdPerson while the server allows cheats)
 */
void thirdperson_frame(int connstate); /* main thread, every frame */
/* checksum.c: cx_weappredict follows the server's codol_319NativeWeapons once
 * the gamestate is in */
void weappredict_frame(int connstate); /* main thread, every frame */
void thirdperson_register(void);
/* binds.c: cx_bind / cx_unbind / cx_binds, any command on a key
 * (r1-mod_binds.txt) */
void binds_register(void);
int binds_console_line(
    const char *line); /* 1 = a bind/unbind/unbindall line, handled and saved */
/* rawmouse.c: cx_rawinput, the mouse's raw counts for the game's mouse move
 * (raw_input in r1xo.ini) */
void rawmouse_register(void);
/* gamepad.c (3.19): XInput controller, cx_gpad / cx_gpadbind / cx_gpadset
 * ([gamepad] in r1xo.ini) */
void gamepad_register(void);
void pumpstats_register_319(void); /* 3.19: cx_pumpstats */
int pumpstats_enabled(void);
void gamepad_frame(void); /* main thread, every frame */

/* crashdump.c: minidumps of crashes and recovery to the menu (crash_dumps /
 * crash_recovery in r1xo.ini) */
void crashdump_install(void); /* once the build is known */
void crashdump_register(
    void); /* cx_crashtest; the packed 3.19 exe's filter import */

/* trace.c: cx_trace (Com_sprintf output) */
int trace_install(void);
void trace_register(void);

/* render.c: version line and the overlay's end-of-frame hook */
int render_install_frame_hook(void);
int render_install_version_319(void);
int render_install_endframe_hook(void);
void render_start_overlay(
    void); /* overlay_start with the running build's engine globals */
void render_register(void);

/* name.c: player name */
void name_register(void);
DWORD WINAPI name_thread_319(
    LPVOID unused); /* 3.19: applies r1xo.ini name= to dw_username */
DWORD WINAPI name_thread(LPVOID unused);

/* direct_connect.c: connect <ip>[:port] over plain UDP */
int direct_connect_install(void);
void direct_connect_register(void);
int parse_target(const char *arg, unsigned *ip, unsigned short *port);

/* redirects.c: loopback STUN/connect redirects; returns 1 = connect, 2 = STUN
 * table */
int redirects_install(void);
void redirects_report(int installed_at_load);

/* ui_inspect.c: cx_uitree / cx_uifind, passive live GFx display-tree inspection
 * (3.19 only) */
void ui_inspect_register(void);
/* scaleform.c: UI files (Scaleform movies) from <mod>\ui\ or ui_319\ /
 * ui_qa\ before the zones */
int scaleform_install(void);
int scaleform_install_319(void);
void scaleform_report(int installed_at_load);
void scaleform_register(void);
void scaleform_start_319(void);
void scaleform_frame_319(void);

/* fxguard.c (3.19): a missing effect definition is skipped instead of crashing
 * (0x4DAE7D) */
int fxguard_install_319(void); /* call sites hooked (18 when recognised) */

/* menu_scene.c (3.19): r1xo.ini menu_scene=<map> puts that map's world behind
 * the frontend (DllMain) */
int menu_scene_install_319(void); /* call sites hooked (3 when recognised, 0
                                     when menu_scene is unset) */
void menu_scene_report(int sites);
void menu_scene_register(void);
void menu_scene_frame(
    void); /* main thread, each frame: the map's ambient effects in the menu */

/* discord.c (3.19): r1xo.ini discord=1 + discord_app_id=, Discord rich
 * presence over its local IPC pipe */
void discord_start(void); /* reads the ini, starts the Discord thread */
void discord_register(void);
/* steam_bridge.c (3.19): with Steam enabled, keeps the TCLS login gate on so the
 * Friends panel and invite UI are drawn; social data comes from friends319 and
 * the Steam adapter (steam_tcls=0 turns it off). */
void steam_bridge_start(void);
/* voice.c (3.19): client-side voice chat over OOB "v" (IMA-ADPCM 16 kHz mono +
 * Win32 waveIn/waveOut). Uses direct_connect_send_raw for TX and recv_hook
 * interception for RX so both Demonware DTLS and cx_net direct work cleanly. */
void voice_register(void);
void voice_start(void);
void voice_frame(int connstate, uintptr_t draw_text_addr, int font, const float *sc);
void voice_on_packet_in(const unsigned *from_na, const unsigned char *payload, int len);
int direct_connect_send_raw(const unsigned na[6], const void *data, int size);
/* onboarding.c's 319 hook reports that Demonware is live and the profile is in;
 * this is when the TCLS gate may be turned on (not before: the client would
 * take its TCLS auth path and the backend does not answer that). */
void steam_bridge_login_seen(void);

/* fsmod.c: client mods, <mods_dir>\<client_mod> on top of the file system's
 * search paths (DllMain) */
int fsmod_install(void);     /* call sites hooked (2 when recognised) */
int fsmod_install_319(void); /* 3.19: call sites hooked (4 when recognised) */
void fsmod_report(int sites);
const char *
fsmod_current(void); /* the loaded client mod's name, NULL when none */
int fsmod_apply(
    const char *name,
    int save); /* load ("" or "off" = unload) a client mod: 0 refused, 1 taken,
                  2 file system restarted + vid_restart queued */
const char *
fsmod_dir(void); /* the loaded client mod's folder, NULL when none */
void fsmod_register(void);
void fsmod_start(
    void); /* queues the r1_clientMod dvar registration on the game thread */
void fsmod_keep(void); /* timescale guard: follow the server's r1_clientMod */
const char *fsmod_mods_dir(void); /* root mods folder (<mods_dir>) */
const char *
fsmod_usermaps_dir(void);         /* root usermaps folder (<usermaps_dir>) */
const char *fsmod_active(void);   /* active client mod name or "" */
void fsmod_rescan_usermaps(void); /* re-index usermaps_dir after FastDL */
long fsmod_build_count(void);     /* FS_Startup/FS_Restart counter */
int fsmod_mod_ff_loaded(void);    /* 1 if DB_ZONE_MOD mod.ff is loaded */
int fsmod_mod_has_ff(const char *name); /* 1 if mods/<name> ships mod.ff */

/* intro.c: start-up logo videos (DllMain; -1 = not asked for, else sites
 * patched). force_319: pick the 3.19 site table before g_engine is set (the
 * runtime-unpack path, where Com_Init runs long before engine_detect() can
 * succeed). */
int intro_install(int force_319);
/* cef.c (3.19): disable_cef=1 in r1xo.ini stubs embedded CEF 3.2623 init,
 * popups, and unguarded callers */
int cef_install_319(void);
void cef_report(int patched);
int matsort_install(void);   /* QA: the material sort comparator survives a null
                                lit technique (2 sites) */
int texsearch_install(void); /* QA: a technique's texture missing from its
                                material uses the default image */
int matsort_install_319(
    void); /* 3.19: the same comparator guard (sub_BEEA70) */
int texsearch_install_319(
    void); /* 3.19: the same bounded texture search (sub_C1D4C0) */
int default_asset_log_install_319(
    void); /* 3.19: the same unresolved-reference log (sub_49CC70) */
int default_asset_log_install(void); /* QA: log the references no loaded zone
                                        can resolve (type and name) */
void intro_report(int patched);

/* onboarding.c: onboarding skip, default binds, room settings */
int onboarding_install(
    void); /* hooks the engine's onboarding check (DllMain) */
int onboarding_install_319(
    void); /* 3.19: the onboarding step machine sets its two profile flags */
void onboarding_report(int installed_at_load);
void onboarding_register(void);
DWORD WINAPI onboarding_thread(LPVOID unused);

/* playerdata.c: persistent playerdata */
unsigned char *pd_buf(void);
int pd_get_int(int off);
void pd_set_int(int off, int value);
void pd_release(void); /* fallback: load and save from now on */
void pd_profile_ready(
    void); /* the engine's profile is in place: apply the file now */
void playerdata_register(void);
DWORD WINAPI playerdata_thread(LPVOID unused);

/* operators.c: cx_operator */
void operators_register(void);

/* unlock.c: every item owned */
void unlock_startup(void);
void unlock_register(void);

/* stats.c: secure stats overlay */
void stats_startup(void);
void stats_profile_ready_319(void); /* 3.19: the profile takes writes (the
                                       onboarding step machine ran) */
void stats_register(void);
DWORD WINAPI stats_thread(LPVOID unused);

/* checksum.c: configstring checksum check */
void checksum_startup(void);
void checksum_register(void);
void checksum_install_319(void); /* 3.19: dump the net-const configstring tables
                                    when the client builds them */
void scorebar_frame_319(int connstate); /* 3.19, every frame: ui_scorelimit kept
                                           >= the leading team score */
void card319_frame(int connstate);      /* card319.c, 3.19, every frame: this
                                           player's killcam card to the server */
void card319_register(void);            /* card319.c: cx_card */

/* backend_ctl.c: control channel to the local backend (joins, devmap starts;
 * backend/local_auth/control.py) */
struct ctl_req;
int backend_ctl_port(void); /* [r1xo] backend_port, default 20812 */
void ctl_json_str(char *out, size_t n,
                  const char *in); /* escape a value for a JSON string */
struct ctl_req *
ctl_open(const char *what,
         const char *json); /* NULL = no control channel (use the files) */
int ctl_wait(struct ctl_req *r, const char *wanted, DWORD timeout_ms,
             char *state, size_t n); /* 1 wanted, 0 ended, -1 timeout */
void ctl_id(struct ctl_req *r, char *id, size_t n);
void ctl_close(struct ctl_req *r);
int ctl_simple(const char *op, const char *id); /* "start" / "cancel" a job */
int ctl_rcon(const char *cmd, ULONGLONG wait_ms, char *reply, size_t reply_size,
             char *target_out, size_t target_size);
int ctl_get_room_options(int *cheats, int *bots, int *botfill, char *botdiff,
                         size_t botdiff_size, int *legacy);
int ctl_inventory_get_item(int item_id, int *out_qty);
int ctl_inventory_mutate(int item_id, int value, int is_delta, int *out_qty);
void backend_ctl_register(void);

/* entlog.c: cx_entlog <entity> [seconds], 3.19 drawn vs snapshot position per
 * frame -> r1-mod_entlog.tsv */
void entlog_frame(void);
void entlog_register(void);

/* multi_instance.c: multi_instance=1 in r1xo.ini renames 3.19's
 * single-instance mutex (a second test client) */
int multi_instance_install_319(void);

/* tersafe_bypass.c (3.19): runtime unpack bypass on the real packed retail exe;
 * installs in-process kernel32 A-hooks from DllMain so TerSafe.dll on disk
 * stays stock retail and never loads/initialises. */
int tersafe_bypass_install_319(void);

/* match.c: cx_match */
#define DEFAULT_JOIN_PORT 28960 /* connect, cx_match and the browser */
void match_register(void);
int match_leave_match(const char *who); /* disconnect + wait for lobby (worker
                                           thread); 0 = timed out */
int match_room_leave(
    const char *who); /* room.leave + wait (worker thread); 0 = timed out */
int match_room_create(const char *who); /* room.create + wait until the room
                                           exists (worker thread) */
void match_join(const char *ip, unsigned short port, const char *password,
                const char *map, const char *mode); /* any thread */
void match_join_direct(const char *ip, unsigned short port,
                       const char *password, const char *map,
                       const char *mode); /* bypasses FastDL preflight */
int match_current_target(char *ip, size_t ipn,
                         unsigned short *port); /* last cx_match/connect target;
                                                  any thread, 0 = none */

/* fastdl.c: HTTP FastDL downloader & join preflight (3.19) */
void fastdl_register(void);
void fastdl_start(void);
void fastdl_cancel(void);
int fastdl_is_active(void);
int fastdl_ui_visible(void);
int fastdl_is_allowed(void);
void fastdl_dismiss_error(void);
void fastdl_retry_last(void);
const char *
match_last_target(void); /* "ip port" of the last join, "" before one */
void match_set_last_target(
    const char *ip,
    int port); /* record private/host target for match_last_target() */

/* fps.c / turn_speed.c: kept dvar values, re-applied by timescale.c */
int fps_install_319(void);
void fps_load_config(void);
void fps_keep(void);
void fps_register(void);
void turn_speed_load_config(void);
void menu_features_start_319(void); /* 3.19: hide menu buttons with no backend,
                                       set the menu theme (ui_theme) */
void menu_features_register(void);  /* 3.19: cx_menu, cx_uitheme */
void turn_speed_keep(void);
void turn_speed_register(void);

/* r1xo_qol.c (3.19): ultrawide aspect ratio, unfocused audio mute, IW4x FOV/ADS, visual clarity, Tencent bloat stubs */
void r1xo_qol_install_early_319(void);
void r1xo_qol_report_early(void);
void r1xo_qol_load_config(void);
void r1xo_qol_keep(void);
void r1xo_qol_frame_319(void);
void r1xo_qol_register(void);

/* timescale.c: time scale guard */
DWORD WINAPI timescale_guard(LPVOID unused);
DWORD WINAPI
keep_thread_319(LPVOID unused); /* 3.19: fps_keep + turn_speed_keep +
                                   movement_keep + legacy_anims_keep */

/* rcon.c: cx_rcon */
int rcon_exec(const char *line, char *reply,
              size_t reply_size); /* blocking; 1 = the server answered */
void rcon_target_info(
    char *target, size_t target_size, int *is_local,
    int *default_password); /* where rcon goes, whether it is this PC, whether
                               the password is the built-in default */
void rcon_register(void);
void rcon_forget_private(
    void); /* delete the backend's private_server.txt (a browser/cx_match join
              must not use the devmap server) */
void match_state_dump(const char *why); /* 3.19 leave/join state diagnostic */
int rcon_preload_keep(
    const char *map,
    const char *mode); /* 3.19: preloadmap + keep the preload through the join's
                          gamestate (worker thread); 1 = both zones loaded */
void rcon_expect_room(
    const char *map,
    const char *mode); /* 3.19: the next room start (90 s) preloads these, not
                          the room's default map */
void chat_register(void); /* chat.c: the chat box and message mode send say to
                             the game server in a match */
/* emoji.c (3.19): ":heart:" in a chat line becomes the game's own inline icon
 * (cx_emoji; chat_emoji in r1xo.ini) */
void emoji_register(void);
int chat_line_open_319(void); /* chat.c: 1 while the 3.19 IW chat line takes the
                                 keyboard (rawmouse.c holds the view) */
void compat_register(
    void); /* compat.c: r1_compat in the connect userinfo, cx_compat */
void compat_server_answer(
    const char *server_compat); /* the server's r1_compat from getinfo ("" = not
                                   declared) */
void textcolor_register(void);  /* textcolor.c: IW4x colour codes ^0..^K (both
                                   builds), cx_textcolors */
const char *textcolor_sample(
    void); /* cx_textcolors show: a line of every code, NULL when off */
void textcolor_set_custom(
    const char *rgb); /* "r g b" 0..1, the server's sv_customTextColor */

/* weapon_anims.c: bg_weaponSwapStyle, IW4 quick drop/raise clips (set by the
 * server) */
void weapon_anims_register(void);
void weapon_anims_start(void); /* queues the install on the game thread */
void weapon_anims_keep(void);  /* timescale guard: style 0 again in the lobby */
int weapon_anims_repair_db(void); /* placeholder clips take the clip one middle
                                     word shorter (game thread) */
/* match.c: the value slot of a loaded localized string (LocalizeEntry, asset
 * type 27), NULL when not loaded */
const char **localize_slot(const char *key);
/* localize.c: the same slot on whichever build g_engine names (QA or 3.19) */
const char **localize_entry_slot(const char *key);
void localize_register(
    void); /* localize.c: r1xo-english.txt + custom_localization.txt over the game's Chinese strings */
void localize_keep(void); /* timescale guard: queue a re-apply when the
                             connection state changes */
int localize_install_319(
    void); /* localize.c: early table load + SEH_StringEd_GetString lookup hook
              (3.19) */
int localize_playlist_install_319(
    void); /* localize.c: English playlist/category text over the publisher file
              (3.19) */
void wintitle_keep(void); /* wintitle.c: both keep loops; English game window
                             title off code page 936 */

/* private\src (its own repository, built only when present): the 3.19 bridge */
#ifdef R1_PRIVATE
void private_register(void);
void private_early(void); /* DllMain, memory patches before the game runs */
void private_background_early(
    void); /* background=1: the game's windows off the screen from the start */
void private_profile_ready(
    void); /* the profile is in place (pd_profile_ready) */
void private_profile_before(
    void); /* just before the saved profile is applied */
#endif

/* mod.c: cx_mod (GSC mods on the local server) */
void mod_register(void);
void mod_client_off(
    const char *folder); /* mod.c: run <folder>\client_off.cfg on the client
                            (undo what the mod set) */

/* movement.c: iw4x movement dvars in the client's prediction (the server sends
 * their values) */
void movement_register(void);
void movement_start(void); /* queues the install on the game thread */
void movement_keep(void);  /* timescale guard: defaults back in the lobby */

/* legacy_anims.c (3.19): bg_legacyAnims, MW2 weapon behaviour for MW2 guns (the
 * server sends the value) */
void legacy_anims_register(void);
void animclothing_register(void); /* animclothing.c: a vest's animated piece
                                     (dog) in a match, cx_animclothing */
void animclothing_install_319(void);
void legacy_anims_start(void); /* queues the install on the game thread */
void legacy_anims_keep(
    void); /* keep_thread_319: apply / restore, 0 in the lobby */
/* weapon_anims.c: the clip bundles (R1XA), also for 3.19 */
int weapon_anims_load_bundle(const char *file); /* clips built */
void *weapon_anims_bundle_clip(const char *name);
int weapon_anims_bundle_refresh(int *names_checked); /* ids that had changed */

/* r1xo_fsr1.cpp (3.19): AMD FidelityFX Super Resolution 1.0 (EASU + RCAS, D3D9 SM3.0) */
void r1xo_fsr1_install_early_319(void);
void r1xo_fsr1_report_early(void);
void r1xo_fsr1_load_config(void);
void r1xo_fsr1_register(void);
void r1xo_fsr1_release_resources(void);

#endif
