/* Engine functions called by r1-mod; addresses in game.h. */
#include "std_include.h"
#include <ctype.h>
#include "game/game.h"
#include "component/components.h"

uintptr_t g_delta;
volatile DWORD g_fault_expected_tid;
const struct engine *g_engine;

static const struct engine g_qa_3333 = {
    BUILD_QA_3333, "QA 3.3.3.3",
    VA_CMD_ARGV, VA_DVAR_FIND, VA_CMD_HEAD, VA_CMD_DISPATCH, VA_CMD_ARGC, VA_CMD_DEPTH, VA_DVAR_HASH,
};

static const struct engine g_retail_319 = {
    BUILD_RETAIL_319, "3.19.26.22",
    EA319_CMD_ARGV, EA319_DVAR_FIND, EA319_CMD_FUNCTIONS, 0, EA319_CMD_ARGC, EA319_CMD_LEVEL, EA319_DVAR_HASH,
};

/* The game's own name and numbers, all read from the running exe and the install it sits in (no debug data):
 *   name    the module name in the exe's export table, up to its first '_': every client build so far, renamed or
 *           not, names itself codoMP_client_shipRetail.exe there -> "codoMP"; without an export table, the version
 *           resource's InternalName
 *   retail  <Version> in TCLS\mmog_data.xml next to the exe (the launcher's record of the installed release:
 *           3.19.26.22, QA 3.3.3.3); the exe itself does not hold it. Left out when the file or tag is missing
 *   build   ProductVersion in the version resource, the number after its last dot (3.19 1649370, QA 0.0.0.983545)
 * e.g. "codoMP 3.19.26.22 build 1649370". g_engine->label is the fallback when nothing can be read. */
