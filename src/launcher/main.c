/* r1-mod launcher - starts the CoD Online 3.19.26.22 client with everything it needs to reach the lobby.
 *
 * 1. Reads r1xo.ini next to the exe (written with defaults on first run).
 * 2. Makes sure the game folder's dwauth.ini / stun.ini / iips.ini / cacert.pem point at the local backend
 *    (originals kept as .orig).
 * 3. Starts the local Demonware backend (backend_dir, by default the repository's backend\ folder found above the
 *    exe; local_auth.server) and waits for its auth (8443) and lobby (3075) ports. A backend of ours that is already
 *    running is stopped first, so every launch runs the current backend code; if anything else holds the auth
 *    port the launch stops (check_running_backend).
 * 4. Starts the 3.19 client with -q plus game_args. With game_skip_intro=1 in r1xo.ini or --skip-intro (--intro
 *    overrides the ini) the game gets R1MOD_SKIP_INTRO=1 in its environment, and r1xo.dll skips the start-up
 *    logo videos.
 * 5. Installs the r1-version.dll proxy as <game>\version.dll (and IIPSHostApp's IIPS\version.dll) and starts the
 *    client normally; the PE loader loads the proxy before the .tp3 packer's entry point runs, and the proxy
 *    loads r1-iips.dll + r1xo.dll in-process for the target exe (no remote thread, no foreign memory).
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
#include "compat.h"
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
    r1cfg_get(g_ini, key, def, out, n);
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
        "; " BRAND_NAME " settings (CoD Online 3.19.26.22) - schema 1\r\n"
        "[r1xo]\r\n"
        "schema=1\r\n"
        "; paths below may be relative: they are relative to this file's folder\r\n"
        "; player name (dw_username and the name dvar; dw_username keeps 15 characters)\r\n"
        "player_name=player\r\n"
        "; your clean retail 3.19.26.22 install folder; it becomes the working dir so Base.dll/zones/cacert resolve\r\n"
        "game_dir=\r\n"
        "; the retail 3.19 client executable inside game_dir (or an absolute path)\r\n"
        "; game_exe=codoMP_client_shipRetail.exe\r\n"
        "; 1 = skip the publisher and CoD Online logo videos at start-up (--skip-intro / --intro override it)\r\n"
        "game_skip_intro=1\r\n"
        "; extra 3.19 client arguments, e.g. +set r_displayMode windowed\r\n"
        "game_args=\r\n"
        "; video settings applied at launch (the launcher adds +set r_mode / r_displayMode / r_displayRefresh after\r\n"
        "; game_args, so they win); empty keeps the value the game's own settings have\r\n"
        "; WxH, e.g. 1920x1080 (+set r_mode)\r\n"
        "video_resolution=\r\n"
        "; fullscreen | borderless | windowed (+set r_displayMode; borderless is the engine's windowed fullscreen (no border))\r\n"
        "video_window_mode=\r\n"
        "; monitor refresh in Hz, e.g. 144 (+set r_displayRefresh)\r\n"
        "video_refresh=\r\n"
        "; where a custom game room's start sends you. auto = a server of your own started for each match (the\r\n"
        "; net_private_server launcher, port game_custom_port) and stopped when nobody is on it, like an IW4x private\r\n"
        "; match; ip:port = a dedicated server you run yourself (e.g. 127.0.0.1:28962); none = only startgame.trigger\r\n"
        "game_server=auto\r\n"
        "; game_server=auto: the custom game server's UDP port, and how long it stays up with nobody on it (s)\r\n"
        "game_custom_port=28971\r\n"
        "game_custom_idle=300\r\n"
        "; where a Zombies room (gametype zm) goes instead (ip:port of a codoMP_319 set up for zm); empty = game_server\r\n"
        "game_zm_server=\r\n"
        "; local Demonware backend (empty: the repository's backend\\ folder); {name} is replaced by the player name\r\n"
        "backend_dir=\r\n"
        "; the backend for the 3.19 client (auth 8443, lobby 3075, discovery 3074, STUN 8000); empty = the default\r\n"
        "backend_cmd=\r\n"
        "; 1 = start the bundled backend; 0 = use an external backend you run yourself\r\n"
        "backend_start=1\r\n"
        "; Steam friends, presence, lobby and invites (docs/STEAM.md). auto = on when a 64-bit Steamworks\r\n"
        "; SDK is found and Steam is usable; 0 = off; 1 = try and log why not\r\n"
        "steam=auto\r\n"
        "; folder holding steam_api64.dll (or the DLL path); empty = $STEAM_SDK_DIR, then this folder\r\n"
        "steam_sdk_dir=\r\n"
        "; Steam app id; 42750 = MW3 dedicated server base (default, free in every Steam library);\r\n"
        "; 480 = Spacewar, development only; empty also uses 42750\r\n"
        "steam_app_id=42750\r\n"
        "; 1 = keep the 3.19 Friends panel unlocked (the TCLS login gate) while Steam is on, with the\r\n"
        "; backend friends store and the Steam adapter supplying the list and invites; 0 = leave it hidden\r\n"
        "steam_tcls=1\r\n"
        "; Discord rich presence and invites (no SDK shipped): 1 = show status; discord_app_id is your\r\n"
        "; Discord application's id; discord_invite=1 adds the party/Join button from the current target\r\n"
        "discord=0\r\n"
        "discord_app_id=\r\n"
        "discord_image=logo\r\n"
        "discord_invite=1\r\n"
        "; server-list master (UDP host:port). The public master is default; 127.0.0.1:20810 starts a local\r\n"
        "; master inside the bundled backend. Servers use net_master= or start-server -Master.\r\n"
        "master=" R1_DEFAULT_MASTER "\r\n"
        "; 1 = " BRAND_ENGLISH_FILE " (and optional user custom_localization.txt) replaces the game's Chinese text;\r\n"
        "; 0 = the game's own text. In game: cx_loc on / off\r\n"
        "text_english=1\r\n"
        "; 1 = hide the 3.19 menu buttons that have no backend yet (supply drops, crafting, theater, esports)\r\n"
        "ui_hide_unsupported=1\r\n"
        "; 3.19 menu theme: 0 CODO, 1 ESport, 2 SDP, 3 Dystopic, 4 Battle City, 5 Space Station; empty = the game's\r\n"
        "ui_theme=\r\n";
    FILE *f;
    r1cfg_migrate();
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
 * folder's cacert.pem) and profile database. A local master runs only when `master=` points at loopback;
 * otherwise the client and servers use the external master. */
