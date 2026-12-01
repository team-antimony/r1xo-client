"""Custom games on a server started for them (3.19 client, `--game-server auto`).

A custom game room used to be sent to one standing server (game_server_319, e.g. 127.0.0.1:28962) that had to be
started by hand beforehand, kept running between matches, and was moved from map to map by rcon. That server's state
leaked from match to match (composed-gun numbering of the last map: error 181 on mp_overgrown, 2026-11-27).

Like an IW4x / Plutonium private match, the room's host now gets a server of their own only while it is needed:

* the room's start (its server search, 21/5) starts a server with the room's map and mode on the custom-game port
  (default 28971) through the same launcher `devmap` / `host` use (r1-mod.ini private_server, START-PRIVATE.cmd
  contract: <port> <map> <gametype> <rcon password> [bind] [master|-] [join password|-] [map|devmap], or a
  start-server.ps1 with named parameters), with a fresh random rcon password, and answers once it runs the map
  (a cold start is ~14 s; the client waits ~30 s);
* the next match from a room reuses it when it already runs that map and mode with no players on it (a fresh round
  with map_restart), and otherwise starts it again from scratch, so no state carries from one match to the next;
* it stops by itself after `idle` seconds with no players on it, when the game's lobby connection has been gone for
  `orphan` seconds, and with the backend (Windows job object: the backend's exit closes the job and kills the server).

Dedicated servers are a separate thing: a fixed --game-server ip:port is still sent rooms as before, and the server
browser / `connect` / `cx_match` join any listed server. codoMP_319 computes per-map NetConstStrings natively from
v461 zones, so no pre-generated r1-mod_ncs319_<map>.tsv file is needed.
SPDX-License-Identifier: GPL-3.0-or-later
"""
import os
import secrets
import subprocess
import threading
import time
from pathlib import Path

from . import matchmaking319 as mm

DEFAULT_PORT = 28971
DEFAULT_IDLE = 300.0         # seconds with no players before the server stops
DEFAULT_ORPHAN = 45.0        # seconds without the game's lobby connection before it stops
START_TIMEOUT = 75.0         # a cold start plus the map load (mp_overgrown: 13.8 s on 2026-11-27)
SETTLE = float(os.environ.get('R1_CUSTOM_SETTLE', '0'))   # experiment: seconds to wait after it answers
REPO = Path(__file__).resolve().parent.parent.parent


def humans(server, timeout=0.5):
    """getstatus player lines -> number of players whose ping is not 0 (codoMP_319's bots report 0), or None when the
    server does not answer."""
    import socket
    try:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
            sock.settimeout(timeout)
            sock.sendto(b'\xff\xff\xff\xffgetstatus\n', tuple(server))
            data, _ = sock.recvfrom(65536)
    except OSError:
        return None
    lines = data.split(b'\n')
    if len(lines) < 2 or not lines[0].endswith(b'statusResponse'):
        return None
    count = 0
    for line in lines[2:]:
        parts = line.split(b' ', 2)
        if len(parts) == 3 and parts[1].isdigit() and int(parts[1]) != 0:
            count += 1
    return count


class _Job:
    """A Windows job object that kills everything in it when its last handle closes (with this process)."""

    def __init__(self):
        import ctypes
        from ctypes import wintypes
        self.k32 = ctypes.WinDLL('kernel32', use_last_error=True)
        self.k32.CreateJobObjectW.restype = wintypes.HANDLE
        self.handle = self.k32.CreateJobObjectW(None, None)
        if not self.handle:
            raise OSError('CreateJobObject failed')

        class BASIC(ctypes.Structure):
            _fields_ = [('PerProcessUserTimeLimit', ctypes.c_int64), ('PerJobUserTimeLimit', ctypes.c_int64),
                        ('LimitFlags', wintypes.DWORD), ('MinimumWorkingSetSize', ctypes.c_size_t),
                        ('MaximumWorkingSetSize', ctypes.c_size_t), ('ActiveProcessLimit', wintypes.DWORD),
                        ('Affinity', ctypes.c_size_t), ('PriorityClass', wintypes.DWORD),
                        ('SchedulingClass', wintypes.DWORD)]

        class IO(ctypes.Structure):
            _fields_ = [(n, ctypes.c_uint64) for n in ('r', 'w', 'o', 'rb', 'wb', 'ob')]

        class EXTENDED(ctypes.Structure):
            _fields_ = [('BasicLimitInformation', BASIC), ('IoInfo', IO), ('ProcessMemoryLimit', ctypes.c_size_t),
                        ('JobMemoryLimit', ctypes.c_size_t), ('PeakProcessMemoryUsed', ctypes.c_size_t),
                        ('PeakJobMemoryUsed', ctypes.c_size_t)]

        info = EXTENDED()
        info.BasicLimitInformation.LimitFlags = 0x2000          # JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
        if not self.k32.SetInformationJobObject(wintypes.HANDLE(self.handle), 9, ctypes.byref(info),
                                                ctypes.sizeof(info)):
            raise OSError('SetInformationJobObject failed')

    def add(self, process_handle):
        from ctypes import wintypes
        return bool(self.k32.AssignProcessToJobObject(wintypes.HANDLE(self.handle), wintypes.HANDLE(process_handle)))

    def terminate(self):
        from ctypes import wintypes
        self.k32.TerminateJobObject(wintypes.HANDLE(self.handle), 1)

    def close(self):
        from ctypes import wintypes
        if self.handle:
            self.k32.CloseHandle(wintypes.HANDLE(self.handle))
            self.handle = None

    def __del__(self):
        try:
            self.close()
        except Exception:
            pass


