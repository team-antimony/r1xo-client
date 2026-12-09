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
 * The mod is [r1xo] client_mod= in r1xo.ini (read at start-up) or cx_clientmod. A change in the lobby calls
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
#include "cfgpath.h"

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
    r1cfg_ini_path(path, sizeof path);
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

/* 3.19: "<usermaps_dir>\" spelled like g_prefix: loose files of the usermap folders (images\*.iwi a map's zone streams) */
static char g_um_prefix[MAX_PATH * 2];
static size_t g_um_prefix_len;

static int __cdecl in_mod(const char *path)
{
    LONG len = g_prefix_len;
    __try {
        if (path && g_um_prefix_len && !_strnicmp(path, g_um_prefix, g_um_prefix_len))
            return 1;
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

/* ---- usermaps: <usermaps_dir>\<folder>\*.ff ----
 * A folder per ported map (or weapon pack): every .ff in it is served by its file name, whichever client mod is loaded,
 * so usermaps\mp_foo\ holds mp_foo.ff, mp_foo_load.ff, localized_mp_foo.ff and whatever else the map's zone list names.
 * The folders are indexed once at start-up and again by `cx_usermaps rescan` (a new zone is picked up without a restart;
 * the loader asks for a zone by name every time it loads one). A client mod's own zone\ folder is looked at first. A
 * usermap zone named like a game zone replaces it, the same as a mod's does (r1xo.log says so when it is served).
 *
 * Zones written by Atlas are unsigned ("IWffu100"); the loader refuses those at sub_483DB0 0x483EC1, a `jz` taken when
 * the header is not the signed magic (edi is 0 there, so the unsigned flag in eax is compared with 0). Two NOPs let it
 * through to sub_483B40 with mode 0, which sets up plain inflate on the stream instead of the signed reader.
 * unsigned_zones=0 in r1xo.ini leaves the check as the game has it. */
#define VA319_ZONE_UNSIGNED_JZ 0x483EC1u /* 74 1C: jz error, when the header is not the signed magic */
#define VA_QA_ZONE_UNSIGNED_JZ 0x4848F1u /* QA 3.3.3.3, sub_4847E0: the same `74 1C` after the same header compare */
#define UM_MAX 1024

struct um_zone {
    char name[72]; /* file name without ".ff", lower case */
    char path[MAX_PATH];
};

static char g_um_root[MAX_PATH];    /* <usermaps_dir>, no trailing slash */
static int g_um_image_dirs;          /* usermaps folders with images added as search paths (3.19) */
static struct um_zone *g_um_zones;  /* UM_MAX entries, allocated once */
static int g_um_count, g_um_folders;
static int g_unsigned_ok;           /* ini unsigned_zones (default 1) */
static int g_unsigned_patched;

/* the zone name of a file name "<name>.ff", lower case; 0 when it is not a plain .ff name */
static int zone_base_name(const char *file, char *name, size_t n)
{
    size_t len = strlen(file);
    if (len < 4 || len - 3 >= n || _stricmp(file + len - 3, ".ff"))
        return 0;
    memcpy(name, file, len - 3);
    name[len - 3] = 0;
    _strlwr(name);
    return 1;
}

static void um_rescan(int verbose)
{
    WIN32_FIND_DATAA dir, ff;
    HANDLE hd, hf;
    char pattern[MAX_PATH * 2];
    struct um_zone *fresh;
    int count = 0, folders = 0, dupes = 0, i;

    if (!g_um_zones) {
        g_um_zones = (struct um_zone *)calloc(UM_MAX, sizeof *g_um_zones);
        if (!g_um_zones)
            return;
    }
    fresh = (struct um_zone *)calloc(UM_MAX, sizeof *fresh);
    if (!fresh)
        return;
    _snprintf(pattern, sizeof pattern, "%s\\*", g_um_root);
    pattern[sizeof pattern - 1] = 0;
    hd = FindFirstFileA(pattern, &dir);
    if (hd != INVALID_HANDLE_VALUE) {
        do {
            if (!(dir.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !valid_name(dir.cFileName))
                continue;
            folders++;
            _snprintf(pattern, sizeof pattern, "%s\\%s\\*.ff", g_um_root, dir.cFileName);
            pattern[sizeof pattern - 1] = 0;
            hf = FindFirstFileA(pattern, &ff);
            if (hf == INVALID_HANDLE_VALUE)
                continue;
            do {
                struct um_zone z;
                if ((ff.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !zone_base_name(ff.cFileName, z.name, sizeof z.name))
                    continue;
                for (i = 0; i < count; i++)
                    if (!strcmp(fresh[i].name, z.name))
                        break;
                if (i < count) { /* the first folder (alphabetical) keeps the name */
                    dupes++;
                    if (verbose)
                        out("usermaps: %s\\%s is hidden by %s\n", dir.cFileName, ff.cFileName, fresh[i].path);
                    continue;
                }
                if (count >= UM_MAX)
                    continue;
                _snprintf(z.path, sizeof z.path, "%s\\%s\\%s", g_um_root, dir.cFileName, ff.cFileName);
                z.path[sizeof z.path - 1] = 0;
                fresh[count++] = z;
            } while (FindNextFileA(hf, &ff));
            FindClose(hf);
        } while (FindNextFileA(hd, &dir));
        FindClose(hd);
    }
    EnterCriticalSection(&g_lock);
    memcpy(g_um_zones, fresh, sizeof *fresh * UM_MAX);
    g_um_count = count;
    g_um_folders = folders;
    LeaveCriticalSection(&g_lock);
    free(fresh);
    if (verbose || count)
        out("usermaps: %d zone(s) in %d folder(s) of %s%s\n", count, folders, g_um_root,
            dupes ? " (some names are taken twice)" : "");
}

/* path of the usermap zone called name (lower case); 1 when there is one and it is still on disk */
static int um_zone_path(const char *name, char *path, size_t n)
{
    int i, ok = 0;
    char lower[72];
    DWORD attr;
    if (!g_um_zones || strlen(name) >= sizeof lower)
        return 0;
    strcpy(lower, name);
    _strlwr(lower);
    EnterCriticalSection(&g_lock);
    for (i = 0; i < g_um_count; i++)
        if (!strcmp(g_um_zones[i].name, lower)) {
            _snprintf(path, n, "%s", g_um_zones[i].path);
            path[n - 1] = 0;
            ok = 1;
            break;
        }
    LeaveCriticalSection(&g_lock);
    if (!ok)
        return 0;
    attr = GetFileAttributesA(path);
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

/* the zone file for "<name>.ff": the loaded mod's root (<mod>\mod.ff), then <mod>\zone\<file>, then usermaps */
static int mod_zone_path(const char *file, char *path, size_t n)
{
    DWORD attr;
    char name[72];
    char mod_dir[MAX_PATH * 2];
    int ok = 0;
    __try {
        if (!file || !*file || strpbrk(file, "\\/:") || strstr(file, ".."))
            return 0;
        EnterCriticalSection(&g_lock);
        if (g_added[0]) {
            _snprintf(mod_dir, sizeof mod_dir, "%s", g_added);
            mod_dir[sizeof mod_dir - 1] = 0;
            ok = 1;
        }
        LeaveCriticalSection(&g_lock);
        if (ok) {
            _snprintf(path, n, "%s\\%s", mod_dir, file);
            path[n - 1] = 0;
            attr = GetFileAttributesA(path);
            if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY))
                return 1;
            _snprintf(path, n, "%s\\zone\\%s", mod_dir, file);
            path[n - 1] = 0;
            attr = GetFileAttributesA(path);
            if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY))
                return 1;
        }
        return zone_base_name(file, name, sizeof name) && um_zone_path(name, path, n);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

static int patch_unsigned_zones(unsigned va)
{
    unsigned char *p = (unsigned char *)A(va);
    DWORD old;
    if (g_unsigned_patched)
        return 1;
    if (p[0] != 0x74 || p[1] != 0x1C || !VirtualProtect(p, 2, PAGE_EXECUTE_READWRITE, &old))
        return 0;
    p[0] = p[1] = 0x90;
    VirtualProtect(p, 2, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 2);
    g_unsigned_patched = 1;
    return 1;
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
        out(BRAND_LOG_PREFIX "zone %s in the mod folder could not be opened (error %lu); using the game's\n", file,
            GetLastError());
        return NULL;
    }
    InterlockedIncrement(&g_zones_served);
    out(BRAND_LOG_PREFIX "zone %s from %s\n", file, path);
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

/* ---- usermaps: loose files beside a map's zones ----
 * A CoD4 map streams most of its textures: the zone names them with an empty load definition and the client reads
 * images/<name>.iwi (sub_C20270, "IWi" version 9) through the search paths. Atlas writes those as
 * usermaps\<map>\images\<name>.iwi. Every usermaps folder with an images\ subfolder is added as a search path on each
 * path build (FS_InitFilesystem / FS_Restart), after the engine's, and the reader hooks open it as plain files (mode 0)
 * like the client mod folder. A folder made after start-up is seen at the next file system restart. */
static void add_usermap_dirs_319(void)
{
    WIN32_FIND_DATAA fd;
    HANDLE h;
    char pattern[MAX_PATH], images[MAX_PATH];
    int n = 0;
    if (!g_um_root[0])
        return;
    _snprintf(pattern, sizeof pattern, "%s\\*", g_um_root);
    pattern[sizeof pattern - 1] = 0;
    h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == '.')
            continue;
        _snprintf(images, sizeof images, "%s\\%s\\images", g_um_root, fd.cFileName);
        images[sizeof images - 1] = 0;
        if (!is_dir(images))
            continue;
        add_game_dir_319(fd.cFileName, g_um_root);
        n++;
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    if (n && !g_um_prefix_len) {
        char raw[MAX_PATH * 2];
        _snprintf(raw, sizeof raw, "%s\\", g_um_root);
        raw[sizeof raw - 1] = 0;
        fs_spelling(g_um_prefix, sizeof g_um_prefix, raw);
        g_um_prefix_len = strlen(g_um_prefix);
    }
    g_um_image_dirs = n;
}

static void __cdecl paths_hook(void)
{
    char mod[sizeof g_mod], path[MAX_PATH], left[MAX_PATH];
    g_orig_paths();
    EnterCriticalSection(&g_lock);
    strcpy(mod, g_mod);
    strcpy(left, g_added); /* the mod this build drops, if it is another one */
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
    if (g_319)
        add_usermap_dirs_319();
    if (left[0] && _stricmp(left, g_added))
        strcpy(path, left); /* reused as the "run client_off.cfg of" buffer below */
    else
        path[0] = 0;
    LeaveCriticalSection(&g_lock);
    InterlockedIncrement(&g_builds);
    /* the client dvars a mod's scripts set stay set when it goes (client_off.cfg undoes them), whichever command, the
     * server's r1_clientMod or a restart of the file system took it away */
    if (path[0])
        mod_client_off(path);
}

/* [r1xo] mods_dir and client_mod from the r1xo.ini next to the DLL */
static void load_config(void)
{
    char dll[MAX_PATH], ini[MAX_PATH], def[MAX_PATH], mod[sizeof g_mod];
    size_t len;
    r1_home_dir(dll, sizeof dll);
    ini_file(ini, sizeof ini, dll);
    _snprintf(def, sizeof def, "%smods", dll);
    def[sizeof def - 1] = 0;
    r1cfg_get(ini, "mods_dir", def, g_root, sizeof g_root);
    cfgpath_resolve(dll, g_root, sizeof g_root);
    len = strlen(g_root);
    while (len && (g_root[len - 1] == '\\' || g_root[len - 1] == '/'))
        g_root[--len] = 0;
    r1cfg_get(ini, "client_mod", "", mod, sizeof mod);
    _strlwr(mod);
    if (valid_name(mod))
        strcpy(g_mod, mod);
    _snprintf(def, sizeof def, "%susermaps", dll);
    def[sizeof def - 1] = 0;
    r1cfg_get(ini, "usermaps_dir", def, g_um_root, sizeof g_um_root);
    cfgpath_resolve(dll, g_um_root, sizeof g_um_root);
    len = strlen(g_um_root);
    while (len && (g_um_root[len - 1] == '\\' || g_um_root[len - 1] == '/'))
        g_um_root[--len] = 0;
    g_unsigned_ok = r1cfg_int(ini, "unsigned_zones", 1) != 0;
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
    if (g_sites == 4) {
        g_zone_sites = install_zone_hooks_319();
        um_rescan(0);
        if (g_unsigned_ok && !patch_unsigned_zones(VA319_ZONE_UNSIGNED_JZ))
            out(BRAND_LOG_PREFIX "unsigned zone check not recognised at 0x%X, only signed zones load\n", VA319_ZONE_UNSIGNED_JZ);
    }
    return g_sites;
}

int fsmod_install(void)
{
    InitializeCriticalSection(&g_lock);
    load_config();
    g_sites = patch_call(VA_FS_INIT_CALL, VA_FS_PATHS, (void *)paths_hook, (void **)&g_orig_paths);
    g_sites += patch_call(VA_FS_RESTART_CALL, VA_FS_PATHS, (void *)paths_hook, NULL);
    /* Atlas zones are unsigned (IWffu100): the same refusal as on 3.19 (see "Zones written by Atlas" above) */
    if (g_unsigned_ok && !patch_unsigned_zones(VA_QA_ZONE_UNSIGNED_JZ))
        out(BRAND_LOG_PREFIX "unsigned zone check not recognised at 0x%X, only signed zones load\n", VA_QA_ZONE_UNSIGNED_JZ);
    return g_sites;
}

const char *fsmod_dir(void)
{
    return g_added[0] ? g_added : NULL;
}

const char *fsmod_current(void)
{
    return g_added[0] ? g_mod : NULL;
}

void fsmod_report(int sites)
{
    if (sites != g_expect) {
        out(BRAND_LOG_PREFIX "file system calls not recognised (%d of %d), client mods unavailable\n", sites, g_expect);
        return;
    }
    if (g_319 && g_zone_sites != ZONE_SITES)
        out(BRAND_LOG_PREFIX "zone open calls not recognised (%d of %d), mod folders serve no zones\n", g_zone_sites,
            ZONE_SITES);
    if (g_319 && g_um_image_dirs)
        out(BRAND_LOG_PREFIX "%d usermaps folder(s) with images\\ added as search paths\n", g_um_image_dirs);
    if (g_added[0])
        out(BRAND_LOG_PREFIX "client mod '%s' loaded from %s\n", g_mod, g_added);
    else if (g_mod[0] && !g_builds)
        out(BRAND_LOG_PREFIX "client mod '%s': hooked after the file system started; cx_clientmod %s in the lobby loads it\n",
            g_mod, g_mod);
    else if (g_mod[0])
        out(BRAND_LOG_PREFIX "client mod '%s' not found in %s\n", g_mod, g_root);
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

static void mod_zone_sync(void);
static int g_mod_from_server;

/* Loads (want = a folder name) or unloads (want = "") the client mod. save: keep it in r1xo.ini (client_mod=). In the
 * lobby the file system restarts and vid_restart is queued; in a match the change waits for the lobby or the next start.
 * Returns 0 when the hook is missing or the name is not a mod folder (the reason is printed), 1 when it was taken, 2 when
 * the file system restarted too (the renderer reloads for a few seconds). */
int fsmod_apply(const char *name, int save)
{
    char want[sizeof g_mod], ini[MAX_PATH], path[MAX_PATH];
    int state;
    LONG before;
    if (g_sites != g_expect) {
        out("cx_clientmod: the file system hook is not installed (see " BRAND_LOG_FILE ")\n");
        return 0;
    }
    strncpy(want, name, sizeof want - 1);
    want[sizeof want - 1] = 0;
    _strlwr(want);
    if (!strcmp(want, "off"))
        want[0] = 0;
    else if (!valid_name(want)) {
        out("cx_clientmod: '%s' is not a folder name\n", name);
        return 0;
    } else {
        _snprintf(path, sizeof path, "%s\\%s", g_root, want);
        path[sizeof path - 1] = 0;
        if (!is_dir(path)) {
            out("cx_clientmod: no folder %s\n", path);
            return 0;
        }
    }
    EnterCriticalSection(&g_lock);
    strcpy(g_mod, want);
    LeaveCriticalSection(&g_lock);
    if (save) {
        ini_file(ini, sizeof ini, g_dir);
        r1cfg_set(ini, "client_mod", want);
    }
    __try {
        state = *(volatile int *)va_connstate();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        state = -1;
    }
    if (state != 0) {
        out("cx_clientmod: %s; it takes effect in the lobby (vid_restart) or at the next start\n",
            save ? "saved" : "noted");
        return 1;
    }
    before = g_builds;
    __try {
        ((void(__cdecl *)(int, int))A(g_319 ? VA319_FS_RESTART : VA_FS_RESTART))(0, 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    if (g_builds == before) {
        out("cx_clientmod: saved; the file system did not restart, so it takes effect at the next start\n");
        return 1;
    }
    g_mod_from_server = (!save && g_added[0]) ? 1 : 0;
    mod_zone_sync();
    out("cx_clientmod: %s; file system restarted, reloading the renderer (vid_restart)\n",
        g_added[0] ? g_added : "off");
    Cbuf_AddText("vid_restart\n");
    return 2;
}

#define VA319_LOAD_XASSETS 0x49E160u /* cdecl (XZoneInfo *list, int count, int sync) */
#define VA319_ZONE_LOADED  0x49F180u /* cdecl bool (const char *zone) */
#define MOD_ZONE_FLAGS     0x80      /* DB_ZONE_MOD: persists across map/UI transitions until freed explicitly */

struct mod_zone_info {
    const char *name;
    int alloc_flags;
    int free_flags;
};

static char g_mod_ff_loaded[sizeof g_mod];

static int mod_has_fastfile(const char *mod_dir, char *out, size_t n)
{
    char cand[MAX_PATH * 2];
    DWORD attr;
    if (!mod_dir || !mod_dir[0])
        return 0;
    _snprintf(cand, sizeof cand, "%s\\mod.ff", mod_dir);
    cand[sizeof cand - 1] = 0;
    attr = GetFileAttributesA(cand);
    if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
        if (out && n) {
            _snprintf(out, n, "%s", cand);
            out[n - 1] = 0;
        }
        return 1;
    }
    _snprintf(cand, sizeof cand, "%s\\zone\\mod.ff", mod_dir);
    cand[sizeof cand - 1] = 0;
    attr = GetFileAttributesA(cand);
    if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
        if (out && n) {
            _snprintf(out, n, "%s", cand);
            out[n - 1] = 0;
        }
        return 1;
    }
    return 0;
}

static int mod_zone_is_loaded(void)
{
    if (!g_319)
        return 0;
    __try {
        return (((int(__cdecl *)(const char *))A(VA319_ZONE_LOADED))("mod") & 0xFF) != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

static void mod_zone_unload(void)
{
    struct mod_zone_info zi;
    if (!g_319)
        return;
    if (!g_mod_ff_loaded[0] && !mod_zone_is_loaded())
        return;
    zi.name = NULL;
    zi.alloc_flags = 0;
    zi.free_flags = MOD_ZONE_FLAGS;
    __try {
        ((int(__cdecl *)(struct mod_zone_info *, int, int))A(VA319_LOAD_XASSETS))(&zi, 1, 0);
        out(BRAND_LOG_PREFIX "mod.ff unloaded (was '%s')\n", g_mod_ff_loaded[0] ? g_mod_ff_loaded : "mod");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out(BRAND_LOG_PREFIX "mod.ff unload faulted\n");
    }
    g_mod_ff_loaded[0] = 0;
}

static void mod_zone_sync(void)
{
    char ff_path[MAX_PATH * 2];
    struct mod_zone_info zi;
    if (!g_319)
        return;
    if (!g_added[0] || !mod_has_fastfile(g_added, ff_path, sizeof ff_path)) {
        mod_zone_unload();
        return;
    }
    if (g_mod_ff_loaded[0] && !strcmp(g_mod_ff_loaded, g_mod) && mod_zone_is_loaded())
        return;
    if (g_mod_ff_loaded[0] || mod_zone_is_loaded())
        mod_zone_unload();
    zi.name = "mod";
    zi.alloc_flags = MOD_ZONE_FLAGS;
    zi.free_flags = 0;
    __try {
        ((int(__cdecl *)(struct mod_zone_info *, int, int))A(VA319_LOAD_XASSETS))(&zi, 1, 0);
        strncpy(g_mod_ff_loaded, g_mod, sizeof g_mod_ff_loaded - 1);
        g_mod_ff_loaded[sizeof g_mod_ff_loaded - 1] = 0;
        out(BRAND_LOG_PREFIX "mod.ff queued from %s\n", ff_path);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out(BRAND_LOG_PREFIX "mod.ff load faulted for %s\n", ff_path);
    }
}

const char *fsmod_mods_dir(void)
{
    return g_root;
}

const char *fsmod_usermaps_dir(void)
{
    return g_um_root;
}

const char *fsmod_active(void)
{
    return g_added[0] ? g_mod : "";
}

void fsmod_rescan_usermaps(void)
{
    if (g_319)
        um_rescan(1);
}

long fsmod_build_count(void)
{
    return (long)InterlockedCompareExchange(&g_builds, 0, 0);
}

int fsmod_mod_ff_loaded(void)
{
    return mod_zone_is_loaded();
}

int fsmod_mod_has_ff(const char *name)
{
    char dir[MAX_PATH], ff[MAX_PATH * 2];
    if (!name || !valid_name(name) || !g_root[0])
        return 0;
    _snprintf(dir, sizeof dir, "%s\\%s", g_root, name);
    dir[sizeof dir - 1] = 0;
    return mod_has_fastfile(dir, ff, sizeof ff);
}

/* cx_clientmod                list the mods and show the loaded one
 * cx_clientmod <name> | off   load or unload a client mod now (vid_restart) and keep it for the next start */
static void __cdecl cmd_cx_clientmod(void)
{
    char ff_path[MAX_PATH * 2];
    if (g_sites != g_expect) {
        out("cx_clientmod: the file system hook is not installed (see " BRAND_LOG_FILE ")\n");
        return;
    }
    if (Cmd_Argc() < 2) {
        int has_ff = g_added[0] ? mod_has_fastfile(g_added, ff_path, sizeof ff_path) : 0;
        int ff_loaded = mod_zone_is_loaded();
        out("client mod: %s%s%s\n", g_added[0] ? g_mod : "none", g_added[0] ? " from " : "",
            g_added[0] ? g_added : "");
        if (g_319) {
            out("  mod.ff: %s%s%s\n",
                ff_loaded ? "loaded" : (has_ff ? "present (not loaded)" : "none"),
                has_ff ? " (" : "", has_ff ? ff_path : "");
            if (has_ff)
                out(")\n");
        }
        out("mods in %s:\n", g_root);
        list_client_mods();
        out("cx_clientmod <name> loads one (vid_restart), cx_clientmod off unloads it\n");
        return;
    }
    /* "server" as a third word: asked for by r1_clientMod, not saved */
    fsmod_apply(Cmd_Argv(1), Cmd_Argc() < 3 || strcmp(Cmd_Argv(2), "server"));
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

/* cx_usermaps            list the usermap zones (usermaps_dir\<folder>\*.ff) and say whether unsigned zones load
 * cx_usermaps rescan     index the folders again (a zone added while the game runs)
 * cx_usermaps rescan_fs  same, and restart FS in the lobby so newly downloaded images\ folders enter search paths */
static void __cdecl cmd_cx_usermaps(void)
{
    int i, want_fs = 0;
    if (!g_319 || g_zone_sites != ZONE_SITES) {
        out("cx_usermaps: needs the 3.19 zone hooks (see " BRAND_LOG_FILE ")\n");
        return;
    }
    if (Cmd_Argc() >= 2 && (!_stricmp(Cmd_Argv(1), "rescan") || !_stricmp(Cmd_Argv(1), "rescan_fs"))) {
        want_fs = !_stricmp(Cmd_Argv(1), "rescan_fs");
        um_rescan(1);
        if (want_fs) {
            int state = -1;
            __try {
                state = *(volatile int *)va_connstate();
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                state = -1;
            }
            if (state == 0) {
                __try {
                    ((void(__cdecl *)(int, int))A(VA319_FS_RESTART))(0, 0);
                } __except (EXCEPTION_EXECUTE_HANDLER) {
                }
            }
        }
    }
    out("usermaps in %s; unsigned zones %s\n", g_um_root,
        g_unsigned_patched ? "load" : g_unsigned_ok ? "are refused (check not patched)" : "are refused (unsigned_zones=0)");
    EnterCriticalSection(&g_lock);
    for (i = 0; i < g_um_count; i++)
        out("  %-32s %s\n", g_um_zones[i].name, g_um_zones[i].path);
    if (!g_um_count)
        out("  (no zones; put <map>.ff in %s\\<map>\\)\n", g_um_root);
    LeaveCriticalSection(&g_lock);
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
 * (FS_Restart + vid_restart, not saved to r1xo.ini) and rejoins the same server with cx_match. Without the folder it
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
    out(BRAND_LOG_PREFIX "this server uses client mod '%s': loading it and rejoining\n", name);
    Cbuf_AddText("disconnect\n");
    for (waited = 0; *(volatile int *)va_connstate() != 0 && waited < 15000; waited += 100)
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
        out(BRAND_LOG_PREFIX "client mod '%s' loaded; join the server again\n", name);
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
        state = *(volatile int *)va_connstate();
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
            if (g_mod_from_server && !g_server_mod_busy) {
                g_mod_from_server = 0;
                Cbuf_AddText("cx_clientmod off server\n");
            }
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
        char ip[64];
        unsigned short port = 0;
        if (g_319 && fastdl_is_allowed() && !fastdl_is_active() &&
            match_current_target(ip, sizeof ip, &port) && port) {
            out(BRAND_LOG_PREFIX "this server uses client mod '%s' (not installed locally): disconnecting to fetch via FastDL\n",
                want);
            Cbuf_AddText("disconnect\n");
            match_join(ip, port, NULL, NULL, NULL);
            return;
        }
        out(BRAND_LOG_PREFIX "this server uses client mod '%s', which is not in %s; playing without it\n", want, g_root);
        return;
    }
    InterlockedExchange(&g_server_mod_busy, 1);
    CloseHandle(CreateThread(NULL, 0, server_mod_thread, _strdup(want), 0, NULL));
}

/* cx_fsmodinit: registers r1_clientMod on the game thread (queued once at start: Dvar_Register* keeps state in the
 * caller's thread-local storage). Both builds: the dvar value is at +0x0C in each, and the server's "s r1_clientMod"
 * match variable sets it like the movement dvars. */
static void __cdecl cmd_cx_fsmodinit(void)
{
    typedef unsigned char *(__cdecl *reg_string_t)(const char *, const char *, int, const char *);
    if (g_server_mod_dvar || g_sites != g_expect)
        return;
    g_server_mod_dvar = ((reg_string_t)A(g_319 ? EA319_DVAR_REGISTER_STRING : VA_DVAR_REGISTER_STRING))(
        "r1_clientMod", "", 0, "Client mod the server uses (set by the server)");
    /* If a user-selected client_mod= was mounted at startup and ships a mod.ff, load it on the game thread. */
    if (g_added[0])
        mod_zone_sync();
}

void fsmod_start(void)
{
    Cbuf_AddText("cx_fsmodinit\n");
}

void fsmod_register(void)
{
    command_add("cx_clientmod", cmd_cx_clientmod);
    command_add("cx_fspath", cmd_cx_fspath);
    command_add("cx_usermaps", cmd_cx_usermaps);
    command_add("cx_fsfind", cmd_cx_fsfind);
    command_add("cx_fsmodinit", cmd_cx_fsmodinit);
}