#define BACKEND_CMD_319 "uv run --with cryptography python -m local_auth.server --player {name} --port 8443 " \
    "--lobby-port 3075 --discovery-port 3074 --stun-port 8000 --game-server {game_server} " \
    "--certificate ../build/pki319/pki/server.pem --database ../build/profiles319.sqlite3"

static int find_ca_pem_319(const char *bdir, char *out, size_t out_sz)
{
    char tmpl[512], cert[MAX_PATH], base[MAX_PATH], *p, *slash;
    const char *flag;
    int i;
    cfg("backend_cmd", BACKEND_CMD_319, tmpl, sizeof tmpl);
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

/* Install our custom splash.bmp / logo.bmp into <game_dir> before game launch, backing up
 * any original file to <name>.orig on first swap. Prefers a loose file in <g_dir>\branding\<brand>\<name>,
 * falling back to embedded RCDATA resources. Never reads <g_dir>\<name> directly because g_dir may be game_dir. */
static void ensure_branding_asset(const char *game_dir, const char *filename, const char *res_name)
{
    char loose[MAX_PATH], dst[MAX_PATH], orig[MAX_PATH];
    unsigned char *want = NULL, *cur = NULL;
    const unsigned char *data = NULL;
    size_t want_len = 0, cur_len = 0;
    FILE *f;

    _snprintf(loose, sizeof loose, "%s" BRAND_ASSET_DIR "%s", g_dir, filename);
    want = slurp_file(loose, &want_len);
    if (want && want_len) {
        data = want;
    } else {
        HMODULE mod = GetModuleHandleA(NULL);
        HRSRC r = FindResourceA(mod, res_name, RT_RCDATA);
        HGLOBAL h = r ? LoadResource(mod, r) : NULL;
        DWORD sz = r ? SizeofResource(mod, r) : 0;
        if (h && sz) {
            data = (const unsigned char *)LockResource(h);
            want_len = (size_t)sz;
        }
    }
    if (!data || !want_len) {
        free(want);
        return;
    }

    _snprintf(dst, sizeof dst, "%s\\%s", game_dir, filename);
    _snprintf(orig, sizeof orig, "%s\\%s.orig", game_dir, filename);

    cur = slurp_file(dst, &cur_len);
    if (cur && cur_len == want_len && memcmp(cur, data, want_len) == 0) {
        free(cur);
        free(want);
        return;
    }
    if (cur && cur_len > 0 && GetFileAttributesA(orig) == INVALID_FILE_ATTRIBUTES) {
        f = fopen(orig, "wb");
        if (f) {
            fwrite(cur, 1, cur_len, f);
            fclose(f);
            say(BRAND_LOG_PREFIX "backed up stock %s\n", orig);
        }
    }
    free(cur);

    f = fopen(dst, "wb");
    if (f) {
        if (fwrite(data, 1, want_len, f) == want_len)
            say(BRAND_LOG_PREFIX "installed custom %s\n", dst);
        fclose(f);
    }
    free(want);
}

static void ensure_branding_assets(const char *game_dir)
{
    if (!game_dir || !game_dir[0])
        return;
    ensure_branding_asset(game_dir, "splash.bmp", "R1XO_SPLASH_BMP");
    ensure_branding_asset(game_dir, "logo.bmp", "R1XO_LOGO_BMP");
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
        say("backend: stopping the running " BRAND_NAME " backend (pid %lu) to start a fresh one\n", owner);
    } else if (!_stricmp(exe, "python.exe")) {
        say("backend: stopping an " BRAND_NAME " backend without a pid record (pid %lu, an older version)\n", owner);
    } else {
        say("backend: 127.0.0.1:%u is held by %s (pid %lu), not " BRAND_NAME "'s backend; close it and launch again\n",
               auth_port, exe, owner);
        return -1;
    }
    return stop_backend(owner, auth_port) ? 0 : -1;
}

/* launcher_account= in r1xo.ini: the key the backend keeps this player's user id (the game's xuid) under, so
 * stats and classes, stored by that id on servers and in the backend, survive a change of name. Made once per
 * profile (16 random hex digits); the backend gets it as R1MOD_ACCOUNT, which works with a custom backend_cmd too.
 * account_from= is the player name the profile had when the key was made, before anything could change it: on its
 * first use the backend hands the key the profile that name already had (R1MOD_ADOPT_NAME), so nothing is lost
 * even when the name was changed before the first launch. Empty = adopt nothing (a new launcher profile). */
