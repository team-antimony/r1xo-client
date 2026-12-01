/* r1-mod launcher - starts the CoD Online 3.3.3.3 QA client with everything it needs to reach the lobby.
 *
 * 1. Reads r1-mod.ini next to the exe (written with defaults on first run).
 * 2. Makes sure the game folder's dwauth.ini / stun.ini point at the local backend (originals kept as .orig).
 * 3. Starts the local Demonware backend (backend_dir, by default the repository's backend\ folder found above the
 *    exe; local_auth.server) and waits for its auth (443) and lobby (3074) ports. A backend of ours that is already
 *    running is stopped first, so every launch runs the current backend code; if anything else holds the auth
 *    port the launch stops (check_running_backend).
 * 4. Starts the client with the QA launch arguments (-q 0 -src=tgp -game_id 29 -zone_id 83886082, without
 *    which WinMain exits with WIN_NO_TCLS) plus +set dw_username <name>. With skip_intro=1 in r1-mod.ini or
 *    --skip-intro (--intro overrides the ini) the game gets R1MOD_SKIP_INTRO=1 in its environment, and
 *    r1-mod.dll skips the start-up logo videos.
 * 5. Injects r1-mod.dll before the game's own code runs: the entry point is held on a `jmp $` while the loader
 *    finishes, LoadLibraryA runs in a remote thread (DllMain installs the loopback STUN/connect redirects, which
 *    must precede Demonware start-up), then the entry bytes are restored. r1-mod.dll then skips the onboarding
 *    screen whose matchmaking search otherwise ends in "server busy", applies playerdata, stats and the name.
 *
 * Started with no arguments from Explorer, Steam or Proton (no console of its own to share) it opens the launcher
 * window (gui.c) for settings and profiles; any launch option, or a start from a terminal, launches straight from
 * the command line as before. --help lists the options.
 */
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <iphlpapi.h>
#include <tlhelp32.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "version.h"
#include "inject.h"
#include "cfgpath.h"
#include "launcher.h"
#pragma comment(lib, "iphlpapi.lib")
#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")

char g_dir[MAX_PATH], g_ini[MAX_PATH];
void (*g_say_sink)(const char *text);

void say(const char *fmt, ...)
{
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf(buf, sizeof buf - 1, fmt, ap);
    va_end(ap);
    buf[sizeof buf - 1] = 0;
    if (g_say_sink) {
        g_say_sink(buf);
    } else {
        fputs(buf, stdout);
        fflush(stdout);
    }
}

void cfg(const char *key, const char *def, char *out, DWORD n)
{
    GetPrivateProfileStringA(SECTION, key, def, out, n, g_ini);
}

int wine_version(char *out, size_t n)
{
    typedef const char *(__cdecl * get_fn)(void);
    get_fn get = (get_fn)GetProcAddress(GetModuleHandleA("ntdll.dll"), "wine_get_version");
    if (!get)
        return 0;
    _snprintf(out, n, "%s", get());
    out[n - 1] = 0;
    return 1;
}

void write_default_ini(void)
{
    static const char text[] =
        "; r1-mod launcher settings\r\n"
        "[r1-mod]\r\n"
        "; paths below may be relative: they are relative to this file's folder\r\n"
        "; player name (dw_username and the name dvar; dw_username keeps 15 characters)\r\n"
        "name=player\r\n"
        "; your unpacked QA 3.3.3.3 game folder\r\n"
        "game_dir=\r\n"
        "game_exe=codoMP_client_shipRetail_loosefs_v2.exe\r\n"
        "; 1 = the room starts the match by itself 10 s after matchmaking; 0 = it waits for Ready\r\n"
        "auto_start=0\r\n"
        "; 1 = skip the publisher and CoD Online logo videos at start-up (--skip-intro / --intro override it)\r\n"
        "skip_intro=1\r\n"
        "; extra client arguments, e.g. +set r_fullscreen 0\r\n"
        "extra_args=\r\n"
        "; local Demonware backend (empty: the repository's backend\\ folder); {name} is replaced by the player name\r\n"
        "backend_dir=\r\n"
        "backend_cmd=uv run --with cryptography python -m local_auth.server --player {name} --lobby-port 3074 "
        "--stun-port 8000\r\n"
        "; 0 = never start the backend (start it yourself)\r\n"
        "start_backend=1\r\n"
        "; 1 = your own r1_english.txt (next to r1-mod.dll or in the client mod) replaces the game's Chinese text;\r\n"
        "; 0 = the game's own text. r1-mod ships no game text. In game: cx_loc on / off\r\n"
        "english=1\r\n"
        "; 1 = the game loads copies of r1-mod.dll / r1-iips.dll from %LOCALAPPDATA%\\r1-mod\\run\\ (nothing is put in\r\n"
        "; the game folder, and a rebuild is not blocked by a running game); 0 = load the DLLs next to r1-mod.exe\r\n"
        "stage_dll=1\r\n"
        "\r\n"
        "; --- CoD Online 3.19.26.22 (build 1649370) ---\r\n"
        "; build=319 launches the 3.19 client; build=qa launches QA 3.3.3.3 (--319 / --qa override this)\r\n"
        "build=319\r\n"
        "; your clean retail 3.19.26.22 install folder; it becomes the working dir so Base.dll/zones/cacert resolve\r\n"
        "game_dir_319=\r\n"
        "; the retail 3.19 client executable inside game_dir_319 (or an absolute path)\r\n"
        "game_exe_319=codoMP_client_shipRetail.exe\r\n"
        "; 1 = boot the stock packed retail exe directly (r1-mod.dll neuters TerSafe/ACE in-process after unpack)\r\n"
        "runtime_unpack_319=1\r\n"
        "; extra 3.19 client arguments\r\n"
        "extra_args_319=\r\n"
        "; where a custom game room's start sends you. auto = a server of your own started for each match (the\r\n"
        "; private_server launcher, port custom_game_port) and stopped when nobody is on it, like an IW4x private\r\n"
        "; match; ip:port = a dedicated server you run yourself (e.g. 127.0.0.1:28962); none = only startgame.trigger\r\n"
        "game_server_319=auto\r\n"
        "; game_server_319=auto: the custom game server's UDP port, and how long it stays up with nobody on it (s)\r\n"
        "custom_game_port=28971\r\n"
        "custom_game_idle=300\r\n"
        "; where a Zombies room (gametype zm) goes instead (ip:port of a codoMP_319 set up for zm); empty = game_server_319\r\n"
        "zm_game_server_319=\r\n"
        "; the backend for the 3.19 client (auth 8443, lobby 3075, discovery 3074, STUN 8000); empty = the default\r\n"
        "backend_cmd_319=\r\n"
        "; 1 = the 3.19 client runs without administrator rights: r1-iips.dll gives Tencent's IIPS file system\r\n"
        "; session-local names and starts IIPSHostApp.exe unelevated (it does nothing in an elevated run)\r\n"
        "iips_noadmin_319=1\r\n"
        "; 1 = hide the 3.19 menu buttons that have no backend yet (supply drops, crafting, theater, esports)\r\n"
        "ui_hide_unsupported=1\r\n"
        "; 3.19 menu theme: 0 CODO, 1 ESport, 2 SDP, 3 Dystopic, 4 Battle City, 5 Space Station; empty = the game's\r\n"
        "ui_theme=\r\n";
    FILE *f;
    if (GetFileAttributesA(g_ini) != INVALID_FILE_ATTRIBUTES)
        return;
    f = fopen(g_ini, "wb");
    if (f) {
        fwrite(text, 1, sizeof text - 1, f);
        fclose(f);
        say("wrote default %s\n", g_ini);
    }
}

