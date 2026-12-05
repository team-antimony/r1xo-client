/* cx_room                create a room (no start timer runs: see
 * apply_room_settings in onboarding.c), so classes can be edited in the room's
 * loadout panel for as long as needed cx_start [ip[:port] [port] [password]]
 * ask the local backend to start this server now (the client is in a room)
 * cx_match [ip[:port] [port] [password]]   both: create a room, then start once
 * it exists (joins any r1-server: the backend fetches its match key first;
 * password = the server's join password) cx_join_cancel         stop a join
 * that is still waiting (before the StartGame)
 *
 * The joins go through the backend's control channel (backend_ctl.c /
 * backend/local_auth/control.py): the backend fetches the server's match key
 * FIRST and says so (refused = wrong join password, unreachable, unsupported
 * mode), and only then does the client leave / create its room and preload;
 * once that is done it tells the backend to start and the backend pushes the
 * StartGame. Every state is printed to the console. When the control port does
 * not answer (an older backend) the join falls back to
 * <backend_dir>\startgame.trigger ([r1xo] backend_dir in r1xo.ini, else
 * R1MOD_BACKEND_DIR) and says so. Class edits in the room are written straight
 * to playerdata and reach the server with the stats the client sends when it
 * connects. Pressing the room's own start button alone in the room also starts
 * at once: the host's all-Ready path, which the backend answers with StartGame.
 */
#include "cfgpath.h"
#include "component/components.h"
#include "component/overlay.h"
#include "game/game.h"
#include "std_include.h"
#include <ctype.h>

static char g_match_target[64];
static CRITICAL_SECTION g_match_cs;
static volatile LONG g_match_busy;   /* a join thread is running */
static volatile LONG g_match_cancel; /* cx_join_cancel */
static char g_match_password[64];
static char g_hint_map[64],
    g_hint_mode[32]; /* the browser's map / mode for this target (no getstatus
                        needed) */
static char g_job_id[24]; /* control channel job of the running join */

/* The client keeps its rooms in a fixed pool of two slots of 9680 bytes (byte 0
 * = in use), filled by sub_6C9A90 (QA) / sub_7E7910 (3.19), and
 * dwRoomImp::create writes through the slot without a null check, so a third
 * room in one session (each cx_match created one and never left it) faulted (QA
 * 0x6E268D writing 0x25C8). room.leave frees the slot. 3.19 (build 1649370,
 * sub_7E7910): pool byte_E374650 .. dword_E3791F0 = 2 slots; the room manager
 * (dwRoomImp, 0x3A128 bytes, made by sub_639D00) is at *0x82E13FC and holds the
 * current room at +28 (set by dwRoomImp::create sub_62CA80, vtable 0xDC7274 +4;
 * vtable +104 sub_62FDC0 tests it). */
#define VA_ROOM_POOL_QA 0xC8032B0u
#define VA_ROOM_POOL_319 0xE374650u
#define VA_ROOM_MGR_319 0x82E13FCu
#define ROOM_MGR_ROOM 28
#define ROOM_POOL_STRIDE 9680u
#define ROOM_POOL_SLOTS 2

static int is_319(void) {
  return g_engine && g_engine->build == BUILD_RETAIL_319;
}

/* slots in use, -1 = unreadable */
static int room_slots_used(void) {
  int i, used = 0;
  __try {
    for (i = 0; i < ROOM_POOL_SLOTS; i++)
      if (*(volatile unsigned char *)(A(is_319() ? VA_ROOM_POOL_319
                                                 : VA_ROOM_POOL_QA) +
                                      ROOM_POOL_STRIDE * i))
        used++;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return -1;
  }
  return used;
}

/* 3.19: the room manager's current room; QA: a pool slot is in use */
static int in_room(void) {
  if (is_319()) {
    __try {
      unsigned mgr = *(volatile unsigned *)A(VA_ROOM_MGR_319);
      return mgr && *(volatile unsigned *)(mgr + ROOM_MGR_ROOM) != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
      return 0;
    }
  }
  return room_slots_used() > 0;
}

/* client connection state: 0 lobby, 1..8 connecting / loading, 9 primed, 10 in
 * a match */
static int connstate(void) {
  return *(volatile int *)A(is_319() ? 0x76446B0u : 0x1A2E7ECu);
}

/* Polls cond every 50 ms for at most ms; 1 = it held. The join's steps wait on
 * states, not on fixed sleeps. */
static int wait_for(int (*cond)(void), DWORD ms) {
  ULONGLONG until = GetTickCount64() + ms;
  for (;;) {
    if (cond())
      return 1;
    if (g_match_cancel || GetTickCount64() >= until)
      return 0;
    Sleep(50);
  }
}

static int not_in_room(void) { return !in_room(); }

static int slot_free(void) {
  int used = room_slots_used();
  return used >= 0 && used < ROOM_POOL_SLOTS;
}

static int in_lobby(void) { return connstate() == 0; }