static int read_account(char *account, size_t n)
{
    int i;
    r1cfg_get(g_ini, "account", "", account, (DWORD)n);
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
    r1cfg_set(g_ini, "account", account);
    r1cfg_set(g_ini, "account_from", name);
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
    r1cfg_get(g_ini, "account_from", "", from, sizeof from);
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

/* video_resolution / video_window_mode / video_refresh: the 3.19 client's launch-time video dvars. r_mode is a
 * WxH string (its enum strings are built with "%ix%i" at 0xBE4370); r_displayMode's three values are the strings at 0xE3CD18
 * (fullscreen / windowed fullscreen (no border) / windowed); r_displayRefresh's enum strings are "%i Hz" (both
 * generated at renderer start, 0xBE4370). Values not understood are left to the game instead of being passed on. */
static void add_video_args(char *cmd, size_t n)
{
    char v[64], mode[32];
    int w, h, hz;
    char tail;
    cfg("video_resolution", "", v, sizeof v);
    if (v[0] && sscanf(v, "%dx%d%c", &w, &h, &tail) == 2 && w >= 1024 && h >= 720 && w <= 16384 && h <= 16384) {
        _snprintf(mode, sizeof mode, "%dx%d", w, h);
        add_arg(cmd, n, "+set r_mode", mode);
    }
    cfg("video_window_mode", "", v, sizeof v);
    if (!_stricmp(v, "fullscreen"))
        add_arg(cmd, n, "+set r_displayMode", "fullscreen");
    else if (!_stricmp(v, "borderless"))
        add_arg(cmd, n, "+set r_displayMode", "windowed fullscreen (no border)");
    else if (!_stricmp(v, "windowed"))
        add_arg(cmd, n, "+set r_displayMode", "windowed");
    cfg("video_refresh", "", v, sizeof v);
    hz = atoi(v);
    if (v[0] && strspn(v, "0123456789") == strlen(v) && hz >= 24 && hz <= 500) {
        /* the engine registers r_displayRefresh's values as the enum strings "60 Hz", "144 Hz", ... (0xBE4370) */
        _snprintf(mode, sizeof mode, "%d Hz", hz);
        add_arg(cmd, n, "+set r_displayRefresh", mode);
    }
}

/* game_server=auto: custom game rooms get a server of their own, started by the backend for each match and
 * stopped when nobody is on it (backend custom_server.py). It uses the same launcher as the client's devmap / host
 * (net_private_server=, else the backend's own fallbacks), listens on net_private_bind, on game_custom_port. */
static void add_custom_game_args(char *cmd, size_t n)
{
    char value[MAX_PATH];
    cfg("net_private_server", "", value, sizeof value);
    cfgpath_resolve(g_dir, value, sizeof value);
    if (value[0] && GetFileAttributesA(value) != INVALID_FILE_ATTRIBUTES)
        add_arg(cmd, n, "--custom-game-launcher", value);
    cfg("game_dir", "", value, sizeof value);
    cfgpath_resolve(g_dir, value, sizeof value);
    add_arg(cmd, n, "--custom-game-dir", value);
    cfg("game_custom_port", "", value, sizeof value);
    if (value[0] && strspn(value, "0123456789") == strlen(value) && atoi(value) > 1024 && atoi(value) < 65536)
        add_arg(cmd, n, "--custom-game-port", value);
    cfg("game_custom_idle", "", value, sizeof value);
    if (value[0] && strspn(value, "0123456789") == strlen(value) && atoi(value) >= 30)
        add_arg(cmd, n, "--custom-game-idle", value);
    cfg("net_private_bind", "", value, sizeof value);
    if (value[0] && strspn(value, "0123456789.") == strlen(value))
        add_arg(cmd, n, "--custom-game-bind", value);
    cfg("game_atlas", "", value, sizeof value);
    cfgpath_resolve(g_dir, value, sizeof value);
    if (value[0] && GetFileAttributesA(value) != INVALID_FILE_ATTRIBUTES)
        add_arg(cmd, n, "--game_atlas", value);
}

static int path_is_file(const char *path)
{
    return path && path[0] && GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
}

/* dir (or a full steam_api64.dll path) -> out; 1 when out names an existing file */
static int steam_dll_in(const char *dir, char *out, size_t n)
{
    size_t len;
    if (!dir || !dir[0])
        return 0;
    len = strlen(dir);
    if (len > 4 && !_stricmp(dir + len - 4, ".dll") && path_is_file(dir)) {
        _snprintf(out, n, "%s", dir);
        out[n - 1] = 0;
        return 1;
    }
    if (dir[len - 1] == '\\' || dir[len - 1] == '/')
        _snprintf(out, n, "%ssteam_api64.dll", dir);
    else
        _snprintf(out, n, "%s\\steam_api64.dll", dir);
    out[n - 1] = 0;
    return path_is_file(out);
}

/* Steam launches a game with SDL_GAMECONTROLLER_IGNORE_DEVICES* set so its own input layer owns the pads. A game
 * Steam did not launch must not inherit them from a shell that has Steam's variables, or SDL hides physical
 * controllers; clear them only when this process was not Steam-launched. */
static void steam_restore_controller_env(void)
{
    const char *launch = getenv("SteamClientLaunch");
    if ((launch && *launch && strcmp(launch, "0")) || getenv("SteamAppId") || getenv("SteamGameId") ||
        getenv("SteamOverlayGameId"))
        return;
    SetEnvironmentVariableA("SDL_GAMECONTROLLER_IGNORE_DEVICES", NULL);
    SetEnvironmentVariableA("SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT", NULL);
}

/* r1xo.ini steam=: decide once, export it to the backend before it starts, and say one line. The backend does the
 * actual SDK load (docs/STEAM.md). steam_app_id defaults to 42750 (MW3 dedicated server base); empty also
 * resolves to 42750, so steam=0 is how to disable Steam. */
static void steam_prepare(void)
{
    char mode[16] = "auto", sdk[1024] = "", app[32] = "", dll[MAX_PATH] = "";
    int on;
    cfg("steam", "auto", mode, sizeof mode);
    cfg("steam_sdk_dir", "", sdk, sizeof sdk);
    cfg("steam_app_id", "42750", app, sizeof app);
    if (!app[0])
        _snprintf(app, sizeof app, "42750");
    if (sdk[0])
        cfgpath_resolve(g_dir, sdk, sizeof sdk);
    steam_restore_controller_env();
    SetEnvironmentVariableA("R1MOD_VERSION", R1_VERSION);
    SetEnvironmentVariableA("R1MOD_CHANNEL", R1_BUILD_CHANNEL);
    SetEnvironmentVariableA("R1MOD_STEAM_APPID", app[0] ? app : NULL);
    if (!_stricmp(mode, "0") || !_stricmp(mode, "off") || !_stricmp(mode, "false")) {
        SetEnvironmentVariableA("R1MOD_STEAM", "0");
        say("steam: off (steam=%s)\n", mode);
        return;
    }
    on = !_stricmp(mode, "1") || !_stricmp(mode, "on") || !_stricmp(mode, "true");
    if (!on) {
        if (!steam_dll_in(sdk, dll, sizeof dll) &&
            !steam_dll_in(getenv("STEAM_SDK_DIR"), dll, sizeof dll))
            steam_dll_in(g_dir, dll, sizeof dll);
        on = path_is_file(dll);
    }
    SetEnvironmentVariableA("R1MOD_STEAM", on ? "1" : "0");
    SetEnvironmentVariableA("R1MOD_STEAM_SDK_DIR", (on && dll[0]) ? dll : (sdk[0] ? sdk : NULL));
    if (!on) {
        say("steam: auto, no steam_api64.dll found; off\n");
    } else if (!_stricmp(mode, "auto")) {
        say("steam: auto, SDK %s; on (%s, %s, app %s)\n", dll, R1_BUILD_CHANNEL, R1_VERSION, app);
    } else {
        say("steam: on (steam=1, app %s, %s)\n", app, R1_BUILD_CHANNEL);
    }
}

/* auth_port / lobby_port: what the 3.19 client dials (8443 / 3075); cmd_key names the r1xo.ini command line,
 * cmd_default is used when it is not set. Returns 1 when r1-mod's backend is up, 0 when it could not be started,
 * -1 when something else holds its port (the launch must stop). */
static int backend_start(const char *name, unsigned short auth_port, unsigned short lobby_port,
                         const char *cmd_key, const char *cmd_default)
{
    char dir[MAX_PATH], tmpl[512], cmd[1024], line[1200], log[MAX_PATH];
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    SECURITY_ATTRIBUTES sa = {sizeof sa, NULL, TRUE};
    HANDLE out, in;
    int i, have_dir, state;
    steam_prepare();
    /* backend_start=0: someone else runs the backend (by hand, or natively on Linux next to Wine / Proton, where
     * the port's owner is not a Windows process at all), so whatever answers is left alone */
    if (!r1cfg_int(g_ini, "backend_start", 1)) {
        if (port_open(auth_port) && port_open(lobby_port)) {
            say("backend: backend_start=0, using the one answering on 127.0.0.1:%u / %u\n", auth_port, lobby_port);
            return 1;
        }
        say("backend: backend_start=0 and nothing answers on 127.0.0.1:%u / %u; start it yourself\n", auth_port,
            lobby_port);
        return 0;
    }
    set_account_env();
    have_dir = backend_dir(dir, sizeof dir);
    state = check_running_backend(have_dir ? dir : NULL, auth_port);
    if (state != 0)
        return state;
    if (!have_dir) {
        say("backend: no backend\\ folder found above %s; set backend_dir in r1xo.ini\n", g_dir);
        return 0;
    }
    cfg(cmd_key, cmd_default, tmpl, sizeof tmpl);
    if (!tmpl[0]) /* "backend_cmd=" with nothing after it */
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
        /* the server a room is sent to when its host starts the match (r1xo.ini game_server, "ip:port").
         * "none" leaves only startgame.trigger, which was lost whenever it was read before the room existed. */
        char game_server[64], expanded[1024];
        cfg("game_server", "auto", game_server, sizeof game_server);
        if (!game_server[0]) _snprintf(game_server, sizeof game_server, "auto");
        replace_all(expanded, sizeof expanded, cmd, "{game_server}", game_server);
        _snprintf(cmd, sizeof cmd, "%s", expanded);
        if (!_stricmp(game_server, "auto") && strstr(cmd, "--game-server auto"))
            add_custom_game_args(cmd, sizeof cmd);
    }
    {
        /* r1xo.ini game_zm_server ("ip:port"): the codoMP_319 set up for Zombies; rooms on gametype zm go
         * there (backend --zm-game-server). Only for the 3.19 backend command, the one that takes --game-server. */
        char zm_server[64];
        cfg("game_zm_server", "", zm_server, sizeof zm_server);
        if (zm_server[0] && strstr(cmd, "--game-server") && strlen(cmd) + strlen(zm_server) + 20 < sizeof cmd &&
            strspn(zm_server, "0123456789.:abcdefghijklmnopqrstuvwxyz-") == strlen(zm_server)) {
            strcat(cmd, " --zm-game-server ");
            strcat(cmd, zm_server);
        }
    }
    {
        /* r1xo.ini game_shared_server=1: game_server is shared with other players, so a room start never
         * changes its map (backend --shared-game-server); a room for another map then gets no server. Default 0: the
         * server is this player's own and a room start loads the room's map on it, as before. */
        char shared[8];
        cfg("game_shared_server", "0", shared, sizeof shared);
        if (atoi(shared) == 1 && strstr(cmd, "--game-server") && strlen(cmd) + 25 < sizeof cmd)
            strcat(cmd, " --shared-game-server");
    }
    {
        /* r1xo.ini backend_control_port: the control channel the game sends its joins and devmap starts to (backend
         * control.py, default 20812). Only for the 3.19 backend command, and only when it is not the default. */
        char port[16], arg[40];
        cfg("backend_control_port", "", port, sizeof port);
        if (port[0] && strspn(port, "0123456789") == strlen(port) && atoi(port) > 1024 && atoi(port) < 65536 &&
            atoi(port) != 20812 && strstr(cmd, "--game-server") && strlen(cmd) + 30 < sizeof cmd) {
            _snprintf(arg, sizeof arg, " --control-port %d", atoi(port));
            strcat(cmd, arg);
        }
    }
    {
        /* r1xo.ini master= (R1_DEFAULT_MASTER when unset): an external host leaves the backend's own
         * master off. A loopback host means the user wants a local master, so the bundled backend
         * starts one on that port; the client browser and hosted servers read the same address.
         * A custom backend that already takes --master-port is left alone. */
        char master[160], host[160];
        const char *port_text = NULL;
        cfg("master", R1_DEFAULT_MASTER, master, sizeof master);
        if (master[0] && strstr(cmd, "local_auth.server") && !strstr(cmd, "--master-port")) {
            _snprintf(host, sizeof host, "%s", master);
            if (host[0] == '[') {
                char *close = strchr(host, ']');
                if (close) {
                    *close = 0;
                    memmove(host, host + 1, strlen(host));
                    if (close[1] == ':') port_text = close + 2;
                }
            } else {
                char *colon = strchr(host, ':');
                if (colon) {
                    *colon = 0;
                    port_text = colon + 1;
                }
            }
            if (!_stricmp(host, "127.0.0.1") || !_stricmp(host, "localhost") || !_stricmp(host, "::1")) {
                int mport = (port_text && *port_text) ? atoi(port_text) : R1_DEFAULT_MASTER_PORT;
                if (mport > 0 && mport < 65536 && strlen(cmd) + 56 < sizeof cmd) {
                    char arg[64];
                    _snprintf(arg, sizeof arg, " --master-port %d --master-bind 127.0.0.1", mport);
                    strcat(cmd, arg);
                }
            }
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
    cfg("game_exe", "codoMP_client_shipRetail.exe", exe, sizeof exe);
    slash = strrchr(exe, '\\');
    if ((pid = running_client(slash ? slash + 1 : exe)) != 0)
        return pid;
    if ((pid = running_client("codoMP_client_shipRetail.exe")) != 0)
        return pid;
    return running_client("cod319_1649370_unpacked.exe");
}

/* ---- proxy DLL install ----
 * The packed retail client (codoMP_client_shipRetail.exe) statically imports codoMP_client_shipRetailBase.dll ->
 * libcef.dll -> VERSION.dll (not a KnownDLL), so <game>\version.dll is loaded by the Windows PE loader before the
 * packer's entry point runs, and loads r1-iips.dll + r1xo.dll from this folder (R1MOD_HOME). TerSafe.dll stays
 * 100% stock retail on disk; r1xo.dll neuters it in-process via tersafe_bypass.c.
 * IIPSHostApp.exe also imports VERSION.dll statically, so <game>\IIPS\version.dll loads r1-iips.dll into it.
 * No process is opened and no memory outside the launcher is written.
 *
 * Nothing is replaced blindly: any pre-existing file is backed up to <name>.orig with its SHA-256 recorded in
 * <name>.orig.sha256, and verified before swapping. */

/* SHA-256 of a file, lowercase hex. 0 when the file cannot be read (GetLastError is meaningful). */
static int sha256_file(const char *path, char hex[65])
{
    static const char digits[] = "0123456789abcdef";
    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_HASH_HANDLE hash = NULL;
    PUCHAR obj = NULL, digest = NULL, buf = NULL;
    DWORD cbObj = 0, cbDigest = 0, got = 0, i;
    HANDLE f = INVALID_HANDLE_VALUE;
    int ok = 0;

    hex[0] = 0;
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0)))
        return 0;
    if (!BCRYPT_SUCCESS(BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, (PUCHAR)&cbObj, sizeof cbObj, &got, 0)) ||
        !BCRYPT_SUCCESS(BCryptGetProperty(alg, BCRYPT_HASH_LENGTH, (PUCHAR)&cbDigest, sizeof cbDigest, &got, 0)) ||
        cbDigest != 32)
        goto done;
    obj = (PUCHAR)malloc(cbObj);
    digest = (PUCHAR)malloc(cbDigest);
    buf = (PUCHAR)malloc(64 * 1024);
    if (!obj || !digest || !buf)
        goto done;
    f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE)
        goto done;
    if (!BCRYPT_SUCCESS(BCryptCreateHash(alg, &hash, obj, cbObj, NULL, 0, 0)))
        goto done;
    for (;;) {
        if (!ReadFile(f, buf, 64 * 1024, &got, NULL))
            goto done;
        if (!got)
            break;
        if (!BCRYPT_SUCCESS(BCryptHashData(hash, buf, got, 0)))
            goto done;
    }
    if (!BCRYPT_SUCCESS(BCryptFinishHash(hash, digest, cbDigest, 0)))
        goto done;
    for (i = 0; i < cbDigest; i++) {
        hex[i * 2] = digits[digest[i] >> 4];
        hex[i * 2 + 1] = digits[digest[i] & 15];
    }
    hex[cbDigest * 2] = 0;
    ok = 1;
