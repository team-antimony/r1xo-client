/* ---- zones from your own 3.19.26.22 install, loaded by the QA client (experimental) ----
 * 3.19's zones are version 461, QA's 423. Comparing the two clients' zone loaders type by type (QA Load_XAsset
 * sub_49A320, stream reader sub_485280 with the size in ecx; 3.19 sub_498900 / sub_484A00) showed the same XFile
 * header (40 bytes), asset list (16-byte records) and, for most asset types, the same stream: physpreset,
 * collmaps, xmodelsurfs, xmodel, material, image, sounds, shaders, localize, rawfile, stringtable and more. The
 * techset differs: 3.19's has 49 technique slots (header 16 + 49 pointers = 212 bytes) where QA's has 48 (208), the
 * new one at index 46 (seen in 254 of 260 techsets present in both clients' common_mp: QA slots 46-47 are 3.19's
 * 47-48). Weapon, impactfx, gfx_map, menus and type 45 differ more and are not handled: a zone with them must not
 * be loaded this way. The skin library zones (common_marketplace_lite1: 1,090 models, 8,235 images; and
 * common_marketplace_lite) hold none of those.
 *
 * How, while a 461 zone loads (on the database thread):
 * - the version check (cmp eax, 423 at 0x48486B in sub_4847E0) accepts 461 and switches the techset reader;
 * - the techset reader sub_488A80 streams 212 header bytes instead of 208 (three immediates patched);
 * - the technique loop sub_488A10 runs over 49 slots (each technique still has to be read to stay in step with
 *   the stream) and then moves 3.19 slots 47-48 to QA's 46-47; the 212-byte block keeps the extra slot unused.
 * Zone files: <zones319_dir>\<name>.ff (r1-mod.ini zones319_dir = your 3.19 client_shipRetail\<language> folder)
 * for the names cx_zone319 asked for, through a CreateFileA import hook; r1-mod ships no game files.
 * Loaded with DB_LoadXAssets (sub_49F960) under zone flag 0x40, which nothing else in QA uses or frees. */
#include "std_include.h"
#include <ctype.h>
#include "game/game.h"
#include "component/components.h"

#define VA_VERSION_CMP     0x48486Bu /* cmp eax, 1A7h (5) ; jz short 0x484898 (2) */
#define VA_VERSION_OK      0x484898u
#define VA_VERSION_BAD     0x484872u
#define VA_TS_MEMSET_SIZE  0x488A91u /* push 0D0h: operand */
#define VA_TS_STREAM_SIZE  0x488AA8u /* mov ecx, 0D0h: operand */
#define VA_TS_ADVANCE_SIZE 0x488ABDu /* add dword_22C7284, 0D0h: operand */
#define VA_TECHNIQUES      0x488A10u /* technique pointer loop: push ecx; push esi; mov esi, [cur] (8 bytes) */
#define VA_TECHNIQUE_LOAD  0x488860u /* one MaterialTechnique, destination in eax and dword_1AD8B94 */
#define VA_TECH_CUR        0x1AD8F0Cu
#define VA_TECH_DEST       0x1AD8B94u
#define VA_STREAM_POS      0x22C7284u
#define VA_BLOCK_BASES     0x21F7DFCu
#define VA_DB_LOAD_XASSETS 0x49F960u /* cdecl (XZoneInfo *, count, sync); XZoneInfo = name, alloc, free */
#define VA_DB_BUCKETS      0x1BC9F20u
#define VA_DB_ENTRIES      0x1FC4E28u
#define DB_HASH_SIZE       0x13880u
#define ZONE_FLAG_319      0x40
#define QA_TECHNIQUES      48
#define TECHNIQUES_319     49
#define TECHNIQUE_ADDED    46

static const unsigned char g_version_orig[7] = {0x3D, 0xA7, 0x01, 0x00, 0x00, 0x74, 0x26};
static const unsigned char g_tech_orig[3] = {0x51, 0x56, 0x8B};
static volatile LONG g_mode461;       /* 1 while a version 461 zone streams */
static volatile LONG g_zones461, g_techsets461;
static uintptr_t g_version_ok, g_version_bad;
static unsigned char *g_tech_tramp;
static int g_installed;
static char g_dir319[MAX_PATH];

/* Materials: the per-technique state-bits array at +0x20 has 49 entries in 3.19 (one per technique, the new one at
 * index 46 again), so the bytes after it sit one later: texture count +0x51 (QA +0x50), constant count +0x52
 * (+0x51), state-bits count +0x53 (+0x52), state flags +0x54, camera region +0x55 (232 materials present in both
 * clients' common_mp, 2026-11-12). While a 461 zone streams, the reader takes its three counts one byte later
 * (disp8 at these addresses); after each material is read its header is rewritten to QA's: entry 46 dropped,
 * +0x4F..+0x57 moved down one. The extra state-bits entry the new technique used stays in the table, unused. */
