/* ---- third person (h1-mod's cg_thirdPerson) ----
 * Both builds kept IW4's third-person camera dvars: cg_thirdPerson (bool), cg_thirdPersonRange (float, 120),
 * cg_thirdPersonAngle (float, 0). They are cheat-protected (flag 4), as in IW4 and h1-mod, so in a match r1-mod only
 * turns the camera on while the server's sv_cheats (the client's copy, set from the server info) is 1, e.g. after
 * cx_devmap on your own server; when cheats go off it puts the camera back. Outside a match there is no player to
 * look at, so the setting just waits.
 *
 *            cg_thirdPerson  cg_thirdPersonRange  cg_thirdPersonAngle  sv_cheats   (pointers to the dvar)
 *   3.19     0x1C166C4       0x1C24B3C            0x1C24E58            0x7ABED7C
 *   QA       0x1A15C58       0x1A200B8            0x1A20390            0x315457C
 * Values sit at +0x0C (bool byte / float), modified flag at +0x09 (tools/data/dvars319.tsv).
 * r1-mod.ini third_person=0|1, third_person_range=, third_person_angle=; cx_thirdperson changes and saves them. */
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"

enum { TP_ON, TP_RANGE, TP_ANGLE, TP_CHEATS, TP_COUNT };
static const unsigned g_va319[TP_COUNT] = {0x1C166C4u, 0x1C24B3Cu, 0x1C24E58u, 0x7ABED7Cu};
static const unsigned g_vaqa[TP_COUNT] = {0x1A15C58u, 0x1A200B8u, 0x1A20390u, 0x315457Cu};
#define CONNSTATE_ACTIVE 10

static volatile LONG g_want;        /* the player's setting */
static float g_range = -1.0f, g_angle = -1000.0f; /* < 0 / < -180: leave the game's value */
static int g_applied;               /* r1-mod turned the camera on */
static int g_frames;

static unsigned char *dvar(int which)
{
    unsigned va = (g_engine && g_engine->build == BUILD_RETAIL_319 ? g_va319 : g_vaqa)[which];
    unsigned char *d = NULL;
    __try {
        d = *(unsigned char **)A(va);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        d = NULL;
    }
    return d;
}

static int cheats_allowed(void)
{
    unsigned char *d = dvar(TP_CHEATS);
    return d && d[0x0C] != 0;
}

static void set_bool(unsigned char *d, int v)
{
    if (d && d[0x0C] != (unsigned char)v) {
        d[0x0C] = (unsigned char)v;
        d[0x09] = 1;
    }
}

static void set_float(unsigned char *d, float v)
{
    if (d && *(float *)(d + 0x0C) != v) {
        *(float *)(d + 0x0C) = v;
        d[0x09] = 1;
    }
}

/* main thread, every frame (render.c); checked a few times a second */
void thirdperson_frame(int connstate)
{
    int on;
    if (++g_frames % 15)
        return;
    on = g_want && connstate == CONNSTATE_ACTIVE && cheats_allowed();
    if (on) {
        set_bool(dvar(TP_ON), 1);
        if (g_range >= 0.0f)
            set_float(dvar(TP_RANGE), g_range);
        if (g_angle >= -180.0f)
            set_float(dvar(TP_ANGLE), g_angle);
        g_applied = 1;
    } else if (g_applied) {
        set_bool(dvar(TP_ON), 0);
        g_applied = 0;
    }
}

static void save_float(const char *key, float v)
{
    char ini[MAX_PATH], text[32];
    _snprintf(ini, sizeof ini, "%sr1-mod.ini", g_dir);
    _snprintf(text, sizeof text, "%g", (double)v);
    WritePrivateProfileStringA("r1-mod", key, text, ini);
}

/* cx_thirdperson [0|1] | range <units> | angle <degrees> */
static void __cdecl cmd_cx_thirdperson(void)
{
    char ini[MAX_PATH];
    const char *a = Cmd_Argc() >= 2 ? Cmd_Argv(1) : "";
    _snprintf(ini, sizeof ini, "%sr1-mod.ini", g_dir);
    if (!_stricmp(a, "range") && Cmd_Argc() >= 3) {
        g_range = (float)atof(Cmd_Argv(2));
        if (g_range < 0.0f) g_range = 0.0f;
        if (g_range > 1024.0f) g_range = 1024.0f;
        save_float("third_person_range", g_range);
    } else if (!_stricmp(a, "angle") && Cmd_Argc() >= 3) {
        g_angle = (float)atof(Cmd_Argv(2));
        if (g_angle < -180.0f) g_angle = -180.0f;
        if (g_angle > 360.0f) g_angle = 360.0f;
        save_float("third_person_angle", g_angle);
    } else if (a[0]) {
        InterlockedExchange(&g_want, atoi(a) != 0);
        WritePrivateProfileStringA("r1-mod", "third_person", g_want ? "1" : "0", ini);
    }
    out("third person: %s%s; range %g, angle %g\n", g_want ? "on" : "off",
        g_want ? (cheats_allowed() ? " (cheats allowed: active in a match)"
                                   : " (waits for a server with sv_cheats 1)")
               : "",
        g_range >= 0.0f ? (double)g_range : 120.0, g_angle >= -180.0f ? (double)g_angle : 0.0);
    out("usage: cx_thirdperson [0|1] | range <0-1024> | angle <-180-360>\n");
}

void thirdperson_register(void)
{
    char ini[MAX_PATH], text[32];
    _snprintf(ini, sizeof ini, "%sr1-mod.ini", g_dir);
    g_want = GetPrivateProfileIntA("r1-mod", "third_person", 0, ini) != 0;
    GetPrivateProfileStringA("r1-mod", "third_person_range", "", text, sizeof text, ini);
    if (text[0])
        g_range = (float)atof(text);
    GetPrivateProfileStringA("r1-mod", "third_person_angle", "", text, sizeof text, ini);
    if (text[0])
        g_angle = (float)atof(text);
    command_add("cx_thirdperson", cmd_cx_thirdperson);
}
