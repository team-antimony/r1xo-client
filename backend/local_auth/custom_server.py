"""Custom games on a server started for them (3.19 client, `--game-server auto`).

A custom game room used to be sent to one standing server (game_server_319, e.g. 127.0.0.1:28962) that had to be
started by hand beforehand, kept running between matches, and was moved from map to map by rcon. That server's state
leaked from match to match (composed-gun numbering of the last map: error 181 on mp_overgrown, 2026-11-27).

Like an IW4x / Plutonium private match, the room's host now gets a server of their own only while it is needed:

* the room's start (its server search, 21/5) starts a server with the room's map and mode on the custom-game port
  (default 28971) through the same launcher `devmap` / `host` use (r1xo.ini net_private_server, START-PRIVATE.cmd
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
import signal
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


def parse_status_response(data):
    """Raw UDP statusResponse -> (dvars dict, human player count) or (None, None).
    Human players are those whose ping is not 0 (codoMP_319's bots report 0)."""
    lines = data.split(b'\n')
    if len(lines) < 2 or not lines[0].endswith(b'statusResponse'):
        return None, None
    fields = lines[1].decode('utf-8', 'replace').split('\\')[1:]
    dvars = dict(zip(fields[0::2], fields[1::2]))
    count = 0
    for line in lines[2:]:
        parts = line.split(b' ', 2)
        if len(parts) == 3 and parts[1].isdigit() and int(parts[1]) != 0:
            count += 1
    return dvars, count


def query_status_and_humans(server, timeout=0.5):
    """One getstatus UDP roundtrip -> (dvars dict, human player count), or (None, None) on timeout/error."""
    import socket
    try:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
            sock.settimeout(timeout)
            sock.sendto(b'\xff\xff\xff\xffgetstatus\n', tuple(server))
            data, _ = sock.recvfrom(65536)
    except OSError:
        return None, None
    return parse_status_response(data)


def humans(server, timeout=0.5):
    """getstatus player lines -> number of players whose ping is not 0 (codoMP_319's bots report 0), or None when the
    server does not answer."""
    return query_status_and_humans(server, timeout)[1]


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

    def active_processes(self):
        """Number of living processes inside this job (launcher and any child server), or None if unavailable."""
        if not self.handle:
            return 0
        import ctypes
        from ctypes import wintypes

        class BASIC_ACCOUNTING(ctypes.Structure):
            _fields_ = [
                ('TotalUserTime', ctypes.c_int64),
                ('TotalKernelTime', ctypes.c_int64),
                ('ThisPeriodTotalUserTime', ctypes.c_int64),
                ('ThisPeriodTotalKernelTime', ctypes.c_int64),
                ('TotalPageFaultCount', wintypes.DWORD),
                ('TotalProcesses', wintypes.DWORD),
                ('ActiveProcesses', wintypes.DWORD),
                ('TotalTerminatedProcesses', wintypes.DWORD),
            ]

        info = BASIC_ACCOUNTING()
        # JobObjectBasicAccountingInformation = 1
        if not self.k32.QueryInformationJobObject(wintypes.HANDLE(self.handle), 1, ctypes.byref(info),
                                                  ctypes.sizeof(info), None):
            return None
        return int(info.ActiveProcesses)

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


class _PosixProcessGroup:
    """A POSIX session/process-group handle mirroring _Job for custom servers on Linux/macOS."""

    def __init__(self, pgid):
        self.pgid = int(pgid)
        self._closed = False

    def active_processes(self):
        if self._closed or self.pgid <= 0:
            return 0
        try:
            os.killpg(self.pgid, 0)
            return 1
        except ProcessLookupError:
            return 0
        except PermissionError:
            return 1
        except OSError:
            return None

    def terminate(self):
        if self._closed or self.pgid <= 0:
            return
        try:
            os.killpg(self.pgid, signal.SIGTERM)
        except ProcessLookupError:
            return
        except OSError:
            pass
        deadline = time.monotonic() + 2.0
        while time.monotonic() < deadline:
            if self.active_processes() == 0:
                return
            time.sleep(0.05)
        try:
            os.killpg(self.pgid, signal.SIGKILL)
        except OSError:
            pass

    def close(self):
        self._closed = True


def spawn_in_job(argv):
    """Start argv inside a kill-on-close Windows job object, or a POSIX process group on Unix -> (Popen, job).
    The launcher's own children (the server it starts) belong to the same job / process group."""
    if os.name != 'nt':
        proc = subprocess.Popen(
            argv,
            start_new_session=True,
            stdin=subprocess.DEVNULL,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            close_fds=True,
        )
        return proc, _PosixProcessGroup(proc.pid)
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


def launcher_command(launcher, port, map_name, mode, password, bind, cheats=False):
    """The command line for the private_server launcher contract (optional cheats, no master, no join password)."""
    lower = str(launcher).lower()
    if lower.endswith('.ps1'):
        cmd = ['powershell.exe', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', str(launcher), '-Port',
               str(port), '-Map', map_name, '-Gametype', mode, '-Rcon', password, '-BindIp', bind, '-Master', '',
               '-Hidden']
        if cheats:
            cmd.append('-Cheats')
        return cmd
    if lower.endswith('.sh'):
        return [
            '/bin/sh',
            str(launcher),
            str(port),
            map_name,
            mode,
            password,
            bind,
            '-',
            '-',
            'devmap' if cheats else 'map',
        ]
    # cmd.exe /c with the whole line quoted once more, as the client's devmap does
    return 'cmd.exe /c ""%s" %d %s %s %s %s - - %s"' % (
        launcher, port, map_name, mode, password, bind, 'devmap' if cheats else 'map')


class CustomGameServers:
    """The one on-demand server of this backend's player. Thread safe.

    Never starts a server while the player is browsing rooms or changing map/mode settings: a server is only
    executed when ensure() is called by the room's server search (21/5, after Ready) or the console `map` command."""

    def __init__(self, launcher, *, port=DEFAULT_PORT, bind='127.0.0.1', idle=DEFAULT_IDLE, orphan=DEFAULT_ORPHAN,
                 game_dir=None, zone_dirs=(), atlas=None, event=None, spawn=None, status=None, players=None,
                 rcon=None, connected=None, clock=None, sleep=None, start_timeout=START_TIMEOUT, watch=True,
                 on_start=None, on_stop=None):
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
        self._custom_probes = status is not None or players is not None
        self.status = status or mm.query_status
        self.players = players or humans
        self.rcon = rcon or mm.send_rcon
        self.connected = connected or (lambda: True)
        self.clock = clock or time.monotonic
        self.sleep = sleep or time.sleep
        self.start_timeout = start_timeout
        self.watch = watch           # the idle / orphan watcher thread (tests call check() themselves)
        self.on_start = on_start     # optional callback(port, map_name, mode, state)
        self.on_stop = on_stop       # optional callback(reason)
        self.lock = threading.RLock()
        self.proc = self.job = None
        self.password = ''
        self.running = None          # (map, mode) it was started with / last put on
        self.cheats = False          # whether the running server was started with -Cheats / devmap
        self._missed_polls = 0
        self.busy_at = 0.0           # last time it had players, or was started / handed to a room
        self.gone_at = None          # when the lobby connection was first seen gone
        self.in_search = 0
        self._watch = None
        self._stopping = threading.Event()
        self.warm_hold = False       # started by warm(): idle with no room yet, exempt from the idle stop

    # the address rooms are sent to; 127.0.0.1 even when it listens on 0.0.0.0 (the host joins locally)
    @property
    def addr(self):
        return ('127.0.0.1' if self.bind in ('0.0.0.0', '') else self.bind, self.port)

    def owns(self, server_addr):
        return server_addr is not None and tuple(server_addr) == self.addr

    def _job_alive(self):
        """True if the job object still has live processes, False if all exited, or None if accounting is unavailable."""
        if self.job is None:
            return False if self.proc is None else (self.proc.poll() is None)
        active_fn = getattr(self.job, 'active_processes', None)
        if not callable(active_fn):
            return None
        active = active_fn()
        return None if active is None else (active > 0)

    def _probe(self, timeout=0.5):
        """Query server dvars and human player count -> (dvars dict or None, human count or None).
        Uses a single getstatus UDP packet when default probes are in use."""
        if not self._custom_probes:
            return query_status_and_humans(self.addr, timeout)
        current = self.status(self.addr, timeout)
        if current is None:
            return None, None
        return current, self.players(self.addr)

    def alive(self):
        with self.lock:
            return self.proc is not None and self.proc_running()

    def proc_running(self):
        alive = self._job_alive()
        if alive is not None:
            return alive
        # the launcher (cmd.exe) returns at once; the server lives on in the job, so ask the server
        return self.status(self.addr, 0.5) is not None or (self.proc is not None and self.proc.poll() is None)

    def describe(self):
        with self.lock:
            if self.proc is None:
                return 'on demand (port %d, not running)' % self.port
            return 'on demand %s:%d (%s %s)' % (self.addr + (self.running or ('?', '?')))

    def ensure(self, map_name, mode, cheats=False):
        """Put a server running map_name / mode on the custom-game port -> ((ip, port), rcon password, state);
        state 'reused' (it already ran them with no players: map_restart) or 'started'. Raises RuntimeError when it
        does not come up."""
        if not (mm._safe(map_name) and mm._safe(mode)):
            raise RuntimeError('map / mode not usable on a command line: %r %r' % (map_name, mode))
        with self.lock:
            self.in_search += 1
            try:
                if self.proc is not None:
                    alive = self._job_alive()
                    if alive is False:
                        self._clear_dead_locked()
                    else:
                        current, count = self._probe(0.75)
                        if current is None and not self._custom_probes and alive is True:
                            # Tolerate a brief UDP hitch (e.g. IWD checksums) before killing a live server.
                            self.sleep(0.25)
                            current, count = self._probe(0.75)
                        on_it = bool(current and current.get('mapname') == mm.level_map(map_name) and
                                     current.get('g_gametype') == mode and
                                     bool(getattr(self, 'cheats', False)) == bool(cheats))
                        # Loading another map over rcon keeps the process's one-time tables. Only reuse
                        # across maps in the same asset category and with the same cheats setting.
                        same_class = mm.zone_class(mode) == mm.zone_class((current or {}).get('g_gametype'))
                        # An rcon `map` between two zm maps wedges codoMP_319 (2026-12-03): always cold-start instead.
                        if mode == 'zm' and not on_it:
                            same_class = False
                        can_reload = (bool(current) and count == 0 and same_class and
                                      bool(getattr(self, 'cheats', False)) == bool(cheats))
                        if (on_it or can_reload) and count == 0:
                            state = mm.prepare_server(self.addr, self.password, map_name, mode, status=self.status,
                                                      rcon=self.rcon, clock=self.clock, sleep=self.sleep,
                                                      map_command='devmap' if cheats else 'map')
                            if state in ('restarted', 'loaded'):
                                self.busy_at = self.clock()
                                self.warm_hold = False
                                self.running = (map_name, mode)
                                self.event('custom_server_reused' if state == 'restarted' else 'custom_server_reloaded',
                                           host='%s:%d' % self.addr, map=map_name, mode=mode)
                                self._notify_start(map_name, mode, 'reused')
                                return self.addr, self.password, 'reused'
                        self._stop_locked('next match on %s %s' % (map_name, mode))
                self._start_locked(map_name, mode, cheats=cheats)
                self._notify_start(map_name, mode, 'started')
                return self.addr, self.password, 'started'
            finally:
                self.in_search -= 1

    def warm(self, map_name='mp_nuked', mode='war'):
        """Start the server on a default map before any room asks for one, so the room's map is a ~3.5 s rcon map change
        instead of a ~17 s cold start. It stays up while the game is connected (the idle stop is skipped until a room
        takes it) and stops with the orphan check. No-op when a server already runs or the port is taken. -> True if
        it started."""
        if not (mm._safe(map_name) and mm._safe(mode)):
            return False
        with self.lock:
            if self.proc is not None:
                return False
            try:
                self._start_locked(map_name, mode)
            except RuntimeError as exc:
                self.event('custom_server_warm_failed', reason=str(exc))
                return False
            self.warm_hold = True
            self.event('custom_server_warm', host='%s:%d' % self.addr, map=map_name, mode=mode)
            return True

    def _start_locked(self, map_name, mode, cheats=False):
        if not self.launcher or not os.path.exists(self.launcher):
            raise RuntimeError('no server launcher (r1xo.ini net_private_server=): %r' % self.launcher)
        if self.status(self.addr, 0.5) is not None:
            # something else (a server started by hand, or a dead backend's) holds the port
            raise RuntimeError('port %d is taken by a server this backend did not start' % self.port)
        self.password = 'r1c' + secrets.token_hex(8)
        started = self.clock()
        self.event('custom_server_starting', host='%s:%d' % self.addr, bind=self.bind, map=map_name, mode=mode,
                   cheats=bool(cheats), launcher=self.launcher)
        self.proc, self.job = self.spawn(launcher_command(self.launcher, self.port, map_name, mode, self.password,
                                                          self.bind, cheats=cheats))
        self.running = (map_name, mode)
        self.cheats = bool(cheats)
        self._missed_polls = 0
        deadline = started + self.start_timeout
        while self.clock() < deadline:
            current = self.status(self.addr, 0.35)
            if current and current.get('mapname') == mm.level_map(map_name) and current.get('g_gametype') == mode:
                if SETTLE:
                    self.sleep(SETTLE)
                self.busy_at = self.clock()
                self.gone_at = None
                self.event('custom_server_started', host='%s:%d' % self.addr, map=map_name, mode=mode,
                           seconds=round(self.clock() - started, 1))
                self._watch_start()
                return
            if self._job_alive() is False:
                # Launcher and any child server exited: verify once before failing fast instead of stalling.
                current = self.status(self.addr, 0.25)
                if current and current.get('mapname') == mm.level_map(map_name) and current.get('g_gametype') == mode:
                    if SETTLE:
                        self.sleep(SETTLE)
                    self.busy_at = self.clock()
                    self.gone_at = None
                    self.event('custom_server_started', host='%s:%d' % self.addr, map=map_name, mode=mode,
                               seconds=round(self.clock() - started, 1))
                    self._watch_start()
                    return
                self._stop_locked('exited before coming up on %s' % map_name)
                raise RuntimeError('the custom game server exited before coming up on %s (see its qconsole.log)' %
                                   map_name)
            self.sleep(0.25)
        self._stop_locked('did not come up on %s within %d s' % (map_name, self.start_timeout))
        raise RuntimeError('the custom game server did not start %s within %d s (see its qconsole.log)' % (
            map_name, self.start_timeout))

    def _notify_start(self, map_name, mode, state):
        if callable(self.on_start):
            try:
                self.on_start(self.port, map_name, mode, state)
            except Exception as exc:
                self.event('custom_server_hook_error', hook='on_start', reason=repr(exc))

    def _notify_stop(self, reason):
        if callable(self.on_stop):
            try:
                self.on_stop(reason)
            except Exception as exc:
                self.event('custom_server_hook_error', hook='on_stop', reason=repr(exc))

    def stop(self, reason):
        with self.lock:
            self._stop_locked(reason)

    def _clear_dead_locked(self, reason='unknown'):
        rc = self.proc.poll() if self.proc is not None else None
        self.event('custom_server_exited', host='%s:%d' % self.addr, reason=reason,
                   missed_polls=self._missed_polls, proc_rc=rc)
        if self.job is not None:
            try:
                self.job.terminate()
                self.job.close()
            except OSError:
                pass
        self.proc = self.job = None
        self.running = None
        self.warm_hold = False
        self._missed_polls = 0
        self.password = ''
        self._notify_stop(reason)

    def _stop_locked(self, reason):
        if self.proc is None and self.job is None:
            return
        if self.password:
            self.rcon(self.addr, self.password, 'quit')
            # brief grace period so codoMP_319 flushes qconsole.log and releases its UDP socket cleanly
            for _ in range(10):
                alive = self._job_alive()
                if alive is False:
                    break
                if alive is None and self.status(self.addr, 0.15) is None:
                    break
                self.sleep(0.1)
        if self.job is not None:
            try:
                self.job.terminate()
                self.job.close()
            except OSError:
                pass
        elif self.proc is not None and self.proc.poll() is None:
            self.proc.kill()
        self.event('custom_server_stopped', host='%s:%d' % self.addr, reason=reason)
        self.warm_hold = False
        self.proc = self.job = None
        self.running = None
        self._missed_polls = 0
        self.password = ''
        self._notify_stop(reason)
        # the UDP port must be free before the next start binds it
        for _ in range(20):
            if self.status(self.addr, 0.15) is None:
                break
            self.sleep(0.15)

    def check(self):
        """One idle / orphan check (the watcher runs it every few seconds)."""
        with self.lock:
            if self.proc is None or self.in_search:
                return
            now = self.clock()
            alive = self._job_alive()
            if alive is False:
                self._clear_dead_locked('job_empty')
                return
            count = self.players(self.addr)
            if count is None:
                self._missed_polls += 1
                if self._missed_polls in (1, 4, 8, 12):
                    self.event('custom_server_poll_missed', host='%s:%d' % self.addr,
                               missed=self._missed_polls, job_alive=alive)
                # The launcher wrapper (cmd.exe / PowerShell) exits immediately while codoMP_319 keeps
                # running in the job, and cold-start weapon/checksum loading can hitch UDP getstatus.
                # When OS job accounting is available, alive is False above catches real exits immediately;
                # only kill a still-living job after a sustained hang (12 polls = ~60 s). Fall back to
                # 2 missed polls when job accounting is unavailable (e.g. test fakes).
                exited = ((alive is None and self.proc.poll() is not None and self._missed_polls >= 2) or
                          self._missed_polls >= 12)
                if exited:
                    reason = 'missed_polls_hang' if self._missed_polls >= 12 else 'proc_exited'
                    self._clear_dead_locked(reason)
                    return
            else:
                self._missed_polls = 0
            if count:
                self.busy_at = now
            if not self.connected():
                if self.gone_at is None:
                    self.gone_at = now
                if now - self.gone_at >= self.orphan and not count:
                    self._stop_locked('the game left (no lobby connection for %d s)' % self.orphan)
                    return
            else:
                self.gone_at = None
            if now - self.busy_at >= self.idle and not self.warm_hold:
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
    """The launcher a custom game starts: --custom-game-launcher; else start-server.ps1 / start-server.sh
    (or server/start-server.*) one folder above the game folder."""
    if explicit and os.path.exists(explicit):
        return explicit
    if game_dir:
        parent = Path(game_dir).resolve().parent
        names = ('start-server.ps1',) if os.name == 'nt' else ('start-server.sh', 'start-server.ps1')
        for name in names:
            for candidate in (parent / name, parent / 'server' / name):
                if candidate.exists():
                    return str(candidate)
    return None