#define VA_MAT_TEX_COUNT_DISP   0x488C9Au /* movzx eax, byte ptr [eax+50h] */
#define VA_MAT_CONST_COUNT_DISP 0x488CE9u /* movzx eax, byte ptr [eax+51h] */
#define VA_MAT_SB_COUNT_DISP    0x488D38u /* movzx eax, byte ptr [eax+52h] */
#define VA_MAT_READ_CALL        0x488DE9u /* call sub_488BD0 (the only caller), then DB_AddXAsset */
#define VA_MAT_READ             0x488BD0u
#define VA_MAT_SLOT             0x1AD8BB4u /* Material ** being loaded */
static uintptr_t g_mat_read;
static volatile LONG g_materials461;

static void set_techset_size(unsigned size)
{
    *(unsigned *)A(VA_TS_MEMSET_SIZE) = size;
    *(unsigned *)A(VA_TS_STREAM_SIZE) = size;
    *(unsigned *)A(VA_TS_ADVANCE_SIZE) = size;
    *(unsigned char *)A(VA_MAT_TEX_COUNT_DISP) = size == 212 ? 0x51 : 0x50;
    *(unsigned char *)A(VA_MAT_CONST_COUNT_DISP) = size == 212 ? 0x52 : 0x51;
    *(unsigned char *)A(VA_MAT_SB_COUNT_DISP) = size == 212 ? 0x53 : 0x52;
}

static void __cdecl material_to_qa(void)
{
    unsigned char *m;
    if (!g_mode461)
        return;
    m = **(unsigned char ***)A(VA_MAT_SLOT);
    memmove(m + 0x4E, m + 0x4F, 9);
    m[0x57] = 0;
    InterlockedIncrement(&g_materials461);
}

static __declspec(naked) void material_read_stub(void)
{
    __asm {
        call dword ptr [g_mat_read]
        pushad
        pushfd
        call material_to_qa
        popfd
        popad
        ret
    }
}

static void __cdecl zone_version(unsigned version)
{
    LONG on = version == 461;
    if (on != g_mode461) {
        set_techset_size(on ? 212u : 208u);
        InterlockedExchange(&g_mode461, on);
    }
    if (on)
        InterlockedIncrement(&g_zones461);
}

static __declspec(naked) void version_stub(void)
{
    __asm {
        cmp eax, 1A7h
        je accepted
        cmp eax, 1CDh
        je accepted
        jmp dword ptr [g_version_bad]
    accepted:
        pushad
        pushfd
        push eax
        call zone_version
        add esp, 4
        popfd
        popad
        jmp dword ptr [g_version_ok]
    }
}

static void load_technique(unsigned *slot)
{
    uintptr_t fn = A(VA_TECHNIQUE_LOAD);
    unsigned dest = (*(volatile unsigned *)A(VA_STREAM_POS) + 3u) & ~3u;
    *(volatile unsigned *)A(VA_STREAM_POS) = dest;
    *slot = dest;
    *(volatile unsigned *)A(VA_TECH_DEST) = dest;
    __asm {
        mov eax, dest
        call fn
    }
}

/* the 49-slot technique loop of a 461 techset, then 3.19's slots mapped onto QA's 48 */
static void __cdecl techniques461(void)
{
    unsigned *p = *(unsigned **)A(VA_TECH_CUR);
    int i;
    for (i = 0; i < TECHNIQUES_319; i++) {
        unsigned v = p[i];
        *(unsigned **)A(VA_TECH_CUR) = p + i;
        if (!v)
            continue;
        if (v == 0xFFFFFFFFu) {
            load_technique(p + i);
        } else {
            const unsigned *bases = *(const unsigned **)A(VA_BLOCK_BASES);
            p[i] = bases[2 * ((v - 1) >> 28)] + ((v - 1) & 0x0FFFFFFFu);
        }
    }
    for (i = TECHNIQUE_ADDED; i < QA_TECHNIQUES; i++)
        p[i] = p[i + 1];
    p[QA_TECHNIQUES] = 0;
    *(unsigned **)A(VA_TECH_CUR) = p;
    InterlockedIncrement(&g_techsets461);
}

static __declspec(naked) void techniques_stub(void)
{
    __asm {
        cmp g_mode461, 0
        jne mode461
        jmp dword ptr [g_tech_tramp]
    mode461:
        pushad
        pushfd
        call techniques461
        popfd
        popad
        ret
    }
}

/* ---- zone files: a zone cx_zone319 asked for opens <zones319_dir>\<name>.ff when QA has no file of that name.
 * The zone keeps its own name: the signed header carries it, and QA compares it with the name it loads
 * (sub_483E90, 32 bytes after the signature); "319_<name>" failed that check (WIN_DISK_ERROR, 2026-11-12). The
 * RSA key that signs the headers is the same in both clients (QA 0xC5A448, 3.19 0xDAC958). */
