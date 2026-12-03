/* ---- skip the start-up logo videos ----
 * Com_Init (sub_59C310, at 0x59CE36) and the renderer start-up (sub_465260, at 0x4655CF) queue
 * `autocinematic PUB_logo` and then CODO_logo only while dvars 2452 and 2628 are both 0, and `autocinematic none`
 * otherwise. Setting those dvars on the command line does not work (they read 0 after registration), so the first
 * `jnz` of each test is made a `jmp` to the `autocinematic none` branch. Patched from DllMain, before Com_Init runs.
 * 3.19 has the same two tests: the start-up one at 0x4FD7DE (-> 0x4FD806, sub_4FC330 queues `autocinematic none`)
 * and the renderer one at 0x5C0060 (-> 0x5C008E).
 * The launcher sets R1MOD_SKIP_INTRO=1 for the game with skip_intro=1 in r1-mod.ini or --skip-intro. */
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"

static const unsigned g_sites_qa[] = {0x59CE3Fu, 0x4655D2u};
static const unsigned g_sites_319[] = {0x4FD7DEu, 0x5C0060u};

static int jnz_to_jmp(unsigned va)
{
    unsigned char *p = (unsigned char *)A(va);
    DWORD old;
    if (p[0] == 0xEB)
        return 1;
    if (p[0] != 0x75) {
        out(BRAND_LOG_PREFIX "intro: site 0x%06x is %02x, not 0x75/0xEB (code not unpacked there yet?)\n", va, p[0]);
        return 0;
    }
    if (!VirtualProtect(p, 1, PAGE_EXECUTE_READWRITE, &old))
        return 0;
    p[0] = 0xEB;
    VirtualProtect(p, 1, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 1);
    return 1;
}

/* force_319: pick the 3.19 site table even when g_engine is not set yet (the runtime-unpack path calls
 * this from DllMain, before engine_detect can succeed, because Com_Init's one-time autocinematic check
 * runs long before wait_for_build()'s poll loop would otherwise let intro_install() run -- by then the
 * check has already executed and the patch would be too late). -1 = not asked for, otherwise the number
 * of sites patched (a mismatched byte at a site is logged: 0 of 2 there means that address was not yet
 * real code when this ran, not that this build is unrecognised). */
int intro_install(int force_319)
{
    char value[8];
    int i, n = 0;
    const unsigned *sites = (force_319 || (g_engine && g_engine->build == BUILD_RETAIL_319)) ? g_sites_319
                                                                                              : g_sites_qa;
    if (!GetEnvironmentVariableA("R1MOD_SKIP_INTRO", value, sizeof value) || value[0] != '1')
        return -1;
    for (i = 0; i < 2; i++)
        n += jnz_to_jmp(sites[i]);
    return n;
}

void intro_report(int patched)
{
    if (patched == 2)
        out(BRAND_LOG_PREFIX "start-up logo videos skipped\n");
    else if (patched >= 0)
        out(BRAND_LOG_PREFIX "logo video test not recognised at %d of 2 sites, the videos may still play\n", 2 - patched);
}
