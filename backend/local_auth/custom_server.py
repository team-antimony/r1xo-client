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
import json
import os
import re
import secrets
import shutil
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
WINE_START_TIMEOUT = 120.0   # Wine/Proton/SteamOS cold boot + IIPS/model indexing headroom
SETTLE = float(os.environ.get('R1_CUSTOM_SETTLE', '0'))   # experiment: seconds to wait after it answers
REPO = Path(__file__).resolve().parent.parent.parent
_WINE_CHECKED = None
_DIRECT_LAUNCH_NAMES = frozenset(('start-server.ps1', 'start-server.sh', 'codomp_319.exe', 'codomp_319'))


def _is_wine():
    """True when running as a Windows Python process inside Wine or Steam Proton."""
    global _WINE_CHECKED
    if _WINE_CHECKED is not None:
        return _WINE_CHECKED
    if os.name != 'nt':
        _WINE_CHECKED = False
        return False
    try:
        import ctypes
        _WINE_CHECKED = hasattr(ctypes.WinDLL('ntdll'), 'wine_get_version')
    except Exception:
        _WINE_CHECKED = False
    return _WINE_CHECKED


def parse_status_response(data):
    """Raw UDP statusResponse -> (dvars dict, human player count) or (None, None).
    Prefers authoritative g_humanplayers when present (a local human can report ping 0),
    falling back to non-zero ping player lines for older servers."""
    lines = data.split(b'\n')
    if len(lines) < 2 or not lines[0].endswith(b'statusResponse'):
        return None, None
    fields = lines[1].decode('utf-8', 'replace').split('\\')[1:]
    dvars = dict(zip(fields[0::2], fields[1::2]))
    raw_humans = dvars.get('g_humanplayers')
    if raw_humans is not None:
        try:
            return dvars, max(0, int(raw_humans))
        except ValueError:
            pass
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

    def __init__(self, pgid, proc=None):
        self.pgid = int(pgid)
        self._proc = proc
        self._closed = False

    def active_processes(self):
        if self._closed or self.pgid <= 0:
            return 0
        # Reap a finished leader so os.killpg(pgid, 0) does not keep returning 0 on a zombie.
        if self._proc is not None:
            try:
                self._proc.poll()
            except OSError:
                pass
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
            if self._proc is not None:
                try:
                    self._proc.poll()
                except OSError:
                    pass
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
        if self._proc is not None:
            try:
                self._proc.wait(timeout=0.5)
            except (OSError, subprocess.TimeoutExpired):
                pass

    def close(self):
        self._closed = True


def _open_spawn_log(log_path):
    if not log_path:
        return None
    try:
        path = Path(log_path)
        path.parent.mkdir(parents=True, exist_ok=True)
        return open(path, 'wb')
    except OSError:
        return None


def spawn_in_job(argv, *, cwd=None, env=None, log_path=None):
    """Start argv inside a kill-on-close Windows job object, or a POSIX process group on Unix -> (Popen, job).
    The launcher's own children (the server it starts) belong to the same job / process group."""
    log_fh = _open_spawn_log(log_path)
    out_target = log_fh if log_fh is not None else subprocess.DEVNULL
    try:
        if os.name != 'nt':
            proc = subprocess.Popen(
                argv,
                cwd=cwd,
                env=env,
                start_new_session=True,
                stdin=subprocess.DEVNULL,
                stdout=out_target,
                stderr=subprocess.STDOUT if log_fh is not None else subprocess.DEVNULL,
                close_fds=True,
            )
            return proc, _PosixProcessGroup(proc.pid, proc=proc)
        import ctypes
        CREATE_SUSPENDED, CREATE_NO_WINDOW = 0x4, 0x08000000
        job = _Job()
        proc = None
        try:
            proc = subprocess.Popen(
                argv,
                cwd=cwd,
                env=env,
                creationflags=CREATE_SUSPENDED | CREATE_NO_WINDOW,
                stdin=subprocess.DEVNULL,
                stdout=out_target,
                stderr=subprocess.STDOUT if log_fh is not None else subprocess.DEVNULL,
                close_fds=True,
            )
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
    finally:
        if log_fh is not None:
            try:
                log_fh.close()
            except OSError:
                pass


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
        cmd = [
            '/bin/sh',
            str(launcher),
            '-Mode', 'private',
            '-Port', str(port),
            '-Map', map_name,
            '-Gametype', mode,
            '-Rcon', password,
            '-BindIp', bind,
            '-NoMaster',
        ]
        if cheats:
            cmd.append('-Cheats')
        return cmd
    # cmd.exe /c with the whole line quoted once more, as the client's devmap does
    return 'cmd.exe /c ""%s" %d %s %s %s %s - - %s"' % (
        launcher, port, map_name, mode, password, bind, 'devmap' if cheats else 'map')


