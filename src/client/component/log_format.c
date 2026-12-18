#include "log_format.h"
#include "../../common/brand.h"

#include <stdio.h>
#include <string.h>

static int is_digit_ch(char c)
{
    return c >= '0' && c <= '9';
}

static char ascii_lower(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
}

static int ascii_icmp(const char *a, const char *b, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++) {
        char ca = ascii_lower(a[i]);
        char cb = ascii_lower(b[i]);
        if (ca != cb)
            return (unsigned char)ca - (unsigned char)cb;
        if (!ca)
            return 0;
    }
    return 0;
}

int r1_log_is_structured(const char *line, size_t len)
{
    return len >= 23 && line[0] == '[' && is_digit_ch(line[1]) && is_digit_ch(line[2]) &&
           line[3] == ':' && is_digit_ch(line[4]) && is_digit_ch(line[5]) &&
           line[6] == ':' && is_digit_ch(line[7]) && is_digit_ch(line[8]) &&
           line[9] == '.' && is_digit_ch(line[10]) && is_digit_ch(line[11]) && is_digit_ch(line[12]) &&
           line[13] == ']' && line[14] == ' ' && line[15] == '[' && line[21] == ']';
}

int r1_log_level_from_label(const char *label, size_t len)
{
    if (len != 5)
        return -1;
    if (!memcmp(label, "DEBUG", 5))
        return R1_LOG_DEBUG;
    if (!memcmp(label, "INFO ", 5))
        return R1_LOG_INFO;
    if (!memcmp(label, "OK   ", 5))
        return R1_LOG_OK;
    if (!memcmp(label, "WARN ", 5))
        return R1_LOG_WARN;
    if (!memcmp(label, "ERROR", 5))
        return R1_LOG_ERROR;
    if (!memcmp(label, "CMD  ", 5))
        return R1_LOG_CMD;
    if (!memcmp(label, "     ", 5))
        return R1_LOG_RAW;
    return -1;
}

const char *r1_log_level_label(int level)
{
    switch (level) {
    case R1_LOG_DEBUG: return "DEBUG";
    case R1_LOG_INFO:  return "INFO ";
    case R1_LOG_OK:    return "OK   ";
    case R1_LOG_WARN:  return "WARN ";
    case R1_LOG_ERROR: return "ERROR";
    case R1_LOG_CMD:   return "CMD  ";
    default:           return "     ";
    }
}

int r1_log_parse(const char *line, size_t len, r1_log_parsed *out)
{
    size_t pos;
    if (!line || !out || !r1_log_is_structured(line, len))
        return 0;
    memset(out, 0, sizeof *out);
    out->level = r1_log_level_from_label(line + 16, 5);
    out->level_offset = 15;
    out->level_len = 7;
    out->body_offset = 22;
    pos = 22;
    if (pos < len && line[pos] == ' ') {
        pos++;
        if (pos < len && line[pos] == '[') {
            const char *rb = (const char *)memchr(line + pos, ']', len - pos);
            if (rb && (size_t)(rb - (line + pos)) <= 20) {
                out->tag_offset = pos;
                out->tag_len = (size_t)(rb + 1 - (line + pos));
                out->body_offset = (size_t)(rb + 1 - line);
            }
        }
    }
    return 1;
}

int r1_log_format_line(char *out, size_t cap, unsigned hh, unsigned mm, unsigned ss, unsigned ms,
                       int level, const char *tag, const char *body)
{
    int n;
    if (!out || cap == 0)
        return 0;
    if (level == R1_LOG_CMD)
        n = snprintf(out, cap, "[%02u:%02u:%02u.%03u] [CMD  ] %s\n", hh, mm, ss, ms, body);
    else if (level == R1_LOG_RAW)
        n = snprintf(out, cap, "[%02u:%02u:%02u.%03u] [     ] %s\n", hh, mm, ss, ms, body);
    else
        n = snprintf(out, cap, "[%02u:%02u:%02u.%03u] [%s] [%s] %s\n", hh, mm, ss, ms,
                     r1_log_level_label(level), tag && tag[0] ? tag : BRAND_NAME, body);
    if (n < 0 || (size_t)n >= cap) {
        out[cap - 1] = '\0';
        n = (int)strlen(out);
    }
    return n;
}

