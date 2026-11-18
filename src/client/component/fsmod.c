/* ---- client-side mods: a mod folder on top of the file system ----
 * The QA build kept IW4's file system. FS_Startup's path builder (sub_627D30) adds every search path through
 * sub_627430 (usercall: ecx = directory name, one stack argument = base path, caller pops; it also adds the
 * directory's localized subfolders), and the last one added is searched first. Every file the client opens walks
 * those paths (sub_626230) and ends in sub_58EE90, which the loose-file exe points at plain fopen, so a directory
 * added after the engine's own overrides every loose file: images\*.iwi, models\ stream models, sound\, .cfg files.
 * Fastfile assets (rawfiles, string tables, weapon definitions) do not go through it, and QA has no mod.ff.
 *
 * Both calls of the path builder are hooked: FS_InitFilesystem (sub_628130, call 0x62815F) and FS_Restart
 * (sub_628210, call 0x62821A). After the engine's paths r1-mod adds <mods_dir>\<client_mod>. IW4's own fs_game (dvar
 * "1006" here) is left alone on purpose: the engine also keeps the player's config in the fs_game folder.
 *
 * The mod is [r1-mod] client_mod= in r1-mod.ini (read at start-up) or cx_clientmod. A change in the lobby calls
 * FS_Restart (sub_628210) on the game thread and then vid_restart to reload what is already loaded. vid_restart alone
 * does not rebuild the paths: sub_465260 restarts the file system only while 0x1A2A578 > 0 and fs_game changed.
 * Installed from DllMain: the file system starts before main_thread runs. A server can name the mod its players need
 * (r1_clientMod, below).
 *
 * 3.19.26.22 keeps the same file system at other addresses (path builder sub_4F65E0, called from FS_InitFilesystem
 * 0x4F6A12 and FS_Restart sub_4F6A90 at 0x4F6AB4; add-directory sub_4F5C90: ecx = directory, push flag, push base,
 * caller pops; search paths at 0x82C9B84). It differs in how each search path is read: with iips.ini enable_iips=1
 * (which 3.19 needs) the global read mode 0xE56FE0 is 1, and the open loop sub_4F4A90 hands every full path to IIPS
 * (exists: sub_66AA20, open: sub_66A8B0). IIPS strips fs_basepath and looks the rest up in its .ifs archives as an
 * encrypted LooseFileStream, so a folder outside the install is never found and a plain file would not decode. Both
 * readers take the mode as an argument (sub_66AA20: esi = path, push mode; sub_66A8B0: ecx = mode, edi = path), so
 * r1-mod hooks their two calls in the open loop (0x4F4B4B, 0x4F4C17) and passes mode 0 (stat / fopen ->
 * StdFileStream) for paths inside the mod folder. Every other file still comes from IIPS. Directory listings
 * (FS_ListFilteredFiles) are not changed, so a file only the mod has is opened by name but not listed. */
#include "std_include.h"
#include <ctype.h>
#include "game/game.h"
#include "utils/hook.h"
#include "component/components.h"

#define VA_FS_PATHS        0x627D30u  /* cdecl void (void): FS_Startup's search paths */
#define VA_FS_ADD_GAME_DIR 0x627430u  /* usercall: ecx = directory, push base path */
#define VA_FS_INIT_CALL    0x62815Fu  /* in FS_InitFilesystem */
#define VA_FS_RESTART_CALL 0x62821Au  /* in FS_Restart */
#define VA_FS_RESTART      0x628210u  /* cdecl FS_Restart(int localClientNum, int checksumFeed) */
#define VA_CONNSTATE       0x1A2E7ECu

