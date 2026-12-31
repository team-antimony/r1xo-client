/* ---- HTTP FastDL downloader & join preflight (3.19) ----
 * Queries a server's `getinfo` for `r1_fastdl`, `r1_clientMod`, and `r1_usermap` before joining.
 * When a required client mod or usermap is missing/outdated, downloads files asynchronously over
 * WinHTTP on a worker thread, verifies SHA-256 (against manifest.json) and IWff magic for .ff
 * files, atomically moves files into place, updates the render-thread progress overlay, rescans
 * usermaps / activates the client mod (auto-loading mod.ff), and resumes the join.
 */
#ifndef FASTDL_STANDALONE
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"
#else
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#endif

#include <winsock2.h>
#include <ws2tcpip.h>
#include <winhttp.h>
#include <bcrypt.h>

#include "fastdl.h"

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "bcrypt.lib")

/* ---------- Pure validation & crypto helpers ---------- */

int fastdl_valid_url(const char *url)
{
    size_t len, i;
    int http, https;
    const char *host;
    if (!url || !url[0])
        return 0;
    http = (_strnicmp(url, "http://", 7) == 0);
    https = (_strnicmp(url, "https://", 8) == 0);
    if (!http && !https)
        return 0;
    len = strlen(url);
    if (len < (size_t)(https ? 9 : 8) || len >= 512)
        return 0;
    host = url + (https ? 8 : 7);
    if (!host[0] || host[0] == '/' || host[0] == ':' || host[0] == '@')
        return 0;
    for (i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)url[i];
        if (c <= 0x20 || c >= 0x7F || c == '\\' || c == '"' || c == ';' || c == '<' || c == '>')
            return 0;
    }
    return 1;
}

int fastdl_valid_pkg_name(const char *name)
{
    size_t len, i;
    if (!name || !name[0])
        return 0;
    len = strlen(name);
    if (len == 0 || len >= 64)
        return 0;
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0 || strstr(name, "..") != NULL)
        return 0;
    for (i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)name[i];
        if (!(isalnum(c) || c == '_' || c == '-' || c == '.'))
            return 0;
    }
    return 1;
}

int fastdl_valid_rel_path(const char *rel)
{
    static const char *const allowed_exts[] = { ".ff", ".iwi", ".iwd", ".gfx", ".cfg", ".wav", ".mp3", ".txt" };
    size_t len, i, ext_idx;
    const char *slash, *dot, *base;

    if (!rel || !rel[0])
        return 0;
    len = strlen(rel);
    if (len >= 240 || rel[0] == '/' || rel[0] == '\\')
        return 0;
    if (_stricmp(rel, "manifest.json") == 0)
        return 0;
    if (strchr(rel, ':') || strchr(rel, '\\'))
        return 0;

    for (i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)rel[i];
        if (c <= 0x20 || c >= 0x7F || c == '"' || c == '\'' || c == '?' || c == '*' || c == '|' || c == '<' || c == '>')
            return 0;
        /* Reject empty path segments or ".." segments */
        if (c == '/' && (i + 1 >= len || rel[i + 1] == '/'))
            return 0;
        if (c == '.' && (i == 0 || rel[i - 1] == '/')) {
            if (rel[i + 1] == '\0' || rel[i + 1] == '/')
                return 0;
            if (rel[i + 1] == '.' && (rel[i + 2] == '\0' || rel[i + 2] == '/'))
                return 0;
        }
    }

    slash = strrchr(rel, '/');
    base = slash ? slash + 1 : rel;
    if (!base[0])
        return 0;
    dot = strrchr(base, '.');
    if (dot) {
        for (ext_idx = 0; ext_idx < sizeof(allowed_exts) / sizeof(allowed_exts[0]); ++ext_idx) {
            if (_stricmp(dot, allowed_exts[ext_idx]) == 0)
                return 1;
        }
        return 0;
    }

    /* Extensionless streamed XModels are only allowed directly under models/<name>. */
    if (_strnicmp(rel, "models/", 7) == 0 && strchr(rel + 7, '/') == NULL && fastdl_valid_pkg_name(rel + 7))
        return 1;

    return 0;
}

int fastdl_check_ff_magic(const unsigned char *buf, size_t len)
{
    if (!buf || len < 8)
        return 0;
    return memcmp(buf, "IWff0100", 8) == 0 || memcmp(buf, "IWffu100", 8) == 0;
}

static int is_hex64(const char *s)
{
    int i;
    if (!s || strlen(s) != 64)
        return 0;
    for (i = 0; i < 64; ++i) {
        if (!isxdigit((unsigned char)s[i]))
            return 0;
    }
    return 1;
}

static void hex_encode_lower(const unsigned char *in, size_t n, char *out)
{
    static const char hex[] = "0123456789abcdef";
    size_t i;
    for (i = 0; i < n; ++i) {
        out[i * 2] = hex[(in[i] >> 4) & 0xF];
        out[i * 2 + 1] = hex[in[i] & 0xF];
    }
    out[n * 2] = '\0';
}

int fastdl_sha256_file(const char *path, char out_hex[65])
{
    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_HASH_HANDLE hash = NULL;
    DWORD obj_len = 0, cb = 0;
    unsigned char *obj = NULL;
    unsigned char digest[32];
    unsigned char buf[65536];
    FILE *f = NULL;
    size_t got;
    int ok = 0;

    if (!path || !out_hex)
        return 0;
    out_hex[0] = '\0';
    f = fopen(path, "rb");
    if (!f)
        return 0;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0) != 0)
        goto done;
    if (BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, (PUCHAR)&obj_len, sizeof(obj_len), &cb, 0) != 0)
        goto done;
    obj = (unsigned char *)malloc(obj_len);
    if (!obj)
        goto done;
    if (BCryptCreateHash(alg, &hash, obj, obj_len, NULL, 0, 0) != 0)
        goto done;
    while ((got = fread(buf, 1, sizeof(buf), f)) > 0) {
        if (BCryptHashData(hash, buf, (ULONG)got, 0) != 0)
            goto done;
    }
    if (ferror(f))
        goto done;
    if (BCryptFinishHash(hash, digest, sizeof(digest), 0) != 0)
        goto done;
    hex_encode_lower(digest, sizeof(digest), out_hex);
    ok = 1;