/* text without carriage returns and trailing whitespace, for comparing line-ending variants */
static size_t normalize(char *dst, size_t cap, const char *src, size_t n)
{
    size_t i, w = 0;
    for (i = 0; i < n && w + 1 < cap; i++)
        if (src[i] != '\r')
            dst[w++] = src[i];
    while (w && (dst[w - 1] == '\n' || dst[w - 1] == ' '))
        w--;
    dst[w] = 0;
    return w;
}

/* Replace path's content with want unless it already matches (ignoring line endings and trailing
 * whitespace); the first replaced original is kept as <path>.orig */
static int ensure_file(const char *path, const char *want)
{
    char raw[1024], have[1024], norm_want[1024], orig[MAX_PATH];
    size_t n = 0, w;
    int existed = 0;
    FILE *f = fopen(path, "rb");
    if (f) {
        existed = 1;
        n = fread(raw, 1, sizeof raw - 1, f);
        fclose(f);
    }
    n = normalize(have, sizeof have, raw, n);
    w = normalize(norm_want, sizeof norm_want, want, strlen(want));
    if (n == w && memcmp(have, norm_want, w) == 0)
        return 1;
    _snprintf(orig, sizeof orig, "%s.orig", path);
    if (existed && GetFileAttributesA(orig) == INVALID_FILE_ATTRIBUTES)
        CopyFileA(path, orig, TRUE);
    f = fopen(path, "wb");
    if (!f)
        return 0;
    fwrite(want, 1, strlen(want), f);
    fclose(f);
    say("updated %s\n", path);
    return 1;
}

