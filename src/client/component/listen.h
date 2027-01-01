/* SPDX-License-Identifier: GPL-3.0-or-later */
/* In-process 3.19 listen-server component (loads r1xo-listen.dll). */
#ifndef R1_COMPONENT_LISTEN_H
#define R1_COMPONENT_LISTEN_H

#include "std_include.h"

void listen_register(void);
void listen_start_319(void);
void listen_notify_login_seen(void);
void listen_shutdown(void);

int listen_is_available(void);
int listen_is_active(void);
int listen_is_running_match(void);
int listen_loopback_enabled(void);
int listen_port(void);
int listen_wait_ready(DWORD timeout_ms);
int listen_spawn_blocking(const char *mapname, const char *gametype, int cheats,
                          const char *rcon_password, const char *join_password,
                          const char *extra_commands, DWORD timeout_ms);
int listen_exec(const char *cmd);
int listen_killserver(void);

/* Returns 1 if enqueued, 0 if transiently dropped while server is healthy
 * (ring full / UDP drop semantics), or -1 if the listen server is inactive/dead. */
int listen_c2s(const void *data, int len);
int listen_s2c(void *buf, int cap);
void listen_reset_loopback(void);

#endif /* R1_COMPONENT_LISTEN_H */