def _server_root_from_launcher(launcher):
    """Return the r1xo-server root directory for start-server.{ps1,sh} or bin/codoMP_319(.exe), else None."""
    if not launcher:
        return None
    p = Path(launcher)
    name = p.name.lower()
    if name not in _DIRECT_LAUNCH_NAMES:
        return None
    if name in ('codomp_319.exe', 'codomp_319'):
        root = p.parent.parent if p.parent.name.lower() == 'bin' else p.parent
    else:
        root = p.parent
    if (root / 'data').is_dir() and (root / 'config' / 'codomp319.mp.cfg.in').is_file():
        return root
    return None


def _posix_to_wine_path(path):
    text = str(path)
    if re.match(r'^[A-Za-z]:[\\/]', text):
        return text
    return 'Z:' + text.replace('/', '\\')


def _read_ini_key(ini_path, key):
    try:
        text = Path(ini_path).read_text(encoding='utf-8', errors='replace')
    except OSError:
        return ''
    pattern = re.compile(r'^\s*%s\s*=\s*(.*?)\s*$' % re.escape(key), re.MULTILINE)
    m = pattern.search(text)
    return m.group(1).strip() if m else ''


def _resolve_server_game_dir(server_root, explicit_game_dir=None):
    """Mirror start-server.ps1 / start-server.sh game_dir discovery."""
    candidates = []
    if explicit_game_dir:
        candidates.append((Path(explicit_game_dir), None))
    for env_key in ('R1_GAME_DIR', 'R1MOD_GAME_DIR'):
        val = os.environ.get(env_key, '').strip()
        if val:
            candidates.append((Path(val), None))
    above = server_root.parent
    for base in (above, above / 'client', REPO):
        ini = base / 'r1xo.ini'
        if ini.is_file():
            val = _read_ini_key(ini, 'game_dir')
            if val:
                candidates.append((Path(val), base))
    local_json = server_root / 'data' / 'local.json'
    if local_json.is_file():
        try:
            data = json.loads(local_json.read_text(encoding='utf-8', errors='replace'))
            val = str(data.get('GameDir') or '').strip()
            if val:
                candidates.append((Path(val), server_root))
        except (OSError, ValueError, TypeError):
            pass

    for path, base in candidates:
        resolved = path if path.is_absolute() or base is None else (base / path)
        resolved_str = str(resolved).rstrip('/\\')
        resolved = Path(resolved_str)
        if (resolved / 'client_shipRetail' / 'chinese').is_dir() or (resolved / 'IIPS' / 'IIPSDownload').is_dir():
            if not local_json.is_file():
                try:
                    local_json.parent.mkdir(parents=True, exist_ok=True)
                    local_json.write_text(json.dumps({'GameDir': str(resolved)}), encoding='ascii')
                except OSError:
                    pass
            return resolved
    return None


def _wine_bin_from_runner_dir(runner_dir):
    """Locate a Wine or Proton executable inside a managed runner install directory."""
    for rel in (
        ('bin', 'wine'),
        ('bin', 'wine64'),
        ('files', 'bin', 'wine'),
        ('files', 'bin', 'wine64'),
        ('proton',),
    ):
        cand = runner_dir.joinpath(*rel)
        if cand.is_file() and os.access(cand, os.X_OK):
            return cand
    return None