/* 3.19 zone loader: EA319_ZONE_PENDING is non-zero while a zone batch is
 * outstanding (cx_zone status). The client returns to connstate 0 before the
 * loader has rebuilt the zone/asset tables, so a join started then pairs the
 * previous match's tables with the new gamestate: error 181 at a net-const
 * weapon slot, then EXE_AWAITINGHOST ("Waiting for other players"). */
#define VA319_ZONE_PENDING 0x239B11Cu
static int loader_idle(void) {
  if (!is_319())
    return 1;
  __try {
    return *(volatile unsigned *)A(VA319_ZONE_PENDING) == 0;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return 1; /* unreadable: do not block every join */
  }
}

static int join_ready(void) { return in_lobby() && loader_idle(); }

/* disconnect from an active match and wait until back in the lobby (connstate
 * == 0); 0 = timed out */
int match_leave_match(const char *who) {
  if (!in_lobby()) {
    Cbuf_AddText("disconnect\n");
    if (!wait_for(in_lobby, 10000)) {
      out("^1%s: step 'disconnect' timed out: still in a match after 10 s\n",
          who);
      return 0;
    }
  }
  return 1;
}

/* room.leave and wait until the room is gone and a pool slot is free; 0 = a
 * step timed out (said why) */
int match_room_leave(const char *who) {
  if (in_room()) {
    Cbuf_AddText("room.leave\n");
    if (!wait_for(not_in_room, 5000)) {
      out("^1%s: step 'room.leave' timed out: still in the old room after 5 "
          "s\n",
          who);
      return 0;
    }
  }
  if (!wait_for(slot_free, 5000)) {
    out("^1%s: step 'room slot' timed out: both room slots are still held "
        "(restart the client)\n",
        who);
    return 0;
  }
  return 1;
}

/* room.create and wait until the room exists */
int match_room_create(const char *who) {
  Cbuf_AddText("room.create\n");
  if (!wait_for(in_room, 5000)) {
    out("^1%s: step 'room.create' timed out: no room after 5 s\n", who);
    return 0;
  }
  return 1;
}

static void trigger_path(char *path, size_t n) {
  char ini[MAX_PATH], dir[MAX_PATH];
  size_t len;
  r1cfg_ini_path(ini, sizeof ini);
  r1cfg_get(ini, "backend_dir", "", dir, sizeof dir);
  if (!dir[0] && !GetEnvironmentVariableA("R1MOD_BACKEND_DIR", dir, sizeof dir))
    dir[0] = 0;
  cfgpath_resolve(g_dir, dir, sizeof dir);
  len = strlen(dir);
  _snprintf(path, n, "%s%sstartgame.trigger", dir,
            len && dir[len - 1] == '\\' ? "" : "\\");
  path[n - 1] = 0;
}

static int plain_token(const char *s) {
  return s && *s && strlen(s) < 63 &&
         strspn(s, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456"
                   "789_-") == strlen(s);
}

/* target from ip, port and password: default 127.0.0.1 and DEFAULT_JOIN_PORT.
 * Without a password, [r1xo] join_password in r1xo.ini. map / mode: what
 * the browser already knows the server runs (NULL = ask the server). */
static void set_target_values(const char *ip_in, const char *port_in,
                              const char *password, const char *map,
                              const char *mode) {
  char ip[48], ini[MAX_PATH], defport[8];
  const char *port = port_in;
  if (!port || !*port) {
    _snprintf(defport, sizeof defport - 1, "%d", DEFAULT_JOIN_PORT);
    defport[sizeof defport - 1] = 0;
    port = defport;
  }
  _snprintf(ip, sizeof ip - 1, "%s", ip_in && *ip_in ? ip_in : "127.0.0.1");
  ip[sizeof ip - 1] = 0;
  EnterCriticalSection(&g_match_cs);
  if (password && *password) {
    _snprintf(g_match_password, sizeof g_match_password - 1, "%s", password);
  } else {
    r1cfg_ini_path(ini, sizeof ini);
    r1cfg_get(ini, "join_password", "", g_match_password, sizeof g_match_password);
  }
  g_match_password[sizeof g_match_password - 1] = 0;
  _snprintf(g_match_target, sizeof g_match_target - 1, "%s %s", ip, port);
  g_hint_map[0] = g_hint_mode[0] = 0;
  if (plain_token(map) && plain_token(mode)) {
    _snprintf(g_hint_map, sizeof g_hint_map - 1, "%s", map);
    _snprintf(g_hint_mode, sizeof g_hint_mode - 1, "%s", mode);
  }
  LeaveCriticalSection(&g_match_cs);
  overlay_motd_query(
      ip, (unsigned short)atoi(port)); /* server name and message of the day for
                                          the loading screen */
}

