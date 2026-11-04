/* ---- console commands ----
 * Each command needs a node in both lists: the executor walks VA_CMD_DISPATCH, while
 * Cmd_FindCommand and the registration code use VA_CMD_HEAD. A node can only be in one list. */
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"

#define MAX_COMMANDS 32

static struct { const char *name; command_fn fn; } g_defs[MAX_COMMANDS];
static int g_count;
static unsigned g_nodes[MAX_COMMANDS][2][3];

void command_add(const char *name, command_fn fn)
{
    if (g_count < MAX_COMMANDS) {
        g_defs[g_count].name = name;
        g_defs[g_count].fn = fn;
        g_count++;
    } else {
        out("r1-mod: too many commands, %s not registered\n", name);
    }
}

void command_register_all(void)
{
    unsigned **heads[2];
    int i, l;
    heads[0] = (unsigned **)A(VA_CMD_DISPATCH);
    heads[1] = (unsigned **)A(VA_CMD_HEAD);
    for (i = 0; i < g_count; i++) {
        for (l = 0; l < 2; l++) {
            g_nodes[i][l][1] = (unsigned)g_defs[i].name;
            g_nodes[i][l][2] = (unsigned)g_defs[i].fn;
            g_nodes[i][l][0] = (unsigned)*heads[l];
            *heads[l] = g_nodes[i][l];
        }
    }
}

int command_engine_count(void)
{
    unsigned *n = *(unsigned **)A(VA_CMD_HEAD);
    int count = 0;
    while (n && count < 4096) {
        n = (unsigned *)n[0];
        count++;
    }
    return count;
}