def _resolve_posix_wine_runner(server_root):
    """Resolve (wine_or_proton_bin, wine_prefix_or_None) for running codoMP_319.exe on POSIX hosts.

    Checks R1_WINE / R1XO_WINE first, then r1xo-launcher's managed runners (<staging>/runners/installed
    and <staging>/launcher.json), then system wine64/wine, then Steam Proton.
    """
    env_prefix = os.environ.get('WINEPREFIX', '').strip() or None
    for env_key in ('R1_WINE', 'R1XO_WINE'):
        explicit = os.environ.get(env_key, '').strip()
        if explicit:
            found = Path(explicit) if os.path.sep in explicit else shutil.which(explicit)
            if found and Path(found).is_file():
                return Path(found), env_prefix

    staging_candidates = []
    for base in (server_root.parent, REPO.parent):
        if base not in staging_candidates:
            staging_candidates.append(base)

    prefer_system = False
    selected_id = ''
    pref_prefix = None
    for staging in staging_candidates:
        cfg_path = staging / 'launcher.json'
        if cfg_path.is_file():
            try:
                cfg = json.loads(cfg_path.read_text(encoding='utf-8', errors='replace'))
                wine_cfg = cfg.get('wine') or {}
                prefer_system = bool(wine_cfg.get('prefer_system_wine'))
                selected_id = str(wine_cfg.get('selected_runner') or '').strip()
                raw_prefix = str(wine_cfg.get('prefix') or '').strip()
                if raw_prefix:
                    pref_prefix = raw_prefix
                break
            except (OSError, ValueError, TypeError):
                pass

    default_prefix = env_prefix or pref_prefix
    if not default_prefix:
        for staging in staging_candidates:
            cand_prefix = staging / 'prefix'
            if cand_prefix.is_dir():
                default_prefix = str(cand_prefix)
                break

    def find_system_wine():
        for name in ('wine64', 'wine'):
            w = shutil.which(name)
            if w:
                return Path(w)
        for raw in (
            '/usr/bin/wine64',
            '/usr/bin/wine',
            '/usr/local/bin/wine64',
            '/usr/local/bin/wine',
            '/Applications/Whisky.app/Contents/Resources/Libraries/Wine/bin/wine64',
            '/Applications/CrossOver.app/Contents/SharedSupport/CrossOver/bin/wine',
        ):
            p = Path(raw)
            if p.is_file() and os.access(p, os.X_OK):
                return p
        return None

    if prefer_system:
        sys_wine = find_system_wine()
        if sys_wine:
            return sys_wine, default_prefix

    # Check r1xo-launcher managed runners (<staging>/runners/installed/<id>)
    for staging in staging_candidates:
        installed_dir = staging / 'runners' / 'installed'
        if not installed_dir.is_dir():
            continue
        if selected_id:
            sel_dir = installed_dir / selected_id
            if sel_dir.is_dir():
                found = _wine_bin_from_runner_dir(sel_dir)
                if found:
                    return found, default_prefix or str(staging / 'prefix')
        entries = [d for d in installed_dir.iterdir() if d.is_dir()]
        # Prefer Kron4ek Wine-Proton WoW64, then Soda, then GE-Proton, newest version first.
        def _rank(entry):
            n = entry.name.lower()
            if 'wine-proton' in n or 'proton' in n and 'ge-' not in n:
                tier = 0
            elif 'soda' in n:
                tier = 1
            elif 'ge-proton' in n:
                tier = 2
            else:
                tier = 3
            return (tier, entry.name)
        entries.sort(key=_rank)
        for entry in entries:
            found = _wine_bin_from_runner_dir(entry)
            if found:
                return found, default_prefix or str(staging / 'prefix')

    sys_wine = find_system_wine()
    if sys_wine:
        return sys_wine, default_prefix

    # Steam Proton fallback (SteamOS / Linux without system wine or managed runner)
    home = Path.home()
    proton_dirs = []
    for rel in (
        '.local/share/Steam/steamapps/common',
        '.steam/steam/steamapps/common',
        '.var/app/com.valvesoftware.Steam/.local/share/Steam/steamapps/common',
    ):
        common = home / rel
        if common.is_dir():
            for entry in common.iterdir():
                if entry.is_dir() and entry.name.startswith('Proton'):
                    proton_dirs.append(entry)
    proton_dirs.sort(key=lambda p: p.name, reverse=True)
    for pdir in proton_dirs:
        found = _wine_bin_from_runner_dir(pdir)
        if found:
            return found, default_prefix
    return None, default_prefix