/* target from the command's arguments: [ip[:port] [port] [password]] */
static void set_target(void) {
  char ip[48];
  const char *port = NULL, *colon;
  int next = 2;
  _snprintf(ip, sizeof ip - 1, "%s",
            Cmd_Argc() >= 2 ? Cmd_Argv(1) : "127.0.0.1");
  ip[sizeof ip - 1] = 0;
  colon = strchr(ip, ':');
  if (colon) {
    port = Cmd_Argv(1) + (colon - ip) + 1;
    ip[colon - ip] = 0;
  } else if (Cmd_Argc() >= 3) {
    port = Cmd_Argv(2);
    next = 3;
  }
  set_target_values(ip, port, Cmd_Argc() > next ? Cmd_Argv(next) : NULL, NULL,
                    NULL);
}

/* Diagnostic for the rejoin black screen after an EXE_MATCHENDED leave
 * (2026-11-20): the state the leave path (sub_5BF940 / sub_5C0FD0) reads or
 * writes. 3.19 only; logged at every Com_Error and every cx_match start. */
void match_state_dump(const char *why) {
  char line[300];
  int n;
  if (!is_319())
    return;
  __try {
    unsigned char *d3151 = Dvar_FindVar("3151");
    unsigned char *d2524 = *(unsigned char **)A(0x849B878u);
    n = _snprintf(line, sizeof line - 1,
                  "state[%s]: dvar3151=%s(+8=%d,+c=0x%x) dvar2524=%s(+c=0x%x)",
                  why, d3151 ? "found" : "none", d3151 ? d3151[8] : -1,
                  d3151 ? *(unsigned *)(d3151 + 0x0C) : 0,
                  d2524 ? "found" : "none",
                  d2524 ? *(unsigned *)(d2524 + 0x0C) : 0);
    n += _snprintf(line + n, sizeof line - 1 - n,
                   " 84ABA50=%u 76446B0=%u preload=%d 33E7904=%u room=%d",
                   *(unsigned *)A(0x84ABA50u), *(unsigned *)A(0x76446B0u),
                   *(unsigned char *)A(0x76446A4u), *(unsigned *)A(0x33E7904u),
                   in_room());
    line[sizeof line - 1] = 0;
    out("%s\n", line);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    out("state[%s]: unreadable\n", why);
  }
}

/* fallback for backends without the control channel */
static void request_start_file(const char *who) {
  char path[MAX_PATH], target[64], password[64];
  FILE *f;
  EnterCriticalSection(&g_match_cs);
  memcpy(target, g_match_target, sizeof target);
  memcpy(password, g_match_password, sizeof password);
  LeaveCriticalSection(&g_match_cs);
  trigger_path(path, sizeof path);
  f = fopen(path, "wb");
  if (!f) {
    out("^1%s: cannot write %s\n", who, path);
    return;
  }
  fputs(target, f);
  if (password[0]) {
    fputc(' ', f);
    fputs(password, f);
  }
  fclose(f);
  out("%s: no control channel on 127.0.0.1:%d; fell back to startgame.trigger "
      "for %s%s\n",
      who, backend_ctl_port(), target,
      password[0] ? " (with join password)" : "");
}

/* The server's map and gametype from its getstatus reply (value of `key` in the
 * info line), 1 = found. */
static int status_value(const char *reply, const char *key, char *out,
                        size_t n) {
  char pattern[64];
  const char *s, *e;
  _snprintf(pattern, sizeof pattern - 1, "\\%s\\", key);
  pattern[sizeof pattern - 1] = 0;
  if (!(s = strstr(reply, pattern)))
    return 0;
  s += strlen(pattern);
  e = s + strcspn(s, "\\\n");
  if (e == s || (size_t)(e - s) >= n)
    return 0;
  memcpy(out, s, (size_t)(e - s));
  out[e - s] = 0;
  return 1;
}

/* the last join target (cx_match / connect / the browser), for Discord's
 * presence join secret; 1 = ip/port filled, 0 = no target yet. Any thread. */
int match_current_target(char *ip, size_t ipn, unsigned short *port) {
  char target[64];
  char *space;
  int p;
  if (!ip || ipn < 2 || !port)
    return 0;
  EnterCriticalSection(&g_match_cs);
  memcpy(target, g_match_target, sizeof target);
  LeaveCriticalSection(&g_match_cs);
  target[sizeof target - 1] = 0;
  space = strchr(target, ' ');
  if (!space || space == target)
    return 0;
  p = atoi(space + 1);
  if (p <= 0 || p > 65535)
    return 0;
  *space = 0;
  _snprintf(ip, ipn - 1, "%s", target);
  ip[ipn - 1] = 0;
  *port = (unsigned short)p;
  return 1;
}

static void target_split(char *ip, size_t ipn, unsigned short *port) {
  const char *space;
  EnterCriticalSection(&g_match_cs);
  space = strchr(g_match_target, ' ');
  _snprintf(ip, ipn - 1, "%.*s",
            space ? (int)(space - g_match_target) : (int)strlen(g_match_target),
            g_match_target);
  ip[ipn - 1] = 0;
  *port = (unsigned short)(space ? atoi(space + 1) : DEFAULT_JOIN_PORT);
  LeaveCriticalSection(&g_match_cs);
}

