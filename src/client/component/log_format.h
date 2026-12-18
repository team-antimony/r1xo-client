/* Shared structured log line contract for r1xo client logs.
 *
 * Every surface (r1xo.log, VT console window, ImGui overlay console, launcher drawer)
 * reads/writes the same shape:
 *   [HH:MM:SS.mmm] [LEVEL] [tag] body
 * where LEVEL is one of DEBUG / INFO  / OK    / WARN  / ERROR / CMD   / five spaces.
 * Keep this file free of Windows/engine headers so tests can compile it standalone. */
#ifndef R1_LOG_FORMAT_H
#define R1_LOG_FORMAT_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

enum r1_log_level {
  R1_LOG_DEBUG = 0,
  R1_LOG_INFO = 1,
  R1_LOG_OK = 2,
  R1_LOG_WARN = 3,
  R1_LOG_ERROR = 4,
  R1_LOG_RAW = 5,
  R1_LOG_CMD = 6 /* parse/format only: echoed console command (`> line`) */
};

typedef struct r1_log_parsed {
  int level;                 /* enum r1_log_level */
  size_t level_offset;       /* '[' of the level badge, normally 15 */
  size_t level_len;          /* 7, including both brackets */
  size_t tag_offset;         /* '[' of optional [tag], 0 when absent */
  size_t tag_len;            /* including both brackets, 0 when absent */
  size_t body_offset;        /* first byte of the body (may be a separating space) */
} r1_log_parsed;

/* Returns 1 when `line` begins with `[HH:MM:SS.mmm] [LEVEL]` (length >= 23). */
int r1_log_is_structured(const char *line, size_t len);

/* Parses a structured line; returns 1 and fills `out` on success, 0 otherwise. */
int r1_log_parse(const char *line, size_t len, r1_log_parsed *out);

const char *r1_log_level_label(int level);
int r1_log_level_from_label(const char *label, size_t len);

/* `out`/"auto" helpers format with the given wall-clock time. Returns bytes written. */
int r1_log_format_line(char *out, size_t cap, unsigned hh, unsigned mm, unsigned ss, unsigned ms,
                       int level, const char *tag, const char *body);
int r1_log_format_raw(char *out, size_t cap, unsigned hh, unsigned mm, unsigned ss, unsigned ms,
                      const char *raw);

/* out() auto-classification: strips an optional "r1xo: " / "r1-mod: " prefix and
 * "<tag>: " component prefix, maps the tag to lowercase, and infers the level. */
void r1_log_extract_tag_and_body(const char *in, char *tag_out, size_t tag_cap, const char **body_out);
int r1_log_infer_level(const char *raw, const char *body);

#ifdef __cplusplus
}
#endif

#endif
