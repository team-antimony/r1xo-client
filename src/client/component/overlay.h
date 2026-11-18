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
void r1_log(const char *fmt, ...);                  /* r1-mod.log, the console window and the overlay */
void r1_exec(const char *line);                     /* the console line runner (dvar, cmdlist, help, Cbuf) */
const char *r1_dir(void);                           /* folder of r1-mod.dll, ends with a backslash */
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
void stats_get_view(struct stats_view *v);
int stats_find_flags(const char *text, struct stats_flag_row *rows, int max);

/* provided by binds.c: a key or mouse message bound with cx_bind, taken (1) or left to the game (0) */
int binds_key(unsigned msg, uintptr_t wparam, intptr_t lparam);
/* provided by rawmouse.c (cx_rawinput): WM_INPUT, focus changes, and the per-frame registration on the game window */
void rawmouse_input(intptr_t lparam);
void rawmouse_focus(void);
void rawmouse_frame(void *hwnd);
/* provided by textcolor.c */
void textcolor_set_custom(const char *rgb);         /* "r g b" 0..1 for ^; text (the server's sv_customTextColor) */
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
void overlay_start(const struct overlay_engine *e); /* reads r1-mod.ini */
void overlay_render_scene(void);                    /* render thread, inside the frame's last scene */
void overlay_print(const char *text);               /* appends text (may hold several lines) to the console */
void overlay_game_frame(void);                      /* main thread, once per frame: input focus upkeep */
void overlay_toggle_browser(void);                  /* cx_browser */
void overlay_toggle_stats(void);                    /* cx_statspanel */
int overlay_frame_times(float *out, int max);       /* last drawn-frame intervals in ms, oldest first (cx_frametime) */
void overlay_frame_times_reset(void);
void overlay_shot(const char *path);                /* cx_shot: the next frame to a BMP */
/* asks the server being joined for its name and message of the day (sv_motd), shown as the loading-screen tip */
void overlay_motd_query(const char *ip, unsigned short port);
/* 1 and the last answer's name and message (UTF-8, colour codes kept) when one arrived for the current join */
int overlay_motd_get(char *host, int host_size, char *motd, int motd_size);

#ifdef __cplusplus
}
#endif

#endif