done:
    if (hash) BCryptDestroyHash(hash);
    if (obj) free(obj);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    if (f) fclose(f);
    return ok;
}

/* ---------- Minimal bounded JSON manifest parser ---------- */

static const char *skip_ws(const char *p)
{
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
        ++p;
    return p;
}

static const char *parse_json_str(const char *p, char *out, size_t out_sz)
{
    size_t n = 0;
    p = skip_ws(p);
    if (*p != '"')
        return NULL;
    ++p;
    while (*p && *p != '"') {
        char ch = *p++;
        if (ch == '\\') {
            if (!*p)
                return NULL;
            ch = *p++;
            if (ch == 'n') ch = '\n';
            else if (ch == 'r') ch = '\r';
            else if (ch == 't') ch = '\t';
            else if (ch != '"' && ch != '\\' && ch != '/')
                return NULL;
        }
        if (out && n + 1 < out_sz)
            out[n++] = ch;
    }
    if (*p != '"')
        return NULL;
    if (out && out_sz)
        out[n] = '\0';
    return p + 1;
}

static const char *skip_json_value(const char *p)
{
    p = skip_ws(p);
    if (*p == '"')
        return parse_json_str(p, NULL, 0);
    if (*p == '{' || *p == '[') {
        char open = *p, close = (open == '{') ? '}' : ']';
        int depth = 1;
        ++p;
        while (*p && depth > 0) {
            if (*p == '"') {
                p = parse_json_str(p, NULL, 0);
                if (!p) return NULL;
                continue;
            }
            if (*p == open) ++depth;
            else if (*p == close) --depth;
            ++p;
        }
        return depth == 0 ? p : NULL;
    }
    while (*p && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n')
        ++p;
    return p;
}

int fastdl_parse_manifest(const char *json, fastdl_entry_t *out, int max_out, unsigned __int64 max_file_bytes)
{
    const char *p;
    int count = 0;

    if (!json || !out || max_out <= 0)
        return -1;
    p = strstr(json, "\"files\"");
    if (!p)
        return -1;
    p = strchr(p + 7, '[');
    if (!p)
        return -1;
    ++p;

    for (;;) {
        p = skip_ws(p);
        if (*p == ']')
            return count;
        if (*p != '{')
            return -1;
        ++p;

        fastdl_entry_t e;
        memset(&e, 0, sizeof(e));
        for (;;) {
            char key[32];
            p = skip_ws(p);
            if (*p == '}') {
                ++p;
                break;
            }
            p = parse_json_str(p, key, sizeof(key));
            if (!p) return -1;
            p = skip_ws(p);
            if (*p != ':') return -1;
            p = skip_ws(p + 1);

            if (strcmp(key, "path") == 0) {
                p = parse_json_str(p, e.path, sizeof(e.path));
                if (!p) return -1;
            } else if (strcmp(key, "sha256") == 0) {
                p = parse_json_str(p, e.sha256, sizeof(e.sha256));
                if (!p) return -1;
                _strlwr(e.sha256);
            } else if (strcmp(key, "size") == 0) {
                char *end = NULL;
                if (!isdigit((unsigned char)*p)) return -1;
                e.size = _strtoui64(p, &end, 10);
                if (!end || end == p) return -1;
                p = end;
            } else {
                p = skip_json_value(p);
                if (!p) return -1;
            }

            p = skip_ws(p);
            if (*p == ',')
                ++p;
            else if (*p != '}')
                return -1;
        }

        if (!fastdl_valid_rel_path(e.path))
            return -1;
        if (e.sha256[0] && !is_hex64(e.sha256))
            return -1;
        if (max_file_bytes > 0 && e.size > max_file_bytes)
            return -1;
        if (count >= max_out)
            return -1;
        out[count++] = e;

        p = skip_ws(p);
        if (*p == ',')
            ++p;
        else if (*p != ']')
            return -1;
    }
}

/* ---------- WinHTTP streaming downloader ---------- */

static void mkdir_p_win(const char *dir)
{
    char buf[MAX_PATH * 2];
    size_t i, n;
    if (!dir || !dir[0])
        return;
    n = strlen(dir);
    if (n >= sizeof(buf))
        return;
    memcpy(buf, dir, n + 1);
    for (i = 0; i < n; ++i)
        if (buf[i] == '/') buf[i] = '\\';
    for (i = 1; i < n; ++i) {
        if (buf[i] == '\\') {
            if (i == 2 && buf[1] == ':')
                continue;
            buf[i] = '\0';
            CreateDirectoryA(buf, NULL);
            buf[i] = '\\';
        }
    }
    CreateDirectoryA(buf, NULL);
}

static void ensure_parent_dir(const char *filepath)
{
    char dir[MAX_PATH * 2];
    char *sep;
    _snprintf(dir, sizeof(dir), "%s", filepath);
    dir[sizeof(dir) - 1] = '\0';
    sep = strrchr(dir, '\\');
    if (!sep) sep = strrchr(dir, '/');
    if (sep) {
        *sep = '\0';
        mkdir_p_win(dir);
    }
}

static void set_err(char *buf, size_t sz, const char *msg)
{
    if (buf && sz) {
        _snprintf(buf, sz, "%s", msg);
        buf[sz - 1] = '\0';
    }
}

int fastdl_download_http(const char *url, const char *dest_path,
                         unsigned __int64 max_bytes, const char *expected_sha256,
                         int check_ff_magic, volatile LONG *cancel_flag,
                         fastdl_progress_cb cb, void *cb_ctx,
                         fastdl_status_t *st_inout,
                         char *err_buf, size_t err_sz)
{
    wchar_t wurl[1024], whost[256], wpath[768];
    URL_COMPONENTSW uc;
    HINTERNET hSession = NULL, hConnect = NULL, hRequest = NULL;
    DWORD status_code = 0, status_sz = sizeof(status_code);
    DWORD redir_policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    wchar_t clen_buf[32];
    DWORD clen_sz = sizeof(clen_buf);
    unsigned __int64 content_len = 0, got_total = 0;
    char part_path[MAX_PATH * 2];
    FILE *f = NULL;
    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_HASH_HANDLE hash = NULL;
    unsigned char *hash_obj = NULL;
    DWORD obj_len = 0, cb_prop = 0;
    unsigned char magic_head[8];
    size_t magic_got = 0;
    unsigned char chunk[32768];
    ULONGLONG start_ms = GetTickCount64(), last_cb_ms = 0;
    int ok = 0;

    if (!fastdl_valid_url(url) || !dest_path || !dest_path[0]) {
        set_err(err_buf, err_sz, "invalid URL or destination path");
        return 0;
    }
    if (MultiByteToWideChar(CP_UTF8, 0, url, -1, wurl, (int)(sizeof(wurl) / sizeof(wurl[0]))) <= 0) {
        set_err(err_buf, err_sz, "URL encoding error");
        return 0;
    }

    memset(&uc, 0, sizeof(uc));
    uc.dwStructSize = sizeof(uc);
    uc.lpszHostName = whost;
    uc.dwHostNameLength = (DWORD)(sizeof(whost) / sizeof(whost[0]));
    uc.lpszUrlPath = wpath;
    uc.dwUrlPathLength = (DWORD)(sizeof(wpath) / sizeof(wpath[0]));
    if (!WinHttpCrackUrl(wurl, 0, 0, &uc) ||
        (uc.nScheme != INTERNET_SCHEME_HTTP && uc.nScheme != INTERNET_SCHEME_HTTPS)) {
        set_err(err_buf, err_sz, "unsupported URL scheme (only http/https allowed)");
        return 0;
    }

    hSession = WinHttpOpen(L"r1xo-fastdl/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                           WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) {
        set_err(err_buf, err_sz, "WinHttpOpen failed");
        goto done;
    }
    WinHttpSetTimeouts(hSession, 10000, 10000, 15000, 30000);
    WinHttpSetOption(hSession, WINHTTP_OPTION_REDIRECT_POLICY, &redir_policy, sizeof(redir_policy));

    hConnect = WinHttpConnect(hSession, whost, uc.nPort, 0);
    if (!hConnect) {
        set_err(err_buf, err_sz, "HTTP connect failed");
        goto done;
    }
    hRequest = WinHttpOpenRequest(hConnect, L"GET", wpath[0] ? wpath : L"/", NULL,
                                  WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                  (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0);
    if (!hRequest) {
        set_err(err_buf, err_sz, "HTTP request creation failed");
        goto done;
    }
    if (!WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(hRequest, NULL)) {
        set_err(err_buf, err_sz, "HTTP request failed or timed out");
        goto done;
    }
    if (!WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status_code, &status_sz, WINHTTP_NO_HEADER_INDEX)) {
        set_err(err_buf, err_sz, "HTTP status query failed");
        goto done;
    }
    if (status_code != 200) {
        char msg[64];
        _snprintf(msg, sizeof(msg), "HTTP status %lu", (unsigned long)status_code);
        set_err(err_buf, err_sz, msg);
        ok = -(int)status_code; /* negative HTTP status lets caller detect 404 */
        goto done;
    }
    if (WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_CONTENT_LENGTH,
                            WINHTTP_HEADER_NAME_BY_INDEX, clen_buf, &clen_sz, WINHTTP_NO_HEADER_INDEX)) {
        content_len = _wcstoui64(clen_buf, NULL, 10);
        if (max_bytes > 0 && content_len > max_bytes) {
            set_err(err_buf, err_sz, "file exceeds maximum allowed download size");
            goto done;
        }
    }

    ensure_parent_dir(dest_path);
    if (_snprintf(part_path, sizeof(part_path), "%s.part", dest_path) >= (int)sizeof(part_path)) {
        set_err(err_buf, err_sz, "destination path too long");
        goto done;
    }
    f = fopen(part_path, "wb");
    if (!f) {
        set_err(err_buf, err_sz, "could not create .part file");
        goto done;
    }

    if (expected_sha256 && expected_sha256[0]) {
        if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0) != 0 ||
            BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, (PUCHAR)&obj_len, sizeof(obj_len), &cb_prop, 0) != 0) {
            set_err(err_buf, err_sz, "SHA-256 init failed");
            goto done;
        }
        hash_obj = (unsigned char *)malloc(obj_len);
        if (!hash_obj || BCryptCreateHash(alg, &hash, hash_obj, obj_len, NULL, 0, 0) != 0) {
            set_err(err_buf, err_sz, "SHA-256 hash create failed");
            goto done;
        }
    }

    unsigned __int64 base_total_done = st_inout ? st_inout->total_done : 0;
    if (st_inout && content_len > 0)
        st_inout->file_total = content_len;

    for (;;) {
        DWORD avail = 0, read_now = 0;
        if (cancel_flag && InterlockedCompareExchange(cancel_flag, 0, 0) != 0) {
            set_err(err_buf, err_sz, "cancelled by user");
            goto done;
        }
        if (!WinHttpQueryDataAvailable(hRequest, &avail)) {
            set_err(err_buf, err_sz, "HTTP read error");
            goto done;
        }
        if (avail == 0)
            break;
        if (avail > sizeof(chunk))
            avail = sizeof(chunk);
        if (!WinHttpReadData(hRequest, chunk, avail, &read_now)) {
            set_err(err_buf, err_sz, "HTTP read failed");
            goto done;
        }
        if (read_now == 0)
            break;
        got_total += read_now;
        if (max_bytes > 0 && got_total > max_bytes) {
            set_err(err_buf, err_sz, "stream exceeded maximum allowed file size");
            goto done;
        }
        if (check_ff_magic && magic_got < sizeof(magic_head)) {
            size_t take = sizeof(magic_head) - magic_got;
            if (take > read_now) take = read_now;
            memcpy(magic_head + magic_got, chunk, take);
            magic_got += take;
        }
        if (fwrite(chunk, 1, read_now, f) != read_now) {
            set_err(err_buf, err_sz, "disk write error");
            goto done;
        }
        if (hash && BCryptHashData(hash, chunk, read_now, 0) != 0) {
            set_err(err_buf, err_sz, "SHA-256 update failed");
            goto done;
        }
        if (cb && st_inout) {
            ULONGLONG now = GetTickCount64();
            st_inout->file_done = got_total;
            st_inout->total_done = base_total_done + got_total;
            if (now - last_cb_ms >= 50) {
                double secs = (now > start_ms) ? ((double)(now - start_ms) / 1000.0) : 0.001;
                double bps = (double)got_total / secs;
                st_inout->speed_mbps = bps / (1024.0 * 1024.0);
                if (bps > 1.0) {
                    unsigned __int64 rem = 0;
                    if (st_inout->total_bytes > st_inout->total_done)
                        rem = st_inout->total_bytes - st_inout->total_done;
                    else if (st_inout->file_total > got_total)
                        rem = st_inout->file_total - got_total;
                    st_inout->eta_seconds = (double)rem / bps;
                } else {
                    st_inout->eta_seconds = -1.0;
                }
                cb(st_inout, cb_ctx);
                last_cb_ms = now;
            }
        }
    }

    fclose(f);
    f = NULL;

    if (check_ff_magic && !fastdl_check_ff_magic(magic_head, magic_got)) {
        set_err(err_buf, err_sz, "invalid .ff fastfile magic header");
        goto done;
    }
    if (hash) {
        unsigned char digest[32];
        char got_hex[65];
        if (BCryptFinishHash(hash, digest, sizeof(digest), 0) != 0) {
            set_err(err_buf, err_sz, "SHA-256 finish failed");
            goto done;
        }
        hex_encode_lower(digest, sizeof(digest), got_hex);
        if (_stricmp(got_hex, expected_sha256) != 0) {
            set_err(err_buf, err_sz, "SHA-256 mismatch (file tampered or corrupt)");
            goto done;
        }
    }
    if (!MoveFileExA(part_path, dest_path, MOVEFILE_REPLACE_EXISTING)) {
        set_err(err_buf, err_sz, "atomic rename into place failed");
        goto done;
    }
    ok = 1;

