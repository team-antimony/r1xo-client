/* ---- 3.19 Steam -> TCLS login bridge ----
 * The 3.19 client only draws its Friends panel (Game Friends / Tencent QQ, friend
 * invite) while its TCLS login state is on: the Scaleform builtin AS_IsTCLSLogOn
 * returns dword_331C5C0 == 1 (0x331C5C0 in the retail image, IDA base 0x400000).
 * The retail TCLS launcher is gone, so when the launcher enabled Steam this
 * thread turns that one gate on *after* the Demonware login has connected. Doing
 * it earlier makes the client take its TCLS auth path, which our backend does not
 * answer; the Friends panel only matters once the menus are up.
 *
 * The social data does not come from TCLS: the backend's friends store and the
 * Steam adapter supply friend records and turn a party invite to a Steam friend
 * into InviteUserToLobby.
 *
 * steam_tcls=0 in r1xo.ini turns the bridge off (the friends UI then stays
 * hidden, exactly as without Steam). 3.19 only; the QA build has no flag. */
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"

#define TCLS_LOGON_FLAG 0x331C5C0u

static volatile LONG g_on;
static HANDLE g_login_event;

static int is_319(void)
{
    return g_engine && g_engine->build == BUILD_RETAIL_319;
}

/* called from onboarding.c's 319 step hook, which the engine reaches only after
 * Demonware is live and the profile has been fetched */
void steam_bridge_login_seen(void)
{
    if (g_login_event)
        SetEvent(g_login_event);
}

static DWORD WINAPI bridge_thread(LPVOID unused)
{
    volatile LONG *flag = (volatile LONG *)A(TCLS_LOGON_FLAG);
    DWORD old;
    (void)unused;
    if (!VirtualProtect((void *)flag, sizeof *flag, PAGE_READWRITE, &old)) {
        out("tcls: cannot open the login flag (%lu); the friends UI stays hidden\n", GetLastError());
        InterlockedExchange(&g_on, 0);
        return 0;
    }
    if (g_login_event)
        WaitForSingleObject(g_login_event, INFINITE);
    if (!g_on) {
        VirtualProtect((void *)flag, sizeof *flag, old, &old);
        return 0;
    }
    out("tcls: login seen; friends UI unlocked (social data stays backend/Steam)\n");
    while (g_on) {
        if (*flag != 1)
            *flag = 1;
        Sleep(250);
    }
    VirtualProtect((void *)flag, sizeof *flag, old, &old);
    return 0;
}

void steam_bridge_start(void)
{
    char ini[MAX_PATH];
    const char *env;
    int enabled;
    if (!is_319())
        return;
    env = getenv("R1MOD_STEAM");
    r1cfg_ini_path(ini, sizeof ini);
    enabled = r1cfg_int(ini, "steam_tcls", 1);
    if (!env || strcmp(env, "1") || !enabled) {
        out("tcls: bridge off (R1MOD_STEAM=%s, steam_tcls=%d)\n", env && *env ? env : "unset", enabled);
        return;
    }
    if (InterlockedCompareExchange(&g_on, 1, 0) != 0)
        return;
    g_login_event = CreateEventA(NULL, TRUE, FALSE, NULL);
    CreateThread(NULL, 0, bridge_thread, NULL, 0, NULL);
    out("tcls: Steam bridge waiting for the Demonware login\n");
}
