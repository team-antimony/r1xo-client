/* ---- configstring checksum ----
 * CL_ParseGamestate compares the server's u32 against the client's checksum of its net-const-string assets
 * (QA: 0x46DEA0 against g_csChecksum 0x2DF7D90, computed by sub_5850B0; 3.19.26.22: 0x473180 against 0x77D8240,
 * computed by sub_661A30 from the ncs_* type-44 assets). The value differs by lobby path (QA Free For All
 * matchmaking 3852334052, room.create something else), so a private server cannot know it up front. Turning the
 * `jz` after the compare (QA 0x46E071, 3.19 0x4731B3) into `jmp` accepts any value; cx_cs shows the client's value
 * afterwards. On 3.19 that value is computed only when the first gamestate arrives. */
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"

struct cs_build {
    unsigned jz, checksum;
    unsigned char rel; /* the jz's displacement, the byte after 0x74 */
};
static const struct cs_build g_cs_qa = {0x46E071u, 0x2DF7D90u, 0x0F};
static const struct cs_build g_cs_319 = {0x4731B3u, 0x77D8240u, 0x3A};
static volatile LONG g_cschk_off;

static const struct cs_build *csb(void)
{
    return g_engine && g_engine->build == BUILD_RETAIL_319 ? &g_cs_319 : &g_cs_qa;
}

static int set_cschk(int off)
{
    unsigned char *p = (unsigned char *)A(csb()->jz);
    unsigned char want = off ? 0xEB : 0x74;
    DWORD old;
    if ((p[0] != 0x74 && p[0] != 0xEB) || p[1] != csb()->rel)
        return 0;
    if (!VirtualProtect(p, 1, PAGE_EXECUTE_READWRITE, &old))
        return 0;
    p[0] = want;
    VirtualProtect(p, 1, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 1);
    g_cschk_off = off;
    return 1;
}

void checksum_startup(void)
{
    if (!set_cschk(1))
        out("r1-mod: configstring checksum compare not recognised, cx_cs unavailable\n");
}

/* cx_cs [0|1]   configstring checksum check off (1, default) or on (0); prints the client's value */
static void __cdecl cmd_cx_cs(void)
{
    if (Cmd_Argc() >= 2 && !set_cschk(atoi(Cmd_Argv(1)) != 0))
        out("cx_cs: unexpected code at the checksum compare, not changed\n");
    out("configstring checksum check: %s, client value %u\n", g_cschk_off ? "ignored" : "enforced",
        *(unsigned *)A(csb()->checksum));
}

void checksum_register(void)
{
    command_add("cx_cs", cmd_cx_cs);
}