done:
    if (f) fclose(f);
    if (ok != 1 && part_path[0]) DeleteFileA(part_path);
    if (hash) BCryptDestroyHash(hash);
    if (hash_obj) free(hash_obj);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    if (hRequest) WinHttpCloseHandle(hRequest);
    if (hConnect) WinHttpCloseHandle(hConnect);
    if (hSession) WinHttpCloseHandle(hSession);
    return ok;
}

static int rel_is_ff(const char *rel)
{
    size_t n = strlen(rel);
    return n > 3 && _stricmp(rel + n - 3, ".ff") == 0;
}

int fastdl_sync_package(const char *base_url, int is_usermap, const char *pkg_name,
                        const char *dest_root,
                        unsigned __int64 max_file_bytes, unsigned __int64 max_total_bytes,
                        volatile LONG *cancel_flag,
                        fastdl_progress_cb cb, void *cb_ctx,
                        const char *server_name,
                        char *err_buf, size_t err_sz)
{
    const char *kind = is_usermap ? "usermaps" : "mods";
    char manifest_url[768], manifest_tmp[MAX_PATH * 2];
    fastdl_entry_t *entries = NULL;
    int entry_count = 0, i, r;
    unsigned __int64 total_bytes = 0, done_bytes = 0;
    fastdl_status_t st;

    if (!fastdl_valid_url(base_url) || !fastdl_valid_pkg_name(pkg_name) || !dest_root || !dest_root[0]) {
        set_err(err_buf, err_sz, "invalid FastDL parameters");
        return 0;
    }

    memset(&st, 0, sizeof(st));
    st.active = 1;
    _snprintf(st.server_name, sizeof(st.server_name), "%s", server_name ? server_name : "");
    _snprintf(st.pkg_label, sizeof(st.pkg_label), "%s/%s", kind, pkg_name);
    _snprintf(st.current_file, sizeof(st.current_file), "manifest.json");
    _snprintf(st.status_text, sizeof(st.status_text), "Fetching manifest...");
    if (cb) cb(&st, cb_ctx);

    _snprintf(manifest_url, sizeof(manifest_url), "%s/%s/%s/manifest.json", base_url, kind, pkg_name);
    _snprintf(manifest_tmp, sizeof(manifest_tmp), "%s\\%s\\.fastdl_manifest.tmp", dest_root, pkg_name);
    r = fastdl_download_http(manifest_url, manifest_tmp, 1024 * 1024, NULL, 0,
                             cancel_flag, NULL, NULL, NULL, err_buf, err_sz);

    entries = (fastdl_entry_t *)calloc(FASTDL_MAX_FILES, sizeof(*entries));
    if (!entries) {
        DeleteFileA(manifest_tmp);
        set_err(err_buf, err_sz, "out of memory");
        return 0;
    }

    if (r == 1) {
        FILE *mf = fopen(manifest_tmp, "rb");
        long mlen = 0;
        char *mjson = NULL;
        if (mf && !fseek(mf, 0, SEEK_END) && (mlen = ftell(mf)) > 0 && mlen <= 1024 * 1024 && !fseek(mf, 0, SEEK_SET)) {
            mjson = (char *)malloc((size_t)mlen + 1);
            if (mjson && fread(mjson, 1, (size_t)mlen, mf) == (size_t)mlen) {
                mjson[mlen] = '\0';
                entry_count = fastdl_parse_manifest(mjson, entries, FASTDL_MAX_FILES, max_file_bytes);
            }
            free(mjson);
        }
        if (mf) fclose(mf);
        DeleteFileA(manifest_tmp);
        if (entry_count < 0) {
            free(entries);
            set_err(err_buf, err_sz, "invalid or unsafe manifest.json");
            return 0;
        }
    } else if (r == -404) {
        /* Single-file fallback when no manifest.json is hosted */
        entry_count = 1;
        if (is_usermap)
            _snprintf(entries[0].path, sizeof(entries[0].path), "%s.ff", pkg_name);
        else
            _snprintf(entries[0].path, sizeof(entries[0].path), "mod.ff");
        entries[0].size = 0;
        entries[0].sha256[0] = '\0';
    } else {
        DeleteFileA(manifest_tmp);
        free(entries);
        return 0;
    }

    for (i = 0; i < entry_count; ++i)
        total_bytes += entries[i].size;
    if (max_total_bytes > 0 && total_bytes > max_total_bytes) {
        free(entries);
        set_err(err_buf, err_sz, "package exceeds maximum total download size");
        return 0;
    }

    st.file_count = entry_count;
    st.total_bytes = total_bytes;

    for (i = 0; i < entry_count; ++i) {
        char file_url[1024], dest_file[MAX_PATH * 2], rel_win[260], *q;
        char have_hex[65];

        if (cancel_flag && InterlockedCompareExchange(cancel_flag, 0, 0) != 0) {
            free(entries);
            set_err(err_buf, err_sz, "cancelled by user");
            return 0;
        }

        _snprintf(rel_win, sizeof(rel_win), "%s", entries[i].path);
        rel_win[sizeof(rel_win) - 1] = '\0';
        for (q = rel_win; *q; ++q)
            if (*q == '/') *q = '\\';

        _snprintf(dest_file, sizeof(dest_file), "%s\\%s\\%s", dest_root, pkg_name, rel_win);
        dest_file[sizeof(dest_file) - 1] = '\0';

        /* Skip if file already exists with matching SHA-256 (or exists in fallback mode without hash). */
        if (GetFileAttributesA(dest_file) != INVALID_FILE_ATTRIBUTES) {
            if (!entries[i].sha256[0] ||
                (fastdl_sha256_file(dest_file, have_hex) && _stricmp(have_hex, entries[i].sha256) == 0)) {
                done_bytes += entries[i].size;
                continue;
            }
        }

        st.file_index = i + 1;
        st.file_done = 0;
        st.file_total = entries[i].size;
        st.total_done = done_bytes;
        _snprintf(st.current_file, sizeof(st.current_file), "%s", entries[i].path);
        _snprintf(st.status_text, sizeof(st.status_text), "Downloading %d/%d", i + 1, entry_count);
        if (cb) cb(&st, cb_ctx);

        _snprintf(file_url, sizeof(file_url), "%s/%s/%s/%s", base_url, kind, pkg_name, entries[i].path);
        r = fastdl_download_http(file_url, dest_file, max_file_bytes,
                                 entries[i].sha256[0] ? entries[i].sha256 : NULL,
                                 rel_is_ff(entries[i].path),
                                 cancel_flag, cb, cb_ctx, &st, err_buf, err_sz);
        if (r != 1) {
            free(entries);
            return 0;
        }
        st.downloaded_count++;
        done_bytes += (entries[i].size > 0) ? entries[i].size : st.file_done;
        st.total_done = done_bytes;
        if (cb) cb(&st, cb_ctx);
    }

    free(entries);
    return 1;
}

