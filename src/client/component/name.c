/* ---- player name ----
 * The `name` dvar defaults to dw_username (sub_4691C0). With no Demonware account name, dw_username keeps
 * "unknown_user" and sub_6CA5B0 replaces it with the first 9 characters of the Windows user name plus "Client"
 * (GetUserNameA in sub_643770), which is where "aClient" came from. The launcher passes +set dw_username; this
 * thread also sets the name dvar from r1-mod.ini ([r1-mod] name=, default player) once the lobby is up, through
 * cx_name so it runs on the game thread. */
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"

/* ---- 3.19 ----
 * dw_username starts as "unknown_user" and sub_7E84A0 turns it into <Windows user name>Client (a1Client for a user
 * called "a"). The player name dvar is registered under a numeric id, so it is found by value: every string dvar
 * that still holds the old dw_username is set to the new name too. Dvar_SetString (0x771240, esi = dvar, cdecl
 * string) is the engine's own setter and is not refused by the dvar flags like the `set` command. */
#define EA319_DVAR_SET_STRING 0x771240u

static void dvar_set_string_319(unsigned char *d, const char *value)
{
    void *fn = (void *)A(EA319_DVAR_SET_STRING);
    __asm {
        push value
        mov esi, d
        call fn
        add esp, 4
    }
}

static void cx_name_319(const char *name)
{
    unsigned char *user = Dvar_FindVar("dw_username");
    char old[64] = "", nm[96];
    int b, n, changed = 0;
    if (!user) {
        out("cx_name: dw_username not registered yet\n");
        return;
    }
    __try {
        const char *cur = *(const char **)(user + 12);
        if (cur)
            strncpy(old, cur, sizeof old - 1);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        old[0] = 0;
    }
    if (strcmp(old, name) == 0)
        return;
    dvar_set_string_319(user, name);
    changed++;
    if (old[0]) {
        __try {
            for (b = 0; b < 1024; b++) {
                unsigned char *d = ((unsigned char **)A(g_engine->dvar_hash))[b];
                for (n = 0; d && n < 256; n++) {
                    const char *cur = d[8] == 7 && d != user ? *(const char **)(d + 12) : NULL;
                    if (cur && strcmp(cur, old) == 0) {
                        const char *dn = *(const char **)d;
                        _snprintf(nm, sizeof nm - 1, "%s", dn ? dn : "?");
                        nm[sizeof nm - 1] = 0;
                        dvar_set_string_319(d, name);
                        out("cx_name: dvar %s also set\n", nm);
                        changed++;
                    }
                    d = *(unsigned char **)(d + 0x48);
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            out("cx_name: dvar table walk stopped by a fault\n");
        }
    }
    out("cx_name: player name \"%s\" (was \"%s\", %d dvar%s)\n", name, old, changed, changed == 1 ? "" : "s");
}

/* cx_notutorial   turns the onboarding help overlays off. The lobby's guide overlays (equipment slot arrows and the
 * like) ask GetDisabledOnboardHelp (sub_688400), which reads the string dvar "3402" (registered with default "0" by
 * sub_601C50): "1" answers "all", a comma list names single helps (onboard_help_<name>). Normally the publisher
 * config fills it. */
static void __cdecl cmd_cx_notutorial(void)
{
    unsigned char *d = Dvar_FindVar("3402");
    if (!d || d[8] != 7) {
        out("cx_notutorial: dvar 3402 not registered yet\n");
        return;
    }
    dvar_set_string_319(d, "1");
    out("cx_notutorial: onboarding help overlays off (dvar 3402 = 1)\n");
}

/* cx_name <new name>   sets the player name dvar, which the connect userinfo base64-encodes */
static void __cdecl cmd_cx_name(void)
{
    unsigned char *d;
    char name[64], cmd[160];
    const char *dvar_name;
    if (g_engine && g_engine->build == BUILD_RETAIL_319) {
        if (Cmd_Argc() < 2) {
            unsigned char *user = Dvar_FindVar("dw_username");
            out("name = \"%s\" (dw_username)\n", user ? *(const char **)(user + 12) : "?");
        } else {
            cx_name_319(Cmd_Argv(1));
        }
        return;
    }
    d = *(unsigned char **)A(VA_NAME_DVAR);
    if (!d) {
        out("cx_name: name dvar not registered yet\n");
        return;
    }
    dvar_name = *(const char **)d;
    if (Cmd_Argc() < 2) {
        out("name = \"%s\" (dvar %s)\n", name_dvar_value(), dvar_name);
        return;
    }
    strncpy(name, Cmd_Argv(1), sizeof name - 1);
    name[sizeof name - 1] = 0;
    if (strlen(name) > 31) {
        name[31] = 0;
        out("cx_name: truncated to 31 bytes\n");
    }
    /* The console `set` path passes source 1/2 to Dvar_SetValueCore, which refuses dvars flagged
     * 0x2800 (this one is 0x2000). Source 0 is what engine code uses, so call it directly; the
     * command handler already runs on the game thread. */
    ((int (__cdecl *)(int, void *, float, float, float, int))A(0x632150u))((int)d, name, 0, 0, 0, 0);
    _snprintf(cmd, sizeof cmd - 1, "dvar %s now \"%s\"\n", dvar_name, name_dvar_value());
    cmd[sizeof cmd - 1] = 0;
    out("cx_name: %s", cmd);
}

void name_register(void)
{
    command_add("cx_name", cmd_cx_name);
    if (g_engine && g_engine->build == BUILD_RETAIL_319)
        command_add("cx_notutorial", cmd_cx_notutorial);
}

static void config_name(char *name, size_t n)
{
    char ini[MAX_PATH];
    _snprintf(ini, sizeof ini, "%sr1-mod.ini", g_dir);
    GetPrivateProfileStringA("r1-mod", "name", "player", name, (DWORD)n, ini);
}

DWORD WINAPI name_thread(LPVOID unused)
{
    char name[64], cmd[128];
    int i;
    (void)unused;
    config_name(name, sizeof name);
    if (!*name)
        return 0;
    for (i = 0; i < 480 && (dw_live_state() != 2 || !*(unsigned char **)A(VA_NAME_DVAR)); i++)
        Sleep(250);
    Sleep(1000);
    if (strcmp(name_dvar_value(), name) != 0) {
        _snprintf(cmd, sizeof cmd - 1, "cx_name \"%s\"\n", name);
        cmd[sizeof cmd - 1] = 0;
        Cbuf_AddText(cmd);
    } else {
        out(BRAND_LOG_PREFIX "player name \"%s\"\n", name);
    }
    return 0;
}

/* 3.19: apply [r1-mod] name= a few seconds after start-up and again once the lobby is up, since the engine writes
 * <user>Client into dw_username during its own start-up and the login can replace it */
DWORD WINAPI name_thread_319(LPVOID unused)
{
    char name[64], cmd[128];
    static const int waits[] = {4000, 8000, 20000};
    int i;
    (void)unused;
    config_name(name, sizeof name);
    if (!*name)
        return 0;
    for (i = 0; i < 3; i++) {
        Sleep(waits[i]);
        _snprintf(cmd, sizeof cmd - 1, "cx_name \"%s\"\n", name);
        cmd[sizeof cmd - 1] = 0;
        Cbuf_AddText(cmd);
        Cbuf_AddText("cx_notutorial\n");
    }
    return 0;
}
