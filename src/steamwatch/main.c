/* r1-mod-steam.exe --steam-watch <game pid> <shortcut app id>
 * Steam launches this through the temporary "r1-mod" shortcut that the client's steam.c makes, and shows it to
 * friends as the game being played. It has no window and does nothing but wait: it exits when the game process
 * exits or when the client signals Local\r1-mod-steam-<pid> (cx_steam 0). On the way out it removes the empty
 * steamapps\shadercache\<app id> folder Steam made for this launch (RemoveDirectory leaves a non-empty one alone)
 * and the steam_appid.txt Steam wrote into its start folder.
 * Run any other way it exits at once. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void remove_shader_cache(unsigned long appid)
{
    char steam[MAX_PATH] = "", path[MAX_PATH + 64];
    DWORD size = sizeof steam;
    HKEY key;
    if (!appid || RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\Valve\\Steam", 0, KEY_READ, &key) != ERROR_SUCCESS)
        return;
    RegQueryValueExA(key, "SteamPath", NULL, NULL, (BYTE *)steam, &size);
    RegCloseKey(key);
    if (!steam[0])
        return;
    _snprintf(path, sizeof path, "%s\\steamapps\\shadercache\\%lu", steam, appid);
    path[sizeof path - 1] = 0;
    {
        /* Steam makes DXVK_state_cache, fozmediav1, fozpipelinesv6, nvidiav1 inside; empty ones go first */
        char pattern[MAX_PATH + 72], sub[MAX_PATH + 72 + MAX_PATH];
        WIN32_FIND_DATAA fd;
        HANDLE h;
        _snprintf(pattern, sizeof pattern, "%s\\*", path);
        pattern[sizeof pattern - 1] = 0;
        h = FindFirstFileA(pattern, &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && strcmp(fd.cFileName, ".") != 0 &&
                    strcmp(fd.cFileName, "..") != 0) {
                    _snprintf(sub, sizeof sub, "%s\\%s", path, fd.cFileName);
                    sub[sizeof sub - 1] = 0;
                    RemoveDirectoryA(sub); /* fails, and keeps it, when anything is inside */
                }
            } while (FindNextFileA(h, &fd));
            FindClose(h);
        }
    }
    RemoveDirectoryA(path);
}

/* steam_appid.txt in the start folder (%LOCALAPPDATA%\r1-mod\steam), only when it holds this launch's app ID
 * (Steam writes it signed: 3940020634 as -354946662) */
static void remove_appid_file(unsigned long appid)
{
    char text[32] = "";
    FILE *f = fopen("steam_appid.txt", "rb");
    if (!f)
        return;
    fread(text, 1, sizeof text - 1, f);
    fclose(f);
    if (appid && (unsigned long)_strtoi64(text, NULL, 10) == appid)
        DeleteFileA("steam_appid.txt");
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmdline, int show)
{
    const char *arg = strstr(cmdline, "--steam-watch");
    char name[64], *end;
    HANDLE wait[2];
    unsigned long pid, appid;
    (void)inst;
    (void)prev;
    (void)show;
    if (!arg)
        return 1;
    pid = strtoul(arg + strlen("--steam-watch"), &end, 10);
    appid = strtoul(end, NULL, 10);
    wait[0] = pid ? OpenProcess(SYNCHRONIZE, FALSE, pid) : NULL;
    if (!wait[0])
        return 1;
    _snprintf(name, sizeof name, "Local\\r1-mod-steam-%lu", pid);
    name[sizeof name - 1] = 0;
    wait[1] = OpenEventA(SYNCHRONIZE, FALSE, name);
    WaitForMultipleObjects(wait[1] ? 2 : 1, wait, FALSE, INFINITE);
    remove_shader_cache(appid);
    remove_appid_file(appid);
    return 0;
}