/* The server's map and mode: the browser's (it read them a moment ago) -> 2, or
 * the server's getstatus -> 1; 0 none. */
static int server_map_mode(char *map, size_t mapn, char *mode, size_t moden) {
  char ip[48], reply[4096];
  unsigned short port;
  struct sockaddr_in to;
  SOCKET s;
  DWORD timeout = 1200;
  int n, attempt;
  EnterCriticalSection(&g_match_cs);
  if (g_hint_map[0] && g_hint_mode[0]) {
    _snprintf(map, mapn - 1, "%s", g_hint_map);
    _snprintf(mode, moden - 1, "%s", g_hint_mode);
    map[mapn - 1] = mode[moden - 1] = 0;
    LeaveCriticalSection(&g_match_cs);
    return 2;
  }
  LeaveCriticalSection(&g_match_cs);
  target_split(ip, sizeof ip, &port);
  memset(&to, 0, sizeof to);
  to.sin_family = AF_INET;
  to.sin_port = htons(port);
  to.sin_addr.s_addr = inet_addr(ip);
  if (to.sin_addr.s_addr == INADDR_NONE) {
    struct hostent *he = gethostbyname(ip);
    if (!he || he->h_addrtype != AF_INET || !he->h_addr_list[0])
      return 0;
    memcpy(&to.sin_addr.s_addr, he->h_addr_list[0], 4);
  }
  if ((s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP)) == INVALID_SOCKET)
    return 0;
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout,
             sizeof timeout);
  /* getstatus twice, then getinfo twice: r1-server rate-limits status queries
   * per address (SVC_RateLimitAddress), so one dropped answer must not end the
   * join (28962 dropped one on 2026-11-26); getinfo has mapname and gametype
   * too */
  for (attempt = 0; attempt < 4; attempt++) {
    int info = attempt >= 2;
    if (info)
      sendto(s, "\xff\xff\xff\xffgetinfo r1map", 16, 0, (struct sockaddr *)&to,
             sizeof to);
    else
      sendto(s, "\xff\xff\xff\xffgetstatus\n", 14, 0, (struct sockaddr *)&to,
             sizeof to);
    n = recvfrom(s, reply, sizeof reply - 1, 0, NULL, NULL);
    if (n <= 0)
      continue;
    reply[n] = 0;
    if (status_value(reply, "mapname", map, mapn) &&
        status_value(reply, info ? "gametype" : "g_gametype", mode, moden) &&
        plain_token(map) && plain_token(mode)) {
      closesocket(s);
      return 1;
    }
  }
  closesocket(s);
  return 0;
}

/* 3.19, before a StartGame that does not come from the room's own start:
 * preload the server's map and mode with the client's own `preloadmap <map>
 * <gametype>` (0x470750 -> sub_5C7C70 -> zone list sub_49E600, which adds
 * common_gametype_mp for the multiplayer modes), as the room's start does.
 * Without it the gametype zone loaded only after the gamestate, the client
 * numbered composed guns 88 lower than the server (1136 vs 1224) and every
 * browser join failed with error 181 (2026-11-18). rcon_preload_keep waits for
 * both zones itself (0x49F180). */
static int preload_server_match(const char *who) {
  char map[64], mode[32];
  int from;
  if (!is_319())
    return 1;
  from = server_map_mode(map, sizeof map, mode, sizeof mode);
  if (!from) {
    out("^1%s: step 'preload' failed: the server did not tell its map and mode "
        "(getstatus, getinfo)\n",
        who);
    return 0;
  }
  out("%s: preloading %s %s (the server's map and mode, from %s)\n", who, map,
      mode, from == 2 ? "the browser" : "getstatus");
  if (!rcon_preload_keep(map, mode)) {
    out("^1%s: step 'preload' timed out: the %s / %s zones did not load in 30 "
        "s\n",
        who, map, mode);
    return 0;
  }
  return 1;
}

/* the JSON join request for the current target */
static void join_json(char *json, size_t n, int hold) {
  char ip[48], pw[160], map[64], mode[32];
  unsigned short port;
  int len;
  target_split(ip, sizeof ip, &port);
  EnterCriticalSection(&g_match_cs);
  ctl_json_str(pw, sizeof pw, g_match_password);
  memcpy(map, g_hint_map, sizeof map);
  memcpy(mode, g_hint_mode, sizeof mode);
  LeaveCriticalSection(&g_match_cs);
  len = _snprintf(
      json, n - 1,
      "{\"op\": \"join\", \"host\": \"%s\", \"port\": %u, \"hold\": %s", ip,
      port, hold ? "true" : "false");
  if (pw[0])
    len += _snprintf(json + len, n - 1 - len, ", \"password\": \"%s\"", pw);
  if (map[0] && mode[0])
    len += _snprintf(json + len, n - 1 - len,
                     ", \"map\": \"%s\", \"mode\": \"%s\"", map, mode);
  _snprintf(json + len, n - 1 - len, "}");
  json[n - 1] = 0;
  SecureZeroMemory(pw, sizeof pw);
}