#define VA319_FS_PATHS        0x4F65E0u /* cdecl void (void) */
#define VA319_FS_ADD_GAME_DIR 0x4F5C90u /* usercall: ecx = directory, push flag (0), push base; caller pops */
#define VA319_FS_INIT_CALL    0x4F6A12u /* in FS_InitFilesystem (sub_4F69E0) */
#define VA319_FS_RESTART_CALL 0x4F6AB4u /* in FS_Restart */
#define VA319_FS_RESTART      0x4F6A90u /* cdecl FS_Restart(int localClientNum, int checksumFeed) */
#define VA319_FS_EXISTS       0x66AA20u /* usercall BOOL (esi = full path, push mode) */
#define VA319_FS_EXISTS_CALL  0x4F4B4Bu
#define VA319_FS_OPEN         0x66A8B0u /* usercall stream * (ecx = mode, edi = full path) */
#define VA319_FS_OPEN_CALL    0x4F4C17u
#define VA319_FS_SEARCHPATHS  0x82C9B84u
#define VA319_CONNSTATE       0x76446B0u

typedef void(__cdecl *paths_fn)(void);

static paths_fn g_orig_paths;
static CRITICAL_SECTION g_lock;
static char g_root[MAX_PATH];  /* <mods_dir>, no trailing slash */
static char g_mod[64];         /* "" = none */
static char g_added[MAX_PATH]; /* folder added by the last path build, "" = none */
static volatile LONG g_builds; /* path builds seen */
static int g_sites;
static int g_319;              /* installed on 3.19.26.22 */
static int g_expect = 2;       /* call sites a full install patches: 2 on QA, 4 on 3.19 */

/* 3.19: "<root>\<mod>\" the way the open loop spells full paths (sub_4F4630: one backslash per run of / and \), for
 * the reader hooks. g_prefix_len is 0 while it is rewritten, so a reader on another thread sees no mod, not half a
 * path. */
static char g_prefix[MAX_PATH * 2];
static volatile LONG g_prefix_len;
static uintptr_t g_exists_orig, g_open_orig;

static uintptr_t va_connstate(void)
{
    return A(g_319 ? VA319_CONNSTATE : VA_CONNSTATE);
}

static void ini_file(char *path, size_t n, const char *dir)
{
    _snprintf(path, n, "%sr1-mod.ini", dir);
    path[n - 1] = 0;
}

/* a mod name is one folder name: letters, digits, '_', '-', '.' (not "." or "..") */
static int valid_name(const char *name)
{
    const char *p;
    if (!*name || strlen(name) >= sizeof g_mod || !strcmp(name, ".") || !strcmp(name, ".."))
        return 0;
    for (p = name; *p; p++)
        if (!isalnum((unsigned char)*p) && *p != '_' && *p != '-' && *p != '.')
            return 0;
    return 1;
}