int r1_log_format_raw(char *out, size_t cap, unsigned hh, unsigned mm, unsigned ss, unsigned ms,
                      const char *raw)
{
    return r1_log_format_line(out, cap, hh, mm, ss, ms,
                              !strncmp(raw, "> ", 2) ? R1_LOG_CMD : R1_LOG_RAW, NULL, raw);
}

static int is_tag_char(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_' || c == '-';
}

void r1_log_extract_tag_and_body(const char *in, char *tag_out, size_t tag_cap, const char **body_out)
{
    const char *p = in;
    size_t blen = strlen(BRAND_LOG_PREFIX);
    size_t i = 0;

    if (!strncmp(p, BRAND_LOG_PREFIX, blen))
        p += blen;
    else if (!strncmp(p, "r1-mod: ", 8))
        p += 8;

    /* Optional component tag: "<ident>: " (2..16 chars, excluding "usage:" / URLs) */
    if ((p[0] >= 'a' && p[0] <= 'z') || (p[0] >= 'A' && p[0] <= 'Z')) {
        while (i < 16 && is_tag_char(p[i]))
            i++;
        if (i >= 2 && p[i] == ':' && p[i + 1] == ' ' &&
            ascii_icmp(p, "usage", 5) != 0 && ascii_icmp(p, "http", 4) != 0 &&
            ascii_icmp(p, "https", 5) != 0) {
            size_t copy = i < tag_cap - 1 ? i : tag_cap - 1;
            size_t k;
            for (k = 0; k < copy; k++)
                tag_out[k] = ascii_lower(p[k]);
            tag_out[copy] = 0;
            *body_out = p + i + 2;
            return;
        }
    }

    snprintf(tag_out, tag_cap, "%s", BRAND_NAME);
    *body_out = p;
}

/* Lowercase the body once and let strstr walk it, instead of running ~25
 * case-insensitive substring scans over the same line. */
int r1_log_infer_level(const char *raw, const char *body)
{
    char low[1900];
    size_t i, n;
    if (!strncmp(raw, "> ", 2) || !strncmp(raw, "  ", 2) || !strncmp(raw, "usage:", 6) || !strncmp(raw, "dvar '", 6))
        return R1_LOG_RAW;
    n = strlen(body);
    if (n >= sizeof low)
        n = sizeof low - 1;
    for (i = 0; i < n; i++)
        low[i] = ascii_lower(body[i]);
    low[n] = 0;
    if (!strncmp(body, "EXCEPTION ", 10) || !strncmp(body, "Com_Error", 9) || !strncmp(body, "Sys_Error", 9) ||
        !strncmp(body, "crash ", 6) || strstr(low, "refusing to hook") || strstr(low, "access fault") ||
        strstr(low, "failed"))
        return R1_LOG_ERROR;
    if (strstr(low, "not recognised") || strstr(low, "not recognized") || strstr(low, "not found") ||
        strstr(low, "not patched") || strstr(low, "dropped (") || strstr(low, "not readable") ||
        strstr(low, "not accepted") || strstr(low, "not recovering") || strstr(low, "mismatch") ||
        strstr(low, "unavailable") || strstr(low, "warning"))
        return R1_LOG_WARN;
    if (strstr(low, "ready on ") || strstr(low, "ready: ") || strstr(low, "connected (") ||
        strstr(low, "protection check skipped") || strstr(low, "stats applied (") ||
        strstr(low, "onboarding skipped"))
        return R1_LOG_OK;
    return R1_LOG_INFO;
}