/* param: 1 = cx_match (room + start), 0 = cx_room (room only), 2 = cx_start
 * (start; the client is in a room) */
static DWORD WINAPI join_thread(LPVOID param) {
  int mode = (int)(intptr_t)param;
  const char *who = mode == 1 ? "cx_match" : mode == 2 ? "cx_start" : "cx_room";
  struct ctl_req *req = NULL;
  char json[512], state[32];
  g_job_id[0] = 0;
  if (mode != 0) {
    /* A connect/cx_match issued in a match must not start the new preload from
     * inside the previous map's loader. The caller has already asked for a
     * disconnect; wait until the lobby is back AND the zone loader is idle
     * before creating the room or preloading. */
    if (!in_lobby())
      Cbuf_AddText("disconnect\n");
    if (!wait_for(join_ready, 60000)) {
      out("^1%s: step 'leave match' timed out: the previous map is still "
          "loading after 60 s\n",
          who);
      goto done;
    }
  }
  if (mode != 0) {
    match_state_dump(who);
    join_json(json, sizeof json, mode == 1);
    req = ctl_open("join", json);
    SecureZeroMemory(json, sizeof json);
    if (req) {
      /* the match key first: a wrong password or a dead server ends the join
       * before the room is touched */
      int r = ctl_wait(req, mode == 1 ? "matchkey_ok" : "pushed", 8000, state,
                       sizeof state);
      ctl_id(req, g_job_id, sizeof g_job_id);
      if (r != 1) {
        if (r < 0) {
          out("^1%s: step 'match key' timed out (no answer from the backend in "
              "8 s, last state '%s')\n",
              who, state);
          if (g_job_id[0])
            ctl_simple("cancel", g_job_id);
        }
        goto done;
      }
      if (mode == 2)
        goto done;
    } else {
      rcon_forget_private(); /* an older backend: a devmap file left behind
                                would steer this room */
      if (mode == 2) {
        request_start_file(who);
        goto done;
      }
    }
  }
  /* leave the room an earlier cx_room / cx_match (or the last match) left
   * behind, then make the new one */
  if (!match_room_leave(who) || !match_room_create(who))
    goto fail;
  if (mode == 0) {
    out("cx_room: room created; edit classes in the room, then cx_start (or "
        "the room's start button)\n");
    goto done;
  }
  if (!preload_server_match(who) || g_match_cancel)
    goto fail;
  if (req) {
    if (!ctl_simple("start", g_job_id)) {
      out("^1%s: step 'start' failed: the backend did not take the start of "
          "job %s\n",
          who, g_job_id);
      goto fail;
    }
    if (ctl_wait(req, "pushed", 10000, state, sizeof state) < 0)
      out("^1%s: step 'StartGame' timed out (last state '%s')\n", who, state);
  } else {
    request_start_file(who);
  }
  goto done;
fail:
  if (req && g_job_id[0])
    ctl_simple("cancel", g_job_id);
done:
  if (req)
    ctl_close(req);
  g_match_cancel = 0;
  InterlockedExchange(&g_match_busy, 0);
  return 0;
}

static void start_join(int mode) {
  HANDLE t;
  if (InterlockedCompareExchange(&g_match_busy, 1, 0) != 0) {
    out("^1a join is already running (cx_join_cancel stops it)\n");
    return;
  }
  g_match_cancel = 0;
  t = CreateThread(NULL, 0, join_thread, (LPVOID)(intptr_t)mode, 0, NULL);
  if (t)
    CloseHandle(t);
  else
    InterlockedExchange(&g_match_busy, 0);
}

static void __cdecl cmd_cx_room(void) { start_join(0); }

static void __cdecl cmd_cx_start(void) {
  set_target();
  start_join(2);
}

static void __cdecl cmd_cx_match(void) {
  if (!in_lobby())
    Cbuf_AddText("disconnect\n"); /* in a match: leave it first (no room can be
                                     made inside a match) */
  set_target();
  start_join(1);
}

static void __cdecl cmd_cx_join_cancel(void) {
  if (!g_match_busy) {
    out("cx_join_cancel: no join is running\n");
    return;
  }
  g_match_cancel = 1;
  if (g_job_id[0])
    ctl_simple("cancel", g_job_id);
  out("cx_join_cancel: stopping the join\n");
}

/* the gamename a server for this client build reports in getinfo (codoMP_319 /
 * the QA build of r1-server) */
const char *match_gamename(void) { return is_319() ? "CoDOL319" : "CoDOLQA"; }

#include "component/fastdl.h"

/* Direct join path (bypasses FastDL preflight; called by match_join or by
 * FastDL once downloads finish). */
