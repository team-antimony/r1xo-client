/* r1-mod overlay: an in-game console and a server browser drawn with Dear ImGui over the
 * game's Direct3D 9 device. The QA build compiled IW4's console out, so both are r1-mod's own.
 *
 * overlay.cpp is C++, the rest of the client is C; this header is the whole interface between them. */
#ifndef R1_OVERLAY_H
#define R1_OVERLAY_H

#include <stdint.h>

#include "version.h"

#ifdef __cplusplus
extern "C" {
#endif

/* provided by console.c */
uintptr_t r1_addr(unsigned ida_va);                 /* IDA address -> runtime address */
void r1_log(const char *fmt, ...);                  /* r1-mod.log, the console window and the overlay */
void r1_exec(const char *line);                     /* the console line runner (dvar, cmdlist, help, Cbuf) */
const char *r1_dir(void);                           /* folder of r1-mod.dll, ends with a backslash */
/* Calls back once per engine command (value NULL) and dvar (value formatted) whose name starts
 * with prefix, case-insensitively, stopping after max matches. Returns the number of matches. */
int r1_complete(const char *prefix, int max, void (*cb)(const char *name, const char *value, void *ctx),
                void *ctx);

/* provided by overlay.cpp */
void overlay_start(void);                           /* reads r1-mod.ini */
void overlay_render_scene(void);                    /* render thread, inside the frame's last scene */
void overlay_print(const char *text);               /* appends text (may hold several lines) to the console */
void overlay_game_frame(void);                      /* main thread, once per frame: input focus upkeep */
void overlay_toggle_browser(void);                  /* cx_browser */

#ifdef __cplusplus
}
#endif

#endif
