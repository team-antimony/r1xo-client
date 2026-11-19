/* Launcher profiles. r1-mod.ini is the active profile (r1-mod.dll reads it and cx_ commands save into it, so it has
 * to stay the live file); every profile is also kept whole as profiles\<name>.ini next to the exe. Switching saves
 * r1-mod.ini over the active profile's copy, then copies the chosen profile over r1-mod.ini. [launcher] profile=
 * in r1-mod.ini names the active profile ("default" when unset, as on an install from before profiles).
 * Nothing is swapped while a client runs: the game would keep saving into the wrong profile. */
#include "launcher.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DEFAULT_PROFILE "default"

static void profile_path(const char *name, char *out, size_t n)
{
    _snprintf(out, n, "%sprofiles\\%s.ini", g_dir, name);
    out[n - 1] = 0;
}

void profile_active(char *out, size_t n)
{
    GetPrivateProfileStringA(LAUNCHER_SECTION, "profile", DEFAULT_PROFILE, out, (DWORD)n, g_ini);
    if (!profile_valid_name(out))
        _snprintf(out, n, "%s", DEFAULT_PROFILE);
}

int profile_valid_name(const char *name)
{
    size_t i, n = strlen(name);
    if (n == 0 || n >= PROFILE_NAME_MAX || name[0] == '.' || name[0] == ' ' || name[n - 1] == ' ' ||
        name[n - 1] == '.')
        return 0;
    for (i = 0; i < n; i++) {
        char c = name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '_' ||
              c == '-' || c == '.' || c == '+'))
            return 0;
    }
    return 1;
}

static int cmp_name(const void *a, const void *b)
{
    return _stricmp((const char *)a, (const char *)b);
}

int profile_list(char names[][PROFILE_NAME_MAX], int max)
{
    char pattern[MAX_PATH], active[PROFILE_NAME_MAX];
    WIN32_FIND_DATAA fd;
    HANDLE h;
    int n = 0, i, have_active = 0;
    profile_active(active, sizeof active);
    _snprintf(pattern, sizeof pattern, "%sprofiles\\*.ini", g_dir);
    h = FindFirstFileA(pattern, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            char *dot;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                continue;
            dot = strrchr(fd.cFileName, '.');
            if (!dot || _stricmp(dot, ".ini"))
                continue;
            *dot = 0;
            if (!profile_valid_name(fd.cFileName) || n >= max)
                continue;
            _snprintf(names[n], PROFILE_NAME_MAX, "%s", fd.cFileName);
            n++;
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    for (i = 0; i < n; i++)
        if (!_stricmp(names[i], active))
            have_active = 1;
    if (!have_active && n < max)
        _snprintf(names[n++], PROFILE_NAME_MAX, "%s", active);
    qsort(names, n, PROFILE_NAME_MAX, cmp_name);
    return n;
}

int profile_save(void)
{
    char active[PROFILE_NAME_MAX], dst[MAX_PATH], dir[MAX_PATH];
    if (GetFileAttributesA(g_ini) == INVALID_FILE_ATTRIBUTES)
        return 1;
    profile_active(active, sizeof active);
    _snprintf(dir, sizeof dir, "%sprofiles", g_dir);
    CreateDirectoryA(dir, NULL);
    profile_path(active, dst, sizeof dst);
    if (!CopyFileA(g_ini, dst, FALSE)) {
        say("profiles: could not save %s (error %lu)\n", dst, GetLastError());
        return 0;
    }
    return 1;
}

static int refuse_while_running(void)
{
    DWORD pid = any_client_running();
    if (pid) {
        say("profiles: the client is running (pid %lu); close it before changing profiles\n", pid);
        return 1;
    }
    return 0;
}

int profile_switch(const char *name)
{
    char active[PROFILE_NAME_MAX], src[MAX_PATH];
    if (!profile_valid_name(name)) {
        say("profiles: \"%s\" is not a usable name (letters, digits, space, _ - . +; up to %d)\n", name,
            PROFILE_NAME_MAX - 1);
        return 0;
    }
    profile_active(active, sizeof active);
    if (!strcmp(active, name))
        return profile_save();
    if (refuse_while_running() || !profile_save())
        return 0;
    profile_path(name, src, sizeof src);
    if (GetFileAttributesA(src) != INVALID_FILE_ATTRIBUTES) {
        if (!CopyFileA(src, g_ini, FALSE)) {
            say("profiles: could not load %s (error %lu)\n", src, GetLastError());
            return 0;
        }
        say("profiles: switched to \"%s\"\n", name);
        WritePrivateProfileStringA(LAUNCHER_SECTION, "profile", name, g_ini);
        account_ensure(1); /* a profile from before accounts keeps its name's progress */
    } else {
        say("profiles: new profile \"%s\", copied from \"%s\"\n", name, active);
        WritePrivateProfileStringA(LAUNCHER_SECTION, "profile", name, g_ini);
        /* a new profile is a new player with its own account key, not the copied one's */
        WritePrivateProfileStringA(LAUNCHER_SECTION, "account", NULL, g_ini);
        WritePrivateProfileStringA(LAUNCHER_SECTION, "account_from", NULL, g_ini);
        account_ensure(0);
    }
    return profile_save();
}

int profile_rename(const char *new_name)
{
    char active[PROFILE_NAME_MAX], from[MAX_PATH], to[MAX_PATH];
    if (!profile_valid_name(new_name)) {
        say("profiles: \"%s\" is not a usable name\n", new_name);
        return 0;
    }
    profile_active(active, sizeof active);
    if (!strcmp(active, new_name))
        return 1;
    profile_path(new_name, to, sizeof to);
    if (_stricmp(active, new_name) && GetFileAttributesA(to) != INVALID_FILE_ATTRIBUTES) {
        say("profiles: \"%s\" already exists\n", new_name);
        return 0;
    }
    if (refuse_while_running())
        return 0;
    profile_path(active, from, sizeof from);
    DeleteFileA(from);
    WritePrivateProfileStringA(LAUNCHER_SECTION, "profile", new_name, g_ini);
    say("profiles: renamed \"%s\" to \"%s\"\n", active, new_name);
    return profile_save();
}

int profile_delete(const char *name)
{
    char active[PROFILE_NAME_MAX], path[MAX_PATH];
    profile_active(active, sizeof active);
    if (!_stricmp(active, name)) {
        say("profiles: \"%s\" is the active profile; switch to another one first\n", name);
        return 0;
    }
    profile_path(name, path, sizeof path);
    if (!DeleteFileA(path)) {
        say("profiles: could not delete %s (error %lu)\n", path, GetLastError());
        return 0;
    }
    say("profiles: deleted \"%s\"\n", name);
    return 1;
}