static int is_dir(const char *path)
{
    DWORD a = GetFileAttributesA(path);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

static void __cdecl add_game_dir(const char *dir, const char *base)
{
    uintptr_t fn = A(VA_FS_ADD_GAME_DIR);
    __asm {
        mov ecx, dir
        push base
        mov eax, fn
        call eax
        add esp, 4
    }
}

static void __cdecl add_game_dir_319(const char *dir, const char *base)
{
    uintptr_t fn = A(VA319_FS_ADD_GAME_DIR);
    __asm {
        push 0
        push base
        mov ecx, dir
        mov eax, fn
        call eax
        add esp, 8
    }
}

/* the path as sub_4F4630 writes it: '/' becomes '\', and a run of separators becomes one */
static void fs_spelling(char *dst, size_t n, const char *src)
{
    size_t o = 0;
    int sep = 0;
    for (; *src && o + 1 < n; src++) {
        if (*src == '/' || *src == '\\') {
            if (!sep)
                dst[o++] = '\\';
            sep = 1;
        } else {
            dst[o++] = *src;
            sep = 0;
        }
    }
    dst[o] = 0;
}

static void set_prefix(const char *mod_dir)
{
    char raw[MAX_PATH * 2];
    InterlockedExchange(&g_prefix_len, 0);
    if (!mod_dir)
        return;
    _snprintf(raw, sizeof raw, "%s\\", mod_dir);
    raw[sizeof raw - 1] = 0;
    fs_spelling(g_prefix, sizeof g_prefix, raw);
    InterlockedExchange(&g_prefix_len, (LONG)strlen(g_prefix));
}

static int __cdecl in_mod(const char *path)
{
    LONG len = g_prefix_len;
    __try {
        return len > 0 && path && !_strnicmp(path, g_prefix, (size_t)len);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

/* call at 0x4F4B4B: esi = full path, [esp+4] = read mode */
static __declspec(naked) void exists_hook_319(void)
{
    __asm {
        push eax
        push ecx
        push edx
        push esi
        call in_mod
        add esp, 4
        test eax, eax
        pop edx
        pop ecx
        pop eax
        jz keep
        mov dword ptr [esp + 4], 0
    keep:
        jmp dword ptr [g_exists_orig]
    }
}

/* call at 0x4F4C17: ecx = read mode, edi = full path */
static __declspec(naked) void open_hook_319(void)
{
    __asm {
        push eax
        push ecx
        push edx
        push edi
        call in_mod
        add esp, 4
        test eax, eax
        pop edx
        pop ecx
        pop eax
        jz keep
        xor ecx, ecx
    keep:
        jmp dword ptr [g_open_orig]
    }
}

/* ---- 3.19: zones (fastfiles) from the mod folder ----
 * Zones do not go through the search paths. DB_LoadXFile (sub_49ED40) formats "<name>.ff" and opens it by the global
 * read mode: sub_776F00 (disk: CreateFileA "<zone dir>\<subfolder><name>.ff", overlapped + no buffering) or
 * sub_776FA0 (IIPS, client_shipRetail\<language>\<name>.ff). Both return {eax = handle, dl = 1 for IIPS, 0 for a
 * file}, and the zone reader (sub_484760) picks IIPS or ReadFileEx from that byte for each open zone. So a zone in
 * <mod>\zone\<name>.ff is opened here as a file (dl = 0) whatever the mode is, and the rest stay on IIPS. The loader
 * then takes it like any other: header "IWff0100", version 461, and its signature/encryption check (sub_483B40);
 * "IWffu100" (unsigned) is refused. sub_4A0410 ("is this zone installed", thiscall ecx = name) gets the mod's zones
 * too, so a map that only the mod has counts as installed. The size sum for the loading bar (sub_484C10) is left
 * alone: a mod zone shows the size of the zone it replaces, or none. */
#define VA319_ZONE_OPEN_IIPS_CALL 0x49ED94u /* call sub_776FA0, esi = "<name>.ff" */
#define VA319_ZONE_OPEN_IIPS      0x776FA0u
#define VA319_ZONE_OPEN_DISK_CALL 0x49EDA3u /* call sub_776F00, edi = "<name>.ff", esi = subfolder */
#define VA319_ZONE_OPEN_DISK      0x776F00u
#define VA319_ZONE_EXISTS         0x4A0410u
static const unsigned g_zone_exists_sites[] = {0x58F535u, 0x59B091u, 0x5BFC56u};
#define ZONE_SITES (2 + (int)(sizeof g_zone_exists_sites / sizeof g_zone_exists_sites[0]))

static uintptr_t g_zone_iips_orig, g_zone_disk_orig, g_zone_exists_orig;
static int g_zone_sites;
static volatile LONG g_zones_served;

/* <mod>\zone\<file> when the loaded mod has it; file is "<name>.ff", one plain file name */
static int mod_zone_path(const char *file, char *path, size_t n)
{
    DWORD attr;
    int ok = 0;
    __try {
        if (!file || !*file || strpbrk(file, "\\/:") || strstr(file, ".."))
            return 0;
        EnterCriticalSection(&g_lock);
        if (g_added[0]) {
            _snprintf(path, n, "%s\\zone\\%s", g_added, file);
            path[n - 1] = 0;
            ok = 1;
        }
        LeaveCriticalSection(&g_lock);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    if (!ok)
        return 0;
    attr = GetFileAttributesA(path);
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

/* the mod's zone opened the way sub_776F00 opens one, or NULL to leave it to the game */
static HANDLE __cdecl mod_zone_open(const char *file)
{
    char path[MAX_PATH * 2];
    HANDLE h;
    if (!mod_zone_path(file, path, sizeof path))
        return NULL;
    h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                    FILE_FLAG_OVERLAPPED | FILE_FLAG_NO_BUFFERING, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        out("r1-mod: zone %s in the mod folder could not be opened (error %lu); using the game's\n", file,
            GetLastError());
        return NULL;
    }
    InterlockedIncrement(&g_zones_served);
    out("r1-mod: zone %s from %s\n", file, path);
    return h;
}

static int __cdecl mod_zone_has(const char *name)
{
    char file[96], path[MAX_PATH * 2];
    __try {
        if (_snprintf(file, sizeof file, "%s.ff", name) < 0)
            return 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    file[sizeof file - 1] = 0;
    return mod_zone_path(file, path, sizeof path);
}

/* call at 0x49ED94 (IIPS mode): esi = "<name>.ff" */
static __declspec(naked) void zone_open_iips_hook(void)
{
    __asm {
        push ecx
        push edx
        push esi
        call mod_zone_open
        add esp, 4
        pop edx
        pop ecx
        test eax, eax
        jz game
        xor edx, edx /* dl = 0: a file handle, read with ReadFileEx */
        ret
    game:
        jmp dword ptr [g_zone_iips_orig]
    }
}

/* call at 0x49EDA3 (disk mode): edi = "<name>.ff", esi = subfolder */
static __declspec(naked) void zone_open_disk_hook(void)
{
    __asm {
        push ecx
        push edx
        push edi
        call mod_zone_open
        add esp, 4
        pop edx
        pop ecx
        test eax, eax
        jz game
        xor edx, edx
        ret
    game:
        jmp dword ptr [g_zone_disk_orig]
    }
}

/* calls of sub_4A0410: thiscall bool (ecx = zone name) */
static __declspec(naked) void zone_exists_hook(void)
{
    __asm {
        push ecx
        push edx
        push ecx
        call mod_zone_has
        add esp, 4
        pop edx
        pop ecx
        test eax, eax
        jz game
        mov eax, 1
        ret
    game:
        jmp dword ptr [g_zone_exists_orig]
    }
}

static int install_zone_hooks_319(void)
{
    int i, n;
    n = patch_call(VA319_ZONE_OPEN_IIPS_CALL, VA319_ZONE_OPEN_IIPS, (void *)zone_open_iips_hook,
                   (void **)&g_zone_iips_orig) != 0;
    n += patch_call(VA319_ZONE_OPEN_DISK_CALL, VA319_ZONE_OPEN_DISK, (void *)zone_open_disk_hook,
                    (void **)&g_zone_disk_orig) != 0;
    for (i = 0; i < ZONE_SITES - 2; i++)
        n += patch_call(g_zone_exists_sites[i], VA319_ZONE_EXISTS, (void *)zone_exists_hook,
                        (void **)&g_zone_exists_orig) != 0;
    return n;
}

static void __cdecl paths_hook(void)
{
    char mod[sizeof g_mod], path[MAX_PATH];
    g_orig_paths();
    EnterCriticalSection(&g_lock);
    strcpy(mod, g_mod);
    g_added[0] = 0;
    if (mod[0]) {
        _snprintf(path, sizeof path, "%s\\%s", g_root, mod);
        path[sizeof path - 1] = 0;
        if (is_dir(path)) {
            if (g_319)
                add_game_dir_319(mod, g_root);
            else
                add_game_dir(mod, g_root);
            strcpy(g_added, path);
        }
    }
    if (g_319)
        set_prefix(g_added[0] ? g_added : NULL);
    LeaveCriticalSection(&g_lock);
    InterlockedIncrement(&g_builds);
}

/* [r1-mod] mods_dir and client_mod from the r1-mod.ini next to the DLL */
static void load_config(void)
{
    char dll[MAX_PATH], ini[MAX_PATH], def[MAX_PATH], mod[sizeof g_mod], *slash;
    size_t len;
    GetModuleFileNameA(g_self, dll, sizeof dll);
    slash = strrchr(dll, '\\');
    if (slash)
        slash[1] = 0;
    ini_file(ini, sizeof ini, dll);
    _snprintf(def, sizeof def, "%smods", dll);
    def[sizeof def - 1] = 0;
    GetPrivateProfileStringA("r1-mod", "mods_dir", def, g_root, sizeof g_root, ini);
    len = strlen(g_root);
    while (len && (g_root[len - 1] == '\\' || g_root[len - 1] == '/'))
        g_root[--len] = 0;
    GetPrivateProfileStringA("r1-mod", "client_mod", "", mod, sizeof mod, ini);
    _strlwr(mod);
    if (valid_name(mod))
        strcpy(g_mod, mod);
}

/* 3.19.26.22: the two path-builder calls and the two reader calls in the open loop. Patches once:
 * main_thread calls it again for the case DllMain did not see a 3.19 exe (the file system is then already up, and
 * cx_clientmod applies a mod with FS_Restart); a later call returns the first count. */
int fsmod_install_319(void)
{
    int builders, readers;
    static int tried;
    if (tried) /* the patched sites no longer call what patch_call expects, so a second pass would undo the count */
        return g_sites;
    tried = 1;
    InitializeCriticalSection(&g_lock);
    load_config();
    g_319 = 1;
    g_expect = 4;
    builders = patch_call(VA319_FS_INIT_CALL, VA319_FS_PATHS, (void *)paths_hook, (void **)&g_orig_paths) != 0;
    builders += patch_call(VA319_FS_RESTART_CALL, VA319_FS_PATHS, (void *)paths_hook, NULL) != 0;
    readers = patch_call(VA319_FS_EXISTS_CALL, VA319_FS_EXISTS, (void *)exists_hook_319, (void **)&g_exists_orig) != 0;
    readers += patch_call(VA319_FS_OPEN_CALL, VA319_FS_OPEN, (void *)open_hook_319, (void **)&g_open_orig) != 0;
    /* a mod folder without its readers would hand mod paths to IIPS, which finds nothing there: harmless, but the
     * mod would not load, so report it as not installed */
    g_sites = readers == 2 ? builders + readers : builders;
    /* the zone hooks only matter with a mod folder; each one works on its own (the opens without the installed
     * check still override existing zones), and fsmod_report says how many were recognised */
    if (g_sites == 4)
        g_zone_sites = install_zone_hooks_319();
    return g_sites;
}

int fsmod_install(void)
{
    InitializeCriticalSection(&g_lock);
    load_config();
    g_sites = patch_call(VA_FS_INIT_CALL, VA_FS_PATHS, (void *)paths_hook, (void **)&g_orig_paths);
    g_sites += patch_call(VA_FS_RESTART_CALL, VA_FS_PATHS, (void *)paths_hook, NULL);
    return g_sites;
}

const char *fsmod_dir(void)
{
    return g_added[0] ? g_added : NULL;
}

void fsmod_report(int sites)
{
    if (sites != g_expect) {
        out("r1-mod: file system calls not recognised (%d of %d), client mods unavailable\n", sites, g_expect);
        return;
    }
    if (g_319 && g_zone_sites != ZONE_SITES)
        out("r1-mod: zone open calls not recognised (%d of %d), mod folders serve no zones\n", g_zone_sites,
            ZONE_SITES);
    if (g_added[0])
        out("r1-mod: client mod '%s' loaded from %s\n", g_mod, g_added);
    else if (g_mod[0] && !g_builds)
        out("r1-mod: client mod '%s': hooked after the file system started; cx_clientmod %s in the lobby loads it\n",
            g_mod, g_mod);
    else if (g_mod[0])
        out("r1-mod: client mod '%s' not found in %s\n", g_mod, g_root);
}

static void list_client_mods(void)
{
    WIN32_FIND_DATAA fd;
    HANDLE h;
    char pattern[MAX_PATH];
    int n = 0;
    _snprintf(pattern, sizeof pattern, "%s\\*", g_root);
    pattern[sizeof pattern - 1] = 0;
    h = FindFirstFileA(pattern, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && valid_name(fd.cFileName)) {
                out("  %s\n", fd.cFileName);
                n++;
            }
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    if (!n)
        out("  (no mod folders in %s)\n", g_root);
}

/* cx_clientmod                list the mods and show the loaded one
 * cx_clientmod <name> | off   load or unload a client mod now (vid_restart) and keep it for the next start */
static void __cdecl cmd_cx_clientmod(void)
{
    char want[sizeof g_mod], ini[MAX_PATH], path[MAX_PATH];
    int state;
    LONG before;
    if (g_sites != g_expect) {
        out("cx_clientmod: the file system hook is not installed (see r1-mod.log)\n");
        return;
    }
    if (Cmd_Argc() < 2) {
        out("client mod: %s%s%s\nmods in %s:\n", g_added[0] ? g_mod : "none", g_added[0] ? " from " : "",
            g_added[0] ? g_added : "", g_root);
        list_client_mods();
        out("cx_clientmod <name> loads one (vid_restart), cx_clientmod off unloads it\n");
        return;
    }
    strncpy(want, Cmd_Argv(1), sizeof want - 1);
    want[sizeof want - 1] = 0;
    _strlwr(want);
    if (!strcmp(want, "off"))
        want[0] = 0;
    else if (!valid_name(want)) {
        out("cx_clientmod: '%s' is not a folder name\n", Cmd_Argv(1));
        return;
    } else {
        _snprintf(path, sizeof path, "%s\\%s", g_root, want);
        path[sizeof path - 1] = 0;
        if (!is_dir(path)) {
            out("cx_clientmod: no folder %s\n", path);
            return;
        }
    }
    EnterCriticalSection(&g_lock);
    strcpy(g_mod, want);
    LeaveCriticalSection(&g_lock);
    if (Cmd_Argc() < 3 || strcmp(Cmd_Argv(2), "server")) { /* "server": asked for by r1_clientMod, not saved */
        ini_file(ini, sizeof ini, g_dir);
        WritePrivateProfileStringA("r1-mod", "client_mod", want, ini);
    }
    __try {
        state = *(volatile int *)va_connstate();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        state = -1;
    }
    if (state != 0) {
        out("cx_clientmod: saved; it takes effect in the lobby (vid_restart) or at the next start\n");
        return;
    }
    before = g_builds;
    __try {
        ((void(__cdecl *)(int, int))A(g_319 ? VA319_FS_RESTART : VA_FS_RESTART))(0, 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    if (g_builds == before) {
        out("cx_clientmod: saved; the file system did not restart, so it takes effect at the next start\n");
        return;
    }
    out("cx_clientmod: %s; file system restarted, reloading the renderer (vid_restart)\n",
        g_added[0] ? g_added : "off");
    Cbuf_AddText("vid_restart\n");
}

/* Search path list (sub_626230 walks it, first node first): node {next, dir, iwd, ?, language}; a directory node
 * points at {char base[256]; char gamedir[256]}. */
#define VA_FS_SEARCHPATHS 0x78852C0u
#define VA_FS_READ_MODE   0x783F654u /* loose / archive order the client was started with */
#define VA_FS_FOPEN_READ  0x626540u  /* usercall int (edi = int *handle, const char *name, int mode): length or < 0 */
#define VA_FS_FCLOSE      0x625FE0u  /* cdecl (int handle) */

struct fs_dir {
    char base[256];
    char gamedir[256];
};

/* calls fn(base, gamedir, ctx) for each directory search path in search order; returns how many */
static int walk_paths(void (*fn)(const struct fs_dir *, int, void *), void *ctx)
{
    int n = 0;
    __try {
        const unsigned *node = *(const unsigned *const *)A(g_319 ? VA319_FS_SEARCHPATHS : VA_FS_SEARCHPATHS);
        for (; node && n < 256; node = (const unsigned *)node[0]) {
            if (node[1]) {
                fn((const struct fs_dir *)node[1], n, ctx);
                n++;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out("  (search path list not readable)\n");
    }
    return n;
}

static void print_path(const struct fs_dir *d, int i, void *ctx)
{
    (void)ctx;
    out("  %2d  %.200s / %.60s\n", i, d->base, d->gamedir);
}

struct find_ctx {
    const char *file;
    int found;
};

static void find_in_path(const struct fs_dir *d, int i, void *ctx)
{
    struct find_ctx *c = (struct find_ctx *)ctx;
    char path[MAX_PATH * 2], *p;
    if (c->found >= 0)
        return;
    _snprintf(path, sizeof path, "%s\\%s\\%s", d->base, d->gamedir, c->file);
    path[sizeof path - 1] = 0;
    for (p = path; *p; p++)
        if (*p == '/')
            *p = '\\';
    if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) {
        out("  served from search path %d: %s\n", i, path);
        c->found = i;
    }
}

static int engine_fopen_read(const char *name, int *handle)
{
    uintptr_t fn = A(VA_FS_FOPEN_READ);
    int mode = *(volatile int *)A(VA_FS_READ_MODE), r;
    __asm {
        push edi
        mov edi, handle
        push mode
        push name
        mov eax, fn
        call eax
        add esp, 8
        pop edi
        mov r, eax
    }
    return r;
}

/* cx_fspath   the search paths, highest priority first */
static void __cdecl cmd_cx_fspath(void)
{
    out("file system path builds: %ld; client mod folder: %s\n", g_builds, g_added[0] ? g_added : "(none)");
    if (g_319)
        out("zones from <mod>\\zone: %ld opened so far (%d of %d hooks)\n", g_zones_served, g_zone_sites, ZONE_SITES);
    out("search paths (first wins):\n");
    walk_paths(print_path, NULL);
}

/* cx_fsfind <file>   open a file the way the game does (FS_FOpenFileRead) and say which search path has it */
static void __cdecl cmd_cx_fsfind(void)
{
    struct find_ctx c;
    int handle = 0, len;
    if (Cmd_Argc() < 2) {
        out("cx_fsfind <file>, e.g. cx_fsfind images/$white.iwi\n");
        return;
    }
    c.file = Cmd_Argv(1);
    c.found = -1;
    if (strstr(c.file, "..")) {
        out("cx_fsfind: no '..' in paths\n");
        return;
    }
    if (g_319) {
        /* 3.19's FS_FOpenFileRead has not been mapped: only say which directory on disk has the file (files IIPS
         * serves from its archives are not on disk under these paths) */
        out("cx_fsfind: on 3.19 only the mod folder and other directories on disk are searched\n");
        walk_paths(find_in_path, &c);
        if (c.found < 0)
            out("  in no directory search path on disk (IIPS or a zone may still have it)\n");
        return;
    }
    __try {
        len = engine_fopen_read(c.file, &handle);
        if (handle)
            ((void(__cdecl *)(int))A(VA_FS_FCLOSE))(handle);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        len = -100;
    }
    if (len >= 0)
        out("cx_fsfind: the game opens %s (%d bytes)\n", c.file, len);
    else if (len == -7)
        out("cx_fsfind: not on a game thread, cannot ask the game's file system\n");
    else
        out("cx_fsfind: the game cannot open %s (%d)\n", c.file, len);
    walk_paths(find_in_path, &c);
    if (c.found < 0)
        out("  in no directory search path (it may come from an archive or a zone)\n");
}


/* ---- the server's client mod (r1_clientMod) ----
 * r1-server sends r1_clientMod with the movement dvars (`s r1_clientMod "<name>"`). When it names a mod other than the
 * loaded one while the client is in a match, and mods_dir has that folder, r1-mod disconnects, loads it in the lobby
 * (FS_Restart + vid_restart, not saved to r1-mod.ini) and rejoins the same server with cx_match. Without the folder it
 * says so once. Back in the lobby the dvar is cleared, so a later server that does not send it changes nothing. */
#define VA_DVAR_REGISTER_STRING 0x633DD0u /* cdecl dvar *(name, default, flags, desc); value string at +0x0C */

static unsigned char *g_server_mod_dvar;
static char g_server_mod_seen[sizeof g_mod]; /* last name acted on or reported, to do it once per server value */
static volatile LONG g_server_mod_busy;

static DWORD WINAPI server_mod_thread(LPVOID param)
{
    char *name = (char *)param, target[64], line[128];
    LONG builds;
    int waited;
    strncpy(target, match_last_target(), sizeof target - 1);
    target[sizeof target - 1] = 0;
    out("r1-mod: this server uses client mod '%s': loading it and rejoining\n", name);
    Cbuf_AddText("disconnect\n");
    for (waited = 0; *(volatile int *)A(VA_CONNSTATE) != 0 && waited < 15000; waited += 100)
        Sleep(100);
    Sleep(1500);
    builds = g_builds;
    _snprintf(line, sizeof line, "cx_clientmod %s server\n", name);
    line[sizeof line - 1] = 0;
    Cbuf_AddText(line);
    for (waited = 0; g_builds == builds && waited < 15000; waited += 100)
        Sleep(100);
    Sleep(6000); /* vid_restart */
    if (target[0]) {
        _snprintf(line, sizeof line, "cx_match %s\n", target);
        line[sizeof line - 1] = 0;
        Cbuf_AddText(line);
    } else {
        out("r1-mod: client mod '%s' loaded; join the server again\n", name);
    }
    free(name);
    InterlockedExchange(&g_server_mod_busy, 0);
    return 0;
}

void fsmod_keep(void)
{
    static int was_connected;
    char want[sizeof g_mod], path[MAX_PATH];
    const char *value;
    int state;
    if (!g_server_mod_dvar || g_sites != g_expect)
        return;
    __try {
        state = *(volatile int *)A(VA_CONNSTATE);
        value = *(const char **)(g_server_mod_dvar + 0x0C);
        strncpy(want, value ? value : "", sizeof want - 1);
        want[sizeof want - 1] = 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return;
    }
    if (state == 0) {
        if (was_connected) {
            was_connected = 0;
            g_server_mod_seen[0] = 0;
            if (want[0])
                Cbuf_AddText("set r1_clientMod \"\"\n");
        }
        return;
    }
    was_connected = 1;
    _strlwr(want);
    if (!want[0] || !valid_name(want) || (g_added[0] && !strcmp(want, g_mod)) || !strcmp(want, g_server_mod_seen) ||
        g_server_mod_busy)
        return;
    strcpy(g_server_mod_seen, want);
    _snprintf(path, sizeof path, "%s\\%s", g_root, want);
    path[sizeof path - 1] = 0;
    if (!is_dir(path)) {
        out("r1-mod: this server uses client mod '%s', which is not in %s; playing without it\n", want, g_root);
        return;
    }
    InterlockedExchange(&g_server_mod_busy, 1);
    CloseHandle(CreateThread(NULL, 0, server_mod_thread, _strdup(want), 0, NULL));
}

/* cx_fsmodinit: registers r1_clientMod on the game thread (queued once at start: Dvar_Register* keeps state in the
 * caller's thread-local storage). QA only: on 3.19 the dvar is not registered, so fsmod_keep does nothing there. */
static void __cdecl cmd_cx_fsmodinit(void)
{
    typedef unsigned char *(__cdecl *reg_string_t)(const char *, const char *, int, const char *);
    if (g_server_mod_dvar || g_319) /* the registrar address is QA's */
        return;
    g_server_mod_dvar = ((reg_string_t)A(VA_DVAR_REGISTER_STRING))("r1_clientMod", "", 0,
                                                                    "Client mod the server uses (set by the server)");
}

void fsmod_start(void)
{
    Cbuf_AddText("cx_fsmodinit\n");
}

void fsmod_register(void)
{
    command_add("cx_clientmod", cmd_cx_clientmod);
    command_add("cx_fspath", cmd_cx_fspath);
    command_add("cx_fsfind", cmd_cx_fsfind);
    command_add("cx_fsmodinit", cmd_cx_fsmodinit);
}
