/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Client-side ABI mirror for r1xo-listen.dll (r1xo-server PROFILE=listen). */
#ifndef R1XO_LISTEN_API_H
#define R1XO_LISTEN_API_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define R1XO_LISTEN_API_VERSION 1
#define R1XO_LISTEN_LOOPBACK_PORT 65535u

typedef enum {
  R1XO_LISTEN_STATE_UNINIT = 0,
  R1XO_LISTEN_STATE_STARTING = 1,
  R1XO_LISTEN_STATE_IDLE = 2,
  R1XO_LISTEN_STATE_RUNNING = 3,
  R1XO_LISTEN_STATE_ERROR = 4,
  R1XO_LISTEN_STATE_STOPPING = 5
} r1xo_listen_state_t;

typedef void(__cdecl *r1xo_listen_log_cb_t)(const char *line, void *user);

typedef struct {
  uint32_t struct_size;
  const char *base_path;
  const char *iips_path;
  const char *cache_path;
  uint16_t net_port;
  uint16_t reserved;
  r1xo_listen_log_cb_t log_cb;
  void *log_user;
} r1xo_listen_init_cfg_t;

typedef struct {
  uint32_t struct_size;
  const char *mapname;
  const char *gametype;
  int cheats;
  int maxclients;
  const char *pre_commands;
} r1xo_listen_spawn_cfg_t;

typedef struct {
  uint32_t struct_size;
  int32_t state;
  uint16_t net_port;
  uint16_t reserved;
  int32_t client_count;
  int32_t max_clients;
  char mapname[64];
  char gametype[32];
  char last_error[256];
} r1xo_listen_status_t;

typedef int(__cdecl *r1xo_listen_api_version_fn)(void);
typedef int(__cdecl *r1xo_listen_init_fn)(const r1xo_listen_init_cfg_t *cfg);
typedef int(__cdecl *r1xo_listen_wait_ready_fn)(uint32_t timeout_ms);
typedef int(__cdecl *r1xo_listen_spawn_fn)(const r1xo_listen_spawn_cfg_t *cfg);
typedef int(__cdecl *r1xo_listen_exec_fn)(const char *cmd);
typedef int(__cdecl *r1xo_listen_killserver_fn)(void);
typedef int(__cdecl *r1xo_listen_status_fn)(r1xo_listen_status_t *out);
typedef void(__cdecl *r1xo_listen_shutdown_fn)(void);
typedef int(__cdecl *r1xo_listen_client_to_server_fn)(const void *data, int len);
typedef int(__cdecl *r1xo_listen_server_to_client_fn)(void *buf, int buf_cap);
typedef void(__cdecl *r1xo_listen_reset_loopback_fn)(void);

#ifdef __cplusplus
}
#endif

#endif /* R1XO_LISTEN_API_H */