#ifndef FASTDL_STANDALONE

/* ---------- Client runtime state, join preflight & console commands ---------- */

static CRITICAL_SECTION g_fdl_lock;
static int g_fdl_lock_init;
static fastdl_status_t g_fdl_status;
static volatile LONG g_fdl_busy;
static volatile LONG g_fdl_cancel;
static unsigned char *g_allow_dvar;

static void ensure_lock(void)
{
    if (!g_fdl_lock_init) {
        InitializeCriticalSection(&g_fdl_lock);
        g_fdl_lock_init = 1;
    }
}

static void publish_status(const fastdl_status_t *st, void *ctx)
{
    (void)ctx;
    ensure_lock();
    EnterCriticalSection(&g_fdl_lock);
    g_fdl_status = *st;
    LeaveCriticalSection(&g_fdl_lock);
}

static void clear_status(void)
{
    ensure_lock();
    EnterCriticalSection(&g_fdl_lock);
    memset(&g_fdl_status, 0, sizeof(g_fdl_status));
    LeaveCriticalSection(&g_fdl_lock);
}

int fastdl_is_active(void)
{
    return InterlockedCompareExchange(&g_fdl_busy, 0, 0) != 0;
}

int fastdl_ui_visible(void)
{
    int vis;
    if (fastdl_is_active())
        return 1;
    ensure_lock();
    EnterCriticalSection(&g_fdl_lock);
    vis = g_fdl_status.active || g_fdl_status.failed;
    LeaveCriticalSection(&g_fdl_lock);
    return vis;
}