def spawn_in_job(argv):
    """Start argv suspended, put it in a fresh kill-on-close job, resume it -> (Popen, job). The launcher's own
    children (the server it `start`s) are created inside the job too."""
    import ctypes
    CREATE_SUSPENDED, CREATE_NO_WINDOW = 0x4, 0x08000000
    job = _Job()
    proc = None
    try:
        proc = subprocess.Popen(argv, creationflags=CREATE_SUSPENDED | CREATE_NO_WINDOW, stdin=subprocess.DEVNULL,
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, close_fds=True)
        if not job.add(int(proc._handle)):
            raise OSError('AssignProcessToJobObject failed')
        ctypes.WinDLL('ntdll').NtResumeProcess(ctypes.c_void_p(int(proc._handle)))
        return proc, job
    except Exception:
        if proc is not None:
            try:
                proc.kill()
            except OSError:
                pass
        job.close()
        raise


def launcher_command(launcher, port, map_name, mode, password, bind):
    """The command line for the private_server launcher contract (no cheats, no master, no join password)."""
    if str(launcher).lower().endswith('.ps1'):
        return ['powershell.exe', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', str(launcher), '-Port',
                str(port), '-Map', map_name, '-Gametype', mode, '-Rcon', password, '-BindIp', bind, '-Master', '',
                '-Hidden']
    # cmd.exe /c with the whole line quoted once more, as the client's devmap does
    return 'cmd.exe /c ""%s" %d %s %s %s %s - - map"' % (launcher, port, map_name, mode, password, bind)


