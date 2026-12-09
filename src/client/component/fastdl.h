#ifndef R1_FASTDL_H
#define R1_FASTDL_H

#include <stddef.h>
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FASTDL_MAX_FILES       512
#define FASTDL_DEFAULT_FILE_MB 512ULL
#define FASTDL_DEFAULT_PKG_MB  2048ULL

typedef struct {
    char               path[260];
    unsigned __int64   size;
    char               sha256[65]; /* lowercase hex or "" */
} fastdl_entry_t;

typedef struct {
    int                active;
    int                failed;
    int                can_retry;
    int                downloaded_count;
    int                file_index;
    int                file_count;
    unsigned __int64   file_done;
    unsigned __int64   file_total;
    unsigned __int64   total_done;
    unsigned __int64   total_bytes;
    double             speed_mbps;
    double             eta_seconds;
    char               server_name[128];
    char               pkg_label[96];
    char               current_file[160];
    char               status_text[160];
    char               error_text[160];
} fastdl_status_t;

typedef void (*fastdl_progress_cb)(const fastdl_status_t *st, void *ctx);

/* Pure validation & manifest helpers (also exercised directly by standalone unit tests). */
int fastdl_valid_url(const char *url);
int fastdl_valid_pkg_name(const char *name);
int fastdl_valid_rel_path(const char *rel);
int fastdl_check_ff_magic(const unsigned char *buf, size_t len);
int fastdl_sha256_file(const char *path, char out_hex[65]);
int fastdl_parse_manifest(const char *json, fastdl_entry_t *out, int max_out, unsigned __int64 max_file_bytes);

int fastdl_download_http(const char *url, const char *dest_path,
                         unsigned __int64 max_bytes, const char *expected_sha256,
                         int check_ff_magic, volatile LONG *cancel_flag,
                         fastdl_progress_cb cb, void *cb_ctx,
                         fastdl_status_t *st_inout,
                         char *err_buf, size_t err_sz);

int fastdl_sync_package(const char *base_url, int is_usermap, const char *pkg_name,
                        const char *dest_root,
                        unsigned __int64 max_file_bytes, unsigned __int64 max_total_bytes,
                        volatile LONG *cancel_flag,
                        fastdl_progress_cb cb, void *cb_ctx,
                        const char *server_name,
                        char *err_buf, size_t err_sz);

#ifndef FASTDL_STANDALONE
/* Client lifecycle & join preflight hooks. */
void fastdl_register(void);
void fastdl_start(void);
void fastdl_cancel(void);
int  fastdl_is_active(void);
int  fastdl_ui_visible(void);
int  fastdl_is_allowed(void);
void fastdl_dismiss_error(void);
void fastdl_retry_last(void);
void fastdl_get_status(fastdl_status_t *out);
/* Called from match_join on 3.19 when r1_allowDownload is on. Returns 1 if FastDL took over
 * the join asynchronously (caller should not start the join directly), 0 to proceed normally. */
int  fastdl_preflight_join(const char *ip, unsigned short port, const char *password,
                           const char *map, const char *mode);
#endif

#ifdef __cplusplus
}
#endif

#endif /* R1_FASTDL_H */