def prepare_direct_server_launch(launcher, port, map_name, mode, password, bind, *, cheats=False, game_dir=None):
    """Prepare ephemeral config/state and build (argv, cwd, env, log_path) to spawn codoMP_319(.exe) directly.

    Eliminates dependency on powershell.exe (which is a no-op stub under Wine/Proton) and lets POSIX hosts
    run either native bin/codoMP_319 or bin/codoMP_319.exe under managed Kron4ek/Soda/Proton/system Wine.
    """
    server_root = _server_root_from_launcher(launcher)
    if server_root is None:
        return None

    data_dir = server_root / 'data'
    bin_dir = server_root / 'bin'
    resolved_game = _resolve_server_game_dir(server_root, game_dir)
    if resolved_game is None:
        raise RuntimeError(
            '3.19 game folder not configured for custom server (pass --custom-game-dir or set R1_GAME_DIR)')

    base_pack = data_dir / 'base' / 'main' / 'r1xo_svr_scripts.iwd'
    if not base_pack.is_file():
        raise RuntimeError('missing server script pack: %s' % base_pack)
    key_exe = resolved_game / 'codoMP_client_shipRetail.exe'
    if not (data_dir / 'base' / 'c1_keys.bin').is_file() and not key_exe.is_file():
        raise RuntimeError('missing archive keys: neither %s nor %s' % (data_dir / 'base' / 'c1_keys.bin', key_exe))

    # Shared security key
    above = server_root.parent
    security_key = None
    for cand in (
        above / 'backend' / 'state' / 'securitykey.bin',
        above / 'client' / 'backend' / 'state' / 'securitykey.bin',
        REPO / 'backend' / 'state' / 'securitykey.bin',
    ):
        if cand.is_file():
            security_key = cand
            break
    if security_key is None:
        security_key = data_dir / 'state' / 'securitykey.bin'
    if not security_key.is_file():
        security_key.parent.mkdir(parents=True, exist_ok=True)
        security_key.write_bytes(secrets.token_bytes(16))
    (data_dir / 'state' / 'profiles').mkdir(parents=True, exist_ok=True)

    # Binary selection
    exe = None
    private_exe = os.environ.get('R1_PRIVATE_EXE', '').strip()
    if private_exe:
        cand = Path(private_exe)
        if not cand.is_absolute():
            cand = bin_dir / cand
        if cand.is_file():
            exe = cand
    if exe is None:
        if os.name == 'nt':
            for cand in (bin_dir / 'r1xo_dedrun.exe', server_root / 'r1xo_dedrun.exe',
                         bin_dir / 'codoMP_319.exe', server_root / 'codoMP_319.exe'):
                if cand.is_file():
                    exe = cand
                    break
        else:
            for cand in (bin_dir / 'r1xo_dedrun', bin_dir / 'codoMP_319'):
                if cand.is_file() and os.access(cand, os.X_OK):
                    exe = cand
                    break
            if exe is None:
                for cand in (bin_dir / 'r1xo_dedrun.exe', server_root / 'r1xo_dedrun.exe',
                             bin_dir / 'codoMP_319.exe', server_root / 'codoMP_319.exe'):
                    if cand.is_file():
                        exe = cand
                        break
    if exe is None:
        raise RuntimeError('r1xo_dedrun server binary not found under %s' % server_root)

    needs_wine = os.name != 'nt' and exe.name.lower().endswith('.exe')
    wine_bin = None
    wine_prefix = None
    if needs_wine:
        wine_bin, wine_prefix = _resolve_posix_wine_runner(server_root)
        if wine_bin is None:
            raise RuntimeError(
                '%s needs Wine/Proton on Linux: install a runner in r1xo Launcher (Runners tab), install wine, or set R1_WINE'
                % exe.name)

    def fmt_path(p):
        return _posix_to_wine_path(p) if needs_wine else str(p)

    # Write ephemeral runtime home & config
    server_home = data_dir / 'home' / ('private-%d' % int(port))
    main_dir = server_home / 'main'
    main_dir.mkdir(parents=True, exist_ok=True)
    cfg_template = server_root / 'config' / 'codomp319.mp.cfg.in'
    cfg_text = cfg_template.read_text(encoding='utf-8', errors='replace')
    cfg_text = re.sub(r'(?m)^set g_gametype .*$', 'set g_gametype %s' % mode, cfg_text)
    motd = '^:r1xo ^<Custom Game ^7| Press ^5~ ^7console, ^5F6 ^7browser, ^5F8 ^7DevGui'
    cfg_text = cfg_text.rstrip('\r\n') + '\nset sv_customTextColor "1 0.7 0"\nset sv_motd "%s"\n' % motd
    (main_dir / 'codomp319.cfg').write_text(cfg_text, encoding='utf-8')

    level_map = mm.level_map(map_name)
    if level_map != map_name:
        session_map = map_name
    elif mode == 'coop':
        session_map = 'coop_survival_' + map_name
    else:
        session_map = map_name

    usermaps_env = os.environ.get('R1_USERMAPS', '').strip()
    usermaps = Path(usermaps_env) if usermaps_env else (resolved_game / 'usermaps')
    if not usermaps.is_absolute():
        usermaps = server_root / usermaps

    trace_env = os.environ.get('R1_PRIVATE_TRACE', '').strip()
    if trace_env in ('0', '1'):
        trace = trace_env
    else:
        trace = '1' if '_debug' in exe.name.lower() else '0'

    server_args = [
        '+set', 'sv_hostname', 'r1xo private match' if cheats else 'r1xo hosted match',
        '+set', 'rcon_password', password,
        '+set', 'dedicated', '1',
        '+set', 'fs_basepath', fmt_path(data_dir / 'base'),
        '+set', 'fs_homepath', fmt_path(server_home),
        '+set', 'net_enabled', '1',
        '+set', 'net_ip', bind,
        '+set', 'net_port', str(port),
        '+set', 'logfile', '1',
        '+set', 'developer', '0',
        '+set', 'sv_fps', '30',
        '+set', 'codol_securityKeyPath', fmt_path(security_key),
        '+set', 'codol_admissionPath', fmt_path(data_dir / 'state' / 'game_admissions.txt'),
        '+set', 'codol_zoneType', 'mp',
    ]
    if not (map_name.startswith(('zm_', 'za_')) or mode in ('zm', 'zarena')):
        server_args.extend(['+set', 'sv_maxclients', '18'])
    if (data_dir / 'overlays' / 'r1dbg').is_dir():
        server_args.extend(['+set', 'codol_scriptOverlay', fmt_path(data_dir / 'overlays' / 'r1dbg')])
    if (data_dir / 'models').is_dir():
        server_args.extend(['+set', 'codol_319ModelPath', fmt_path(data_dir / 'models')])
    server_args.extend([
        '+set', 'codol_sessionMap', session_map,
        '+exec', 'codomp319.cfg',
        '+set', 'codol_319IipsPath', fmt_path(resolved_game),
        '+set', 'codol_319ZonePath', fmt_path(resolved_game / 'client_shipRetail' / 'chinese'),
        '+set', 'codol_usermapsPath', fmt_path(usermaps),
        '+set', 'codol_319TracePmWeapon', trace,
        '+set', 'codol_quitAfterMatch', '1',
        '+set', 'scr_r1xo_wait_for_human', '1',
        '+set', 'g_gametype', mode,
    ])
    if mode in ('coop', 'survival'):
        server_args.extend(['+set', 'fs_game', 'coop'])
    elif mode == 'dmz':
        server_args.extend(['+set', 'fs_game', 'dmz'])
    try:
        from . import lobby as _lobby_mod
        eco_url = getattr(_lobby_mod, 'ECONOMY_API_URL', '')
        eco_secret = getattr(_lobby_mod, 'ECONOMY_API_SECRET', '')
    except Exception:
        eco_url = ''
        eco_secret = ''
    if eco_url:
        server_args.extend(['+set', 'codol_backendUrl', eco_url])
        if eco_secret:
            server_args.extend(['+set', 'codol_backendSecret', eco_secret])
    server_args.extend(['+devmap' if cheats else '+map', level_map])

    env = dict(os.environ)
    env['CODOL_NO_ERROR_BOX'] = '1'
    env['CODOL_HEADLESS'] = '1'
    env.pop('CODOL_ASSERT_FATAL', None)

    if needs_wine:
        env.setdefault('WINEDEBUG', '-all')
        env.setdefault('CUPS_SERVER', '/nonexistent.sock')
        env.setdefault('WINEDLLOVERRIDES', 'mscoree,mshtml=')
        if wine_prefix:
            Path(wine_prefix).mkdir(parents=True, exist_ok=True)
            env['WINEPREFIX'] = wine_prefix
            env.setdefault('WINEARCH', 'win64')
        if wine_bin.name == 'proton':
            compat_data = wine_prefix or str(server_root.parent / 'prefix')
            Path(compat_data).mkdir(parents=True, exist_ok=True)
            env.setdefault('STEAM_COMPAT_DATA_PATH', compat_data)
            env.setdefault('STEAM_COMPAT_APP_ID', '0')
            argv = [str(wine_bin), 'run', str(exe)] + server_args
        else:
            argv = [str(wine_bin), str(exe)] + server_args
    else:
        argv = [str(exe)] + server_args

    log_path = server_home / 'launcher.log'
    return argv, str(bin_dir if bin_dir.is_dir() else server_root), env, str(log_path)


