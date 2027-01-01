import os
import tempfile
import unittest

from local_auth import custom_server as cs


class FakeProc:
    def __init__(self):
        self.code = None

    def poll(self):
        return self.code

    def kill(self):
        self.code = 1


class FakeJob:
    def __init__(self, world):
        self.world = world

    def terminate(self):
        self.world.server = None

    def close(self):
        pass


class World:
    """A fake server, its clock and what was sent to it."""

    def __init__(self, boot=3):
        self.now = 0.0
        self.server = None          # {'mapname', 'g_gametype'} while it runs
        self.booting = None
        self.boot = boot
        self.players = 0
        self.spawned = []
        self.rcon_lines = []
        self.connected = True
        self.reload = 1                # seconds an rcon map change takes
        self.pending_mode = None
        self.pending_category = None
        self.mounted_category = None
        self.maps_loaded = []

    def spawn(self, command):
        self.spawned.append(command)
        parts = command.replace('"', ' ').split() if isinstance(command, str) else command
        self.mounted_category = parts[-6] if parts[-6] == 'dmz' else 'mp'
        self.booting = (self.now + self.boot, {'mapname': parts[-7], 'g_gametype': parts[-6]})
        return FakeProc(), FakeJob(self)

    def status(self, addr, timeout=0.5):
        if self.booting and self.now >= self.booting[0]:
            self.server, self.booting = self.booting[1], None
        return dict(self.server) if self.server else None

    def rcon(self, addr, password, line):
        self.rcon_lines.append((password, line))
        if line == 'quit':
            self.server = None
        elif line.startswith('g_gametype '):
            self.pending_mode = line.split()[1]
        elif line.startswith('set fs_game '):
            self.pending_category = line.split()[2]
        elif line == 'map_restart':
            self.mounted_category, self.pending_category = self.pending_category or 'mp', None
        elif line.split()[0] in ('map', 'devmap'):
            # a map change: the running server stops answering, then answers on the new map (no cold boot)
            self.mounted_category, self.pending_category = self.pending_category or 'mp', None
            self.maps_loaded.append(line)
            self.server = None
            self.booting = (self.now + self.reload, {'mapname': line.split()[1], 'g_gametype': self.pending_mode})
        return True

    def sleep(self, seconds):
        self.now += seconds


def manager(world, launcher, **kw):
    return cs.CustomGameServers(launcher, spawn=world.spawn, status=world.status,
                                players=lambda addr: world.players if world.server else None, rcon=world.rcon,
                                connected=lambda: world.connected, clock=lambda: world.now, sleep=world.sleep, watch=False,
                                **kw)


class CustomGameServerTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.launcher = os.path.join(tmp.name, 'START-PRIVATE.cmd')
        open(self.launcher, 'w').close()
        self.world = World()
        self.events = []
        self.m = manager(self.world, self.launcher, event=lambda name, **kw: self.events.append((name, kw)))

    def names(self):
        return [name for name, _ in self.events]

    def test_starts_with_the_room_map(self):
        addr, password, state = self.m.ensure('mp_overgrown', 'dm')
        self.assertEqual((addr, state), (('127.0.0.1', 28971), 'started'))
        self.assertTrue(password.startswith('r1c') and len(password) == 19)
        self.assertIn('" 28971 mp_overgrown dm %s 127.0.0.1 - - map"' % password, self.world.spawned[0])
        self.assertEqual(self.world.server['mapname'], 'mp_overgrown')
        self.assertIn('custom_server_started', self.names())

    def test_same_map_empty_server_is_reused(self):
        _, first, _ = self.m.ensure('mp_nuked', 'war')
        _, again, state = self.m.ensure('mp_nuked', 'war')
        self.assertEqual((state, again, len(self.world.spawned)), ('reused', first, 1))
        self.assertIn((first, 'map_restart'), self.world.rcon_lines)

    def test_other_map_empty_server_loads_it_over_rcon(self):
        _, first, _ = self.m.ensure('mp_nuked', 'war')
        _, second, state = self.m.ensure('mp_raid', 'dm')
        self.assertEqual((state, len(self.world.spawned)), ('reused', 1))    # no second process
        self.assertEqual(second, first)
        self.assertEqual(self.world.maps_loaded, ['map mp_raid'])
        self.assertNotIn((first, 'quit'), self.world.rcon_lines)
        self.assertEqual(self.world.server, {'mapname': 'mp_raid', 'g_gametype': 'dm'})
        self.assertIn('custom_server_reloaded', self.names())

    def test_dmz_warm_worker_mounts_dmz_after_reload_and_restart(self):
        self.m.ensure('mp_battlecity', 'dmz')
        for map_name in ('mp_battlecity_mountains', 'mp_battlecity_mountains'):
            _, _, state = self.m.ensure(map_name, 'dmz')
            self.assertEqual((state, len(self.world.spawned)), ('reused', 1))
            self.assertEqual(self.world.mounted_category, 'dmz')

    def test_dmz_and_mp_do_not_share_a_warm_worker(self):
        for spawn_count, (map_name, mode) in enumerate(
                (('mp_nuked', 'war'), ('mp_battlecity', 'dmz'), ('mp_raid', 'dm')), 1):
            _, _, state = self.m.ensure(map_name, mode)
            self.assertEqual((state, len(self.world.spawned)), ('started', spawn_count))

    def test_other_map_with_players_starts_fresh(self):
        _, first, _ = self.m.ensure('mp_nuked', 'war')
        self.world.players = 1
        _, second, state = self.m.ensure('mp_raid', 'dm')
        self.assertEqual((state, len(self.world.spawned)), ('started', 2))
        self.assertNotEqual(first, second)                      # a new rcon password per server
        self.assertIn((first, 'quit'), self.world.rcon_lines)
        self.assertEqual(self.world.server['mapname'], 'mp_raid')

    def test_coop_class_change_starts_fresh(self):
        self.m.ensure('mp_nuked', 'war')
        _, _, state = self.m.ensure('mp_nuked', 'survival')
        self.assertEqual((state, len(self.world.spawned)), ('started', 2))

    def test_cheats_change_starts_fresh(self):
        self.m.ensure('mp_nuked', 'war')
        _, _, state = self.m.ensure('mp_raid', 'dm', cheats=True)
        self.assertEqual((state, len(self.world.spawned)), ('started', 2))

    def test_players_on_it_mean_a_fresh_server(self):
        self.m.ensure('mp_nuked', 'war')
        self.world.players = 2
        _, _, state = self.m.ensure('mp_nuked', 'war')
        self.assertEqual((state, len(self.world.spawned)), ('started', 2))

    def test_idle_stop(self):
        self.m.ensure('mp_nuked', 'war')
        self.world.players = 1
        self.world.now += 250
        self.m.check()
        self.world.players = 0
        self.world.now += 299
        self.m.check()
        self.assertIsNotNone(self.world.server)                 # 299 s since the last player
        self.world.now += 2
        self.m.check()
        self.assertIsNone(self.world.server)
        self.assertEqual(self.events[-1][1]['reason'], 'idle: no players for 300 s')

    def test_game_closed_stops_it(self):
        self.m.ensure('mp_nuked', 'war')
        self.world.connected = False
        self.m.check()
        self.world.now += 46
        self.m.check()
        self.assertIsNone(self.world.server)
        self.assertIn('game left', self.events[-1][1]['reason'])

    def test_does_not_come_up(self):
        self.world.boot = 10_000
        with self.assertRaises(RuntimeError):
            self.m.ensure('mp_nuked', 'war')
        self.assertEqual(self.names()[-1], 'custom_server_stopped')
        self.assertIsNone(self.m.proc)

    def test_foreign_server_on_the_port(self):
        self.world.server = {'mapname': 'mp_raid', 'g_gametype': 'war'}
        with self.assertRaises(RuntimeError):
            self.m.ensure('mp_nuked', 'war')
        self.assertEqual(self.world.spawned, [])

    def test_unsafe_names(self):
        with self.assertRaises(RuntimeError):
            self.m.ensure('mp_nuked;quit', 'war')

    def test_no_launcher(self):
        m = manager(self.world, os.path.join(os.path.dirname(self.launcher), 'missing.cmd'))
        with self.assertRaises(RuntimeError):
            m.ensure('mp_nuked', 'war')

    def test_ps1_launcher_command(self):
        cmd = cs.launcher_command(r'C:\x\start-server.ps1', 28971, 'mp_dome', 'dm', 'pw', '0.0.0.0')
        self.assertEqual(cmd[cmd.index('-Port') + 1:cmd.index('-Port') + 3], ['28971', '-Map'])
        self.assertIn('-Hidden', cmd)

    def test_sh_launcher_command(self):
        cmd = cs.launcher_command('/opt/r1xo/server/start-server.sh', 28971, 'mp_dome', 'dm', 'pw', '127.0.0.1',
                                  cheats=True)
        self.assertEqual(cmd, [
            '/bin/sh',
            '/opt/r1xo/server/start-server.sh',
            '-Mode', 'private',
            '-Port', '28971',
            '-Map', 'mp_dome',
            '-Gametype', 'dm',
            '-Rcon', 'pw',
            '-BindIp', '127.0.0.1',
            '-NoMaster',
            '-Cheats',
        ])

    def test_sh_launcher_command_without_cheats(self):
        cmd = cs.launcher_command('/opt/r1xo/server/start-server.sh', 28971, 'mp_killhouse_sh', 'war', 'pw',
                                  '127.0.0.1', cheats=False)
        self.assertNotIn('-Cheats', cmd)
        self.assertIn('-Mode', cmd)
        self.assertEqual(cmd[cmd.index('-Map') + 1], 'mp_killhouse_sh')

    def test_prepare_direct_server_launch_writes_cfg_and_builds_args(self):
        from pathlib import Path
        from unittest import mock
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            srv = root / 'server'
            (srv / 'bin').mkdir(parents=True)
            (srv / 'config').mkdir(parents=True)
            (srv / 'data' / 'base' / 'main').mkdir(parents=True)
            (srv / 'data' / 'base' / 'main' / 'r1xo_svr_scripts.iwd').write_bytes(b'PK')
            (srv / 'data' / 'base' / 'c1_keys.bin').write_bytes(b'\x00' * 16)
            (srv / 'config' / 'codomp319.mp.cfg.in').write_text('set g_gametype dm\nset sv_fps 30\n', encoding='utf-8')
            exe_name = 'codoMP_319.exe' if os.name == 'nt' else 'codoMP_319'
            exe = srv / 'bin' / exe_name
            exe.write_bytes(b'MZ' if os.name == 'nt' else b'#!/bin/sh\n')
            if os.name != 'nt':
                os.chmod(exe, 0o755)
            launcher = srv / ('start-server.ps1' if os.name == 'nt' else 'start-server.sh')
            launcher.write_text('# launcher\n', encoding='utf-8')

            game = root / 'game'
            (game / 'client_shipRetail' / 'chinese').mkdir(parents=True)

            with mock.patch.dict(os.environ, {'R1_PRIVATE_EXE': ''}):
                argv, cwd, env, log_path = cs.prepare_direct_server_launch(
                    str(launcher), 28971, 'mp_killhouse_sh', 'war', 'r1ctestpw', '127.0.0.1',
                    cheats=False, game_dir=str(game))
            self.assertEqual(Path(argv[0]), exe)
            self.assertEqual(Path(cwd), srv / 'bin')
            self.assertEqual(env['CODOL_NO_ERROR_BOX'], '1')
            self.assertEqual(env['CODOL_HEADLESS'], '1')
            self.assertIn('+map', argv)
            self.assertEqual(argv[argv.index('+map') + 1], 'mp_killhouse_sh')
            self.assertEqual(argv[argv.index('+set') + 1:argv.index('+set') + 3], ['sv_hostname', 'r1xo hosted match'])
            self.assertTrue((srv / 'data' / 'state' / 'securitykey.bin').is_file())
            cfg_written = (srv / 'data' / 'home' / 'private-28971' / 'main' / 'codomp319.cfg').read_text(encoding='utf-8')
            self.assertIn('set g_gametype war', cfg_written)
            self.assertIn('set sv_motd', cfg_written)
            self.assertTrue(log_path.endswith('launcher.log'))

    def test_posix_process_group_reaps_exited_leader(self):
        if os.name == 'nt':
            self.skipTest('POSIX process group only')
        import sys
        import time
        proc, job = cs.spawn_in_job([sys.executable, '-c', 'import sys; sys.exit(2)'])
        try:
            deadline = time.monotonic() + 3.0
            while job.active_processes() != 0 and time.monotonic() < deadline:
                time.sleep(0.05)
            self.assertEqual(job.active_processes(), 0)
            self.assertEqual(proc.poll(), 2)
        finally:
            job.terminate()
            job.close()

    def test_posix_to_wine_path(self):
        self.assertEqual(cs._posix_to_wine_path('/home/deck/game'), r'Z:\home\deck\game')
        self.assertEqual(cs._posix_to_wine_path(r'D:\CODOL'), r'D:\CODOL')

    def test_find_launcher_discovers_sibling_server(self):
        from pathlib import Path
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            game = root / 'game'
            game.mkdir()
            srv = root / 'server'
            srv.mkdir()
            target = srv / ('start-server.ps1' if os.name == 'nt' else 'start-server.sh')
            target.write_text('stub', encoding='utf-8')
            orig_repo = cs.REPO
            try:
                cs.REPO = root / 'client'
                self.assertEqual(cs.find_launcher(None, str(game)), str(target))
            finally:
                cs.REPO = orig_repo

    def test_listen_everywhere_joins_locally(self):
        m = manager(self.world, self.launcher, bind='0.0.0.0')
        self.assertEqual(m.addr, ('127.0.0.1', 28971))

    def test_humans_counts_nonzero_ping(self):
        import socket
        import threading
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        sock.bind(('127.0.0.1', 0))
        reply = (b'\xff\xff\xff\xffstatusResponse\n\\mapname\\mp_nuked\n'
                 b'10 0 "bot"\n5 999 "connecting"\n7 12 "player"\n')

        def serve():
            data, peer = sock.recvfrom(100)
            sock.sendto(reply, peer)
        t = threading.Thread(target=serve)
        t.start()
        self.assertEqual(cs.humans(sock.getsockname(), 2.0), 2)
        t.join()
        sock.close()

    def test_zero_tsv_start_writes_no_ncs_tsv(self):
        with tempfile.TemporaryDirectory() as game_dir:
            m = manager(self.world, self.launcher, game_dir=game_dir)
            addr, _, state = m.ensure('mp_citystreets', 'war')
            self.assertEqual((addr, state), (('127.0.0.1', 28971), 'started'))
            self.assertEqual(os.listdir(game_dir), [])

    def test_single_packet_status_and_humans(self):
        import socket
        import threading
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        sock.bind(('127.0.0.1', 0))
        reply = (b'\xff\xff\xff\xffstatusResponse\n\\mapname\\mp_nuked\\g_gametype\\war\n'
                 b'10 0 "bot"\n5 999 "connecting"\n7 12 "player"\n')
        received = []

        def serve():
            data, peer = sock.recvfrom(100)
            received.append(data)
            sock.sendto(reply, peer)
        t = threading.Thread(target=serve)
        t.start()
        dvars, count = cs.query_status_and_humans(sock.getsockname(), 2.0)
        t.join()
        sock.close()
        self.assertEqual(len(received), 1)
        self.assertEqual(dvars, {'mapname': 'mp_nuked', 'g_gametype': 'war'})
        self.assertEqual(count, 2)

    def test_parse_status_response_prefers_g_humanplayers_for_zero_ping_local_human(self):
        reply = (b'\xff\xff\xff\xffstatusResponse\n'
                 b'\\mapname\\mp_nuked\\g_gametype\\war\\g_humanplayers\\1\\clients\\3\n'
                 b'0 0 "LocalPlayer"\n10 0 "BotA"\n5 0 "BotB"\n')
        dvars, count = cs.parse_status_response(reply)
        self.assertEqual(dvars['g_humanplayers'], '1')
        self.assertEqual(count, 1)

        bot_only = (b'\xff\xff\xff\xffstatusResponse\n'
                    b'\\mapname\\mp_nuked\\g_gametype\\war\\g_humanplayers\\0\\clients\\2\n'
                    b'10 0 "BotA"\n5 999 "ConnectingBot"\n')
        _, count_empty = cs.parse_status_response(bot_only)
        self.assertEqual(count_empty, 0)

    def test_nothing_starts_before_ensure_or_warm(self):
        self.assertEqual(self.world.spawned, [])

    def test_warm_starts_a_default_map_and_a_room_reuses_it(self):
        self.assertTrue(self.m.warm())
        self.assertEqual(len(self.world.spawned), 1)
        self.assertFalse(self.m.warm())                        # already running: no second process
        _, password, state = self.m.ensure('mp_raid', 'dm')
        self.assertEqual((state, len(self.world.spawned)), ('reused', 1))
        self.assertEqual(self.world.server['mapname'], 'mp_raid')
        self.assertEqual(self.m.password, password)
        self.assertFalse(self.m.warm_hold)

    def test_warm_server_is_not_stopped_for_idleness(self):
        self.m.warm()
        self.world.now += self.m.idle + 60
        self.m.check()
        self.assertIsNotNone(self.world.server)
        self.world.connected = False                           # but it stops once the game is gone
        self.m.check()
        self.world.now += self.m.orphan + 1
        self.m.check()
        self.assertIsNone(self.world.server)

    def test_warm_refuses_unsafe_names(self):
        self.assertFalse(self.m.warm('mp_nuked; rm', 'war'))
        self.assertEqual(self.world.spawned, [])

    def test_start_fails_fast_when_job_exits(self):
        self.world.boot = 10_000
        orig_spawn = self.world.spawn

        def dying_spawn(command):
            proc, job = orig_spawn(command)
            job.active_processes = lambda: 0
            return proc, job

        self.m.spawn = dying_spawn
        with self.assertRaisesRegex(RuntimeError, 'exited before coming up'):
            self.m.ensure('mp_nuked', 'war')
        self.assertLess(self.world.now, 5.0)     # failed immediately, did not wait start_timeout (75 s)
        self.assertIsNone(self.m.proc)

    def test_ensure_clears_dead_job_without_rcon_quit(self):
        self.m.ensure('mp_nuked', 'war')
        self.world.server = None
        self.m.job.active_processes = lambda: 0
        _, _, state = self.m.ensure('mp_raid', 'dm')
        self.assertEqual((state, len(self.world.spawned)), ('started', 2))
        self.assertIn('custom_server_exited', self.names())
        self.assertEqual(self.world.rcon_lines, [])

    def test_real_windows_job_active_processes(self):
        if os.name != 'nt':
            self.skipTest('Windows job objects only')
        import sys
        import time
        proc, job = cs.spawn_in_job([sys.executable, '-c', 'import time; time.sleep(0.3)'])
        try:
            self.assertGreaterEqual(job.active_processes(), 1)
            proc.wait(timeout=5)
            deadline = time.monotonic() + 2.0
            while job.active_processes() != 0 and time.monotonic() < deadline:
                time.sleep(0.05)
            self.assertEqual(job.active_processes(), 0)
        finally:
            job.terminate()
            job.close()

    def test_players_timeout_none_does_not_reuse(self):
        self.m.ensure('mp_nuked', 'war')
        self.m.players = lambda addr: None
        _, _, state = self.m.ensure('mp_nuked', 'war')
        self.assertEqual((state, len(self.world.spawned)), ('started', 2))

    def test_check_detects_dead_server_with_job(self):
        self.m.ensure('mp_nuked', 'war')
        self.world.server = None
        self.m.proc.code = 0
        self.m.check()
        self.assertIsNotNone(self.m.proc)   # 1 missed poll: tolerates transient hitch
        self.m.check()
        self.assertIsNone(self.m.proc)      # 2 missed polls: cleaned up
        self.assertIn('custom_server_exited', self.names())

    def test_check_does_not_kill_hitching_server_with_active_job(self):
        self.m.ensure('mp_nuked', 'war')
        self.world.server = None
        self.m.proc.code = 0
        self.m.job.active_processes = lambda: 1
        for _ in range(5):
            self.m.check()
            self.assertIsNotNone(self.m.proc)
        self.assertNotIn('custom_server_exited', self.names())
        self.m.job.active_processes = lambda: 0
        self.m.check()
        self.assertIsNone(self.m.proc)
        self.assertIn('custom_server_exited', self.names())

    def test_room_choice_matches_unsupported_mode(self):
        from local_auth import matchmaking319 as mm
        payload = b'\x00mp_nuked\x00zhunt\x00'
        self.assertEqual(mm.room_choice(payload), ('mp_nuked', 'zhunt'))