void match_join_direct(const char *ip, unsigned short port,
                       const char *password, const char *map,
                       const char *mode) {
  char p[8];
  _snprintf(p, sizeof p - 1, "%u", port);
  p[sizeof p - 1] = 0;
  if (!in_lobby())
    Cbuf_AddText("disconnect\n");
  set_target_values(ip, p, password, map, mode);
  start_join(1);
}

/* The server browser and `connect`: join ip:port with an optional password and
 * the map / mode the caller already knows (NULL = ask the server). The password
 * goes to the backend only; it is not printed or logged. Any thread. */
void match_join(const char *ip, unsigned short port, const char *password,
                const char *map, const char *mode) {
  if (fastdl_preflight_join(ip, port, password, map, mode))
    return;
  match_join_direct(ip, port, password, map, mode);
}

/* ---- the server's message of the day on the loading screen ----
 * The loading screen's intel panel (F1) shows up to three tips: dvars
 * loadHintEnable_N / loadHintIcon_N / loadHintName_N / loadHintDesc_N, which
 * the UI script command setLoadingHint (QA 0x617740 at 0xC52404, 3.19
 * 0x5F53E0 at 0xDAA69C in the UI command table) fills with localization keys
 * from mp/loadingScreenHints.csv
 * ("LOAD_HINT_TDM_HINT_DESC_0"); the menu shows "@" + key, localized. Its table
 * entry is pointed at a wrapper: after the game has picked its tips, the
 * localized strings of tip 0's two keys (LocalizeEntry assets, type 27: {value,
 * name}) point at the server's name and sv_motd, so the panel shows them
 * through the game's own path (a plain dvar value came out as "@Welcome!...").
 * They get their own text back on the next join. overlay_motd_query asked the
 * server when the join started.
 *
 * The text is the server's, so only this reaches the UI: printable characters,
 * and colour codes ^0..^9, ^: and ^; (the text renderer draws them as colours).
 * Every other '^' sequence is dropped: '^' followed by a control character
 * embeds a material (button icons) in this renderer. Control characters and a
 * leading '@' (a localization key) go too. */
#define VA_UI_CMD_SET_LOADING_HINT_QA                                          \
  0xC52404u /* {name, function} pair: the function pointer */
#define VA_SET_LOADING_HINT_QA 0x617740u
/* 3.19 keeps the same UI command (name at 0xDAA698, function slot 0xDAA69C) and
 * still fills loadHintName_N / loadHintDesc_N from mp/loadingscreenhints.csv,
 * whose rows are LocalizeEntry keys (LOAD_HINT_TDM_HINT_NAME_0). */
#define VA_UI_CMD_SET_LOADING_HINT_319 0xDAA69Cu
#define VA_SET_LOADING_HINT_319 0x5F53E0u
#define VA_DB_BUCKETS 0x1BC9F20u
#define DB_HASH_SIZE 0x13880u
#define ASSET_LOCALIZE 27
#define MOTD_HINT_MAX 240

typedef void(__cdecl *ui_command_fn)(int, int, int);
static ui_command_fn g_set_loading_hint;

static void safe_text(char *out, size_t size, const char *in) {
  size_t n = 0;
  while (*in == '@' || *in == ' ')
    in++;
  for (; *in && n + 1 < size; in++) {
    if (in[0] == '^') {
      if (((in[1] >= '0' && in[1] <= '9') || in[1] == ':' || in[1] == ';' ||
           in[1] == '<') &&
          n + 2 < size) {
        out[n++] = '^';
        out[n++] = in[1];
      }
      if (in[1])
        in++;
      continue;
    }
    if ((unsigned char)*in < 32)
      continue;
    out[n++] = *in;
  }
  out[n] = 0;
}

/* the value field of a loaded LocalizeEntry, NULL when the key is not loaded */
const char **localize_slot(const char *key) {
  const unsigned *buckets = (const unsigned *)A(VA_DB_BUCKETS);
  const unsigned *entries = db_entries();
  unsigned h = ASSET_LOCALIZE, i, guard;
  const char *c;
  if (!key || !*key)
    return NULL;
  for (c = key; *c; c++)
    h = (*c == '\\' ? '/' : (unsigned)tolower((unsigned char)*c)) + 31u * h;
  for (i = buckets[h % DB_HASH_SIZE], guard = 0; i && guard < 4096;
       i = entries[7 * i + 5], guard++) {
    const unsigned *e = &entries[7 * i];
    const char **loc = (const char **)e[2];
    if (e[0] == ASSET_LOCALIZE && loc && loc[1] && !_stricmp(loc[1], key))
      return loc;
  }
  return NULL;
}

static struct {
  const char **slot;
  const char *orig;
} g_loc_patch[2];
static char g_hint_name[128], g_hint_desc[MOTD_HINT_MAX];