void fastdl_dismiss_error(void)
{
    if (!fastdl_is_active())
        clear_status();
}

void fastdl_get_status(fastdl_status_t *out)
{
    if (!out)
        return;
    ensure_lock();
    EnterCriticalSection(&g_fdl_lock);
    *out = g_fdl_status;
    LeaveCriticalSection(&g_fdl_lock);
}

void fastdl_cancel(void)
{
    if (fastdl_is_active()) {
        InterlockedExchange(&g_fdl_cancel, 1);
        out("cx_fastdl: cancelling download...\n");
    }
}

static int allow_downloads(void)
{
    if (!g_allow_dvar)
        return 1;
    __try {
        return *(const unsigned char *)(g_allow_dvar + 0x0C) != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 1;
    }
}

int fastdl_is_allowed(void)
{
    return allow_downloads();
}

static void info_get_key(const char *info, const char *key, char *out, size_t out_sz)
{
    const char *p = info;
    size_t klen = strlen(key);
    out[0] = '\0';
    if (!info || !key)
        return;
    while (*p) {
        const char *k, *v, *end;
        if (*p == '\\') ++p;
        k = p;
        v = strchr(k, '\\');
        if (!v) break;
        end = strchr(v + 1, '\\');
        if (!end) end = v + 1 + strlen(v + 1);
        if ((size_t)(v - k) == klen && _strnicmp(k, key, klen) == 0) {
            size_t vlen = (size_t)(end - (v + 1));
            if (vlen >= out_sz) vlen = out_sz - 1;
            memcpy(out, v + 1, vlen);
            out[vlen] = '\0';
            return;
        }
        p = end;
    }
}