class _MockListenBridge:
    """Real loopback TCP control server mirroring listen.c's listen_server.json protocol."""

    def __init__(self, world, token='tok_test_1234', game_port=28971):
        import json
        import socket
        import threading
        self.world = world
        self.token = token
        self.game_port = game_port
        self.requests = []
        self._stop = threading.Event()
        self._sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self._sock.bind(('127.0.0.1', 0))
        self._sock.listen(8)
        self._sock.settimeout(0.2)
        self.control_port = self._sock.getsockname()[1]
        self._thread = threading.Thread(target=self._serve, args=(json,), daemon=True)
        self._thread.start()

    def _serve(self, json_mod):
        while not self._stop.is_set():
            try:
                cli, _ = self._sock.accept()
            except OSError:
                continue
            with cli:
                cli.settimeout(1.0)
                data = b''
                while b'\n' not in data:
                    chunk = cli.recv(4096)
                    if not chunk:
                        break
                    data += chunk
                if not data:
                    continue
                req = json_mod.loads(data.split(b'\n', 1)[0].decode('utf-8'))
                if req.get('token') != self.token:
                    cli.sendall(b'{"ok":false,"error":"unauthorized"}\n')
                    continue
                self.requests.append(req)
                op = req.get('op')
                if op == 'ping':
                    resp = {'ok': True, 'state': getattr(self, 'status_state', 2), 'game_port': self.game_port}
                elif op == 'status':
                    resp = {
                        'ok': True,
                        'state': getattr(self, 'status_state', 2),
                        'last_error': getattr(self, 'status_error', ''),
                        'game_port': self.game_port,
                    }
                elif op == 'ensure':
                    if getattr(self, 'ensure_sets_server', True):
                        self.world.server = {'mapname': req['map'], 'g_gametype': req['mode']}
                    resp = {'ok': True, 'game_port': self.game_port}
                elif op == 'kill':
                    self.world.server = None
                    resp = {'ok': True}
                else:
                    resp = {'ok': False, 'error': 'unknown op'}
                cli.sendall((json_mod.dumps(resp) + '\n').encode('utf-8'))

    def write_state(self, state_dir, *, pid=None, token=None, game_port=None):
        import json
        os.makedirs(state_dir, exist_ok=True)
        path = os.path.join(state_dir, 'listen_server.json')
        with open(path, 'w', encoding='utf-8') as f:
            json.dump({
                'schema': 1,
                'pid': os.getpid() if pid is None else pid,
                'control_port': self.control_port,
                'game_port': self.game_port if game_port is None else game_port,
                'token': self.token if token is None else token,
            }, f)
        return path

    def close(self):
        self._stop.set()
        try:
            self._sock.close()
        except OSError:
            pass
        self._thread.join(timeout=2.0)


class InProcListenServerTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.state_dir = os.path.join(tmp.name, 'state')
        self.launcher = os.path.join(tmp.name, 'START-PRIVATE.cmd')
        open(self.launcher, 'w').close()
        self.world = World()
        self.events = []
        self.started_hooks = []
        self.stopped_hooks = []
        self.bridge = _MockListenBridge(self.world)
        self.addCleanup(self.bridge.close)
        self.bridge.write_state(self.state_dir)
        self.m = manager(
            self.world, self.launcher,
            state_dir=self.state_dir,
            event=lambda name, **kw: self.events.append((name, kw)),
            on_start=lambda port, mp, mode, st: self.started_hooks.append((port, mp, mode, st)),
            on_stop=lambda reason: self.stopped_hooks.append(reason),
        )

    def test_ensure_uses_inproc_bridge_with_zero_subprocesses(self):
        addr, pw, state = self.m.ensure('mp_killhouse_sh', 'war', cheats=True)
        self.assertEqual((addr, state), (('127.0.0.1', 28971), 'inproc'))
        self.assertTrue(pw.startswith('r1c'))
        self.assertEqual(self.world.spawned, [])
        self.assertEqual(self.started_hooks, [(28971, 'mp_killhouse_sh', 'war', 'inproc')])
        ensure_reqs = [r for r in self.bridge.requests if r.get('op') == 'ensure']
        self.assertEqual(len(ensure_reqs), 1)
        self.assertTrue(ensure_reqs[0]['cheats'])
        self.assertIn('set codol_quitAfterMatch 0', ensure_reqs[0]['pre_commands'])

    def test_mode_switch_and_warm_are_inproc_and_spawn_nothing(self):
        self.assertTrue(self.m.warm())
        self.assertEqual(self.world.spawned, [])
        self.m.ensure('mp_nuked', 'war')
        self.m.ensure('zm_asylum_sh', 'zm')
        self.m.ensure('mp_battlecity', 'dmz')
        self.assertEqual(self.world.spawned, [])
        ensure_reqs = [r for r in self.bridge.requests if r.get('op') == 'ensure']
        self.assertEqual([r['map'] for r in ensure_reqs], ['mp_nuked', 'zm_asylum_sh', 'mp_battlecity'])
        self.assertIn('set fs_game dmz', ensure_reqs[-1]['pre_commands'])

    def test_idle_check_parks_inproc_server_and_fires_on_stop(self):
        self.m.ensure('mp_nuked', 'war')
        self.assertTrue(self.m.alive())
        self.world.now += self.m.idle + 1.0
        self.m.check()
        self.assertFalse(self.m.alive())
        self.assertTrue(any(r.get('op') == 'kill' for r in self.bridge.requests))
        self.assertEqual(len(self.stopped_hooks), 1)

    def test_bad_token_or_stale_pid_falls_back_to_subprocess_worker(self):
        self.bridge.write_state(self.state_dir, token='wrong_token')
        _, _, state = self.m.ensure('mp_nuked', 'war')
        self.assertEqual(state, 'started')
        self.assertEqual(len(self.world.spawned), 1)

    def test_inproc_ensure_fails_fast_on_listen_error_state(self):
        self.bridge.ensure_sets_server = False
        self.bridge.status_state = 4
        self.bridge.status_error = 'Invalid CoDOL asset configstring 1379'
        t0 = self.world.now
        with self.assertRaises(RuntimeError) as ctx:
            self.m.ensure('mp_seatown', 'dm')
        self.assertIn('Invalid CoDOL asset configstring 1379', str(ctx.exception))
        self.assertLess(self.world.now - t0, 1.0)
        self.assertEqual(self.world.spawned, [])

    def test_inproc_ensure_sets_fs_game_for_zhunt_and_tdmz(self):
        self.m.ensure('mp_deathmarch_chap1', 'zhunt')
        self.m.ensure('mp_battlecity', 'tdmz')
        ensure_reqs = [r for r in self.bridge.requests if r.get('op') == 'ensure']
        self.assertIn('set fs_game zhunt', ensure_reqs[0]['pre_commands'])
        self.assertIn('set fs_game dmz', ensure_reqs[1]['pre_commands'])

    def test_room_option_commands_suppresses_mp_bots_in_pve_modes(self):
        from local_auth.lobby import room_option_commands
        opts = {'cheats': True, 'bots': 3, 'botfill': 6, 'bot_difficulty': 'regular', 'legacy': True}
        for pve_mode in ('coop', 'survival', 'zm', 'zarena', 'zhunt'):
            cmds = room_option_commands(opts, gametype=pve_mode)
            self.assertIn('set scr_codol_bots 0', cmds, f'{pve_mode} must force scr_codol_bots 0')
            self.assertIn('set scr_codol_botfill 0', cmds, f'{pve_mode} must force scr_codol_botfill 0')
            self.assertNotIn('set scr_codol_bots 3', cmds)
        mp_cmds = room_option_commands(opts, gametype='war')
        self.assertIn('set scr_codol_bots 3', mp_cmds)
        self.assertIn('set scr_codol_botfill 6', mp_cmds)


if __name__ == '__main__':
    unittest.main()