done:
    if (hash)
        BCryptDestroyHash(hash);
    if (f != INVALID_HANDLE_VALUE)
        CloseHandle(f);
    free(obj);
    free(digest);
    free(buf);
    if (alg)
        BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

/* the recorded SHA-256 of a backup, without the trailing newline */
static int read_hash_file(const char *path, char hex[65])
{
    FILE *f = fopen(path, "rb");
    size_t n;
    if (!f)
        return 0;
    n = fread(hex, 1, 64, f);
    fclose(f);
    hex[n] = 0;
    while (n && (hex[n - 1] == '\r' || hex[n - 1] == '\n' || hex[n - 1] == ' '))
        hex[--n] = 0;
    return n == 64;
}

static int write_hash_file(const char *path, const char *hex)
{
    FILE *f = fopen(path, "wb");
    if (!f)
        return 0;
    fputs(hex, f);
    fputs("\r\n", f);
    fclose(f);
    return 1;
}

/* The retail 3.19.26.22 client image (build 1649370). */
#define RETAIL_319_SHA256 "36997674b18f2896de5e9d755686f6922af10708f355175714058d0a0172b537"

/* the executable's FileVersion string (retail 3.19.26.22: "1649370"), when its version resource has one */
static int read_exe_build(const char *path, char *out, size_t n)
{
    DWORD dummy = 0, size;
    void *buf, *val;
    UINT len = 0;
    out[0] = 0;
    size = GetFileVersionInfoSizeA(path, &dummy);
    if (!size)
        return 0;
    buf = malloc(size);
    if (!buf)
        return 0;
    if (GetFileVersionInfoA(path, 0, size, buf)) {
        struct r1_translation {
            WORD lang, codepage;
        } *tr;
        if (VerQueryValueA(buf, "\\VarFileInfo\\Translation", &val, &len) && len >= sizeof *tr) {
            char sub[96];
            tr = (struct r1_translation *)val;
            _snprintf(sub, sizeof sub, "\\StringFileInfo\\%04x%04x\\FileVersion", tr->lang, tr->codepage);
            if (VerQueryValueA(buf, sub, &val, &len) && len) {
                _snprintf(out, n, "%s", (const char *)val);
                out[n - 1] = 0;
            }
        }
        if (!out[0] && VerQueryValueA(buf, "\\", &val, &len) && len >= sizeof(VS_FIXEDFILEINFO)) {
            VS_FIXEDFILEINFO *fi = (VS_FIXEDFILEINFO *)val;
            _snprintf(out, n, "%u.%u.%u.%u", HIWORD(fi->dwFileVersionMS), LOWORD(fi->dwFileVersionMS),
                      HIWORD(fi->dwFileVersionLS), LOWORD(fi->dwFileVersionLS));
            out[n - 1] = 0;
        }
    }
    free(buf);
    return out[0] != 0;
}

