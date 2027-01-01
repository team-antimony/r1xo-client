/* r1-mod overlay: an in-game console and a server browser drawn with Dear ImGui over the
 * game's Direct3D 9 device. The QA build compiled IW4's console out, so both are r1-mod's own.
 *
 * overlay.cpp is C++, the rest of the client is C; this header is the whole interface between them. */
#ifndef R1_OVERLAY_H
#define R1_OVERLAY_H

#include <stdint.h>

#include "version.h"
#include "compat.h"

#ifdef __cplusplus
extern "C" {
#endif

/* provided by console.c */
uintptr_t r1_addr(unsigned ida_va);                 /* IDA address -> runtime address */
const char *r1_build(void);                         /* "build N", from the game exe's version resource */
void r1_log(const char *fmt, ...);                  /* r1xo.log, the console window and the overlay */
void r1_exec(const char *line);                     /* the console line runner (dvar, cmdlist, help, Cbuf) */
const char *r1_dir(void);                           /* folder of r1xo.dll, ends with a backslash */
/* Calls back once per engine command (d NULL) and dvar (d described) whose name starts
 * with prefix, case-insensitively, stopping after max matches. Returns the number of matches. */
/* a dvar as the console shows it (text in the game's code page: GBK on these builds) */
struct r1_dvar {
    int type;             /* 0 bool, 1 float, 2-4 vec2-vec4, 5 int, 6 enum, 7 string, 8 color, else unknown */
    char type_name[12];   /* "bool", "int", ... */
    char value[192];      /* current value, an enum by name */
    char reset[192];      /* default (reset) value, same form */
    char domain[256];     /* what it accepts: "0 / 1", "0 .. 200", "a | b | c", "text", "r g b a (0..1)" */
    int is_default;       /* value == reset */
};
/* cb gets d == NULL for an engine command */
int r1_complete(const char *prefix, int max, void (*cb)(const char *name, const struct r1_dvar *d, void *ctx),
                void *ctx);
/* a command's argument forms (" | " between them, "" for none) and short description; 0 when it has no entry */
int r1_command_usage(const char *name, const char **args, const char **desc);

/* provided by stats.c: a read-only view for the stats panel (safe on the render thread) */
struct stats_view {
    int on, level, max_level, prestige, max_prestige, xp, flags, weapon_xp, gate_flags, overrides, replaced, tables;
    int cp, coins, has_wallet; /* 3.19 wallet: COD points and coins (-1 = left alone); has_wallet is 0 on QA */
};
struct stats_flag_row {
    char name[64];
    int index, live, profile, override; /* profile / override: -1 when the overlay has none */
};
struct stats_inv_row {
    int item_id;
    const char *name;
    const char *category;
    int live;    /* live in-memory client DemonWare inventory count (-1 if not loaded) */
    int backend; /* last synced backend store319.sqlite count (-1 if unknown) */
};
void stats_get_view(struct stats_view *v);
int stats_find_flags(const char *text, struct stats_flag_row *rows, int max);
int stats_get_inventory(struct stats_inv_row *rows, int max);

/* provided by binds.c: a key or mouse message bound with cx_bind, taken (1) or left to the game (0) */
int binds_key(unsigned msg, uintptr_t wparam, intptr_t lparam);
/* provided by rawmouse.c (cx_rawinput): WM_INPUT (none reach the game window now), focus changes, and the game window handed to the raw input thread */
void rawmouse_input(intptr_t lparam);
void rawmouse_focus(void);
void rawmouse_frame(void *hwnd);
/* provided by textcolor.c */
void textcolor_set_custom(const char *rgb);         /* "r g b" 0..1 for ^; text (the server's sv_customTextColor) */
/* provided by collision.c (render thread): the debug collision scene of the frame being drawn, polygons in screen
 * pixels. fill / line are IM_COL32 colours (alpha 0 = not drawn). The arrays live until the next call. */
struct coll_poly {
    unsigned start;       /* first vertex */
    unsigned short count; /* vertices */
    unsigned fill, line;
};
struct coll_scene {
    int npoly;
    const struct coll_poly *poly;
    const float (*vert)[2];
};
int collision_active(void);                  /* a scene is wanted this frame */
void collision_scene(struct coll_scene *out);
/* provided by devgui.c (3.19): the DevGui's rendering dvars, sun and day cycle. Reads are safe on the render thread;
 * changes are queued and applied on the main thread. */
struct devgui_dvar {
    const char *group, *label; /* label: IW4's name for the dvar, or what it does with the engine's number */
    unsigned ptr;              /* IDA address of the global holding the dvar pointer */
};
struct devgui_dvar_state {
    int ok, type, cheat, changed; /* type as struct r1_dvar; cheat: the engine flags it as a cheat */
    char engine_name[24];         /* the name the engine registered (a number for most) */
    unsigned raw[4], reset[4];    /* current and default value, as the engine stores them */
    float min, max;               /* the domain (ints converted) */
    int enum_count;
    const char *enum_names[32];
};
struct devgui_sun {
    int dir_on, color_on, cycle_on, cycle_run;
    float yaw, pitch;             /* degrees: the direction the light comes from */
    float color[3], intensity;
    float hour, day_minutes;      /* day cycle: hour 0..24, real minutes per day */
    float night_ambient;          /* light grid intensity at night */
    /* read only: the map's own sun */
    int have_original, original_colour_found;
    float orig_dir[3], orig_color[3];
};
int devgui_dvar_count(void);
const struct devgui_dvar *devgui_dvar_row(int i);
int devgui_dvar_read(int i, struct devgui_dvar_state *s);
void devgui_dvar_set(int i, const unsigned *raw);
void devgui_dvar_reset(int i);
void devgui_reset_all(void);
int devgui_allowed(void);     /* changes allowed: not in a match, or the server allows cheats */
void devgui_sun_get(struct devgui_sun *s);
void devgui_sun_set(const struct devgui_sun *s);
void devgui_angles_of(const float *dir, float *yaw, float *pitch);
/* provided by collision.c: the brushes nearest the camera or under the crosshair, for the DevGui's collision tab */
struct coll_brush_info {
    int index;
    unsigned contents;
    float dist;
    char kinds[64], material[64];
};
int collision_nearest(struct coll_brush_info *out, int max); /* any thread */
int collision_aimed(struct coll_brush_info *out);            /* the brush under the crosshair; 0 when none */
struct coll_settings {
    int mode, max, hook_ok, last_brushes, path_mode;
    float dist, alpha, path_time, path_speed;
    long path_points;
    char filter[128], index[64];
};
void collision_get_settings(struct coll_settings *s);
/* provided by gamepad.c (3.19): the controller as the DevGui's Controller tab shows it */
#define GP_VIEW_SETS    16
#define GP_VIEW_BUTTONS 16
struct gp_view {
    int on, installed, connected, last_pad, playstation, prompt_sites;
    long presses;
    char source[32];              /* "xinput1_4.dll", "DualSense", ... */
    unsigned short buttons;       /* XInput bits */
    unsigned char lt, rt;
    short lx, ly, rx, ry;
    int nset;
    struct {
        const char *name, *help;
        float value, lo, hi, def;
    } set[GP_VIEW_SETS];
    struct {
        const char *name, *label; /* cx_gpadbind's name; the prompt shown for it */
        unsigned short mask;      /* XInput bit, 0 for a trigger */
        char action[32];
    } button[GP_VIEW_BUTTONS];
};
void gamepad_get_view(struct gp_view *v);
int gamepad_action_names(const char **names, int max);
void gamepad_input_kbm(void);         /* a key or mouse button went down: prompts go back to the keyboard's */
int gamepad_prompts_active(void);
/* provided by compat.c */
void compat_server_answer(const char *server_compat); /* the server's r1_compat from getinfo ("" = not declared) */

/* The engine globals the overlay reads, as IDA addresses of the running build (render.c picks them). */
struct overlay_engine {
    unsigned device;      /* IDirect3DDevice9 * the renderer draws with */
    unsigned hwnd;        /* HWND of the main game window */
    unsigned keycatchers; /* int; bit 0 is IW4's KEYCATCH_CONSOLE (the game frees the mouse while set) */
    unsigned connstate;   /* int; 1..8 while a match connects and loads */
    int console_only;     /* 1: no server browser (its code reads QA addresses) and no stats panel unless stats_panel */
    int stats_panel;      /* with console_only: the stats panel (F7, cx_statspanel) still runs (3.19) */
};

/* provided by overlay.cpp */
void overlay_start(const struct overlay_engine *e); /* reads r1xo.ini */
void overlay_render_scene(void);                    /* render thread, inside the frame's last scene */
void overlay_print(const char *text);               /* appends text (may hold several lines) to the console */
void overlay_game_frame(void);                      /* main thread, once per frame: input focus upkeep */
void overlay_toggle_browser(void);                  /* cx_browser */
void overlay_browser_join(const char *address);     /* cx_browser_join <ip:port>: the browser's join for a listed server */
void overlay_browser_join_pw(const char *address, const char *password); /* Scaleform join with optional password */
void overlay_browser_refresh(void);                 /* cx_browser_refresh */
struct r1_browser_server {
    char address[32];
    char host[128];
    char map[64];
    char gametype[32];
    int ping, clients, humans, maxclients;
    int password, answered;
    char blocked[200];
};
/* Copies the current server browser list under lock; returns server count, writes status/refreshing/seq. */
int overlay_browser_snapshot(struct r1_browser_server *out, int max, char *status, int status_size, int *refreshing,
                             unsigned *seq);
void overlay_toggle_stats(void);                    /* cx_statspanel */
void overlay_toggle_devgui(void);                   /* cx_devgui (3.19) */
void overlay_devgui_tab(int tab);                   /* cx_devgui tab <n>: opens the panel on that tab (0-3) */
int overlay_frame_times(float *out, int max);       /* last drawn-frame intervals in ms, oldest first (cx_frametime) */
void overlay_frame_times_reset(void);                /* also clears the input-wait numbers below */
/* the longest wait (ms) of the window procedure before an input message went on while a panel was open, how many
 * input messages were timed and how many waited over 1 ms, since the last reset */
void overlay_input_stats(double *max_ms, long *count, long *over_1ms);
int pumpfix_fast_cursor(void);                      /* pumpstats.c: cx_pumpfix on (WM_NCHITTEST / WM_SETCURSOR shortcut) */
int pumpstats_enabled(void);                        /* pumpstats.c: cx_pumpstats telemetry active */
void overlay_msg_stats_print(void);                /* cx_pumpstats: the game's window procedure per message class */
void overlay_msg_stats_reset(void);
void overlay_set_console(int open);                /* cx_console: -1 toggles */
void overlay_shot(const char *path);                /* cx_shot: the next frame to a BMP */
/* asks the server being joined for its name and message of the day (sv_motd), shown as the loading-screen tip */
void overlay_motd_query(const char *ip, unsigned short port);
/* 1 and the last answer's name and message (UTF-8, colour codes kept) when one arrived for the current join */
int overlay_motd_get(char *host, int host_size, char *motd, int motd_size);

#ifdef __cplusplus
}
#endif

#endif