#define MAX_REQUESTED 16
typedef HANDLE(WINAPI *create_file_t)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
static create_file_t g_create_file;
static char g_requested[MAX_REQUESTED][64];
static volatile LONG g_requested_n;

static HANDLE WINAPI create_file_hook(LPCSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disp,
                                      DWORD flags, HANDLE tmpl)
{
    const char *base = name ? strrchr(name, '\\') : NULL;
    size_t n;
    LONG i;
    if (base && g_dir319[0] && (n = strlen(base + 1)) > 3 && !_stricmp(base + 1 + n - 3, ".ff") &&
        GetFileAttributesA(name) == INVALID_FILE_ATTRIBUTES) {
        for (i = 0; i < g_requested_n && i < MAX_REQUESTED; i++)
            if (strlen(g_requested[i]) == n - 3 && !_strnicmp(base + 1, g_requested[i], n - 3)) {
                char path[MAX_PATH];
                _snprintf(path, sizeof path, "%s%s", g_dir319, base);
                path[sizeof path - 1] = 0;
                return g_create_file(path, access, share, sa, disp, flags, tmpl);
            }
    }
    return g_create_file(name, access, share, sa, disp, flags, tmpl);
}

/* the exe's import slot of kernel32!CreateFileA */
static int hook_create_file(void)
{
    unsigned char *mod = (unsigned char *)GetModuleHandleA(NULL);
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(mod + ((IMAGE_DOS_HEADER *)mod)->e_lfanew);
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    IMAGE_IMPORT_DESCRIPTOR *d = (IMAGE_IMPORT_DESCRIPTOR *)(mod + dir.VirtualAddress);
    FARPROC target = GetProcAddress(GetModuleHandleA("kernel32.dll"), "CreateFileA");
    for (; dir.VirtualAddress && d->Name; d++) {
        IMAGE_THUNK_DATA *t = (IMAGE_THUNK_DATA *)(mod + d->FirstThunk);
        for (; t->u1.Function; t++)
            if ((FARPROC)t->u1.Function == target) {
                DWORD old;
                if (!VirtualProtect(&t->u1.Function, 4, PAGE_READWRITE, &old))
                    return 0;
                g_create_file = (create_file_t)target;
                t->u1.Function = (DWORD)(uintptr_t)create_file_hook;
                VirtualProtect(&t->u1.Function, 4, old, &old);
                return 1;
            }
    }
    return 0;
}

static int patch_jmp(uintptr_t at, void *to, int len)
{
    unsigned char code[16];
    DWORD old;
    int i;
    code[0] = 0xE9;
    *(int *)(code + 1) = (int)((uintptr_t)to - (at + 5));
    for (i = 5; i < len; i++)
        code[i] = 0x90;
    if (!VirtualProtect((void *)at, (SIZE_T)len, PAGE_EXECUTE_READWRITE, &old))
        return 0;
    memcpy((void *)at, code, (size_t)len);
    VirtualProtect((void *)at, (SIZE_T)len, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void *)at, (SIZE_T)len);
    return 1;
}

static int install(void)
{
    unsigned char *ver = (unsigned char *)A(VA_VERSION_CMP), *tech = (unsigned char *)A(VA_TECHNIQUES);
    DWORD old;
    char ini[MAX_PATH];
    if (g_installed)
        return g_installed > 0;
    g_installed = -1;
    _snprintf(ini, sizeof ini, "%sr1-mod.ini", g_dir);
    ini[sizeof ini - 1] = 0;
    GetPrivateProfileStringA("r1-mod", "zones319_dir", "", g_dir319, sizeof g_dir319, ini);
    if (memcmp(ver, g_version_orig, sizeof g_version_orig) || memcmp(tech, g_tech_orig, sizeof g_tech_orig) ||
        *(unsigned *)A(VA_TS_MEMSET_SIZE) != 208 || *(unsigned *)A(VA_TS_STREAM_SIZE) != 208 ||
        *(unsigned *)A(VA_TS_ADVANCE_SIZE) != 208)
        return 0;
    if (*(unsigned char *)A(VA_MAT_TEX_COUNT_DISP) != 0x50 || *(unsigned char *)A(VA_MAT_CONST_COUNT_DISP) != 0x51 ||
        *(unsigned char *)A(VA_MAT_SB_COUNT_DISP) != 0x52 || *(unsigned char *)A(VA_MAT_READ_CALL) != 0xE8 ||
        A(VA_MAT_READ_CALL) + 5 + *(int *)A(VA_MAT_READ_CALL + 1) != A(VA_MAT_READ))
        return 0;
    /* the techset size immediates and the material count displacements are rewritten per zone */
    if (!VirtualProtect((void *)A(VA_TS_MEMSET_SIZE), 0x30, PAGE_EXECUTE_READWRITE, &old) ||
        !VirtualProtect((void *)A(VA_MAT_TEX_COUNT_DISP), VA_MAT_READ_CALL + 5 - VA_MAT_TEX_COUNT_DISP,
                        PAGE_EXECUTE_READWRITE, &old))
        return 0;
    g_mat_read = A(VA_MAT_READ);
    *(int *)A(VA_MAT_READ_CALL + 1) = (int)((uintptr_t)material_read_stub - (A(VA_MAT_READ_CALL) + 5));
    FlushInstructionCache(GetCurrentProcess(), (void *)A(VA_MAT_READ_CALL), 5);
    g_tech_tramp = (unsigned char *)VirtualAlloc(NULL, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!g_tech_tramp || !hook_create_file())
        return 0;
    memcpy(g_tech_tramp, tech, 8); /* push ecx; push esi; mov esi, [dword_1AD8F0C] (absolute, already relocated) */
    g_tech_tramp[8] = 0xE9;
    *(int *)(g_tech_tramp + 9) = (int)((uintptr_t)(tech + 8) - ((uintptr_t)g_tech_tramp + 13));
    g_version_ok = A(VA_VERSION_OK);
    g_version_bad = A(VA_VERSION_BAD);
    if (!patch_jmp(A(VA_VERSION_CMP), version_stub, 7) || !patch_jmp(A(VA_TECHNIQUES), techniques_stub, 8))
        return 0;
    g_installed = 1;
    return 1;
}