int game_exe_identity(const char *path, char *build, size_t n)
{
    char hex[65];
    const char *name;
    if (build && n)
        build[0] = 0;
    if (!path || !path[0] || GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES)
        return GAME_EXE_MISSING;
    read_exe_build(path, build, n);
    if (sha256_file(path, hex) && !_stricmp(hex, RETAIL_319_SHA256))
        return GAME_EXE_RETAIL;
    /* inference: the unpacked workspace image is a supported analysis build; it has no fixed retail hash,
     * so its exact name (and a readable file) is what we accept */
    name = strrchr(path, '\\');
    name = name ? name + 1 : path;
    if (!_stricmp(name, "cod319_1649370_unpacked.exe"))
        return GAME_EXE_UNPACKED;
    return GAME_EXE_UNSUPPORTED;
}

/* Install <launcher folder>\src_name as <dir>\dst_name. The first pre-existing file becomes dst_name.orig with
 * its hash recorded in dst_name.orig.sha256; later runs verify that backup before trusting it. */
static int install_guard(const char *dir, const char *dst_name, const char *src_name)
{
    char src[MAX_PATH], dst[MAX_PATH], bak[MAX_PATH], meta[MAX_PATH], shim[MAX_PATH];
    char hsrc[65], hdst[65], hbak[65], saved[65];
    int have_dst, have_bak, dst_is_shim;

    _snprintf(src, sizeof src, "%s%s", g_dir, src_name);
    _snprintf(dst, sizeof dst, "%s\\%s", dir, dst_name);
    _snprintf(bak, sizeof bak, "%s.orig", dst);
    _snprintf(meta, sizeof meta, "%s.sha256", bak);
    _snprintf(shim, sizeof shim, "%s.sha256", dst);
    src[sizeof src - 1] = dst[sizeof dst - 1] = bak[sizeof bak - 1] = meta[sizeof meta - 1] = 0;
    shim[sizeof shim - 1] = 0;

    if (GetFileAttributesA(src) == INVALID_FILE_ATTRIBUTES) {
        say("missing %s (build the guard DLLs with build.bat)\n", src);
        return 0;
    }
    if (!sha256_file(src, hsrc)) {
        say("cannot hash %s (error %lu)\n", src, GetLastError());
        return 0;
    }

    have_dst = GetFileAttributesA(dst) != INVALID_FILE_ATTRIBUTES;
    if (have_dst && sha256_file(dst, hdst) && strcmp(hdst, hsrc) == 0)
        return 1; /* already installed and current */
    have_bak = GetFileAttributesA(bak) != INVALID_FILE_ATTRIBUTES;
    /* a shim installed by an earlier build is replaceable: its own hash is recorded in <dst>.sha256 */
    dst_is_shim = have_dst && read_hash_file(shim, saved) && strcmp(saved, hdst) == 0;

    if (!have_bak) {
        if (have_dst && !dst_is_shim) {
            if (!sha256_file(dst, hdst)) {
                say("cannot hash %s (error %lu)\n", dst, GetLastError());
                return 0;
            }
            if (!CopyFileA(dst, bak, TRUE) || !sha256_file(bak, hbak) || strcmp(hbak, hdst) != 0) {
                say("could not back up %s (error %lu); not touching it\n", dst, GetLastError());
                return 0;
            }
            if (!write_hash_file(meta, hdst))
                say("note: could not record %s; the backup hash will not be checked next time\n", meta);
            say("%s: original saved as %s (sha256 %s)\n", dst_name, bak, hdst);
        }
    } else {
        if (!sha256_file(bak, hbak)) {
            say("cannot hash backup %s (error %lu); not touching %s\n", bak, GetLastError(), dst);
            return 0;
        }
        if (read_hash_file(meta, saved) && strcmp(saved, hbak) != 0) {
            say("%s: backup %s does not match its recorded sha256; refusing to swap\n", dst_name, bak);
            return 0;
        }
        if (have_dst) {
            if (!sha256_file(dst, hdst)) {
                say("cannot hash %s (error %lu)\n", dst, GetLastError());
                return 0;
            }
            if (strcmp(hdst, hbak) != 0 && !dst_is_shim) {
                say("%s exists and is neither the shim nor %s; move it away and relaunch\n", dst, bak);
                return 0;
            }
        }
    }

    if (!CopyFileA(src, dst, FALSE)) {
        say("cannot install %s (error %lu; is the game running?)\n", dst, GetLastError());
        return 0;
    }
    if (!sha256_file(dst, hdst) || strcmp(hdst, hsrc) != 0) {
        say("installed %s does not verify against the build output\n", dst);
        return 0;
    }
    if (!write_hash_file(shim, hsrc))
        say("note: could not record %s; a later shim update will refuse to replace this one\n", shim);
    say("%s: shim installed (sha256 %s)\n", dst_name, hsrc);
    return 1;
}

