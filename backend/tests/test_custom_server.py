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
        self.assertEqual(cmd, ['/bin/sh', '/opt/r1xo/server/start-server.sh', '28971', 'mp_dome', 'dm', 'pw',
                               '127.0.0.1', '-', '-', 'devmap'])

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


if __name__ == '__main__':
    unittest.main()