class CustomGameServers:
    """The one on-demand server of this backend's player. Thread safe."""

    def __init__(self, launcher, *, port=DEFAULT_PORT, bind='127.0.0.1', idle=DEFAULT_IDLE, orphan=DEFAULT_ORPHAN,
                 game_dir=None, zone_dirs=(), atlas=None, event=None, spawn=None, status=None, players=None,
                 rcon=None, connected=None, clock=None, sleep=None, start_timeout=START_TIMEOUT, watch=True):
        self.launcher = str(launcher) if launcher else ''
        self.port = int(port)
        self.bind = bind or '127.0.0.1'
        self.idle = float(idle)
        self.orphan = float(orphan)
        self.game_dir = game_dir
        self.zone_dirs = list(zone_dirs)
        self.atlas = atlas
        self.event = event or (lambda *a, **k: None)
        self.spawn = spawn or spawn_in_job
        self.status = status or mm.query_status
        self.players = players or humans
        self.rcon = rcon or mm.send_rcon
        self.connected = connected or (lambda: True)
        self.clock = clock or time.monotonic
        self.sleep = sleep or time.sleep
        self.start_timeout = start_timeout
        self.watch = watch           # the idle / orphan watcher thread (tests call check() themselves)
        self.lock = threading.RLock()
        self.proc = self.job = None
        self.password = ''
        self.running = None          # (map, mode) it was started with / last put on
        self._fresh_for = None       # (map, mode) pre-warmed and not yet handed to a match (skip map_restart)
        self._starting = None        # (map, mode, threading.Event, dict) while a background pre-warm is booting
        self._cancel_start = threading.Event()
        self._missed_polls = 0
        self.busy_at = 0.0           # last time it had players, or was started / handed to a room
        self.gone_at = None          # when the lobby connection was first seen gone
        self.in_search = 0
        self._watch = None
        self._stopping = threading.Event()

    # the address rooms are sent to; 127.0.0.1 even when it listens on 0.0.0.0 (the host joins locally)
    @property
    def addr(self):
        return ('127.0.0.1' if self.bind in ('0.0.0.0', '') else self.bind, self.port)

    def owns(self, server_addr):
        return server_addr is not None and tuple(server_addr) == self.addr

    def alive(self):
        with self.lock:
            return self.proc is not None and self.proc_running()

    def proc_running(self):
        # the launcher (cmd.exe) returns at once; the server lives on in the job, so ask the server
        return self.status(self.addr, 0.5) is not None or (self.proc is not None and self.proc.poll() is None)

    def describe(self):
        with self.lock:
            if self.proc is None:
                return 'on demand (port %d, not running)' % self.port
            return 'on demand %s:%d (%s %s)' % (self.addr + (self.running or ('?', '?')))

    def prewarm(self, map_name, mode):
        """Start booting a server for (map_name, mode) in the background when the player enters or updates a custom
        room, so the server is already up (or nearly up) by the time they click Ready (21/5)."""
        if not (mm._safe(map_name) and mm._safe(mode)):
            return False
        if mode in mm.UNSUPPORTED_MODES or mode == 'zm' or map_name.startswith('zm_'):
            return False
        if not self.launcher or not os.path.exists(self.launcher):
            return False
        with self.lock:
            if self.in_search:
                return False
            if self._starting is not None:
                if self._starting[0] == map_name and self._starting[1] == mode:
                    return True
                self._cancel_start.set()
            elif self.proc is not None and self.running == (map_name, mode) and self._fresh_for == (map_name, mode):
                return True
            done = threading.Event()
            box = {}
            token = (map_name, mode, done, box)
            self._starting = token

        def run():
            try:
                self._ensure_impl(map_name, mode, fresh=True, token=token)
                box['ok'] = True
            except Exception as exc:
                box['error'] = exc
            finally:
                done.set()
                with self.lock:
                    if self._starting is token:
                        self._starting = None

        threading.Thread(target=run, name='custom-server-prewarm', daemon=True).start()
        return True

    def ensure(self, map_name, mode):
        """Put a server running map_name / mode on the custom-game port -> ((ip, port), rcon password, state);
        state 'reused' (it ran them with no players: map_restart, or freshly pre-warmed) or 'started'. Raises
        RuntimeError when it does not come up."""
        if not (mm._safe(map_name) and mm._safe(mode)):
            raise RuntimeError('map / mode not usable on a command line: %r %r' % (map_name, mode))
        # If a background pre-warm is already booting this exact (map, mode), join it instead of restarting.
        # If it is booting a different (map, mode), cancel it first so it releases self.lock promptly.
        wait_for = None
        with self.lock:
            if self._starting is not None:
                if self._starting[0] == map_name and self._starting[1] == mode:
                    wait_for = self._starting
                else:
                    self._cancel_start.set()
        if wait_for is not None:
            wait_for[2].wait(self.start_timeout + 5.0)
        return self._ensure_impl(map_name, mode, fresh=False, token=None)

    def _ensure_impl(self, map_name, mode, *, fresh, token):
        with self.lock:
            if token is not None and self._starting is not token:
                return None
            self._cancel_start.clear()
            self.in_search += 1
            try:
                if self.proc is not None:
                    current = self.status(self.addr, 0.5)
                    on_it = bool(current and current.get('mapname') == map_name and
                                 current.get('g_gametype') == mode)
                    if on_it and self.players(self.addr) == 0:
                        if self._fresh_for == (map_name, mode):
                            self._fresh_for = (map_name, mode) if fresh else None
                            self.busy_at = self.clock()
                            self.event('custom_server_reused', host='%s:%d' % self.addr, map=map_name, mode=mode,
                                       prewarmed=True)
                            return self.addr, self.password, 'reused'
                        if fresh:
                            return self.addr, self.password, 'reused'
                        state = mm.prepare_server(self.addr, self.password, map_name, mode, status=self.status,
                                                  rcon=self.rcon, clock=self.clock, sleep=self.sleep)
                        if state == 'restarted':
                            self._fresh_for = None
                            self.busy_at = self.clock()
                            self.event('custom_server_reused', host='%s:%d' % self.addr, map=map_name, mode=mode)
                            return self.addr, self.password, 'reused'
                    self._stop_locked('next match on %s %s' % (map_name, mode))
                self._start_locked(map_name, mode, fresh=fresh)
                return self.addr, self.password, 'started'
            finally:
                self.in_search -= 1

    def _start_locked(self, map_name, mode, *, fresh=False):
        if not self.launcher or not os.path.exists(self.launcher):
            raise RuntimeError('no server launcher (r1-mod.ini private_server=): %r' % self.launcher)
        if self.status(self.addr, 0.5) is not None:
            # something else (a server started by hand, or a dead backend's) holds the port
            raise RuntimeError('port %d is taken by a server this backend did not start' % self.port)
        self.password = 'r1c' + secrets.token_hex(8)
        started = self.clock()
        self.event('custom_server_starting', host='%s:%d' % self.addr, bind=self.bind, map=map_name, mode=mode,
                   launcher=self.launcher, prewarm=fresh)
        self.proc, self.job = self.spawn(launcher_command(self.launcher, self.port, map_name, mode, self.password,
                                                          self.bind))
        self.running = (map_name, mode)
        self._fresh_for = (map_name, mode) if fresh else None
        self._missed_polls = 0
        deadline = started + self.start_timeout
        while self.clock() < deadline:
            if fresh and self._cancel_start.is_set():
                self._stop_locked('prewarm superseded')
                raise RuntimeError('prewarm cancelled')
            current = self.status(self.addr, 0.5)
            if current and current.get('mapname') == map_name and current.get('g_gametype') == mode:
                if SETTLE:
                    self.sleep(SETTLE)
                self.busy_at = self.clock()
                self.gone_at = None
                self.event('custom_server_started', host='%s:%d' % self.addr, map=map_name, mode=mode,
                           seconds=round(self.clock() - started, 1), prewarm=fresh)
                self._watch_start()
                return
            self.sleep(0.5)
        self._stop_locked('did not come up on %s within %d s' % (map_name, self.start_timeout))
        raise RuntimeError('the custom game server did not start %s within %d s (see its qconsole.log)' % (
            map_name, self.start_timeout))

    def stop(self, reason):
        self._cancel_start.set()
        with self.lock:
            self._stop_locked(reason)

    def _stop_locked(self, reason):
        if self.proc is None and self.job is None:
            return
        if self.password:
            self.rcon(self.addr, self.password, 'quit')
            # brief grace period so codoMP_319 flushes qconsole.log and releases its UDP socket cleanly
            for _ in range(5):
                if self.status(self.addr, 0.2) is None:
                    break
                self.sleep(0.2)
        if self.job is not None:
            try:
                self.job.terminate()
                self.job.close()
            except OSError:
                pass
        elif self.proc is not None and self.proc.poll() is None:
            self.proc.kill()
        self.event('custom_server_stopped', host='%s:%d' % self.addr, reason=reason)
        self.proc = self.job = None
        self.running = None
        self._fresh_for = None
        self._missed_polls = 0
        self.password = ''
        # the UDP port must be free before the next start binds it
        for _ in range(20):
            if self.status(self.addr, 0.25) is None:
                break
            self.sleep(0.25)

    def check(self):
        """One idle / orphan check (the watcher runs it every few seconds)."""
        with self.lock:
            if self.proc is None or self.in_search:
                return
            now = self.clock()
            count = self.players(self.addr)
            if count is None:
                self._missed_polls += 1
                if self.proc.poll() is not None and self._missed_polls >= 2:
                    self.event('custom_server_exited', host='%s:%d' % self.addr)
                    if self.job is not None:
                        try:
                            self.job.terminate()
                            self.job.close()
                        except OSError:
                            pass
                    self.proc = self.job = None
                    self.running = None
                    self._fresh_for = None
                    self._missed_polls = 0
                    self.password = ''
                    return
            else:
                self._missed_polls = 0
            if count:
                self._fresh_for = None
                self.busy_at = now
            if not self.connected():
                if self.gone_at is None:
                    self.gone_at = now
                if now - self.gone_at >= self.orphan and not count:
                    self._stop_locked('the game left (no lobby connection for %d s)' % self.orphan)
                    return
            else:
                self.gone_at = None
            if now - self.busy_at >= self.idle:
                self._stop_locked('idle: no players for %d s' % self.idle)

    def _watch_start(self):
        if not self.watch or (self._watch is not None and self._watch.is_alive()):
            return

        def loop():
            while not self._stopping.wait(5.0):
                try:
                    self.check()
                except Exception as exc:
                    self.event('custom_server_watch_error', reason=repr(exc))

        self._watch = threading.Thread(target=loop, name='custom-server-watch', daemon=True)
        self._watch.start()

    def close(self):
        self._stopping.set()
        self.stop('backend stopping')


def find_launcher(explicit=None, game_dir=None):
    """The launcher a custom game starts: --custom-game-launcher; else the clean copy's start-server.ps1 one folder
    above the game folder; else this repository's tools/dev/private_match.cmd (the same order as the client's
    `devmap`)."""
    if explicit and os.path.exists(explicit):
        return explicit
    if game_dir:
        candidate = Path(game_dir).resolve().parent / 'start-server.ps1'
        if candidate.exists():
            return str(candidate)
    candidate = REPO / 'tools' / 'dev' / 'private_match.cmd'
    return str(candidate) if candidate.exists() else None