static unsigned char *slurp_file(const char *path, size_t *out_len)
{
    FILE *f = fopen(path, "rb");
    long sz;
    unsigned char *buf;
    *out_len = 0;
    if (!f)
        return NULL;
    if (fseek(f, 0, SEEK_END) != 0 || (sz = ftell(f)) < 0 || sz > 16 * 1024 * 1024 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    buf = (unsigned char *)malloc((size_t)sz + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    if (sz > 0 && fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        free(buf);
        fclose(f);
        return NULL;
    }
    fclose(f);
    buf[sz] = 0;
    *out_len = (size_t)sz;
    return buf;
}

/* Decode PEM base64 body into raw DER to check whether a trailing certificate is already codol-local-ca. */
static int pem_block_has_local_ca(const char *begin, size_t len)
{
    unsigned char der[4096];
    size_t di = 0, i;
    unsigned acc = 0;
    int bits = 0;
    const char *nl = (const char *)memchr(begin, '\n', len);
    if (!nl)
        return 0;
    for (i = (size_t)(nl - begin) + 1; i < len && di < sizeof der; i++) {
        unsigned char c = (unsigned char)begin[i];
        int v = -1;
        if (c == '-')
            break;
        if (c >= 'A' && c <= 'Z')
            v = c - 'A';
        else if (c >= 'a' && c <= 'z')
            v = c - 'a' + 26;
        else if (c >= '0' && c <= '9')
            v = c - '0' + 52;
        else if (c == '+')
            v = 62;
        else if (c == '/')
            v = 63;
        if (v >= 0) {
            acc = (acc << 6) | (unsigned)v;
            bits += 6;
            if (bits >= 8) {
                bits -= 8;
                der[di++] = (unsigned char)((acc >> bits) & 0xff);
            }
        }
    }
    for (i = 0; i + 14 <= di; i++)
        if (memcmp(der + i, "codol-local-ca", 14) == 0)
            return 1;
    return 0;
}

/* Strip any trailing codol-local-ca PEM blocks from a cacert.pem buffer so cacert.pem.orig holds only stock CAs. */
static size_t strip_local_ca_tail(const unsigned char *buf, size_t len)
{
    static const char marker[] = "-----BEGIN CERTIFICATE-----";
    size_t mlen = sizeof marker - 1;
    while (len >= mlen) {
        size_t pos = len - mlen;
        int found = 0;
        for (;; pos--) {
            if (memcmp(buf + pos, marker, mlen) == 0) {
                found = 1;
                break;
            }
            if (pos == 0)
                break;
        }
        if (!found || !pem_block_has_local_ca((const char *)(buf + pos), len - pos))
            break;
        len = pos;
        while (len > 0 && (buf[len - 1] == '\r' || buf[len - 1] == '\n' || buf[len - 1] == ' '))
            len--;
    }
    return len;
}

/* The 3.19 client's endpoints: auth 8443 and lobby 3075 (its dwauth.ini), address discovery on UDP 3074 (a default
 * built into the client), STUN 8000 (stun.ini); its own certificate (build\pki319, trusted through the 3.19
 * folder's cacert.pem) and profile database. The master (UDP 20810) runs too: the server browser reads it. */
#define BACKEND_CMD_QA "uv run --with cryptography python -m local_auth.server --player {name} --lobby-port 3074 " \
    "--stun-port 8000"
#define BACKEND_CMD_319 "uv run --with cryptography python -m local_auth.server --player {name} --port 8443 " \
    "--lobby-port 3075 --discovery-port 3074 --stun-port 8000 --game-server {game_server} " \
    "--certificate ../build/pki319/pki/server.pem --database ../build/profiles319.sqlite3"

static int find_ca_pem_319(const char *bdir, char *out, size_t out_sz)
{
    char tmpl[512], cert[MAX_PATH], base[MAX_PATH], *p, *slash;
    const char *flag;
    int i;
    cfg("backend_cmd_319", BACKEND_CMD_319, tmpl, sizeof tmpl);
    if (!tmpl[0])
        _snprintf(tmpl, sizeof tmpl, "%s", BACKEND_CMD_319);
    flag = strstr(tmpl, "--certificate");
    if (flag) {
        p = (char *)(flag + strlen("--certificate"));
        while (*p == ' ' || *p == '=')
            p++;
        if (*p == '"') {
            char *end = strchr(++p, '"');
            size_t cl = end ? (size_t)(end - p) : 0;
            if (cl > 0 && cl < sizeof cert) {
                memcpy(cert, p, cl);
                cert[cl] = 0;
            } else
                cert[0] = 0;
        } else {
            size_t cl = strcspn(p, " \t\r\n");
            if (cl > 0 && cl < sizeof cert) {
                memcpy(cert, p, cl);
                cert[cl] = 0;
            } else
                cert[0] = 0;
        }
        for (p = cert; *p; p++)
            if (*p == '/')
                *p = '\\';
        if (cert[0]) {
            _snprintf(base, sizeof base, "%s%s", bdir && bdir[0] ? bdir : g_dir,
                      bdir && bdir[0] && bdir[strlen(bdir) - 1] != '\\' ? "\\" : "");
            cfgpath_resolve(base, cert, sizeof cert);
            slash = strrchr(cert, '\\');
            if (slash) {
                slash[1] = 0;
                _snprintf(out, out_sz, "%sca.pem", cert);
                out[out_sz - 1] = 0;
                if (GetFileAttributesA(out) != INVALID_FILE_ATTRIBUTES)
                    return 1;
            }
        }
    }
    for (i = 0; i < 3; i++) {
        if (i == 0 && bdir && bdir[0])
            _snprintf(cert, sizeof cert, "%s\\..\\build\\pki319\\pki\\ca.pem", bdir);
        else if (i == 1)
            _snprintf(cert, sizeof cert, "%s..\\build\\pki319\\pki\\ca.pem", g_dir);
        else if (bdir && bdir[0])
            _snprintf(cert, sizeof cert, "%s\\pki\\ca.pem", bdir);
        else
            continue;
        cert[sizeof cert - 1] = 0;
        if (GetFileAttributesA(cert) != INVALID_FILE_ATTRIBUTES) {
            _snprintf(out, out_sz, "%s", cert);
            out[out_sz - 1] = 0;
            return 1;
        }
    }
    return 0;
}

/* Make sure <game_dir>\cacert.pem trusts the 3.19 backend's local CA, backing up stock cacert.pem to cacert.pem.orig
 * on first launch so a completely untouched retail 3.19.26.22 folder works out of the box. */
static int ensure_cacert_319(const char *game_dir, const char *bdir)
{
    char ca_path[MAX_PATH], cacert[MAX_PATH], orig[MAX_PATH];
    unsigned char *ca_buf = NULL, *stock_buf = NULL, *cur_buf = NULL, *want = NULL;
    size_t ca_len = 0, stock_len = 0, cur_len = 0, trim_len, want_len;
    FILE *f;
    int ok = 0;

    if (!find_ca_pem_319(bdir, ca_path, sizeof ca_path)) {
        say("319: local CA (ca.pem) not found; HTTPS login on 8443 will fail if cacert.pem lacks it\n");
        return 0;
    }
    ca_buf = slurp_file(ca_path, &ca_len);
    if (!ca_buf || !ca_len) {
        free(ca_buf);
        return 0;
    }
    _snprintf(cacert, sizeof cacert, "%s\\cacert.pem", game_dir);
    _snprintf(orig, sizeof orig, "%s\\cacert.pem.orig", game_dir);

    if (GetFileAttributesA(orig) == INVALID_FILE_ATTRIBUTES) {
        cur_buf = slurp_file(cacert, &cur_len);
        if (!cur_buf) {
            say("319: missing %s in game folder\n", cacert);
            free(ca_buf);
            return 0;
        }
        trim_len = strip_local_ca_tail(cur_buf, cur_len);
        f = fopen(orig, "wb");
        if (f) {
            if (trim_len > 0)
                fwrite(cur_buf, 1, trim_len, f);
            fwrite("\r\n", 1, 2, f);
            fclose(f);
            say("saved stock %s\n", orig);
        }
        free(cur_buf);
        cur_buf = NULL;
    }

    stock_buf = slurp_file(orig, &stock_len);
    if (!stock_buf)
        stock_buf = slurp_file(cacert, &stock_len);
    if (!stock_buf) {
        free(ca_buf);
        return 0;
    }
    trim_len = strip_local_ca_tail(stock_buf, stock_len);
    while (trim_len > 0 && (stock_buf[trim_len - 1] == '\r' || stock_buf[trim_len - 1] == '\n'))
        trim_len--;

    want_len = trim_len + 2 + ca_len;
    want = (unsigned char *)malloc(want_len);
    if (!want)
        goto done;
    if (trim_len > 0)
        memcpy(want, stock_buf, trim_len);
    want[trim_len] = '\n';
    want[trim_len + 1] = '\n';
    memcpy(want + trim_len + 2, ca_buf, ca_len);

    cur_buf = slurp_file(cacert, &cur_len);
    if (cur_buf && cur_len == want_len && memcmp(cur_buf, want, want_len) == 0) {
        ok = 1;
        goto done;
    }
    f = fopen(cacert, "wb");
    if (!f) {
        say("319: could not write %s (is the game folder read-only or under Program Files?)\n", cacert);
        goto done;
    }
    ok = fwrite(want, 1, want_len, f) == want_len;
    fclose(f);
    if (ok)
        say("updated %s (trusted local CA)\n", cacert);
done:
    free(ca_buf);
    free(stock_buf);
    free(cur_buf);
    free(want);
    return ok;
}

static int port_open(unsigned short port)
{
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    struct sockaddr_in a;
    int ok;
    if (s == INVALID_SOCKET)
        return 0;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ok = connect(s, (struct sockaddr *)&a, sizeof a) == 0;
    closesocket(s);
    return ok;
}

static void replace_all(char *dst, size_t n, const char *src, const char *key, const char *val)
{
    size_t kl = strlen(key), used = 0;
    while (*src && used + 1 < n) {
        if (!strncmp(src, key, kl)) {
            size_t vl = strlen(val);
            if (used + vl >= n)
                break;
            memcpy(dst + used, val, vl);
            used += vl;
            src += kl;
        } else {
            dst[used++] = *src++;
        }
    }
    dst[used] = 0;
}

/* backend_dir, or the repository's backend\ folder: the first backend\local_auth\server.py in the exe's folder or
 * up to six folders above it (the exe is built into build\bin\Win32\<config>\) */
static int backend_dir(char *out, DWORD n)
{
    char base[MAX_PATH], probe[MAX_PATH], *slash;
    int up;
    cfg("backend_dir", "", out, n);
    cfgpath_resolve(g_dir, out, n);
    if (out[0])
        return 1;
    strncpy(base, g_dir, sizeof base - 1);
    base[sizeof base - 1] = 0;
    for (up = 0; up <= 6; up++) {
        _snprintf(probe, sizeof probe, "%sbackend\\local_auth\\server.py", base);
        if (GetFileAttributesA(probe) != INVALID_FILE_ATTRIBUTES) {
            _snprintf(out, n, "%sbackend", base);
            return 1;
        }
        base[strlen(base) - 1] = 0; /* drop the trailing backslash, then the last folder */
        slash = strrchr(base, '\\');
        if (!slash)
            break;
        slash[1] = 0;
    }
    return 0;
}

/* pid of the process listening on TCP port (loopback or any address), 0 if none */
static DWORD port_owner(unsigned short port)
{
    DWORD size = 0, pid = 0, i;
    MIB_TCPTABLE_OWNER_PID *table;
    GetExtendedTcpTable(NULL, &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0);
    table = (MIB_TCPTABLE_OWNER_PID *)malloc(size);
    if (!table)
        return 0;
    if (GetExtendedTcpTable(table, &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0) == NO_ERROR) {
        for (i = 0; i < table->dwNumEntries; i++) {
            MIB_TCPROW_OWNER_PID *row = &table->table[i];
            if (ntohs((unsigned short)row->dwLocalPort) == port &&
                (row->dwLocalAddr == htonl(INADDR_LOOPBACK) || row->dwLocalAddr == INADDR_ANY)) {
                pid = row->dwOwningPid;
                break;
            }
        }
    }
    free(table);
    return pid;
}

static int process_name(DWORD pid, char *out, size_t n)
{
    PROCESSENTRY32 pe;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    int found = 0;
    _snprintf(out, n, "unknown");
    if (snap == INVALID_HANDLE_VALUE)
        return 0;
    pe.dwSize = sizeof pe;
    if (Process32First(snap, &pe)) {
        do {
            if (pe.th32ProcessID == pid) {
                _snprintf(out, n, "%s", pe.szExeFile);
                found = 1;
                break;
            }
        } while (Process32Next(snap, &pe));
    }
    CloseHandle(snap);
    return found;
}

/* backend\state\backend_<auth port>.pid, written by local_auth.server: "<pid> <start unix seconds>" */
static int read_pid_record(const char *dir, unsigned short auth_port, DWORD *pid, long long *started)
{
    char path[MAX_PATH];
    unsigned long p = 0;
    long long s = 0;
    FILE *f;
    _snprintf(path, sizeof path, "%s\\state\\backend_%u.pid", dir, auth_port);
    f = fopen(path, "r");
    if (!f)
        return 0;
    if (fscanf(f, "%lu %lld", &p, &s) != 2) {
        fclose(f);
        return 0;
    }
    fclose(f);
    *pid = p;
    *started = s;
    return 1;
}

static int stop_backend(DWORD pid, unsigned short auth_port)
{
    HANDLE h = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid);
    int i;
    if (!h || !TerminateProcess(h, 0)) {
        say("backend: could not stop pid %lu (error %lu); close it yourself\n", pid, GetLastError());
        if (h)
            CloseHandle(h);
        return 0;
    }
    WaitForSingleObject(h, 10000);
    CloseHandle(h);
    for (i = 0; i < 40 && port_open(auth_port); i++)
        Sleep(250);
    return !port_open(auth_port);
}

/* Every launch gets a fresh r1-mod backend, so the client always runs against the current backend code. Whatever
 * holds the auth port: r1-mod's backend (its pid record names the port's owner) is stopped; a python.exe with no
 * record is an r1-mod backend from before the records and is stopped too; anything else is left alone and the
 * launch stops. Returns 0 = port free (start one), -1 = do not launch. */
static int check_running_backend(const char *dir, unsigned short auth_port)
{
    DWORD owner = port_owner(auth_port), rec_pid = 0;
    long long started = 0;
    char exe[MAX_PATH];
    if (!owner)
        return port_open(auth_port) ? -1 : 0;
    process_name(owner, exe, sizeof exe);
    if (dir && read_pid_record(dir, auth_port, &rec_pid, &started) && rec_pid == owner) {
        say("backend: stopping the running r1-mod backend (pid %lu) to start a fresh one\n", owner);
    } else if (!_stricmp(exe, "python.exe")) {
        say("backend: stopping an r1-mod backend without a pid record (pid %lu, an older version)\n", owner);
    } else {
        say("backend: 127.0.0.1:%u is held by %s (pid %lu), not r1-mod's backend; close it and launch again\n",
               auth_port, exe, owner);
        return -1;
    }
    return stop_backend(owner, auth_port) ? 0 : -1;
}

/* The 3.3.3.3 backend (auth 443, lobby 3074) and the 3.19 one (auth 8443, lobby 3075, discovery UDP 3074) both bind
 * STUN on UDP 8000, so only one can run. check_running_backend only looks at the port of the backend about to start,
 * so the other client's backend kept running after a switch and the new one died on bind ("exited early"). This stops
 * the other one, but only when its pid record names the port's owner: a python.exe or anything else on that port is
 * not touched, since the other port is none of this launch's business. */
static void stop_other_backend(const char *dir, unsigned short other_auth_port)
{
    DWORD owner = port_owner(other_auth_port), rec_pid = 0;
    long long started = 0;
    if (!owner || !dir || !read_pid_record(dir, other_auth_port, &rec_pid, &started) || rec_pid != owner)
        return;
    say("backend: stopping the other client's r1-mod backend (127.0.0.1:%u, pid %lu); both use STUN on UDP 8000\n",
        other_auth_port, owner);
    stop_backend(owner, other_auth_port);
}

/* [launcher] account= in r1-mod.ini: the key the backend keeps this player's user id (the game's xuid) under, so
 * stats and classes, stored by that id on servers and in the backend, survive a change of name. Made once per
 * profile (16 random hex digits); the backend gets it as R1MOD_ACCOUNT, which works with a custom backend_cmd too.
 * account_from= is the player name the profile had when the key was made, before anything could change it: on its
 * first use the backend hands the key the profile that name already had (R1MOD_ADOPT_NAME), so nothing is lost
 * even when the name was changed before the first launch. Empty = adopt nothing (a new launcher profile). */
static int read_account(char *account, size_t n)
{
    int i;
    GetPrivateProfileStringA(LAUNCHER_SECTION, "account", "", account, (DWORD)n, g_ini);
    for (i = 0; account[i]; i++)
        if (!strchr("0123456789abcdefABCDEF", account[i]))
            return 0;
    return i > 0 && i <= 64;
}

int account_ensure(int adopt_current_name)
{
    char account[80], name[64] = "";
    unsigned char raw[8];
    int i;
    if (read_account(account, sizeof account))
        return 1;
    if (BCryptGenRandom(NULL, raw, sizeof raw, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
        say("account: no random source; the backend keys this player by name\n");
        return 0;
    }
    for (i = 0; i < (int)sizeof raw; i++)
        _snprintf(account + 2 * i, 3, "%02x", raw[i]);
    if (adopt_current_name)
        cfg("name", "player", name, sizeof name);
    WritePrivateProfileStringA(LAUNCHER_SECTION, "account", account, g_ini);
    WritePrivateProfileStringA(LAUNCHER_SECTION, "account_from", name, g_ini);
    profile_save();
    say("account: new account key %s for this profile%s%s%s\n", account, name[0] ? " (keeps the progress of \"" : "",
        name, name[0] ? "\")" : "");
    return 1;
}

static void set_account_env(void)
{
    char account[80], from[64];
    if (!read_account(account, sizeof account) && !account_ensure(1)) {
        SetEnvironmentVariableA("R1MOD_ACCOUNT", NULL);
        SetEnvironmentVariableA("R1MOD_ADOPT_NAME", NULL);
        return;
    }
    read_account(account, sizeof account);
    GetPrivateProfileStringA(LAUNCHER_SECTION, "account_from", "", from, sizeof from, g_ini);
    SetEnvironmentVariableA("R1MOD_ACCOUNT", account);
    /* set even when empty: an empty value tells the backend not to adopt by the current name */
    SetEnvironmentVariableA("R1MOD_ADOPT_NAME", from);
}

/* appends " --<opt> <value>" (quoted when it holds a space) when it fits */
static void add_arg(char *cmd, size_t n, const char *opt, const char *value)
{
    char arg[MAX_PATH + 64];
    if (!value || !value[0] || strchr(value, '"'))
        return;
    _snprintf(arg, sizeof arg, strchr(value, ' ') ? " %s \"%s\"" : " %s %s", opt, value);
    arg[sizeof arg - 1] = 0;
    if (strlen(cmd) + strlen(arg) < n)
        strcat(cmd, arg);
}

/* game_server_319=auto: custom game rooms get a server of their own, started by the backend for each match and
 * stopped when nobody is on it (backend custom_server.py). It uses the same launcher as the client's devmap / host
 * (private_server=, else the backend's own fallbacks), listens on private_bind, on custom_game_port. */
static void add_custom_game_args(char *cmd, size_t n)
{
    char value[MAX_PATH];
    cfg("private_server", "", value, sizeof value);
    cfgpath_resolve(g_dir, value, sizeof value);
    if (value[0] && GetFileAttributesA(value) != INVALID_FILE_ATTRIBUTES)
        add_arg(cmd, n, "--custom-game-launcher", value);
    cfg("game_dir_319", "", value, sizeof value);
    cfgpath_resolve(g_dir, value, sizeof value);
    add_arg(cmd, n, "--custom-game-dir", value);
    cfg("custom_game_port", "", value, sizeof value);
    if (value[0] && strspn(value, "0123456789") == strlen(value) && atoi(value) > 1024 && atoi(value) < 65536)
        add_arg(cmd, n, "--custom-game-port", value);
    cfg("custom_game_idle", "", value, sizeof value);
    if (value[0] && strspn(value, "0123456789") == strlen(value) && atoi(value) >= 30)
        add_arg(cmd, n, "--custom-game-idle", value);
    cfg("private_bind", "", value, sizeof value);
    if (value[0] && strspn(value, "0123456789.") == strlen(value))
        add_arg(cmd, n, "--custom-game-bind", value);
    cfg("atlas", "", value, sizeof value);
    cfgpath_resolve(g_dir, value, sizeof value);
    if (value[0] && GetFileAttributesA(value) != INVALID_FILE_ATTRIBUTES)
        add_arg(cmd, n, "--atlas", value);
}

/* auth_port / lobby_port: what the build's client dials (QA 443 / 3074, 3.19 8443 / 3075); cmd_key names the
 * r1-mod.ini command line, cmd_default is used when it is not set. Returns 1 when r1-mod's backend is up, 0 when it
 * could not be started, -1 when something else holds its port (the launch must stop). */
static int start_backend(const char *name, unsigned short auth_port, unsigned short lobby_port,
                         unsigned short other_auth_port, const char *cmd_key, const char *cmd_default)
{
    char dir[MAX_PATH], tmpl[512], cmd[1024], line[1200], log[MAX_PATH];
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    SECURITY_ATTRIBUTES sa = {sizeof sa, NULL, TRUE};
    HANDLE out, in;
    int i, have_dir, state;
    /* start_backend=0: someone else runs the backend (by hand, or natively on Linux next to Wine / Proton, where
     * the port's owner is not a Windows process at all), so whatever answers is left alone */
    if (!GetPrivateProfileIntA(SECTION, "start_backend", 1, g_ini)) {
        if (port_open(auth_port) && port_open(lobby_port)) {
            say("backend: start_backend=0, using the one answering on 127.0.0.1:%u / %u\n", auth_port, lobby_port);
            return 1;
        }
        say("backend: start_backend=0 and nothing answers on 127.0.0.1:%u / %u; start it yourself\n", auth_port,
            lobby_port);
        return 0;
    }
    set_account_env();
    have_dir = backend_dir(dir, sizeof dir);
    state = check_running_backend(have_dir ? dir : NULL, auth_port);
    if (state != 0)
        return state;
    stop_other_backend(have_dir ? dir : NULL, other_auth_port);
    if (!have_dir) {
        say("backend: no backend\\ folder found above %s; set backend_dir in r1-mod.ini\n", g_dir);
        return 0;
    }
    cfg(cmd_key, cmd_default, tmpl, sizeof tmpl);
    if (!tmpl[0]) /* "backend_cmd_319=" with nothing after it */
        _snprintf(tmpl, sizeof tmpl, "%s", cmd_default);
    {
        /* the line runs through cmd.exe, which eats ^ (the colour-code prefix, e.g. ^:yuzu for a rainbow name) and
         * reads & | < > ( ) as its own: each gets a ^ in front so the backend sees the name as written */
        char quoted[160];
        size_t q = 0;
        const char *p;
        for (p = name; *p && q + 2 < sizeof quoted; p++) {
            if (strchr("^&|<>()", *p))
                quoted[q++] = '^';
            quoted[q++] = *p;
        }
        quoted[q] = 0;
        replace_all(cmd, sizeof cmd, tmpl, "{name}", quoted);
    }
    {
        /* the server a room is sent to when its host starts the match (r1-mod.ini game_server_319, "ip:port").
         * "none" leaves only startgame.trigger, which was lost whenever it was read before the room existed. */
        char game_server[64], expanded[1024];
        cfg("game_server_319", "auto", game_server, sizeof game_server);
        if (!game_server[0]) _snprintf(game_server, sizeof game_server, "auto");
        replace_all(expanded, sizeof expanded, cmd, "{game_server}", game_server);
        _snprintf(cmd, sizeof cmd, "%s", expanded);
        if (!_stricmp(game_server, "auto") && strstr(cmd, "--game-server auto"))
            add_custom_game_args(cmd, sizeof cmd);
    }
    {
        /* r1-mod.ini zm_game_server_319 ("ip:port"): the codoMP_319 set up for Zombies; rooms on gametype zm go
         * there (backend --zm-game-server). Only for the 3.19 backend command, the one that takes --game-server. */
        char zm_server[64];
        cfg("zm_game_server_319", "", zm_server, sizeof zm_server);
        if (zm_server[0] && strstr(cmd, "--game-server") && strlen(cmd) + strlen(zm_server) + 20 < sizeof cmd &&
            strspn(zm_server, "0123456789.:abcdefghijklmnopqrstuvwxyz-") == strlen(zm_server)) {
            strcat(cmd, " --zm-game-server ");
            strcat(cmd, zm_server);
        }
    }
    {
        /* r1-mod.ini shared_game_server_319=1: game_server_319 is shared with other players, so a room start never
         * changes its map (backend --shared-game-server); a room for another map then gets no server. Default 0: the
         * server is this player's own and a room start loads the room's map on it, as before. */
        char shared[8];
        cfg("shared_game_server_319", "0", shared, sizeof shared);
        if (atoi(shared) == 1 && strstr(cmd, "--game-server") && strlen(cmd) + 25 < sizeof cmd)
            strcat(cmd, " --shared-game-server");
    }
    {
        /* r1-mod.ini backend_port: the control channel the game sends its joins and devmap starts to (backend
         * control.py, default 20812). Only for the 3.19 backend command, and only when it is not the default. */
        char port[16], arg[40];
        cfg("backend_port", "", port, sizeof port);
        if (port[0] && strspn(port, "0123456789") == strlen(port) && atoi(port) > 1024 && atoi(port) < 65536 &&
            atoi(port) != 20812 && strstr(cmd, "--game-server") && strlen(cmd) + 30 < sizeof cmd) {
            _snprintf(arg, sizeof arg, " --control-port %d", atoi(port));
            strcat(cmd, arg);
        }
    }
    _snprintf(line, sizeof line, "cmd.exe /c %s", cmd);
    _snprintf(log, sizeof log, "%sbackend.log", g_dir);
    out = CreateFileA(log, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_ALWAYS,
                      FILE_ATTRIBUTE_NORMAL, NULL);
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = si.hStdError = out;
    /* NUL, not our own stdin: started from the window the launcher has no console, and an invalid stdin handle
     * makes uv fail with "Failed to spawn: python ... The handle is invalid" */
    in = CreateFileA("NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);
    si.hStdInput = in;
    say("backend: starting in %s: %s\n", dir, cmd);
    if (!CreateProcessA(NULL, line, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, dir, &si, &pi)) {
        say("backend: start failed (error %lu)\n", GetLastError());
        if (out != INVALID_HANDLE_VALUE)
            CloseHandle(out);
        if (in != INVALID_HANDLE_VALUE)
            CloseHandle(in);
        return 0;
    }
    CloseHandle(pi.hThread);
    if (out != INVALID_HANDLE_VALUE)
        CloseHandle(out);
    if (in != INVALID_HANDLE_VALUE)
        CloseHandle(in);
    for (i = 0; i < 60; i++) {
        if (port_open(auth_port) && port_open(lobby_port)) {
            say("backend: up (pid %lu, log %s)\n", pi.dwProcessId, log);
            CloseHandle(pi.hProcess);
            return 1;
        }
        if (WaitForSingleObject(pi.hProcess, 500) == WAIT_OBJECT_0) {
            say("backend: exited early, see %s\n", log);
            CloseHandle(pi.hProcess);
            return 0;
        }
    }
    say("backend: ports %u/%u not open after 30 s, see %s\n", auth_port, lobby_port, log);
    CloseHandle(pi.hProcess);
    return 0;
}

static DWORD running_client(const char *exe)
{
    PROCESSENTRY32 pe;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    DWORD pid = 0;
    if (snap == INVALID_HANDLE_VALUE)
        return 0;
    pe.dwSize = sizeof pe;
    if (Process32First(snap, &pe)) {
        do {
            if (!_stricmp(pe.szExeFile, exe)) {
                pid = pe.th32ProcessID;
                break;
            }
        } while (Process32Next(snap, &pe));
    }
    CloseHandle(snap);
    return pid;
}

DWORD any_client_running(void)
{
    char exe[MAX_PATH], *slash;
    DWORD pid;
    cfg("game_exe", "codoMP_client_shipRetail_loosefs_v2.exe", exe, sizeof exe);
    slash = strrchr(exe, '\\');
    if ((pid = running_client(slash ? slash + 1 : exe)) != 0)
        return pid;
    cfg("game_exe_319", "codoMP_client_shipRetail.exe", exe, sizeof exe);
    slash = strrchr(exe, '\\');
    if ((pid = running_client(slash ? slash + 1 : exe)) != 0)
        return pid;
    if ((pid = running_client("codoMP_client_shipRetail.exe")) != 0)
        return pid;
    return running_client("cod319_1649370_unpacked.exe");
}

/* Load the DLLs at the entry point (src/common/inject.h), r1-iips.dll first when it is given. */
static int inject(PROCESS_INFORMATION *pi, const char *const *dlls, int count)
{
    int ok[2] = {0, 0}, i, n = inject_dlls(pi, dlls, count, ok);
    if (!n && !ok[0])
        say("inject: entry point never reached or nothing loaded\n");
    for (i = 0; i < count; i++)
        say("inject: %s %s\n", dlls[i], ok[i] ? "loaded" : "FAILED");
    return n == count; /* all requested DLLs (including r1-iips.dll when passed) must load */
}

/* The unpacked 3.19 image (sha256 55f067ac..., base 0x400000, no relocations, so it loads at
 * 0x400000 and these VAs are absolute). Two patches let it boot without Tencent's protection
 * module, the same two sites the Ember Forge launcher documents, re-derived here from the
 * disassembly of our own unpacked image:
 *   0x642752  push offset "TerSafe.dll"  ->  jmp 0x642785
 *             skips LoadLibrary("TerSafe.dll")/CreateObj; the protection-object pointer at
 *             0x82E1584 is left null (xor eax,eax; mov [0x82E1584],eax at 0x642785/0x642787).
 *   0x64278E  jz 0x64285A                ->  jmp 0x6427D7 (+nop)
 *             with a null object the fall-through derefs it (mov ecx,[0x82E1584]; mov edx,[ecx];
 *             call edx at 0x6427CD..0x6427D5) and the jz target 0x64285A is the "no protection"
 *             error branch; jumping to 0x6427D7 skips both and continues past the virtual call.
 * Preimages are verified before writing: a mismatch means this is not the known unpacked build,
 * so we refuse rather than corrupt it. */
struct patch319 {
    DWORD va;
    int len;
    unsigned char before[6];
    unsigned char after[6];
};

static int patch_mem_319(HANDLE proc)
{
    static const struct patch319 patches[] = {
        {0x642752, 5, {0x68, 0xF4, 0x6E, 0xDC, 0x00}, {0xE9, 0x2E, 0x00, 0x00, 0x00}},
        {0x64278E, 6, {0x0F, 0x84, 0xC6, 0x00, 0x00, 0x00}, {0xE9, 0x44, 0x00, 0x00, 0x00, 0x90}},
    };
    int i;
    for (i = 0; i < (int)(sizeof patches / sizeof patches[0]); i++) {
        const struct patch319 *p = &patches[i];
        void *addr = (void *)(uintptr_t)p->va;
        unsigned char have[6];
        SIZE_T done;
        DWORD old;
        if (!ReadProcessMemory(proc, addr, have, p->len, &done) || done != (SIZE_T)p->len) {
            say("319: cannot read patch site 0x%06lx (error %lu)\n", p->va, GetLastError());
            return 0;
        }
        if (memcmp(have, p->before, p->len) != 0) {
            say("319: patch site 0x%06lx is not the known unpacked 1649370 image; refusing to patch\n", p->va);
            return 0;
        }
        if (!VirtualProtectEx(proc, addr, p->len, PAGE_EXECUTE_READWRITE, &old) ||
            !WriteProcessMemory(proc, addr, p->after, p->len, &done) || done != (SIZE_T)p->len) {
            say("319: cannot write patch at 0x%06lx (error %lu)\n", p->va, GetLastError());
            return 0;
        }
        VirtualProtectEx(proc, addr, p->len, old, &old);
        FlushInstructionCache(proc, addr, p->len);
    }
    say("319: protection-object skip applied (TerSafe/ACE not initialised)\n");
    return 1;
}

/* ---- staged DLLs ----
 * The game loads copies of r1-mod.dll / r1-iips.dll from %LOCALAPPDATA%\r1-mod\run\<pid>-<tick>\, so the launcher
 * can run from the build folder and nothing is written into the game folder; a running game holds only its copy,
 * so a rebuild is never blocked. The DLL finds r1-mod.ini and its data files through R1MOD_HOME (the launcher's own
 * folder). Folders of earlier launches are deleted when they are no longer in use (a running game keeps its own). */
static char g_run[MAX_PATH];

static int make_dirs(const char *path)
{
    char tmp[MAX_PATH], *p;
    _snprintf(tmp, sizeof tmp, "%s", path);
    tmp[sizeof tmp - 1] = 0;
    for (p = tmp + 3; *p; p++)
        if (*p == '\\') {
            *p = 0;
            CreateDirectoryA(tmp, NULL);
            *p = '\\';
        }
    CreateDirectoryA(tmp, NULL);
    return GetFileAttributesA(tmp) != INVALID_FILE_ATTRIBUTES;
}

static void prune_run(const char *root)
{
    char pat[MAX_PATH], dir[MAX_PATH], file[MAX_PATH];
    WIN32_FIND_DATAA fd, fd2;
    HANDLE h, h2;
    _snprintf(pat, sizeof pat, "%s*", root);
    pat[sizeof pat - 1] = 0;
    if ((h = FindFirstFileA(pat, &fd)) == INVALID_HANDLE_VALUE)
        return;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == '.')
            continue;
        _snprintf(dir, sizeof dir, "%s%s\\", root, fd.cFileName);
        dir[sizeof dir - 1] = 0;
        _snprintf(pat, sizeof pat, "%s*", dir);
        pat[sizeof pat - 1] = 0;
        if ((h2 = FindFirstFileA(pat, &fd2)) != INVALID_HANDLE_VALUE) {
            do {
                if (!(fd2.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
                    _snprintf(file, sizeof file, "%s%s", dir, fd2.cFileName);
                    file[sizeof file - 1] = 0;
                    DeleteFileA(file); /* fails while a game still has it loaded */
                }
            } while (FindNextFileA(h2, &fd2));
            FindClose(h2);
        }
        _snprintf(file, sizeof file, "%s%s", root, fd.cFileName);
        file[sizeof file - 1] = 0;
        RemoveDirectoryA(file);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

/* before the game is created: the folder for this launch's copies (empty: staging off or not possible) */
static void stage_init(void)
{
    char base[MAX_PATH];
    DWORD n;
    g_run[0] = 0;
    if (!GetPrivateProfileIntA(SECTION, "stage_dll", 1, g_ini))
        return;
    n = GetEnvironmentVariableA("LOCALAPPDATA", base, sizeof base);
    if (!n || n + 40 >= sizeof base)
        return;
    strcat(base, "\\r1-mod\\run\\");
    if (!make_dirs(base))
        return;
    prune_run(base);
    _snprintf(g_run, sizeof g_run, "%s%lu-%lu\\", base, GetCurrentProcessId(), GetTickCount());
    g_run[sizeof g_run - 1] = 0;
    if (!make_dirs(g_run))
        g_run[0] = 0;
}

/* dst = the copy of <launcher folder>\name in the run folder, or the original when it cannot be staged */
static void stage_dll(const char *name, char *dst, size_t size)
{
    char src[MAX_PATH], copy[MAX_PATH];
    _snprintf(src, sizeof src, "%s%s", g_dir, name);
    src[sizeof src - 1] = 0;
    _snprintf(dst, size, "%s", src);
    if (!g_run[0])
        return;
    _snprintf(copy, sizeof copy, "%s%s", g_run, name);
    copy[sizeof copy - 1] = 0;
    if (CopyFileA(src, copy, FALSE))
        _snprintf(dst, size, "%s", copy);
    else
        say("could not stage %s (error %lu); using it in place\n", name, GetLastError());
}

int launch_game(const struct launch_opts *o)
{
    char name[64], game_dir[MAX_PATH], game_exe[MAX_PATH], extra[512], path[MAX_PATH], dll[MAX_PATH];
    char cmdline[2048], build[16], iips_dll[MAX_PATH], profile[PROFILE_NAME_MAX];
    const char *dlls[2];
    int ndll = 0;
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    WSADATA wsa;
    DWORD pid, code = 0;
    int wait = o->wait, skip_intro = o->skip_intro, is319 = o->is319;
    int runtime_unpack_319 = 0;
    char *slash, *exe_name;

    _snprintf(dll, sizeof dll, "%sr1-mod.dll", g_dir);
    write_default_ini();
    profile_active(profile, sizeof profile);
    say("profile: %s\n", profile);
    if (is319 < 0) {
        cfg("build", "319", build, sizeof build);
        is319 = (_stricmp(build, "319") == 0 || _stricmp(build, "3.19") == 0);
    }
    if (GetFileAttributesA(dll) == INVALID_FILE_ATTRIBUTES) {
        say("missing %s\n", dll);
        return 1;
    }

    if (is319) {
        /* 3.19.26.22: launch the retail client (runtime_unpack_319=1 by default), prepare dwauth.ini /
         * stun.ini / iips.ini / cacert.pem in game_dir_319 (keeping .orig backups), start the local
         * backend on the 3.19 ports (BACKEND_CMD_319), and inject r1-iips.dll + r1-mod.dll. */
        cfg("name", "player", name, sizeof name);
        cfg("game_dir_319", "", game_dir, sizeof game_dir);
        cfgpath_resolve(g_dir, game_dir, sizeof game_dir);
        if (!game_dir[0]) {
            say("set game_dir_319 in %s to your 3.19.26.22 install folder\n", g_ini);
            return 1;
        }
        cfg("game_exe_319", "codoMP_client_shipRetail.exe", game_exe, sizeof game_exe);
        if (!game_exe[0])
            _snprintf(game_exe, sizeof game_exe, "codoMP_client_shipRetail.exe");
        cfg("extra_args_319", "", extra, sizeof extra);
        /* runtime_unpack_319=1 (default): game_exe_319 may be the real packed retail exe; the launcher
         * skips patch_mem_319 (fixed VAs do not exist before unpack) and r1-mod.dll neuters the Tencent
         * protection module from inside the process by signature (tersafe_bypass.c). */
        runtime_unpack_319 = GetPrivateProfileIntA(SECTION, "runtime_unpack_319", 1, g_ini) != 0;
        if (strchr(game_exe, ':') || game_exe[0] == '\\') /* absolute path, else a name under game_dir_319 */
            _snprintf(path, sizeof path, "%s", game_exe);
        else
            _snprintf(path, sizeof path, "%s\\%s", game_dir, game_exe);
        /* An older r1-mod.ini pointing at cod319_1649370_unpacked.exe falls back to the retail exe on a clean install. */
        if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES &&
            !_stricmp(game_exe, "cod319_1649370_unpacked.exe")) {
            char retail[MAX_PATH];
            _snprintf(retail, sizeof retail, "%s\\codoMP_client_shipRetail.exe", game_dir);
            if (GetFileAttributesA(retail) != INVALID_FILE_ATTRIBUTES) {
                _snprintf(game_exe, sizeof game_exe, "codoMP_client_shipRetail.exe");
                _snprintf(path, sizeof path, "%s", retail);
                runtime_unpack_319 = 1;
                say("319: %s has no unpacked exe; using retail codoMP_client_shipRetail.exe (runtime unpack)\n",
                    game_dir);
            }
        }
        if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) {
            say("missing 3.19 client image %s (set game_exe_319 in %s)\n", path, g_ini);
            return 1;
        }
        exe_name = (slash = strrchr(path, '\\')) ? slash + 1 : path;
        _snprintf(cmdline, sizeof cmdline, "\"%s\" -q %s", path, extra);
    } else {
        cfg("name", "player", name, sizeof name);
        cfg("game_dir", "", game_dir, sizeof game_dir);
        cfgpath_resolve(g_dir, game_dir, sizeof game_dir);
        if (!game_dir[0]) {
            say("set game_dir in %s to your unpacked QA 3.3.3.3 game folder (see README.md)\n", g_ini);
            return 1;
        }
        cfg("game_exe", "codoMP_client_shipRetail_loosefs_v2.exe", game_exe, sizeof game_exe);
        cfg("extra_args", "", extra, sizeof extra);
        if (strpbrk(name, "\" \t")) {
            say("name must not contain spaces or quotes: \"%s\"\n", name);
            return 1;
        }
        exe_name = game_exe;
        _snprintf(path, sizeof path, "%s\\%s", game_dir, game_exe);
    }

    if ((pid = running_client(exe_name)) != 0) {
        say("the client is already running (pid %lu); close it first\n", pid);
        return 1;
    }

    WSAStartup(MAKEWORD(2, 2), &wsa);

    if (!is319) {
        /* loopback Demonware endpoints: lobby 3074, auth 443, game port 0x3EA for the STUN NAT check */
        _snprintf(path, sizeof path, "%s\\dwauth.ini", game_dir);
        ensure_file(path, "127.0.0.1 3074\n127.0.0.1 443\n0x03EA\n");
        _snprintf(path, sizeof path, "%s\\stun.ini", game_dir);
        ensure_file(path, "127.0.0.1\n");
        /* inherited by the game: r1-mod.dll writes cx_match's startgame.trigger there */
        if (backend_dir(path, sizeof path))
            SetEnvironmentVariableA("R1MOD_BACKEND_DIR", path);
        switch (start_backend(name, 443, 3074, 8443, "backend_cmd", BACKEND_CMD_QA)) {
        case -1:
            return 1;
        case 0:
            say("continuing without a confirmed backend; the client will stop with error 100\n");
        }
        _snprintf(path, sizeof path, "%s\\%s", game_dir, game_exe);
        _snprintf(cmdline, sizeof cmdline,
                  "\"%s\" -q 0 -src=tgp -game_id 29 -zone_id 83886082 +set dw_username %s %s", path, name, extra);
    } else {
        char bdir[MAX_PATH] = "";
        int have_bdir = backend_dir(bdir, sizeof bdir);
        /* Loopback Demonware + IIPS config for 3.19 (stock files backed up as .orig on first launch). */
        _snprintf(path, sizeof path, "%s\\dwauth.ini", game_dir);
        ensure_file(path, "127.0.0.1 3075\r\n127.0.0.1 8443\r\n0x03EA\r\n");
        _snprintf(path, sizeof path, "%s\\stun.ini", game_dir);
        ensure_file(path, "127.0.0.1\r\n");
        _snprintf(path, sizeof path, "%s\\iips.ini", game_dir);
        ensure_file(path, "enable_iips=1\r\niips_url=\"http://127.0.0.1/\"\r\n");
        if (have_bdir)
            SetEnvironmentVariableA("R1MOD_BACKEND_DIR", bdir);
        switch (start_backend(name, 8443, 3075, 443, "backend_cmd_319", BACKEND_CMD_319)) {
        case -1:
            return 1;
        case 0:
            say("continuing without a confirmed backend; the client will stop with a lobby service error\n");
        }
        ensure_cacert_319(game_dir, have_bdir ? bdir : NULL);
        if (game_exe[0] && (strchr(game_exe, ':') || game_exe[0] == '\\'))
            _snprintf(path, sizeof path, "%s", game_exe);
        else
            _snprintf(path, sizeof path, "%s\\%s", game_dir, game_exe);
    }

    /* inherited by the game (both builds); read by r1-mod.dll in DllMain */
    if (skip_intro < 0)
        skip_intro = GetPrivateProfileIntA(SECTION, "skip_intro", 0, g_ini) != 0;
    SetEnvironmentVariableA("R1MOD_SKIP_INTRO", skip_intro ? "1" : NULL);

    /* inherited by the game: r1-mod.dll installs the kernel32 bypass in DllMain when this is set */
    SetEnvironmentVariableA("R1MOD_RUNTIME_UNPACK_319", runtime_unpack_319 ? "1" : NULL);

    /* inherited by the game: the folder r1-mod.dll keeps r1-mod.ini, the log and its data in (set before the
     * process exists, the DLL is injected afterwards) */
    SetEnvironmentVariableA("R1MOD_HOME", g_dir);
    SetEnvironmentVariableA("R1MOD_GAME_DIR", game_dir); /* r1-iips.dll: <game>\IIPS\ gets the hooks */
    stage_init();

    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    if (!CreateProcessA(path, cmdline, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, game_dir, &si, &pi)) {
        say("could not start %s (error %lu)\n", path, GetLastError());
        return 1;
    }
    if (is319)
        say("client: pid %lu (3.19.26.22, console only)\n", pi.dwProcessId);
    else
        say("client: pid %lu, player \"%s\"\n", pi.dwProcessId, name);
    if (is319 && runtime_unpack_319)
        say("319: runtime unpack on; r1-mod.dll neuters TerSafe/ACE in-process (no static patch)\n");
    if (is319 && !runtime_unpack_319 && !patch_mem_319(pi.hProcess)) {
        say("patching failed; terminating the client\n");
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return 1;
    }
    /* r1-iips.dll (3.19, iips_noadmin_319=1): before r1-mod.dll, so it is in place before IIPS starts */
    if (is319 && GetPrivateProfileIntA(SECTION, "iips_noadmin_319", 1, g_ini)) {
        _snprintf(iips_dll, sizeof iips_dll, "%sr1-iips.dll", g_dir);
        if (GetFileAttributesA(iips_dll) != INVALID_FILE_ATTRIBUTES) {
            stage_dll("r1-iips.dll", iips_dll, sizeof iips_dll);
            dlls[ndll++] = iips_dll;
        } else
            say("missing %s: the 3.19 client will need administrator rights\n", iips_dll);
    }
    stage_dll("r1-mod.dll", dll, sizeof dll);
    dlls[ndll++] = dll;
    if (!inject(&pi, dlls, ndll)) {
        say("injection failed; terminating the client\n");
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return 1;
    }
    if (wait) {
        say(g_say_sink ? "waiting for the client to exit\n"
                       : "waiting for the client to exit (Ctrl+C leaves it running)\n");
        WaitForSingleObject(pi.hProcess, INFINITE);
        GetExitCodeProcess(pi.hProcess, &code);
        say("client exited with code 0x%08lx\n", code);
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}

static void usage(void)
{
    say("usage: r1-mod.exe [options]\n"
        "  with no options, started from Explorer, Steam or Proton: opens the launcher window;\n"
        "  started from a terminal, or with any launch option: launches from the command line\n"
        "\n"
        "  --gui                 open the launcher window (with --profile / --set applied first)\n"
        "  --cli                 launch without the window\n"
        "  --profile <name>      make <name> the active profile (a new name copies the active one)\n"
        "  --list-profiles       list the profiles (* = active) and exit\n"
        "  --set <key>=<value>   change an [r1-mod] setting in the active profile (repeatable, saved)\n"
        "  --no-launch           apply --profile / --set and exit without launching\n"
        "  --qa | --319          which client to start (default: build= in r1-mod.ini)\n"
        "  --skip-intro | --intro  skip or play the start-up videos (default: skip_intro=)\n"
        "  --no-wait             return once the client is injected instead of waiting for it to exit\n"
        "  --help                this text\n");
}

/* 1 when this process has a console to itself (Windows made one for a start from Explorer or a shortcut) or none at
 * all (Steam, Proton, a desktop launcher under Wine); 0 when it shares the console of the shell that started it */
static int own_console(void)
{
    DWORD list[4];
    if (!GetConsoleWindow())
        return 1;
    return GetConsoleProcessList(list, 4) <= 1;
}

int main(int argc, char **argv)
{
    struct launch_opts o = {1, -1, -1};
    const char *profile = NULL, *sets[64];
    char wine[64], *slash;
    int i, nsets = 0, gui = -1, list = 0, no_launch = 0;

    GetModuleFileNameA(NULL, g_dir, sizeof g_dir);
    slash = strrchr(g_dir, '\\');
    if (slash)
        slash[1] = 0;
    _snprintf(g_ini, sizeof g_ini, "%sr1-mod.ini", g_dir);

    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "--no-wait"))
            o.wait = 0;
        else if (!strcmp(a, "--skip-intro"))
            o.skip_intro = 1;
        else if (!strcmp(a, "--intro"))
            o.skip_intro = 0;
        else if (!strcmp(a, "--319"))
            o.is319 = 1;
        else if (!strcmp(a, "--qa"))
            o.is319 = 0;
        else if (!strcmp(a, "--gui"))
            gui = 1;
        else if (!strcmp(a, "--cli"))
            gui = 0;
        else if (!strcmp(a, "--list-profiles"))
            list = 1;
        else if (!strcmp(a, "--no-launch"))
            no_launch = 1;
        else if (!strncmp(a, "--profile=", 10))
            profile = a + 10;
        else if (!strcmp(a, "--profile") && i + 1 < argc)
            profile = argv[++i];
        else if (!strncmp(a, "--set=", 6) && nsets < 64)
            sets[nsets++] = a + 6;
        else if (!strcmp(a, "--set") && i + 1 < argc && nsets < 64)
            sets[nsets++] = argv[++i];
        else if (!strcmp(a, "--help") || !strcmp(a, "-h") || !strcmp(a, "/?")) {
            usage();
            return 0;
        } else {
            say("unknown option %s\n\n", a);
            usage();
            return 2;
        }
    }
    if (gui < 0)
        gui = argc == 1 && own_console();

    if (!gui) {
        say("r1-mod launcher %s\n", R1_VERSION_LONG);
        if (wine_version(wine, sizeof wine))
            say("running under Wine %s\n", wine);
    }
    write_default_ini();
    account_ensure(1); /* before --set or the window can change the name (account_from) */
    if (list) {
        char names[PROFILE_MAX][PROFILE_NAME_MAX], active[PROFILE_NAME_MAX];
        int n = profile_list(names, PROFILE_MAX);
        profile_active(active, sizeof active);
        for (i = 0; i < n; i++)
            say("%c %s\n", strcmp(names[i], active) ? ' ' : '*', names[i]);
        return 0;
    }
    if (profile && !profile_switch(profile))
        return 1;
    for (i = 0; i < nsets; i++) {
        char key[128];
        const char *eq = strchr(sets[i], '=');
        size_t kl = eq ? (size_t)(eq - sets[i]) : 0;
        if (!eq || !kl || kl >= sizeof key) {
            say("--set wants key=value, not \"%s\"\n", sets[i]);
            return 2;
        }
        memcpy(key, sets[i], kl);
        key[kl] = 0;
        WritePrivateProfileStringA(SECTION, key, eq + 1, g_ini);
        say("set %s=%s\n", key, eq + 1);
    }
    if (nsets && !profile_save())
        return 1;
    if (gui) {
        if (own_console())
            FreeConsole(); /* the window replaces the console Windows opened for a double-click */
        return gui_run();
    }
    if (no_launch)
        return 0;
    return launch_game(&o);
}
