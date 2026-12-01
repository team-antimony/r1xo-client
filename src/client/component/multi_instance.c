/* ---- multi_instance=1: a second 3.19 client on this PC (tests: a second player for a hosted match) ----
 * 3.19 build 1649370 makes the mutex "Global\{{5BD75B76-601A-4b20-80C8-D2317C94BB30}}" in a static initializer
 * (0xC95040, string at 0xDDBA14 in .rdata) before WinMain, which keeps GetLastError in dword_E1F80C0; WinMain
 * (0x77EE40) sees 183 (ERROR_ALREADY_EXISTS), brings the first client's window to the front and exits. With
 * multi_instance=1 in r1-mod.ini this client renames its mutex (one hex digit from the process id), so it starts
 * beside the first. It must run in DllMain: the launcher injects into the suspended process, before the CRT
 * initializers. Off by default. The second client needs its own backend (dwauth.ini ports) and launcher folder. */
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"

#define EA319_SINGLE_INSTANCE_MUTEX 0xDDBA14u /* 3.19 1649370 .rdata: the mutex name */
#define MUTEX_DIGIT 9                          /* "Global\{{" is 9 characters: the first GUID digit ('5') */

int multi_instance_install_319(void)
{
    char home[MAX_PATH], ini[MAX_PATH + 16];
    char *name = (char *)A(EA319_SINGLE_INSTANCE_MUTEX);
    DWORD old, n;
    char digit;
    n = GetEnvironmentVariableA("R1MOD_HOME", home, sizeof home);
    if (!n || n >= sizeof home)
        return 0; /* only under the launcher (a test setup) */
    _snprintf(ini, sizeof ini - 1, "%s%sr1-mod.ini", home, home[n - 1] == '\\' ? "" : "\\");
    ini[sizeof ini - 1] = 0;
    if (!GetPrivateProfileIntA("r1-mod", "multi_instance", 0, ini))
        return 0;
    if (memcmp(name, "Global\\{{5BD75B76-", 18) != 0)
        return -1; /* another build: leave it */
    digit = "0123456789ABCDEF"[GetCurrentProcessId() % 15]; /* 0..E */
    if (digit == '5')
        digit = 'F';
    if (!VirtualProtect(name + MUTEX_DIGIT, 1, PAGE_READWRITE, &old))
        return -1;
    name[MUTEX_DIGIT] = digit;
    VirtualProtect(name + MUTEX_DIGIT, 1, old, &old);
    {
        /* the log is not open yet (DllMain): say it in a file next to the ini */
        char path[MAX_PATH + 32];
        HANDLE f;
        DWORD w;
        _snprintf(path, sizeof path - 1, "%s%sr1-mod_multi_instance.txt", home, home[n - 1] == '\\' ? "" : "\\");
        path[sizeof path - 1] = 0;
        f = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, 0, NULL);
        if (f != INVALID_HANDLE_VALUE) {
            WriteFile(f, name, (DWORD)strlen(name), &w, NULL);
            CloseHandle(f);
        }
    }
    return 1;
}