int launch_game(const struct launch_opts *o)
{
    char name[64], game_dir[MAX_PATH], game_exe[MAX_PATH], extra[512], path[MAX_PATH], dll[MAX_PATH];
    char cmdline[2048], profile[PROFILE_NAME_MAX], bdir[MAX_PATH] = "";
    int have_bdir;
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    WSADATA wsa;
    DWORD pid, code = 0;
    int wait = o->wait, game_skip_intro = o->game_skip_intro;
    char *slash, *exe_name;

    _snprintf(dll, sizeof dll, "%sr1xo.dll", g_dir);
    write_default_ini();
    profile_active(profile, sizeof profile);
    say("profile: %s\n", profile);
    if (GetFileAttributesA(dll) == INVALID_FILE_ATTRIBUTES) {
        say("missing %s\n", dll);
        return 1;
    }

    /* 3.19.26.22: launch the retail client, prepare dwauth.ini / stun.ini / iips.ini / buildconfig.ini / cacert.pem in
     * game_dir (keeping .orig backups), start the local backend on the 3.19 ports (BACKEND_CMD_319),
     * and install the TerSafe shim that loads r1-iips.dll + r1xo.dll in-process. */
    cfg("name", "player", name, sizeof name);
    cfg("game_dir", "", game_dir, sizeof game_dir);
    cfgpath_resolve(g_dir, game_dir, sizeof game_dir);
    if (!game_dir[0]) {
        say("set game_dir in %s to your 3.19.26.22 install folder\n", g_ini);
        return 1;
    }
    cfg("game_exe", "codoMP_client_shipRetail.exe", game_exe, sizeof game_exe);
    if (!game_exe[0])
        _snprintf(game_exe, sizeof game_exe, "codoMP_client_shipRetail.exe");
    cfg("game_args", "", extra, sizeof extra);
    if (strchr(game_exe, ':') || game_exe[0] == '\\') /* absolute path, else a name under game_dir */
        _snprintf(path, sizeof path, "%s", game_exe);
    else
        _snprintf(path, sizeof path, "%s\\%s", game_dir, game_exe);
    /* An older r1xo.ini pointing at cod319_1649370_unpacked.exe falls back to the retail exe on a clean install. */
    if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES &&
        !_stricmp(game_exe, "cod319_1649370_unpacked.exe")) {
        char retail[MAX_PATH];
        _snprintf(retail, sizeof retail, "%s\\codoMP_client_shipRetail.exe", game_dir);
        if (GetFileAttributesA(retail) != INVALID_FILE_ATTRIBUTES) {
            _snprintf(game_exe, sizeof game_exe, "codoMP_client_shipRetail.exe");
            _snprintf(path, sizeof path, "%s", retail);
            say("319: %s has no unpacked exe; using retail codoMP_client_shipRetail.exe\n", game_dir);
        }
    }
    if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) {
        say("missing 3.19 client image %s (set game_exe in %s)\n", path, g_ini);
        return 1;
    }
    {
        char build[32];
        int kind = game_exe_identity(path, build, sizeof build);
        if (kind != GAME_EXE_RETAIL && kind != GAME_EXE_UNPACKED) {
            say("319: %s is not a verified 3.19.26.22 client (%s); set game_exe in %s\n", path,
                kind == GAME_EXE_MISSING ? "missing" : "unsupported build", g_ini);
            return 1;
        }
        say("319: build %s%s (%s)\n", build[0] ? build : "unknown",
            kind == GAME_EXE_UNPACKED ? ", unpacked image accepted" : "", path);
    }
    exe_name = (slash = strrchr(path, '\\')) ? slash + 1 : path;
    _snprintf(cmdline, sizeof cmdline, "\"%s\" -q %s", path, extra);
    add_video_args(cmdline, sizeof cmdline);

    if ((pid = running_client(exe_name)) != 0) {
        say("the client is already running (pid %lu); close it first\n", pid);
        return 1;
    }

    ensure_branding_assets(game_dir);

    WSAStartup(MAKEWORD(2, 2), &wsa);

    have_bdir = backend_dir(bdir, sizeof bdir);
    /* Loopback Demonware + IIPS config for 3.19 (stock files backed up as .orig on first launch). */
    _snprintf(path, sizeof path, "%s\\dwauth.ini", game_dir);
    ensure_file(path, "127.0.0.1 3075\r\n127.0.0.1 8443\r\n0x03EA\r\n");
    _snprintf(path, sizeof path, "%s\\stun.ini", game_dir);
    ensure_file(path, "127.0.0.1\r\n");
    _snprintf(path, sizeof path, "%s\\iips.ini", game_dir);
    ensure_file(path, "enable_iips=1\r\niips_url=\"http://127.0.0.1/\"\r\n");
    /* The version line the game shows is composed by its own Com_Init from buildconfig.ini (main_version, stream,
     * build_version, build_version_column) plus the compiled build stamp, and drawn by the lobby UI from dvar
     * "version". These are the retail defaults with our name; r1xo.dll hooks that composition before Com_Init
     * (and replaces the dvar after start-up only if the site is not recognised). */
    _snprintf(path, sizeof path, "%s\\buildconfig.ini", game_dir);
    ensure_file(path, "build_version=release\r\nbuild_version_column=2\r\nstream=release\r\nmain_version=" BRAND_NAME "\r\n");
    if (have_bdir)
        SetEnvironmentVariableA("R1MOD_BACKEND_DIR", bdir);
    switch (backend_start(name, 8443, 3075, "backend_cmd", BACKEND_CMD_319)) {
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

    /* inherited by the game; read by r1xo.dll in DllMain */
    if (game_skip_intro < 0)
        game_skip_intro = r1cfg_int(g_ini, "game_skip_intro", 0) != 0;
    SetEnvironmentVariableA("R1MOD_SKIP_INTRO", game_skip_intro ? "1" : NULL);
    if (o->connect_target && o->connect_target[0]) {
        SetEnvironmentVariableA("R1XO_CONNECT", o->connect_target);
        say("auto-connect target: %s\n", o->connect_target);
    } else {
        SetEnvironmentVariableA("R1XO_CONNECT", NULL);
    }

    /* codoMP_client_shipRetail.exe statically imports codoMP_client_shipRetailBase.dll -> libcef.dll ->
     * VERSION.dll (not a KnownDLL), so <game>\version.dll loads r1-iips.dll + r1xo.dll before the packer's
     * entry point runs. TerSafe.dll stays 100% stock retail; r1xo.dll neuters it in-process. IIPSHostApp.exe
     * also statically imports VERSION.dll, so <game>\IIPS\version.dll loads r1-iips.dll into it. */
    if (!install_guard(game_dir, "version.dll", "r1-version.dll"))
        return 1;
    {
        char iips_dir[MAX_PATH], iips_dll[MAX_PATH];
        _snprintf(iips_dir, sizeof iips_dir, "%s\\IIPS", game_dir);
        iips_dir[sizeof iips_dir - 1] = 0;
        if (GetFileAttributesA(iips_dir) != INVALID_FILE_ATTRIBUTES &&
            !install_guard(iips_dir, "version.dll", "r1-version.dll"))
            return 1;
        _snprintf(iips_dll, sizeof iips_dll, "%sr1-iips.dll", g_dir);
        iips_dll[sizeof iips_dll - 1] = 0;
        if (GetFileAttributesA(iips_dll) == INVALID_FILE_ATTRIBUTES)
            say("missing %s: the 3.19 client will need administrator rights\n", iips_dll);
    }

    /* inherited by the game: the proxy loads r1-iips.dll + r1xo.dll from R1MOD_HOME only for this exe */
    SetEnvironmentVariableA("R1MOD_HOME", g_dir);
    SetEnvironmentVariableA("R1MOD_GAME_DIR", game_dir); /* r1-iips.dll: <game>\IIPS\ gets the hooks */
    SetEnvironmentVariableA("R1MOD_TARGET_EXE", exe_name);
    SetEnvironmentVariableA("R1MOD_RUNTIME_UNPACK_319", "1");
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    say("---- client command: %s\n", cmdline);
    if (!CreateProcessA(path, cmdline, NULL, NULL, FALSE, 0, NULL, game_dir, &si, &pi)) {
        say("could not start %s (error %lu)\n", path, GetLastError());
        return 1;
    }
    say("client: pid %lu, player \"%s\"\n", pi.dwProcessId, name);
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

static int valid_connect_target(const char *s)
{
    const char *colon = NULL, *p;
    size_t host_len;
    if (!s || !s[0] || strlen(s) > 128)
        return 0;
    for (p = s; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == ':') {
            if (colon)
                return 0;
            colon = p;
        } else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
                     (c >= 'A' && c <= 'Z') || c == '.' || c == '-' || c == '_')) {
            return 0;
        }
    }
    host_len = colon ? (size_t)(colon - s) : strlen(s);
    if (host_len == 0 || host_len > 96)
        return 0;
    if (colon) {
        long port = 0;
        if (!colon[1])
            return 0;
        for (p = colon + 1; *p; p++) {
            if (*p < '0' || *p > '9')
                return 0;
            port = port * 10 + (*p - '0');
            if (port > 65535)
                return 0;
        }
        if (port <= 0 || port > 65535)
            return 0;
    }
    return 1;
}