static int exe_export_name(char *out, size_t size)
{
    unsigned char *base = (unsigned char *)GetModuleHandleA(NULL);
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    __try {
        const char *name, *end;
        size_t n;
        if (!dir.VirtualAddress || dir.Size < sizeof(IMAGE_EXPORT_DIRECTORY))
            return 0;
        name = (const char *)base + ((IMAGE_EXPORT_DIRECTORY *)(base + dir.VirtualAddress))->Name;
        end = strchr(name, '_');
        if (!end)
            end = strchr(name, '.');
        n = end ? (size_t)(end - name) : strlen(name);
        if (n == 0 || n >= size)
            return 0;
        memcpy(out, name, n);
        out[n] = 0;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

/* <Version>...</Version> in TCLS\mmog_data.xml next to the exe */
static int retail_version(const char *exe_path, char *out, size_t size)
{
    char path[MAX_PATH], buf[8192], *v, *e;
    const char *slash = strrchr(exe_path, '\\');
    size_t n;
    FILE *f;
    if (!slash)
        return 0;
    _snprintf(path, sizeof path, "%.*s\\TCLS\\mmog_data.xml", (int)(slash - exe_path), exe_path);
    path[sizeof path - 1] = 0;
    f = fopen(path, "rb");
    if (!f)
        return 0;
    n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    v = strstr(buf, "<Version>");
    if (!v)
        return 0;
    v += 9;
    e = strstr(v, "</Version>");
    if (!e || e == v || (size_t)(e - v) >= size)
        return 0;
    for (n = 0; v + n < e; n++)
        if (!(isdigit((unsigned char)v[n]) || v[n] == '.'))
            return 0; /* only a plain dotted number */
    memcpy(out, v, (size_t)(e - v));
    out[e - v] = 0;
    return 1;
}

static int version_string(void *data, const char *key, char **value)
{
    struct { WORD lang, codepage; } *tr = NULL;
    char sub[80];
    UINT len = 0;
    if (!VerQueryValueA(data, "\\VarFileInfo\\Translation", (LPVOID *)&tr, &len) || len < 4)
        return 0;
    _snprintf(sub, sizeof sub - 1, "\\StringFileInfo\\%04x%04x\\%s", tr->lang, tr->codepage, key);
    sub[sizeof sub - 1] = 0;
    return VerQueryValueA(data, sub, (LPVOID *)value, &len) && *value && **value;
}

const char *engine_build_label(void)
{
    static char label[96];
    static volatile LONG done;
    if (done)
        return label;
    {
        char path[MAX_PATH] = "", name[48] = "", retail[32] = "", build[32] = "", *value = NULL, *dot;
        DWORD handle = 0, size = 0;
        void *data = NULL;
        GetModuleFileNameA(NULL, path, sizeof path);
        if (path[0] && (size = GetFileVersionInfoSizeA(path, &handle)) != 0 && (data = malloc(size)) != NULL &&
            GetFileVersionInfoA(path, 0, size, data)) {
            if (version_string(data, "ProductVersion", &value)) {
                dot = strrchr(value, '.');
                _snprintf(build, sizeof build - 1, "%s", dot ? dot + 1 : value);
            }
            if (!exe_export_name(name, sizeof name) && version_string(data, "InternalName", &value))
                _snprintf(name, sizeof name - 1, "%s", value);
        } else {
            exe_export_name(name, sizeof name);
        }
        free(data);
        retail_version(path, retail, sizeof retail);
        if (!name[0] && !build[0])
            _snprintf(label, sizeof label - 1, "%s", g_engine ? g_engine->label : "unknown build");
        else
            _snprintf(label, sizeof label - 1, "%s%s%s%s%s", name, retail[0] ? " " : "", retail,
                      build[0] ? " build " : "", build);
        label[sizeof label - 1] = 0;
    }
    done = 1;
    return label;
}

typedef const char *(__cdecl *Cmd_Argv_t)(int);
typedef unsigned char *(__cdecl *Dvar_FindVar_t)(const char *);

/* In another exe these addresses may not be mapped at all. Asked of the OS rather than left to a fault:
 * an injector can take an access violation before a __try around the read sees it (frida's default). */
static int readable(const void *p, size_t n)
{
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQuery(p, &mbi, sizeof mbi) || mbi.State != MEM_COMMIT ||
        (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) || !mbi.Protect)
        return 0;
    return (const unsigned char *)p + n <= (const unsigned char *)mbi.BaseAddress + mbi.RegionSize;
}

/* QA: Cbuf_AddText starts with push ebx / push esi / push edi / push imm32.
 * 3.19: Cmd_Argv is push ebp / mov ebp, esp / mov eax, [cmd level] / mov ecx, [ebp+8] /
 * cmp ecx, [eax*4 + cmd argc]; the two addresses make it specific to this build. */
int engine_detect(void)
{
    const unsigned char *p = (const unsigned char *)A(VA_CBUF_ADDTEXT);
    if (readable(p, 4) && !memcmp(p, "\x53\x56\x57\x68", 4)) {
        g_engine = &g_qa_3333;
        return 1;
    }
    p = (const unsigned char *)A(EA319_CMD_ARGV);
    if (readable(p, 18) && !memcmp(p, "\x55\x8B\xEC\xA1", 4) &&
        *(const unsigned *)(p + 4) == (unsigned)A(EA319_CMD_LEVEL) &&
        !memcmp(p + 8, "\x8B\x4D\x08\x3B\x0C\x85", 6) && *(const unsigned *)(p + 14) == (unsigned)A(EA319_CMD_ARGC)) {
        g_engine = &g_retail_319;
        return 1;
    }
    return 0;
}

/* 3.19 has no Cbuf_AddText to call: the engine inlines it. Same steps here, on cmd_text[0] under the
 * engine's own lock, which the QA call below does without. */
static void cbuf_add_319(const char *text)
{
    struct cmd_text { char *data; int maxsize; int cmdsize; } *ct = (struct cmd_text *)A(EA319_CMD_TEXT);
    CRITICAL_SECTION *lock = (CRITICAL_SECTION *)A(EA319_CMD_TEXT_LOCK);
    int len = (int)strlen(text), added = 0;
    EnterCriticalSection(lock);
    if (ct->data && ct->cmdsize + len < ct->maxsize) {
        memcpy(ct->data + ct->cmdsize, text, (size_t)len + 1);
        ct->cmdsize += len;
        added = 1;
    }
    LeaveCriticalSection(lock);
    if (!added)
        out(BRAND_LOG_PREFIX "the game's command buffer is full or not set up, line dropped\n");
}

void Cbuf_AddText(const char *text)
{
    void *fn;
    if (g_engine->build == BUILD_RETAIL_319) {
        cbuf_add_319(text);
        return;
    }
    fn = (void *)A(VA_CBUF_ADDTEXT);
    __asm {
        mov eax, text
        xor ecx, ecx
        call fn
    }
}

int Cmd_Argc(void)
{
    int depth = *(int *)A(g_engine->cmd_depth);
    return ((int *)A(g_engine->cmd_argc))[depth];
}

const char *Cmd_Argv(int i)
{
    return ((Cmd_Argv_t)A(g_engine->cmd_argv))(i);
}

unsigned char *Dvar_FindVar(const char *name)
{
    return ((Dvar_FindVar_t)A(g_engine->dvar_find))(name);
}

void Dvar_SetString(unsigned char *dvar, const char *value)
{
    void *fn;
    if (!dvar || !g_engine || g_engine->build != BUILD_RETAIL_319)
        return;
    fn = (void *)A(EA319_DVAR_SET_STRING);
    __asm {
        push value
        mov esi, dvar
        call fn
        add esp, 4
    }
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
        /* 3.19's sub_49CF30 is the same (type, name, 1) asset request; type 37 is the string table */
        return (const unsigned char *)((req_t)A(g_engine && g_engine->build == BUILD_RETAIL_319 ? 0x49CF30u : VA_DB_REQUEST))(
            37, name, 1);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return NULL;
    }
}