static int probe_server_getinfo(const char *ip, unsigned short port, char *info_out, size_t info_sz)
{
    SOCKET s;
    struct sockaddr_in to, from;
    DWORD timeout = 400;
    static const char req[] = "\xff\xff\xff\xff" "getinfo r1fdl";
    static const char head[] = "\xff\xff\xff\xff" "infoResponse\n";
    int attempt, ok = 0;

    info_out[0] = '\0';
    s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET)
        return 0;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof(timeout));
    memset(&to, 0, sizeof(to));
    to.sin_family = AF_INET;
    to.sin_port = htons(port);
    if (inet_pton(AF_INET, ip, &to.sin_addr) != 1) {
        closesocket(s);
        return 0;
    }

    for (attempt = 0; attempt < 2 && !ok; ++attempt) {
        char buf[4096];
        int fl = sizeof(from), n;
        sendto(s, req, (int)sizeof(req) - 1, 0, (struct sockaddr *)&to, sizeof(to));
        n = recvfrom(s, buf, sizeof(buf) - 1, 0, (struct sockaddr *)&from, &fl);
        if (n >= (int)sizeof(head) - 1 && memcmp(buf, head, sizeof(head) - 1) == 0 &&
            from.sin_addr.s_addr == to.sin_addr.s_addr) {
            buf[n] = '\0';
            _snprintf(info_out, info_sz, "%s", buf + sizeof(head) - 1);
            info_out[info_sz - 1] = '\0';
            ok = 1;
        }
    }
    closesocket(s);
    return ok;
}

typedef struct {
    char           ip[64];
    unsigned short port;
    char           password[128];
    char           map[64];
    char           mode[32];
} preflight_job_t;

static preflight_job_t g_last_job;
static int g_have_last_job;

static void publish_failure(const char *server_name, const char *pkg_label, const char *err, int can_retry)
{
    fastdl_status_t st;
    memset(&st, 0, sizeof(st));
    st.failed = 1;
    st.can_retry = can_retry;
    _snprintf(st.server_name, sizeof(st.server_name), "%s", server_name ? server_name : "");
    _snprintf(st.pkg_label, sizeof(st.pkg_label), "%s", pkg_label ? pkg_label : "");
    _snprintf(st.error_text, sizeof(st.error_text), "%s", (err && err[0]) ? err : "Download failed");
    publish_status(&st, NULL);
}