/* an asset of `type` named `name` that a zone really loaded (not a placeholder), else NULL */
static void *loaded_asset(unsigned type, const char *name)
{
    const unsigned *buckets = (const unsigned *)A(VA_DB_BUCKETS);
    const unsigned *entries = (const unsigned *)A(VA_DB_ENTRIES);
    unsigned h = type, i, guard;
    const char *c;
    for (c = name; *c; c++)
        h = (*c == '\\' ? '/' : (unsigned)tolower((unsigned char)*c)) + 31u * h;
    for (i = buckets[h % DB_HASH_SIZE], guard = 0; i && guard < 4096; i = entries[7 * i + 5], guard++) {
        const unsigned *e = &entries[7 * i];
        const unsigned char *hdr = (const unsigned char *)e[2];
        const char *n;
        if (e[0] != type || !hdr)
            continue;
        __try {
            /* the name pointer: image +48, material +16, the rest +0 (xmodel, techset, xanim, ...) */
            n = *(const char *const *)(hdr + (type == 10 ? 48 : type == 5 ? 16 : 0));
            if (!n || _stricmp(n, name))
                continue;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            continue;
        }
        return ((const unsigned char *)e)[16] ? (void *)hdr : NULL;
    }
    return NULL;
}

/* ---- 3.19's .ifs archives, read in place ----
 * 3.19 keeps its loose files (the streamed .iwi images among them) in Tencent NIFS archives (IIPS\IIPSDownload\*.ifs,
 * 974 of them). They are read through your own 3.19 install's IIPS\IFS2.dll (x86, loaded into this process); its
 * archive entry points are not exported, so they are taken at fixed RVAs of that DLL, checked by a signature byte
 * each: open archive +0x163E0 (stdcall: path, 0; the library interface's method 0), open file +0x1FED0 (stdcall:
 * archive, name, 1, &file, 0), read +0x22570 (fastcall: file, buffer, size, &read), close file +0x210A0 (stdcall).
 * An archive lists its files in "(listfile)". Nothing is written to disk. */
#define IFS_OPEN_ARCHIVE 0x163E0u
#define IFS_OPEN_FILE    0x1FED0u
#define IFS_READ         0x22570u
#define IFS_CLOSE_FILE   0x210A0u
#define IFS_EXTRACT      0x25DF0u /* checked only (signature) */
#define IFS_MAX_ARCHIVES 1024
typedef int(__stdcall *ifs_open_archive_t)(const char *, int);
typedef unsigned char(__stdcall *ifs_open_file_t)(int, const char *, int, unsigned *, int);
/* read: fastcall (file, buffer, size, &read, flag 0); close: usercall, the file in esi (it frees it) */
typedef int(__fastcall *ifs_read_t)(unsigned, void *, unsigned, unsigned *, int);
typedef int(__stdcall *ifs_close_t)(unsigned);
static ifs_open_archive_t g_ifs_open_archive;
static ifs_open_file_t g_ifs_open_file;
static ifs_read_t g_ifs_read;
static ifs_close_t g_ifs_close;
static int g_ifs_archive[IFS_MAX_ARCHIVES], g_ifs_archives;
static char g_ifs_archive_name[IFS_MAX_ARCHIVES][96];
struct ifs_entry { char *name; unsigned short archive; };
static struct ifs_entry *g_ifs_index;
static int g_ifs_entries, g_ifs_cap;

