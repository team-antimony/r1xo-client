/* r1-mod launcher: what main.c (the launch itself), profiles.c and gui.c share.
 *
 * Settings live in r1-mod.ini next to the exe, [r1-mod] section; r1-mod.dll reads and writes the same file, so it
 * is always the active profile. Other profiles are kept whole in profiles\<name>.ini and swapped in
 * (profiles.c); [launcher] profile= in r1-mod.ini names the active one. */
#pragma once
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define SECTION "r1-mod"
#define LAUNCHER_SECTION "launcher"

extern char g_dir[MAX_PATH]; /* the exe's folder, with a trailing backslash */
extern char g_ini[MAX_PATH]; /* <g_dir>r1-mod.ini */

/* all launcher output: stdout, or the window's log once gui.c sets a sink (called from any thread) */
void say(const char *fmt, ...);
extern void (*g_say_sink)(const char *text);

void cfg(const char *key, const char *def, char *out, DWORD n);
void write_default_ini(void);
/* [launcher] account= / account_from= of the active profile, made when missing; adopt_current_name = 0 for a new
 * profile, which must not take over the progress of the name it was copied with */
int account_ensure(int adopt_current_name);
int wine_version(char *out, size_t n); /* 1 under Wine / Proton, with its version */

struct launch_opts {
    int wait;       /* wait for the client to exit */
    int skip_intro; /* -1: r1-mod.ini decides */
    int is319;      /* -1: r1-mod.ini decides */
};
/* the whole launch: backend, client, patches, injection. 0 = the client started (and, with wait, exited) */
int launch_game(const struct launch_opts *o);
/* pid of a running QA or 3.19 client named in r1-mod.ini, 0 if none */
DWORD any_client_running(void);

/* profiles.c */
#define PROFILE_NAME_MAX 48
#define PROFILE_MAX 64
void profile_active(char *out, size_t n);
int profile_list(char names[][PROFILE_NAME_MAX], int max); /* sorted, the active one included */
int profile_valid_name(const char *name);
int profile_save(void);                    /* r1-mod.ini -> profiles\<active>.ini */
int profile_switch(const char *name);      /* a new name starts as a copy of the active profile */
int profile_rename(const char *new_name);  /* the active one */
int profile_delete(const char *name);      /* not the active one */

/* gui.c */
int gui_run(void);