def _read_log_tail(path, max_lines=6):
    if not path:
        return ''
    try:
        lines = [ln.strip() for ln in Path(path).read_text(encoding='utf-8', errors='replace').splitlines() if ln.strip()]
    except OSError:
        return ''
    return ' | '.join(lines[-max_lines:])


def _pid_alive(pid):
    try:
        pid = int(pid)
    except (TypeError, ValueError):
        return False
    if pid <= 0:
        return False
    if pid == os.getpid():
        return True
    if os.name == 'nt':
        try:
            import ctypes
            from ctypes import wintypes
            k32 = ctypes.WinDLL('kernel32', use_last_error=True)
            k32.OpenProcess.restype = wintypes.HANDLE
            h = k32.OpenProcess(0x1000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION
            if not h:
                return False
            try:
                code = wintypes.DWORD(0)
                if not k32.GetExitCodeProcess(h, ctypes.byref(code)):
                    return False
                return int(code.value) == 259  # STILL_ACTIVE
            finally:
                k32.CloseHandle(h)
        except Exception:
            return False
    try:
        os.kill(pid, 0)
        return True
    except PermissionError:
        return True
    except OSError:
        return False


def _listen_rpc(bridge, payload, timeout=2.0):
    import socket
    try:
        port = int(bridge.get('control_port', 0))
        token = str(bridge.get('token', ''))
        if port <= 0 or not token:
            return None
        req = dict(payload)
        req['token'] = token
        wire = (json.dumps(req, separators=(',', ':')) + '\n').encode('utf-8')
        with socket.create_connection(('127.0.0.1', port), timeout=timeout) as sock:
            sock.settimeout(timeout)
            sock.sendall(wire)
            buf = b''
            while b'\n' not in buf and len(buf) < 65536:
                chunk = sock.recv(4096)
                if not chunk:
                    break
                buf += chunk
        if not buf:
            return None
        return json.loads(buf.split(b'\n', 1)[0].decode('utf-8', 'replace'))
    except Exception:
        return None


class CustomGameServers:
    """The one on-demand server of this backend's player. Thread safe.

    Never starts a server while the player is browsing rooms or changing map/mode settings: a server is only
    executed when ensure() is called by the room's server search (21/5, after Ready) or the console `map` command."""

    def __init__(self, launcher, *, port=DEFAULT_PORT, bind='127.0.0.1', idle=DEFAULT_IDLE, orphan=DEFAULT_ORPHAN,
                 game_dir=None, zone_dirs=(), atlas=None, event=None, spawn=None, status=None, players=None,
                 rcon=None, connected=None, clock=None, sleep=None, start_timeout=None, watch=True,
                 on_start=None, on_stop=None, state_dir=None):
        self.launcher = str(launcher) if launcher else ''
        self.port = int(port)
        self.bind = bind or '127.0.0.1'
        self.idle = float(idle)
        self.orphan = float(orphan)
        self.game_dir = game_dir
        self.zone_dirs = list(zone_dirs)
        self.atlas = atlas
        self.state_dir = Path(state_dir) if state_dir is not None else None
        self.event = event or (lambda *a, **k: None)
        self.spawn = spawn or spawn_in_job
        self._custom_probes = status is not None or players is not None
        self.status = status or mm.query_status
        self.players = players or humans
        self.rcon = rcon or mm.send_rcon
        self.connected = connected or (lambda: True)
        self.clock = clock or time.monotonic
        self.sleep = sleep or time.sleep
        if start_timeout is None:
            env_timeout = os.environ.get('R1_CUSTOM_START_TIMEOUT', '').strip()
            if env_timeout:
                start_timeout = float(env_timeout)
            elif os.name != 'nt' or _is_wine():
                start_timeout = WINE_START_TIMEOUT
            else:
                start_timeout = START_TIMEOUT
        self.start_timeout = float(start_timeout)
        self.watch = watch           # the idle / orphan watcher thread (tests call check() themselves)
        self.on_start = on_start     # optional callback(port, map_name, mode, state)
        self.on_stop = on_stop       # optional callback(reason)
        self.lock = threading.RLock()
        self.proc = self.job = None
        self._inproc_active = False
        self._inproc_bridge = None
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

    def _bridge_file(self):
        if self.state_dir is not None:
            return self.state_dir / 'listen_server.json'
        if self.spawn is not spawn_in_job:
            return None
        env_dir = os.environ.get('R1MOD_BACKEND_DIR', '').strip()
        if env_dir:
            return Path(env_dir) / 'state' / 'listen_server.json'
        return REPO / 'state' / 'listen_server.json'

    def _probe_inproc_bridge(self):
        path = self._bridge_file()
        if path is None:
            return None
        try:
            data = json.loads(path.read_text(encoding='utf-8'))
        except (OSError, ValueError):
            return None
        if not isinstance(data, dict) or data.get('schema') != 1:
            return None
        if int(data.get('game_port', 0)) != self.port:
            return None
        if not _pid_alive(data.get('pid')):
            return None
        resp = _listen_rpc(data, {'op': 'ping'}, timeout=1.0)
        if not resp or not resp.get('ok'):
            return None
        return data

    def _ensure_inproc_locked(self, bridge, map_name, mode, cheats):
        if self.proc is not None or self.job is not None:
            self._stop_locked('switching to in-process listen server')
        if not self.password:
            self.password = 'r1c' + secrets.token_hex(8)
        level_map = mm.level_map(map_name)
        session_map = map_name if map_name != level_map else ''
        pre_lines = [
            f'set rcon_password "{self.password}"',
            'set codol_quitAfterMatch 0',
            'set scr_r1xo_wait_for_human 1',
            f'set codol_sessionMap "{session_map}"',
        ]
        if mode in ('coop', 'survival'):
            pre_lines.append('set fs_game coop')
        elif mode in ('dmz', 'tdmz'):
            pre_lines.append('set fs_game dmz')
        elif mode == 'zhunt':
            pre_lines.append('set fs_game zhunt')
        else:
            pre_lines.append('set fs_game ""')
        try:
            from . import lobby as _lobby_mod
            eco_url = getattr(_lobby_mod, 'ECONOMY_API_URL', '')
            eco_secret = getattr(_lobby_mod, 'ECONOMY_API_SECRET', '')
        except Exception:
            eco_url = ''
            eco_secret = ''
        if eco_url:
            pre_lines.append(f'set codol_backendUrl "{eco_url}"')
            if eco_secret:
                pre_lines.append(f'set codol_backendSecret "{eco_secret}"')
        maxclients = 4 if (map_name.startswith(('zm_', 'za_')) or mode in ('zm', 'zarena')) else 18
        started = self.clock()
        self.event('custom_server_starting', host='%s:%d' % self.addr, bind=self.bind, map=map_name, mode=mode,
                   cheats=bool(cheats), inproc=True)
        resp = _listen_rpc(bridge, {
            'op': 'ensure',
            'map': level_map,
            'mode': mode,
            'cheats': bool(cheats),
            'maxclients': maxclients,
            'pre_commands': '\n'.join(pre_lines),
        }, timeout=max(30.0, float(self.start_timeout)))
        if not resp or not resp.get('ok'):
            raise RuntimeError('in-process listen server refused ensure for %s %s' % (map_name, mode))
        deadline = started + self.start_timeout
        while self.clock() < deadline:
            current = self.status(self.addr, 0.35)
            if current and current.get('mapname') == level_map and current.get('g_gametype') == mode:
                if SETTLE:
                    self.sleep(SETTLE)
                self._inproc_active = True
                self._inproc_bridge = bridge
                self.running = (map_name, mode)
                self.cheats = bool(cheats)
                self._missed_polls = 0
                self.busy_at = self.clock()
                self.gone_at = None
                self.warm_hold = False
                self.event('custom_server_started', host='%s:%d' % self.addr, map=map_name, mode=mode,
                           seconds=round(self.clock() - started, 1), inproc=True)
                self._watch_start()
                self._notify_start(map_name, mode, 'inproc')
                return self.addr, self.password, 'inproc'
            st = _listen_rpc(bridge, {'op': 'status'}, timeout=0.5)
            if st and st.get('ok') and st.get('state') in (4, 5):
                err = st.get('last_error') or ('state=%s' % st.get('state'))
                raise RuntimeError('in-process listen server failed starting %s %s: %s' % (map_name, mode, err))
            self.sleep(0.1)
        raise RuntimeError('in-process listen server did not start %s within %d s' % (map_name, self.start_timeout))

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
            if self._inproc_active:
                return self._probe_inproc_bridge() is not None
            return self.proc is not None and self.proc_running()

    def proc_running(self):
        alive = self._job_alive()
        if alive is not None:
            return alive
        # the launcher (cmd.exe) returns at once; the server lives on in the job, so ask the server
        return self.status(self.addr, 0.5) is not None or (self.proc is not None and self.proc.poll() is None)

    def describe(self):
        with self.lock:
            if self._inproc_active:
                return 'in-process listen %s:%d (%s %s)' % (self.addr + (self.running or ('?', '?')))
            if self.proc is None:
                return 'on demand (port %d, not running)' % self.port
            return 'on demand %s:%d (%s %s)' % (self.addr + (self.running or ('?', '?')))

    def ensure(self, map_name, mode, cheats=False):
        """Put a server running map_name / mode on the custom-game port -> ((ip, port), rcon password, state);
        state 'reused' (it already ran them with no players: map_restart), 'started', or 'inproc'. Raises RuntimeError
        when it does not come up."""
        if not (mm._safe(map_name) and mm._safe(mode)):
            raise RuntimeError('map / mode not usable on a command line: %r %r' % (map_name, mode))
        with self.lock:
            self.in_search += 1
            try:
                bridge = self._probe_inproc_bridge()
                if bridge is not None:
                    return self._ensure_inproc_locked(bridge, map_name, mode, cheats=cheats)
                if self._inproc_active:
                    self._inproc_active = False
                    self._inproc_bridge = None
                    self.running = None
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
            if self._probe_inproc_bridge() is not None:
                self.event('custom_server_warm', host='%s:%d' % self.addr, map=map_name, mode=mode, inproc=True)
                return True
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

    def _should_use_direct_launch(self):
        if self.spawn is not spawn_in_job:
            return False
        if _server_root_from_launcher(self.launcher) is None:
            return False
        if os.name != 'nt' or _is_wine():
            return True
        if str(self.launcher).lower().endswith(('.exe', 'codomp_319')):
            return True
        if str(self.launcher).lower().endswith('.ps1') and shutil.which('powershell.exe') is None:
            return True
        return False

    def _start_locked(self, map_name, mode, cheats=False):
        if not self.launcher or not os.path.exists(self.launcher):
            raise RuntimeError('no server launcher (r1xo.ini net_private_server=): %r' % self.launcher)
        if self.status(self.addr, 0.5) is not None:
            # something else (a server started by hand, or a dead backend's) holds the port
            raise RuntimeError('port %d is taken by a server this backend did not start' % self.port)
        self.password = 'r1c' + secrets.token_hex(8)
        started = self.clock()
        launch_log = None
        if self._should_use_direct_launch():
            argv, cwd, env, launch_log = prepare_direct_server_launch(
                self.launcher, self.port, map_name, mode, self.password, self.bind,
                cheats=cheats, game_dir=self.game_dir)
            self.event('custom_server_starting', host='%s:%d' % self.addr, bind=self.bind, map=map_name, mode=mode,
                       cheats=bool(cheats), launcher=self.launcher, direct=True, exe=argv[0])
            self.proc, self.job = spawn_in_job(argv, cwd=cwd, env=env, log_path=launch_log)
        else:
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
                tail = _read_log_tail(launch_log)
                if tail:
                    self.event('custom_server_launch_output', host='%s:%d' % self.addr, tail=tail)
                self._stop_locked('exited before coming up on %s' % map_name)
                detail = (': ' + tail) if tail else ' (see its qconsole.log)'
                raise RuntimeError('the custom game server exited before coming up on %s%s' % (map_name, detail))
            self.sleep(0.25)
        tail = _read_log_tail(launch_log)
        if tail:
            self.event('custom_server_launch_output', host='%s:%d' % self.addr, tail=tail)
        self._stop_locked('did not come up on %s within %d s' % (map_name, self.start_timeout))
        detail = (': ' + tail) if tail else ' (see its qconsole.log)'
        raise RuntimeError('the custom game server did not start %s within %d s%s' % (
            map_name, self.start_timeout, detail))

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
        if self._inproc_active:
            if self._inproc_bridge is not None:
                _listen_rpc(self._inproc_bridge, {'op': 'kill'}, timeout=1.5)
            self.event('custom_server_stopped', host='%s:%d' % self.addr, reason=reason, inproc=True)
            self._inproc_active = False
            self._inproc_bridge = None
            self.warm_hold = False
            self.running = None
            self._missed_polls = 0
            self._notify_stop(reason)
            return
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
            if self._inproc_active:
                if self.in_search:
                    return
                now = self.clock()
                if self._probe_inproc_bridge() is None:
                    self._inproc_active = False
                    self._inproc_bridge = None
                    self.running = None
                    self._notify_stop('inproc_bridge_gone')
                    return
                count = self.players(self.addr)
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
                return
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
    """The launcher a custom game starts: --custom-game-launcher; else a sibling r1xo-server
    (start-server.sh / start-server.ps1 / bin/codoMP_319*) beside client/backend or game_dir."""
    if explicit and os.path.exists(explicit):
        return explicit
    roots = []
    for base in (REPO.parent, REPO):
        if base not in roots:
            roots.append(base)
    if game_dir:
        parent = Path(game_dir).resolve().parent
        if parent not in roots:
            roots.append(parent)
    rel_names = (
        ('start-server.ps1', os.path.join('bin', 'r1xo_dedrun.exe'), os.path.join('bin', 'codoMP_319.exe'))
        if os.name == 'nt'
        else ('start-server.sh', 'start-server.ps1', os.path.join('bin', 'r1xo_dedrun'),
              os.path.join('bin', 'r1xo_dedrun.exe'), os.path.join('bin', 'codoMP_319'),
              os.path.join('bin', 'codoMP_319.exe'))
    )
    for root in roots:
        for rel in rel_names:
            for candidate in (root / 'server' / rel, root / rel):
                if candidate.is_file():
                    return str(candidate)
    return None