/* <zones319_dir> is <root>\client_shipRetail\<language>: two folders up */
static int root319(char *out, size_t n)
{
    char *s;
    int up;
    if (!g_dir319[0] || strlen(g_dir319) >= n)
        return 0;
    strcpy(out, g_dir319);
    for (up = 0; up < 2; up++) {
        size_t len = strlen(out);
        while (len && (out[len - 1] == '\\' || out[len - 1] == '/'))
            out[--len] = 0;
        if (!(s = strrchr(out, '\\')))
            return 0;
        *s = 0;
    }
    return 1;
}

static int ifs_load(void)
{
    static int state; /* 0 untried, 1 ready, -1 failed */
    char root[MAX_PATH], path[MAX_PATH];
    unsigned char *b;
    HMODULE m;
    if (state)
        return state > 0;
    state = -1;
    if (!root319(root, sizeof root))
        return 0;
    _snprintf(path, sizeof path, "%s\\IIPS\\IFS2.dll", root);
    path[sizeof path - 1] = 0;
    if (!(m = LoadLibraryExA(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH))) {
        out("cx_ifs319: %s not loaded (%lu)\n", path, GetLastError());
        return 0;
    }
    b = (unsigned char *)m;
    if (b[IFS_OPEN_ARCHIVE] != 0x51 || b[IFS_EXTRACT] != 0x8B || b[IFS_CLOSE_FILE] != 0x81 || b[IFS_OPEN_FILE] != 0x55) {
        out("cx_ifs319: %s is not the IFS2.dll of 3.19.26.22 (signature bytes differ)\n", path);
        return 0;
    }
    g_ifs_open_archive = (ifs_open_archive_t)(b + IFS_OPEN_ARCHIVE);
    g_ifs_open_file = (ifs_open_file_t)(b + IFS_OPEN_FILE);
    g_ifs_read = (ifs_read_t)(b + IFS_READ);
    g_ifs_close = (ifs_close_t)(b + IFS_CLOSE_FILE);
    state = 1;
    return 1;
}

/* a whole file of an open archive into a malloc'd buffer (size in *n), NULL when absent */
static unsigned char *ifs_read_file(int archive, const char *name, unsigned *n)
{
    /* one large read, as the library's own callers do: smaller chunks were overrun (the read writes whole
     * pieces) and corrupted the heap */
    unsigned file = 0, got, cap = 32u << 20, len = 0;
    unsigned char *buf;
    if (!g_ifs_open_file(archive, name, 1, &file, 0) || !file)
        return NULL;
    buf = (unsigned char *)malloc(cap);
    for (;;) {
        if (!buf)
            break;
        if (len == cap) {
            unsigned char *more = (unsigned char *)realloc(buf, cap *= 2);
            if (!more) {
                free(buf);
                buf = NULL;
                break;
            }
            buf = more;
        }
        got = 0;
        g_ifs_read(file, buf + len, cap - len, &got, 0);
        if (!got)
            break;
        len += got;
    }
    {
        void *close = (void *)g_ifs_close;
        __asm {
            push esi
            mov esi, file
            call close
            pop esi
        }
    }
    *n = len;
    return buf;
}

static void ifs_add(const char *name, int archive)
{
    if (g_ifs_entries == g_ifs_cap) {
        int cap = g_ifs_cap ? 2 * g_ifs_cap : 65536;
        struct ifs_entry *more = (struct ifs_entry *)realloc(g_ifs_index, (size_t)cap * sizeof *more);
        if (!more)
            return;
        g_ifs_index = more;
        g_ifs_cap = cap;
    }
    g_ifs_index[g_ifs_entries].name = _strdup(name);
    g_ifs_index[g_ifs_entries].archive = (unsigned short)archive;
    g_ifs_entries++;
}

