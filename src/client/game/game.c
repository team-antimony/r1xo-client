/* Engine functions called by r1-mod; addresses in game.h. */
#include "std_include.h"
#include "game/game.h"

uintptr_t g_delta;

typedef const char *(__cdecl *Cmd_Argv_t)(int);
typedef unsigned char *(__cdecl *Dvar_FindVar_t)(const char *);

void Cbuf_AddText(const char *text)
{
    void *fn = (void *)A(VA_CBUF_ADDTEXT);
    __asm {
        mov eax, text
        xor ecx, ecx
        call fn
    }
}

int Cmd_Argc(void)
{
    int depth = *(int *)A(VA_CMD_DEPTH);
    return ((int *)A(VA_CMD_ARGC))[depth];
}

const char *Cmd_Argv(int i)
{
    return ((Cmd_Argv_t)A(VA_CMD_ARGV))(i);
}

unsigned char *Dvar_FindVar(const char *name)
{
    return ((Dvar_FindVar_t)A(VA_DVAR_FIND))(name);
}

const char *name_dvar_value(void)
{
    unsigned char *d = *(unsigned char **)A(VA_NAME_DVAR);
    const char *v;
    if (!d)
        return "";
    __try {
        v = *(const char **)(d + 12);
        return v ? v : "";
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return "";
    }
}

int dw_live_state(void)
{
    __try {
        unsigned char *o = *(unsigned char **)A(VA_DW_LIVE);
        return o ? *(int *)(o + 500) : -1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

const char *table_cell(const unsigned char *t, int row, int col)
{
    int cols = *(const int *)(t + 4), rows = *(const int *)(t + 8);
    const char *s;
    if (row < 0 || row >= rows || col < 0 || col >= cols)
        return "";
    s = *(const char *const *)(*(const unsigned char *const *)(t + 12) + 8 * (row * cols + col));
    return s ? s : "";
}

const unsigned char *find_table(const char *name)
{
    typedef void *(__cdecl *req_t)(int, const char *, int);
    __try {
        return (const unsigned char *)((req_t)A(VA_DB_REQUEST))(37, name, 1);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return NULL;
    }
}