static DWORD WINAPI preflight_thread(LPVOID param)
{
    preflight_job_t *job = (preflight_job_t *)param;
    char info[4096];
    char fastdl_url[512], client_mod[64], is_um[8], srv_map[64], host[128], err[160];
    int need_um = 0, need_mod = 0, rescan = 0, apply_mod = 0;

    if (probe_server_getinfo(job->ip, job->port, info, sizeof(info))) {
        info_get_key(info, "r1_fastdl", fastdl_url, sizeof(fastdl_url));
        info_get_key(info, "r1_clientMod", client_mod, sizeof(client_mod));
        info_get_key(info, "r1_usermap", is_um, sizeof(is_um));
        info_get_key(info, "mapname", srv_map, sizeof(srv_map));
        info_get_key(info, "hostname", host, sizeof(host));

        if (fastdl_valid_url(fastdl_url)) {
            if (is_um[0] == '1' && fastdl_valid_pkg_name(srv_map)) {
                const char *um_root = fsmod_usermaps_dir();
                if (um_root && um_root[0])
                    need_um = 1;
            }
            if (client_mod[0] && fastdl_valid_pkg_name(client_mod)) {
                const char *mods_root = fsmod_mods_dir();
                if (mods_root && mods_root[0])
                    need_mod = 1;
            }
        }
    }

    if (need_um || need_mod) {
        int um_downloaded = 0;
        InterlockedExchange(&g_fdl_cancel, 0);
        if (need_um) {
            fastdl_status_t snap;
            out(BRAND_LOG_PREFIX "FastDL: syncing usermap '%s' from %s\n", srv_map, fastdl_url);
            if (!fastdl_sync_package(fastdl_url, 1, srv_map, fsmod_usermaps_dir(),
                                     FASTDL_DEFAULT_FILE_MB << 20, FASTDL_DEFAULT_PKG_MB << 20,
                                     &g_fdl_cancel, publish_status, NULL, host, err, sizeof(err))) {
                char pkg[96];
                _snprintf(pkg, sizeof(pkg), "usermaps/%s", srv_map);
                out(BRAND_LOG_PREFIX "FastDL: usermap '%s' failed: %s\n", srv_map, err);
                if (InterlockedCompareExchange(&g_fdl_cancel, 0, 0) != 0)
                    clear_status();
                else
                    publish_failure(host, pkg, err, 1);
                InterlockedExchange(&g_fdl_busy, 0);
                free(job);
                return 0;
            }
            fastdl_get_status(&snap);
            um_downloaded = snap.downloaded_count;
            rescan = 1;
        }
        if (need_mod) {
            out(BRAND_LOG_PREFIX "FastDL: syncing client mod '%s' from %s\n", client_mod, fastdl_url);
            if (!fastdl_sync_package(fastdl_url, 0, client_mod, fsmod_mods_dir(),
                                     FASTDL_DEFAULT_FILE_MB << 20, FASTDL_DEFAULT_PKG_MB << 20,
                                     &g_fdl_cancel, publish_status, NULL, host, err, sizeof(err))) {
                char pkg[96];
                _snprintf(pkg, sizeof(pkg), "mods/%s", client_mod);
                out(BRAND_LOG_PREFIX "FastDL: client mod '%s' failed: %s\n", client_mod, err);
                if (InterlockedCompareExchange(&g_fdl_cancel, 0, 0) != 0)
                    clear_status();
                else
                    publish_failure(host, pkg, err, 1);
                InterlockedExchange(&g_fdl_busy, 0);
                free(job);
                return 0;
            }
            if (_stricmp(fsmod_active(), client_mod) != 0)
                apply_mod = 1;
        }
        if (rescan) {
            if (um_downloaded > 0)
                Cbuf_AddText("cx_usermaps rescan_fs\n");
            else
                Cbuf_AddText("cx_usermaps rescan\n");
        }
        if (apply_mod) {
            fastdl_status_t st;
            char cmd[128];
            long before = fsmod_build_count();
            int waited, need_ff = fsmod_mod_has_ff(client_mod);
            memset(&st, 0, sizeof(st));
            st.active = 1;
            _snprintf(st.server_name, sizeof(st.server_name), "%s", host);
            _snprintf(st.pkg_label, sizeof(st.pkg_label), "mods/%s", client_mod);
            _snprintf(st.status_text, sizeof(st.status_text),
                      need_ff ? "Activating mod & loading mod.ff..." : "Activating mod...");
            publish_status(&st, NULL);

            _snprintf(cmd, sizeof(cmd), "cx_clientmod %s server\n", client_mod);
            cmd[sizeof(cmd) - 1] = '\0';
            Cbuf_AddText(cmd);
            for (waited = 0; waited < 15000 && fsmod_build_count() == before; waited += 100) {
                if (InterlockedCompareExchange(&g_fdl_cancel, 0, 0) != 0)
                    break;
                Sleep(100);
            }
            if (need_ff) {
                for (waited = 0; waited < 15000 && !fsmod_mod_ff_loaded(); waited += 100) {
                    if (InterlockedCompareExchange(&g_fdl_cancel, 0, 0) != 0)
                        break;
                    Sleep(100);
                }
            }
            if (InterlockedCompareExchange(&g_fdl_cancel, 0, 0) != 0) {
                clear_status();
                InterlockedExchange(&g_fdl_busy, 0);
                free(job);
                return 0;
            }
            Sleep(1500); /* allow vid_restart to settle before joining */
        }
        clear_status();
    }

    InterlockedExchange(&g_fdl_busy, 0);
    match_join_direct(job->ip, job->port,
                      job->password[0] ? job->password : NULL,
                      job->map[0] ? job->map : NULL,
                      job->mode[0] ? job->mode : NULL);
    free(job);
    return 0;
}

void fastdl_retry_last(void)
{
    preflight_job_t copy;
    if (fastdl_is_active())
        return;
    ensure_lock();
    EnterCriticalSection(&g_fdl_lock);
    if (!g_have_last_job) {
        LeaveCriticalSection(&g_fdl_lock);
        return;
    }
    copy = g_last_job;
    LeaveCriticalSection(&g_fdl_lock);
    clear_status();
    fastdl_preflight_join(copy.ip, copy.port,
                          copy.password[0] ? copy.password : NULL,
                          copy.map[0] ? copy.map : NULL,
                          copy.mode[0] ? copy.mode : NULL);
}