/* open every archive and index its (listfile) */
static int ifs_index(void)
{
    char root[MAX_PATH], pattern[MAX_PATH], path[MAX_PATH];
    WIN32_FIND_DATAA fd;
    HANDLE h;
    if (g_ifs_archives)
        return 1;
    if (!ifs_load() || !root319(root, sizeof root))
        return 0;
    _snprintf(pattern, sizeof pattern, "%s\\IIPS\\IIPSDownload\\*.ifs", root);
    pattern[sizeof pattern - 1] = 0;
    if ((h = FindFirstFileA(pattern, &fd)) == INVALID_HANDLE_VALUE)
        return 0;
    do {
        int a;
        unsigned n = 0;
        unsigned char *list;
        char *line, *next;
        if (g_ifs_archives == IFS_MAX_ARCHIVES)
            break;
        _snprintf(path, sizeof path, "%s\\IIPS\\IIPSDownload\\%s", root, fd.cFileName);
        path[sizeof path - 1] = 0;
        __try {
            a = g_ifs_open_archive(path, 0);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            a = 0;
        }
        if (!a)
            continue;
        g_ifs_archive[g_ifs_archives] = a;
        strncpy(g_ifs_archive_name[g_ifs_archives], fd.cFileName, sizeof g_ifs_archive_name[0] - 1);
        list = ifs_read_file(a, "(listfile)", &n);
        if (list) {
            list = (unsigned char *)realloc(list, n + 1);
            list[n] = 0;
            for (line = (char *)list; line && *line; line = next) {
                size_t len = strcspn(line, "\r\n;");
                next = line[len] ? line + len + 1 : NULL;
                line[len] = 0;
                if (len)
                    ifs_add(line, g_ifs_archives);
            }
            free(list);
        }
        g_ifs_archives++;
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    return g_ifs_archives > 0;
}

/* the index entry of a file: exact name, else one whose name ends with "\<name>" or "/<name>" */
static const struct ifs_entry *ifs_find(const char *name)
{
    size_t n = strlen(name);
    int i;
    for (i = 0; i < g_ifs_entries; i++)
        if (!_stricmp(g_ifs_index[i].name, name))
            return &g_ifs_index[i];
    for (i = 0; i < g_ifs_entries; i++) {
        size_t m = strlen(g_ifs_index[i].name);
        const char *tail = g_ifs_index[i].name + m - n;
        if (m > n && (tail[-1] == '/' || tail[-1] == '\\') && !_stricmp(tail, name))
            return &g_ifs_index[i];
    }
    return NULL;
}

/* ---- serving 3.19 images to QA from memory ----
 * QA's streamed-image loader (sub_AD9010) opens "images/<name>.iwi" through FS_FOpenFileRead (sub_6264D0: name,
 * &handle -> length), reads it sequentially (sub_626780) and closes it (sub_625FE0). A file handle is an entry of
 * dword_35F2450 (69 dwords each) whose first dword is a stream object; QA's own (vtable 0xC75C8C) has 12 thiscall
 * methods: +0 destructor(flags), +4 is open, +8 at end, +12 is closed, +16 length, +20 tell, +24 seek(offset,
 * origin), +28 read(buffer, count), +32 write, +36 flush, +40 close, +44 nothing. When QA's open misses an
 * images/*.iwi, the file is looked up in your 3.19 archives ("main\images\..."), read into memory and handed to
 * QA as a memory stream in a free handle (sub_625CE0, edi = the calling thread's handle range, as sub_6264D0
 * picks it). Nothing is written to disk.
 * NOT WORKING YET, by design: a file in the archives is stored encoded (fire_aks74u_lava.iwi: 2,438 bytes that do
 * not start with "IWi"). The game decodes such files with its own stream wrapper (QA sub_62F0B0: 4-byte trailer
 * key, length - 4), which this does not use: r1-mod does not drive decryption. QA rejects the served bytes
 * ("490 <image>"), so cx_ifs319 images stays off by default. */
#define VA_FS_OPEN_READ   0x6264D0u
#define VA_FS_ALLOC       0x625CE0u
#define VA_FS_HANDLES     0x35F2450u
#define VA_FS_NAMES       0x35F2464u
#define VA_TID_MAIN       0x2F24558u
#define VA_TID_STREAM2    0x2F24584u
#define VA_TID_STREAM3    0x2F2455Cu
static const unsigned char g_open_prologue[5] = {0x55, 0x8B, 0xEC, 0x51, 0x56};
static unsigned char *g_open_tramp;
static CRITICAL_SECTION g_ifs_lock;
static volatile LONG g_images_served, g_images_missing;
static int g_serve_images;

struct mstream {
    void **vt;
    unsigned char *data;
    unsigned size, pos;
};

static void *__fastcall ms_dtor(struct mstream *s, void *edx, int flags)
{
    (void)edx;
    free(s->data);
    s->data = NULL;
    if (flags & 1)
        free(s);
    return s;
}
static int __fastcall ms_open(struct mstream *s) { return s->data != NULL; }
static int __fastcall ms_eof(struct mstream *s) { return s->pos >= s->size; }
static int __fastcall ms_closed(struct mstream *s) { return s->data == NULL; }
static int __fastcall ms_length(struct mstream *s) { return (int)s->size; }
static int __fastcall ms_tell(struct mstream *s) { return (int)s->pos; }
static int __fastcall ms_seek(struct mstream *s, void *edx, int offset, int origin)
{
    long long to = origin == SEEK_SET ? offset : origin == SEEK_CUR ? (long long)s->pos + offset : (long long)s->size + offset;
    (void)edx;
    if (to < 0 || to > s->size)
        return 0;
    s->pos = (unsigned)to;
    return 1;
}
static unsigned __fastcall ms_read(struct mstream *s, void *edx, void *buf, int count)
{
    unsigned n = count < 0 ? 0 : (unsigned)count;
    (void)edx;
    if (!s->data || s->pos >= s->size)
        return 0;
    if (n > s->size - s->pos)
        n = s->size - s->pos;
    memcpy(buf, s->data + s->pos, n);
    s->pos += n;
    return n;
}
static unsigned __fastcall ms_write(struct mstream *s, void *edx, const void *buf, int count)
{
    (void)s; (void)edx; (void)buf; (void)count;
    return 0;
}
static int __fastcall ms_flush(struct mstream *s) { (void)s; return 0; }
static int __fastcall ms_close(struct mstream *s)
{
    free(s->data);
    s->data = NULL;
    return 0;
}
static int __fastcall ms_nothing(struct mstream *s) { (void)s; return 0; }
static void *g_ms_vtable[12] = {(void *)ms_dtor,  (void *)ms_open,  (void *)ms_eof,   (void *)ms_closed,
                                (void *)ms_length, (void *)ms_tell, (void *)ms_seek,  (void *)ms_read,
                                (void *)ms_write, (void *)ms_flush, (void *)ms_close, (void *)ms_nothing};

static int fs_alloc_handle(int range)
{
    uintptr_t fn = A(VA_FS_ALLOC);
    int h;
    __asm {
        push edi
        mov edi, range
        call fn
        mov h, eax
        pop edi
    }
    return h;
}

/* an images/*.iwi QA does not have, from the 3.19 archives: QA file handle and length, or -1 */
static int serve_image(const char *name, int *handle)
{
    char want[160], *c;
    const struct ifs_entry *e;
    struct mstream *s;
    unsigned char *data;
    unsigned n = 0;
    DWORD tid = GetCurrentThreadId();
    int range, h;
    if (_snprintf(want, sizeof want, "main\\%s", name) < 0)
        return -1;
    want[sizeof want - 1] = 0;
    for (c = want; *c; c++)
        if (*c == '/')
            *c = '\\';
    range = tid == *(DWORD *)A(VA_TID_MAIN) ? 0 : tid == *(DWORD *)A(VA_TID_STREAM2) ? 2 :
            tid == *(DWORD *)A(VA_TID_STREAM3) ? 3 : -1;
    if (range < 0)
        return -1;
    EnterCriticalSection(&g_ifs_lock);
    e = ifs_index() ? ifs_find(want) : NULL;
    data = e ? ifs_read_file(g_ifs_archive[e->archive], e->name, &n) : NULL;
    LeaveCriticalSection(&g_ifs_lock);
    if (!data || !n) {
        free(data);
        InterlockedIncrement(&g_images_missing);
        return -1;
    }
    if (!(h = fs_alloc_handle(range)) || !(s = (struct mstream *)calloc(1, sizeof *s))) {
        free(data);
        return -1;
    }
    s->vt = g_ms_vtable;
    s->data = data;
    s->size = n;
    ((void **)A(VA_FS_HANDLES))[69 * h] = s;
    strncpy((char *)A(VA_FS_NAMES) + 276 * h, name, 255);
    *handle = h;
    InterlockedIncrement(&g_images_served);
    return (int)n;
}

static int __cdecl fs_open_read_hook(const char *name, int *handle)
{
    int r = ((int(__cdecl *)(const char *, int *))g_open_tramp)(name, handle);
    size_t n;
    if (r >= 0 || !g_serve_images || !handle || !name || _strnicmp(name, "images/", 7) || (n = strlen(name)) < 12 ||
        _stricmp(name + n - 4, ".iwi"))
        return r;
    {
        int served = serve_image(name, handle);
        return served >= 0 ? served : r;
    }
}

static int install_image_bridge(void)
{
    unsigned char *p = (unsigned char *)A(VA_FS_OPEN_READ);
    if (g_open_tramp)
        return 1;
    if (memcmp(p, g_open_prologue, sizeof g_open_prologue))
        return 0;
    InitializeCriticalSection(&g_ifs_lock);
    g_open_tramp = (unsigned char *)VirtualAlloc(NULL, 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!g_open_tramp)
        return 0;
    memcpy(g_open_tramp, p, 5);
    g_open_tramp[5] = 0xE9;
    *(int *)(g_open_tramp + 6) = (int)((uintptr_t)(p + 5) - ((uintptr_t)g_open_tramp + 10));
    return patch_jmp(A(VA_FS_OPEN_READ), fs_open_read_hook, 5);
}

/* cx_ifs319 index         open your 3.19 .ifs archives and index the files they list
 * cx_ifs319 images 1|0    serve images QA lacks from those archives (from memory)
 * cx_ifs319 find <name>   which archive holds a file and its size (read into memory, nothing written) */
static void __cdecl cmd_cx_ifs319(void)
{
    const char *arg = Cmd_Argc() >= 2 ? Cmd_Argv(1) : "";
    if (!install())
        return;
    if (!ifs_index()) {
        out("cx_ifs319: no archives indexed (zones319_dir set? IFS2.dll found?)\n");
        return;
    }
    if (!strcmp(arg, "images")) {
        if (Cmd_Argc() >= 3)
            g_serve_images = atoi(Cmd_Argv(2)) && install_image_bridge();
        out("cx_ifs319: images from the 3.19 archives %s; %ld served, %ld not found\n", g_serve_images ? "on" : "off",
            g_images_served, g_images_missing);
        return;
    }
    if (!strcmp(arg, "grep") && Cmd_Argc() >= 3) {
        int i, shown = 0;
        for (i = 0; i < g_ifs_entries && shown < 20; i++)
            if (strstr(g_ifs_index[i].name, Cmd_Argv(2))) {
                out("  %s  (%s)\n", g_ifs_index[i].name, g_ifs_archive_name[g_ifs_index[i].archive]);
                shown++;
            }
        out("cx_ifs319: %d shown\n", shown);
        return;
    }
    if (!strcmp(arg, "find") && Cmd_Argc() >= 3) {
        char want[160], *c;
        const struct ifs_entry *e;
        unsigned n = 0;
        unsigned char *data;
        strncpy(want, Cmd_Argv(2), sizeof want - 1);
        want[sizeof want - 1] = 0;
        for (c = want; *c; c++)
            if (*c == '/')
                *c = '\\';
        e = ifs_find(want);
        if (e)
            out("cx_ifs319: entry %d: %s (archive %u)\n", (int)(e - g_ifs_index), e->name, e->archive);
        if (!e) {
            out("cx_ifs319: %s is in none of the %d archives\n", Cmd_Argv(2), g_ifs_archives);
            return;
        }
        data = ifs_read_file(g_ifs_archive[e->archive], e->name, &n);
        out("cx_ifs319: %s in %s, %u bytes read%s\n", e->name, g_ifs_archive_name[e->archive], n,
            data && n >= 3 && !memcmp(data, "IWi", 3) ? " (an IWi image)" : "");
        if (data && n >= 32) {
            unsigned k;
            char hex[3 * 32 + 1];
            for (k = 0; k < 32; k++)
                sprintf(hex + 3 * k, "%02x ", data[k]);
            out("  header %s\n", hex);
        }
        free(data);
        return;
    }
    out("cx_ifs319: %d archives, %d files listed\n", g_ifs_archives, g_ifs_entries);
}

/* cx_zone319 <name>              load <zones319_dir>\<name>.ff (a zone without weapons, menus or map data)
 * cx_zone319 unload              free the zones loaded this way
 * cx_zone319 find <type> <name>  whether an asset is loaded (type number: 4 xmodel, 5 material, 10 image ...)
 * cx_zone319                     state */
static void __cdecl cmd_cx_zone319(void)
{
    struct { const char *name; int alloc, free_flags; } info;
    char name[96];
    const char *arg = Cmd_Argc() >= 2 ? Cmd_Argv(1) : "";
    if (!install()) {
        out("cx_zone319: the zone loader is not the QA 3.3.3.3 one this was written for; not installed\n");
        return;
    }
    if (!*arg) {
        out("cx_zone319: zones319_dir %s; %ld zone(s) of version 461 read, %ld techsets and %ld materials "
            "converted, mode %ld\n", g_dir319[0] ? g_dir319 : "(not set in r1-mod.ini)", g_zones461, g_techsets461,
            g_materials461, g_mode461);
        return;
    }
    if (!strcmp(arg, "find") && Cmd_Argc() >= 4) {
        void *a = loaded_asset((unsigned)atoi(Cmd_Argv(2)), Cmd_Argv(3));
        out("cx_zone319: %s type %s %s (%p)\n", Cmd_Argv(3), Cmd_Argv(2), a ? "loaded" : "not loaded", a);
        return;
    }
    memset(&info, 0, sizeof info);
    if (!strcmp(arg, "unload")) {
        info.free_flags = ZONE_FLAG_319;
    } else {
        if (!g_dir319[0]) {
            out("cx_zone319: set zones319_dir in r1-mod.ini to your 3.19 client_shipRetail\\<language> folder\n");
            return;
        }
        _snprintf(name, sizeof name, "%s", arg);
        name[sizeof name - 1] = 0;
        if (g_requested_n < MAX_REQUESTED) {
            strncpy(g_requested[g_requested_n], name, sizeof g_requested[0] - 1);
            InterlockedIncrement(&g_requested_n);
        }
        info.name = name;
        info.alloc = ZONE_FLAG_319;
    }
    ((void(__cdecl *)(void *, int, int))A(VA_DB_LOAD_XASSETS))(&info, 1, 1);
    out("cx_zone319: %s %s; %ld techsets and %ld materials converted so far\n", info.name ? "loaded" : "freed",
        info.name ? info.name : "the 3.19 zones", g_techsets461, g_materials461);
}

void zone319_register(void)
{
    command_add("cx_zone319", cmd_cx_zone319);
    command_add("cx_ifs319", cmd_cx_ifs319);
}
