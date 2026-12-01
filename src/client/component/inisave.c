/* ---- r1-mod.ini saves, off the game thread ----
 * WritePrivateProfileString rewrites the whole r1-mod.ini each call. Settings that follow a dvar (r1_draw*, cgaz,
 * collision, third person, the menu scene camera) were saved on the game thread on every change, so dragging a DevGui
 * slider wrote the file once a frame. ini_save() only notes the value; a thread writes a key once its value has been
 * unchanged for INI_SETTLE_MS, and whatever is still waiting is written when the process exits normally. */
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"

#define INI_SLOTS 64
#define INI_SETTLE_MS 500
static struct {
    char key[64];
    char value[512];
    int remove;  /* value NULL: the key is deleted */
    int pending;
    DWORD changed;
} g_ini[INI_SLOTS];
static SRWLOCK g_ini_lock = SRWLOCK_INIT;
static volatile LONG g_ini_started;

static void ini_file(char *path)
{
    _snprintf(path, MAX_PATH, "%sr1-mod.ini", g_dir);
    path[MAX_PATH - 1] = 0;
}

/* writes the keys that settled (all of them with force); the file is written outside the lock */
static void ini_write_settled(int force, int nonblock)
{
    char path[MAX_PATH], key[64], value[512];
    int i, rm;
    ini_file(path);
    for (i = 0; i < INI_SLOTS; i++) {
        int go = 0;
        if (nonblock) {
            if (!TryAcquireSRWLockExclusive(&g_ini_lock))
                return;
        } else {
            AcquireSRWLockExclusive(&g_ini_lock);
        }
        if (g_ini[i].pending && (force || GetTickCount() - g_ini[i].changed >= INI_SETTLE_MS)) {
            memcpy(key, g_ini[i].key, sizeof key);
            memcpy(value, g_ini[i].value, sizeof value);
            rm = g_ini[i].remove;
            g_ini[i].pending = 0;
            go = 1;
        }
        ReleaseSRWLockExclusive(&g_ini_lock);
        if (go)
            WritePrivateProfileStringA("r1-mod", key, rm ? NULL : value, path);
    }
}

static DWORD WINAPI ini_thread(LPVOID unused)
{
    (void)unused;
    for (;;) {
        Sleep(100);
        ini_write_settled(0, 0);
    }
}

void ini_save_flush(void)
{
    ini_write_settled(1, 1);
}

static void ini_start(void)
{
    if (InterlockedCompareExchange(&g_ini_started, 1, 0) == 0) {
        HANDLE th;
        atexit(ini_save_flush);
        th = CreateThread(NULL, 0, ini_thread, NULL, 0, NULL);
        if (th)
            CloseHandle(th);
    }
}

/* [r1-mod] key = value in r1-mod.ini, written once the value has settled; value NULL deletes the key */
void ini_save(const char *key, const char *value)
{
    int i, slot = -1, full = 0;
    if (!key || !*key)
        return;
    ini_start();
    AcquireSRWLockExclusive(&g_ini_lock);
    for (i = 0; i < INI_SLOTS; i++) {
        if (g_ini[i].key[0] && !strcmp(g_ini[i].key, key)) {
            slot = i;
            break;
        }
        if (slot < 0 && !g_ini[i].key[0])
            slot = i;
    }
    if (slot < 0) {
        full = 1;
    } else {
        strncpy(g_ini[slot].key, key, sizeof g_ini[slot].key - 1);
        strncpy(g_ini[slot].value, value ? value : "", sizeof g_ini[slot].value - 1);
        g_ini[slot].value[sizeof g_ini[slot].value - 1] = 0;
        g_ini[slot].remove = value == NULL;
        g_ini[slot].pending = 1;
        g_ini[slot].changed = GetTickCount();
    }
    ReleaseSRWLockExclusive(&g_ini_lock);
    if (full) {
        /* more different keys than slots at once: write this one now, as before */
        char path[MAX_PATH];
        ini_file(path);
        WritePrivateProfileStringA("r1-mod", key, value, path);
    }
}