static void usage(void)
{
    say("usage: r1xo.exe [options]\n"
        "  with no options, started from Explorer, Steam or Proton: opens the launcher window;\n"
        "  started from a terminal, or with any launch option: launches from the command line\n"
        "\n"
        "  --gui                 open the launcher window (with --profile / --set applied first)\n"
        "  --cli                 launch without the window\n"
        "  --connect <ip[:port]> launch and auto-join the given server once in the lobby\n"
        "  --version             print version, channel, and r1_compat and exit\n"
        "  --profile <name>      make <name> the active profile (a new name copies the active one)\n"
        "  --list-profiles       list the profiles (* = active) and exit\n"
        "  --set <key>=<value>   change an [r1xo] setting in the active profile (repeatable, saved)\n"
        "  --no-launch           apply --profile / --set and exit without launching\n"
        "  --skip-intro | --intro  skip or play the start-up videos (default: game_skip_intro=)\n"
        "  --no-wait             return once the client is started instead of waiting for it to exit\n"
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
    struct launch_opts o = {1, -1, NULL};
    const char *profile = NULL, *sets[64];
    char wine[64], *slash;
    int i, nsets = 0, gui = -1, list = 0, no_launch = 0;

    GetModuleFileNameA(NULL, g_dir, sizeof g_dir);
    slash = strrchr(g_dir, '\\');
    if (slash)
        slash[1] = 0;
    _snprintf(g_ini, sizeof g_ini, "%s" R1CFG_FILE, g_dir);
    r1cfg_migrate();

    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "--no-wait"))
            o.wait = 0;
        else if (!strcmp(a, "--skip-intro"))
            o.game_skip_intro = 1;
        else if (!strcmp(a, "--intro"))
            o.game_skip_intro = 0;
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
        else if (!strncmp(a, "--connect=", 10))
            o.connect_target = a + 10;
        else if (!strcmp(a, "--connect")) {
            if (i + 1 >= argc) {
                say("--connect requires an <ip[:port]> argument\n");
                return 2;
            }
            o.connect_target = argv[++i];
        } else if (!strcmp(a, "--version") || !strcmp(a, "-V")) {
            say("r1xo %s (channel=%s, compat=%d)\n", R1_VERSION_LONG, R1_BUILD_CHANNEL, R1_COMPAT);
            return 0;
        } else if (!strcmp(a, "--help") || !strcmp(a, "-h") || !strcmp(a, "/?")) {
            usage();
            return 0;
        } else {
            say("unknown option %s\n\n", a);
            usage();
            return 2;
        }
    }
    if (o.connect_target && !valid_connect_target(o.connect_target)) {
        say("invalid --connect target \"%s\" (expected <host[:port]>)\n", o.connect_target);
        return 2;
    }
    if (gui < 0)
        gui = argc == 1 && own_console();

    if (!gui) {
        say(BRAND_LAUNCHER_TITLE " %s\n", R1_VERSION_LONG);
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
        r1cfg_set(g_ini, key, eq + 1);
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