static void hint_restore(void) {
  int i;
  for (i = 0; i < 2; i++) {
    __try {
      if (g_loc_patch[i].slot)
        *g_loc_patch[i].slot = g_loc_patch[i].orig;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    g_loc_patch[i].slot = NULL;
  }
}

/* tip 0's localized name and description now read name and desc */
static void hint_apply(const char *name, const char *desc) {
  static const char *const dvars[2] = {"loadHintName_0", "loadHintDesc_0"};
  char key[96];
  int i;
  strcpy(g_hint_name, name);
  strcpy(g_hint_desc, desc);
  for (i = 0; i < 2; i++) {
    __try {
      unsigned char *dvar = Dvar_FindVar(dvars[i]);
      const char *value = dvar ? *(const char **)(dvar + 0x0C) : NULL;
      const char **slot;
      if (!value)
        continue;
      _snprintf(key, sizeof key - 1, "%s", value[0] == '@' ? value + 1 : value);
      key[sizeof key - 1] = 0;
      if (!(slot = localize_entry_slot(key)))
        continue;
      g_loc_patch[i].slot = slot;
      g_loc_patch[i].orig = *slot;
      *slot = i ? g_hint_desc : g_hint_name;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
  }
}

/* The black bar above the loading bar is the loadscreen menu's "did you know"
 * line: one random row of mp/didyouknow.csv (one column of "@PLATFORM_DYK_..."
 * keys; the coop, zombies and other modes have their own tables). With a
 * message of the day every row of those tables points at it (plain text, which
 * the menu shows as it is, where a '@' key is localized); the rows get their
 * own text back for a server without one. */
static const char *const g_dyk_tables[] = {
    "mp/didyouknow.csv",         "mp/didyouknowcoop.csv",
    "mp/didyouknowzm.csv",       "mp/didyouknowevac.csv",
    "mp/didyouknowsurvival.csv", "mp/didyouknowgunship.csv",
    "mp/didyouknowasym.csv",     "mp/didyouknowborg.csv",
};
#define DYK_MAX_ROWS 128
static struct {
  const unsigned char *table;
  const char *orig[DYK_MAX_ROWS];
  int rows;
} g_dyk[sizeof g_dyk_tables / sizeof g_dyk_tables[0]];
static char g_dyk_text[MOTD_HINT_MAX];

static void dyk_apply(const char *text) {
  size_t t;
  int r;
  if (text)
    strcpy(g_dyk_text, text);
  for (t = 0; t < sizeof g_dyk_tables / sizeof g_dyk_tables[0]; t++) {
    __try {
      const unsigned char *table = find_table(g_dyk_tables[t]);
      int cols, rows;
      const char **cells;
      if (!table)
        continue;
      cols = *(const int *)(table + 4);
      rows = *(const int *)(table + 8);
      cells = *(const char ***)(table + 12);
      if (cols < 1 || rows < 1 || rows > DYK_MAX_ROWS || !cells)
        continue;
      if (g_dyk[t].table != table) { /* first use (or a reloaded table): keep
                                        the table's own text */
        g_dyk[t].table = table;
        g_dyk[t].rows = rows;
        for (r = 0; r < rows; r++)
          g_dyk[t].orig[r] = cells[2 * (r * cols)];
      }
      for (r = 0; r < g_dyk[t].rows && r < rows; r++)
        cells[2 * (r * cols)] = text ? g_dyk_text : g_dyk[t].orig[r];
    } __except (EXCEPTION_EXECUTE_HANDLER) {
      g_dyk[t].table = NULL;
    }
  }
}

static void __cdecl set_loading_hint(int a, int b, int c) {
  char host[128], motd[MOTD_HINT_MAX], name[128], text[MOTD_HINT_MAX];
  hint_restore(); /* the last join's patched strings get their own text back
                     before the game reads them */
  g_set_loading_hint(a, b, c);
  if (!overlay_motd_get(host, sizeof host, motd, sizeof motd) || !motd[0]) {
    dyk_apply(NULL);
    return;
  }
  safe_text(name, sizeof name, host[0] ? host : "Message of the day");
  safe_text(text, sizeof text, motd);
  if (!text[0]) {
    dyk_apply(NULL);
    return;
  }
  dyk_apply(text);
  hint_apply(name[0] ? name : "Message of the day", text);
}

static void install_motd_hint(void) {
  int is319 = g_engine && g_engine->build == BUILD_RETAIL_319;
  unsigned slot_va =
      is319 ? VA_UI_CMD_SET_LOADING_HINT_319 : VA_UI_CMD_SET_LOADING_HINT_QA;
  ui_command_fn expected = (ui_command_fn)A(is319 ? VA_SET_LOADING_HINT_319
                                                  : VA_SET_LOADING_HINT_QA);
  ui_command_fn *slot = (ui_command_fn *)A(slot_va);
  DWORD old;
  if (*slot != expected ||
      !VirtualProtect(slot, sizeof *slot, PAGE_READWRITE, &old)) {
    out(BRAND_LOG_PREFIX
        "loading tip not hooked (setLoadingHint not where expected)\n");
    return;
  }
  g_set_loading_hint = *slot;
  *slot = set_loading_hint;
  VirtualProtect(slot, sizeof *slot, old, &old);
}

/* cx_ready [0|1]: the custom lobby's Ready button without the menu (3.19). The
 * Scaleform binding AS_SetReadyState (0x7CF850, build 1649370) calls the room
 * manager's virtual 0x84 (thiscall, one bool); the same call here, so a test
 * rig can press Ready and drive the real room start (consent -> search ->
 * prepare -> StartGame). */
typedef void(__fastcall *room_set_ready_fn)(void *self, void *edx, int ready);
int rcon_preload_keep(const char *map, const char *mode);
static char g_ready_map[64], g_ready_mode[32];
static volatile LONG g_ready_pending;

static void ready_press(int ready) {
  void *mgr = *(void *volatile *)A(VA_ROOM_MGR_319);
  if (!mgr || !*(void **)((char *)mgr + 28)) {
    out("cx_ready: no room (cx_room first)\n");
    return;
  }
  ((room_set_ready_fn)(*(void ***)mgr)[0x84 / 4])(mgr, 0, ready & 0xFF);
  out("cx_ready: ready %d\n", ready);
}

/* A room made without the menu (cx_room) names no mode, so its start preloads
 * nothing and the join numbers composed guns from 1136 (error 181), as with the
 * devmap room (rcon.c). `cx_ready <map> <mode>` preloads like cx_match first,
 * then queues `cx_ready 1` for the main thread (the room manager is not
 * thread-safe). */
static DWORD WINAPI ready_worker(LPVOID unused) {
  char json[256], jmap[96], jmode[64], state[32];
  struct ctl_req *req;
  (void)unused;
  /* the room's map and mode for the backend, as the menu's room settings
   * message names them: a custom game with game_server_319=auto starts its own
   * server on them (backend custom_server.py) */
  ctl_json_str(jmap, sizeof jmap, g_ready_map);
  ctl_json_str(jmode, sizeof jmode, g_ready_mode);
  _snprintf(json, sizeof json - 1,
            "{\"op\": \"room_choice\", \"map\": \"%s\", \"mode\": \"%s\"}",
            jmap, jmode);
  json[sizeof json - 1] = 0;
  if ((req = ctl_open("cx_ready", json)) != NULL) {
    if (ctl_wait(req, "set", 3000, state, sizeof state) != 1)
      out("cx_ready: the backend did not take the room's map / mode (%s)\n",
          state[0] ? state : "no answer");
    ctl_close(req);
  }
  if (rcon_preload_keep(g_ready_map, g_ready_mode)) {
    /* the room's own start preloads again, with the room's default map and no
     * mode unless told (rcon.c) */
    rcon_expect_room(g_ready_map, g_ready_mode);
    Cbuf_AddText("cx_ready 1\n");
  } else
    out("cx_ready: preload of %s / %s failed; not pressing Ready\n",
        g_ready_map, g_ready_mode);
  InterlockedExchange(&g_ready_pending, 0);
  return 0;
}

static void __cdecl cmd_cx_ready(void) {
  HANDLE t;
  if (!is_319()) {
    out("cx_ready: 3.19 only\n");
    return;
  }
  if (Cmd_Argc() < 3) {
    ready_press(Cmd_Argc() >= 2 ? atoi(Cmd_Argv(1)) != 0 : 1);
    return;
  }
  if (InterlockedExchange(&g_ready_pending, 1)) {
    out("cx_ready: a preload is already running\n");
    return;
  }
  _snprintf(g_ready_map, sizeof g_ready_map - 1, "%s", Cmd_Argv(1));
  _snprintf(g_ready_mode, sizeof g_ready_mode - 1, "%s", Cmd_Argv(2));
  t = CreateThread(NULL, 0, ready_worker, NULL, 0, NULL);
  if (t)
    CloseHandle(t);
  else
    InterlockedExchange(&g_ready_pending, 0);
}

void match_register(void) {
  InitializeCriticalSection(&g_match_cs);
  command_add("cx_ready", cmd_cx_ready);
  command_add("cx_room", cmd_cx_room);
  command_add("cx_start", cmd_cx_start);
  command_add("cx_match", cmd_cx_match);
  command_add("cx_join_cancel", cmd_cx_join_cancel);
  if (g_engine)
    install_motd_hint(); /* QA and 3.19 both fill the loading screen's hint
                            dvars through setLoadingHint */
}

/* "ip port" of the last cx_match / cx_start target, "" before the first
 * (fsmod.c rejoins with it) */
const char *match_last_target(void) { return g_match_target; }

void match_set_last_target(const char *ip, int port) {
  EnterCriticalSection(&g_match_cs);
  _snprintf(g_match_target, sizeof g_match_target - 1, "%s %d",
            ip && *ip ? ip : "127.0.0.1", port);
  g_match_target[sizeof g_match_target - 1] = 0;
  LeaveCriticalSection(&g_match_cs);
}