int fastdl_preflight_join(const char *ip, unsigned short port, const char *password,
                          const char *map, const char *mode)
{
    preflight_job_t *job;
    HANDLE t;
    if (!g_engine || g_engine->build != BUILD_RETAIL_319 || !allow_downloads())
        return 0;
    if (InterlockedCompareExchange(&g_fdl_busy, 1, 0) != 0) {
        out("cx_fastdl: a download is already in progress (use `cx_fastdl cancel`)\n");
        return 1;
    }
    clear_status();
    job = (preflight_job_t *)calloc(1, sizeof(*job));
    if (!job) {
        InterlockedExchange(&g_fdl_busy, 0);
        return 0;
    }
    _snprintf(job->ip, sizeof(job->ip), "%s", ip ? ip : "");
    job->port = port;
    if (password) _snprintf(job->password, sizeof(job->password), "%s", password);
    if (map) _snprintf(job->map, sizeof(job->map), "%s", map);
    if (mode) _snprintf(job->mode, sizeof(job->mode), "%s", mode);

    ensure_lock();
    EnterCriticalSection(&g_fdl_lock);
    g_last_job = *job;
    g_have_last_job = 1;
    LeaveCriticalSection(&g_fdl_lock);

    t = CreateThread(NULL, 0, preflight_thread, job, 0, NULL);
    if (!t) {
        free(job);
        InterlockedExchange(&g_fdl_busy, 0);
        return 0;
    }
    CloseHandle(t);
    return 1;
}

typedef struct {
    char url[512];
    int  is_usermap;
    char name[64];
} test_dl_job_t;

static DWORD WINAPI test_dl_thread(LPVOID param)
{
    test_dl_job_t *j = (test_dl_job_t *)param;
    char err[160];
    const char *root = j->is_usermap ? fsmod_usermaps_dir() : fsmod_mods_dir();
    InterlockedExchange(&g_fdl_cancel, 0);
    if (fastdl_sync_package(j->url, j->is_usermap, j->name, root,
                            FASTDL_DEFAULT_FILE_MB << 20, FASTDL_DEFAULT_PKG_MB << 20,
                            &g_fdl_cancel, publish_status, NULL, "cx_fastdl test", err, sizeof(err))) {
        out("cx_fastdl: downloaded %s/%s into %s\n", j->is_usermap ? "usermaps" : "mods", j->name, root);
        if (j->is_usermap)
            Cbuf_AddText("cx_usermaps rescan\n");
    } else {
        out("cx_fastdl: download failed: %s\n", err);
    }
    clear_status();
    InterlockedExchange(&g_fdl_busy, 0);
    free(j);
    return 0;
}

static void __cdecl cmd_cx_fastdl(void)
{
    const char *sub = Cmd_Argc() >= 2 ? Cmd_Argv(1) : "status";
    if (!strcmp(sub, "status")) {
        fastdl_status_t st;
        fastdl_get_status(&st);
        if (!st.active) {
            out("cx_fastdl: idle (r1_allowDownload %d)\n", allow_downloads());
        } else {
            out("cx_fastdl: %s %s (%d/%d, %llu/%llu B, %.2f MB/s)\n",
                st.pkg_label, st.current_file, st.file_index, st.file_count,
                st.file_done, st.file_total, st.speed_mbps);
        }
        return;
    }
    if (!strcmp(sub, "cancel")) {
        fastdl_cancel();
        return;
    }
    if (!strcmp(sub, "test") && Cmd_Argc() >= 5) {
        test_dl_job_t *j;
        HANDLE t;
        const char *url = Cmd_Argv(2), *kind = Cmd_Argv(3), *name = Cmd_Argv(4);
        int is_um = !strcmp(kind, "usermap");
        if (!is_um && strcmp(kind, "mod") != 0) {
            out("cx_fastdl test: kind must be 'mod' or 'usermap'\n");
            return;
        }
        if (!fastdl_valid_url(url) || !fastdl_valid_pkg_name(name)) {
            out("cx_fastdl test: invalid URL or package name\n");
            return;
        }
        if (InterlockedCompareExchange(&g_fdl_busy, 1, 0) != 0) {
            out("cx_fastdl: a download is already in progress\n");
            return;
        }
        j = (test_dl_job_t *)calloc(1, sizeof(*j));
        if (!j) {
            InterlockedExchange(&g_fdl_busy, 0);
            return;
        }
        _snprintf(j->url, sizeof(j->url), "%s", url);
        j->is_usermap = is_um;
        _snprintf(j->name, sizeof(j->name), "%s", name);
        t = CreateThread(NULL, 0, test_dl_thread, j, 0, NULL);
        if (!t) {
            free(j);
            InterlockedExchange(&g_fdl_busy, 0);
        } else {
            CloseHandle(t);
        }
        return;
    }
    out("usage: cx_fastdl status | cancel | test <url> <mod|usermap> <name>\n");
}

static void __cdecl cmd_cx_fastdlinit(void)
{
    typedef unsigned char *(__cdecl *reg_bool_t)(const char *, int, int, const char *);
    if (g_allow_dvar || !g_engine || g_engine->build != BUILD_RETAIL_319)
        return;
    g_allow_dvar = ((reg_bool_t)A(EA319_DVAR_REGISTER_BOOL))(
        "r1_allowDownload", 1, 0, "Allow HTTP FastDL downloads of server client mods and usermaps");
}

void fastdl_start(void)
{
    ensure_lock();
    if (g_engine && g_engine->build == BUILD_RETAIL_319)
        Cbuf_AddText("cx_fastdlinit\n");
}

void fastdl_register(void)
{
    ensure_lock();
    if (g_engine && g_engine->build == BUILD_RETAIL_319) {
        command_add("cx_fastdl", cmd_cx_fastdl);
        command_add("cx_fastdlinit", cmd_cx_fastdlinit);
    }
}

#endif /* !FASTDL_STANDALONE */
