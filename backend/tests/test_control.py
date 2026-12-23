import json
import socket
import tempfile
import threading
import time
import types
import unittest
from pathlib import Path
from unittest import mock

from local_auth import control, lobby
from local_auth import matchmaking319 as mm
from local_auth.matchkey import MatchKeyRefused

SESSION = (b'I' * 8, b'K' * 16)


class FakeHandler:
    def __init__(self, fail=False):
        self.pushes = []
        self.fail = fail

    def push_startgame(self, ip, port, session, event, job=None):
        if self.fail:
            raise OSError('connection reset')
        self.pushes.append((ip, port, session))


def fake_lobby(handler=None):
    events = []
    return types.SimpleNamespace(sessions_lock=threading.Lock(), active=handler, private_lock=threading.Lock(),
                                 private_record=None, private_inactive_since=0.0, join_password='',
                                 event=lambda name, **kw: events.append((name, kw)), events=events)


class ControlTests(unittest.TestCase):
    def start(self, lobby_ns, fetch=None, hold_seconds=5.0, private_seconds=5.0):
        options = {'run_join': {'hold_seconds': hold_seconds}, 'run_host_private': {'timeout': private_seconds}}
        if fetch is not None:
            options['run_join']['fetch'] = fetch
        server = control.make_control_server(lobby_ns, port=0, runner_options=options)
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        self.addCleanup(lambda: (server.shutdown(), server.server_close()))
        self.port = server.server_address[1]
        self.server = server
        return server

    def ask(self, obj):
        return control.request(self.port, obj)

    def states(self, replies):
        return [r['state'] for r in replies]

    def test_bound_to_loopback_only(self):
        server = self.start(fake_lobby())
        self.assertEqual(server.server_address[0], '127.0.0.1')

    def test_join_pushes_after_the_match_key(self):
        handler = FakeHandler()
        self.start(fake_lobby(handler), fetch=lambda ip, port, pw: (SESSION[1], SESSION[0]))
        replies = self.ask({'op': 'join', 'host': '10.0.0.5', 'port': 28962})
        self.assertEqual(self.states(replies), ['queued', 'matchkey_ok', 'pushed'])
        self.assertEqual(len({r['id'] for r in replies}), 1)
        self.assertEqual(handler.pushes, [('10.0.0.5', 28962, SESSION)])

    def test_wrong_password_is_refused_and_not_echoed(self):
        def fetch(ip, port, password):
            self.assertEqual(password, 'nope')
            raise MatchKeyRefused('wrong join password', 'refused')
        handler = FakeHandler()
        self.start(fake_lobby(handler), fetch=fetch)
        replies = self.ask({'op': 'join', 'host': '10.0.0.5', 'port': 28962, 'password': 'nope'})
        self.assertEqual(self.states(replies), ['queued', 'refused'])
        self.assertIn('password', replies[-1]['reason'])
        self.assertNotIn('nope', json.dumps(replies))
        self.assertEqual(handler.pushes, [])

    def test_no_key_handed_out_fails(self):
        def fetch(ip, port, password):
            raise MatchKeyRefused('the server hands out no match key', 'unavailable')
        self.start(fake_lobby(FakeHandler()), fetch=fetch)
        replies = self.ask({'op': 'join', 'host': '10.0.0.5', 'port': 28962})
        self.assertEqual(self.states(replies), ['queued', 'failed'])

    def test_silent_remote_server_is_unreachable(self):
        self.start(fake_lobby(FakeHandler()), fetch=lambda ip, port, pw: None)
        replies = self.ask({'op': 'join', 'host': '10.0.0.5', 'port': 28962})
        self.assertEqual(self.states(replies), ['queued', 'unreachable'])
        self.assertIn('10.0.0.5:28962', replies[-1]['reason'])

    def test_unsupported_mode(self):
        mode = sorted(mm.UNSUPPORTED_MODES)[0]
        self.start(fake_lobby(FakeHandler()), fetch=lambda *a: self.fail('no fetch for an unsupported mode'))
        replies = self.ask({'op': 'join', 'host': '10.0.0.5', 'port': 28962, 'map': 'mp_nuked', 'mode': mode})
        self.assertEqual(self.states(replies), ['unsupported_mode'])

    def test_bad_requests_fail(self):
        self.start(fake_lobby(FakeHandler()), fetch=lambda *a: None)
        for bad in ({'op': 'join', 'host': 'a;b', 'port': 1}, {'op': 'join', 'host': '1.2.3.4', 'port': 0},
                    {'op': 'join', 'host': '1.2.3.4', 'port': 28962, 'map': 'mp nuked'},
                    {'op': 'host_private', 'host': '127.0.0.1', 'port': 'x'}):
            self.assertEqual(self.states(self.ask(bad))[-1], 'failed', bad)
        self.assertEqual(self.states(self.ask({'op': 'nope'})), ['failed'])
        with socket.create_connection(('127.0.0.1', self.port), timeout=5) as sock:
            sock.sendall(b'not json\n')
            self.assertEqual(json.loads(sock.makefile('rb').readline())['state'], 'failed')

    def test_no_lobby_connection_fails(self):
        self.start(fake_lobby(None), fetch=lambda ip, port, pw: (SESSION[1], SESSION[0]))
        replies = self.ask({'op': 'join', 'host': '10.0.0.5', 'port': 28962})
        self.assertEqual(self.states(replies), ['queued', 'matchkey_ok', 'failed'])
        self.assertIn('not connected', replies[-1]['reason'])

    def test_room_choice_sets_the_rooms_map_and_mode(self):
        handler = FakeHandler()
        self.start(fake_lobby(handler))
        self.assertEqual(self.states(self.ask({'op': 'room_choice', 'map': 'mp_overgrown', 'mode': 'dm'})), ['set'])
        self.assertEqual(handler.room_choice, ('mp_overgrown', 'dm'))
        self.assertEqual(self.states(self.ask({'op': 'room_choice', 'map': 'mp_x;quit', 'mode': 'dm'})), ['failed'])
        self.assertEqual(handler.room_choice, ('mp_overgrown', 'dm'))

    def test_room_options_legacy_weapon_switch(self):
        lobby_ns = fake_lobby(FakeHandler())
        self.start(lobby_ns)
        replies = self.ask({'op': 'room_options', 'cheats': 0, 'bots': 2, 'botfill': 0,
                            'bot_difficulty': 'regular', 'legacy': 1})
        self.assertEqual(replies[-1]['state'], 'set')
        self.assertEqual(replies[-1]['legacy'], 1)
        self.assertEqual(lobby_ns.custom_room_options['legacy'], 1)
        self.assertEqual(lobby_ns.custom_room_options['bots'], 2)
        # bot count clamps at 17 (sv_maxclients - 1)
        reply = self.ask({'op': 'room_options', 'bots': 25})[-1]
        self.assertEqual(reply['bots'], 17)
        self.assertEqual(lobby_ns.custom_room_options['bots'], 17)
        # missing (older client) leaves the server's own legacy setting alone; invalid fails cleanly
        reply = self.ask({'op': 'room_options'})[-1]
        self.assertNotIn('legacy', reply)
        self.assertNotIn('legacy', lobby_ns.custom_room_options)
        self.assertEqual(self.states(self.ask({'op': 'room_options', 'legacy': 'on'})), ['failed'])

    def test_room_options_reach_a_running_private_server(self):
        lobby_ns = fake_lobby(FakeHandler())
        lobby_ns.private_lock = threading.Lock()
        lobby_ns.private_record = {'server': ('127.0.0.1', 28970), 'password': 'secret', 'active': True}
        self.start(lobby_ns)
        with mock.patch.object(mm, 'send_rcon', return_value=True) as rcon:
            reply = self.ask({'op': 'room_options', 'cheats': 1, 'bots': 4, 'botfill': 6,
                              'bot_difficulty': 'hardened', 'legacy': 1})[-1]
        self.assertEqual(reply['state'], 'set')
        self.assertEqual(reply['target'], '127.0.0.1:28970')
        self.assertEqual(reply['applied'], len(rcon.call_args_list))
        commands = [c.args[2] for c in rcon.call_args_list]
        self.assertEqual(commands, [
            'set sv_cheats 1', 'set scr_codol_bots 4', 'set scr_codol_botfill 6',
            'set sv_botDifficulty hardened', 'set bg_legacyTimings 1', 'set bg_legacyAnims 1',
            'set bg_legacyDoubleTap 1', 'set bg_weaponSwapStyle 1'])
        self.assertEqual({c.args[0] for c in rcon.call_args_list}, {('127.0.0.1', 28970)})
        self.assertEqual({c.args[1] for c in rcon.call_args_list}, {'secret'})

    def test_room_options_menu_maximum_reaches_the_server(self):
        # The menu's largest odd bot count (17) and fill target (12) go out verbatim:
        # 17 bots plus the host is 18 (sv_maxclients), and fill 12 with the host is
        # 11 bots (botmax 11).
        lobby_ns = fake_lobby(FakeHandler())
        lobby_ns.private_lock = threading.Lock()
        lobby_ns.private_record = {'server': ('127.0.0.1', 28970), 'password': 'secret', 'active': True}
        self.start(lobby_ns)
        with mock.patch.object(mm, 'send_rcon', return_value=True) as rcon:
            reply = self.ask({'op': 'room_options', 'cheats': 0, 'bots': 17, 'botfill': 12,
                              'bot_difficulty': 'veteran', 'legacy': 0})[-1]
        self.assertEqual(reply['state'], 'set')
        commands = [c.args[2] for c in rcon.call_args_list]
        self.assertEqual(commands, [
            'set sv_cheats 0', 'set scr_codol_bots 17', 'set scr_codol_botfill 12',
            'set sv_botDifficulty veteran', 'set bg_legacyTimings 0', 'set bg_legacyAnims 0',
            'set bg_legacyDoubleTap 0', 'set bg_weaponSwapStyle 0'])

    def test_get_room_options_returns_saved_state(self):
        lobby_ns = fake_lobby(FakeHandler())
        self.start(lobby_ns)
        reply = self.ask({'op': 'get_room_options'})[-1]
        self.assertEqual(reply, {'state': 'ok', 'cheats': 0, 'bots': 0, 'botfill': 0,
                                 'bot_difficulty': 'regular', 'legacy': 0})
        lobby_ns.custom_room_options = {'cheats': 1, 'bots': 3, 'botfill': 8,
                                        'bot_difficulty': 'veteran', 'legacy': 1}
        reply = self.ask({'op': 'get_room_options'})[-1]
        self.assertEqual(reply, {'state': 'ok', 'cheats': 1, 'bots': 3, 'botfill': 8,
                                 'bot_difficulty': 'veteran', 'legacy': 1})

    def test_room_options_survive_a_backend_restart(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'profiles319.room_options.json'
            lobby.save_room_options(path, {'cheats': 1, 'bots': 4, 'botfill': 6,
                                           'bot_difficulty': 'hardened', 'legacy': 1, 'junk': 9})
            self.assertEqual(lobby.load_room_options(path),
                             {'cheats': 1, 'bots': 4, 'botfill': 6,
                              'bot_difficulty': 'hardened', 'legacy': 1})
            path.write_text('not json', encoding='utf-8')
            self.assertEqual(lobby.load_room_options(path), {})

    def test_room_choice_without_a_lobby_connection(self):
        self.start(fake_lobby(None))
        self.assertEqual(self.states(self.ask({'op': 'room_choice', 'map': 'mp_nuked', 'mode': 'war'})), ['failed'])

    def test_lost_lobby_connection_fails(self):
        self.start(fake_lobby(FakeHandler(fail=True)), fetch=lambda ip, port, pw: (SESSION[1], SESSION[0]))
        self.assertEqual(self.states(self.ask({'op': 'join', 'host': '10.0.0.5', 'port': 1}))[-1], 'failed')

    def test_held_join_waits_for_start(self):
        handler = FakeHandler()
        self.start(fake_lobby(handler), fetch=lambda ip, port, pw: (SESSION[1], SESSION[0]))
        replies = []
        reader = threading.Thread(target=lambda: replies.extend(
            self.ask({'op': 'join', 'host': '10.0.0.5', 'port': 28962, 'hold': True})))
        reader.start()
        for _ in range(100):
            job = self.server.jobs.get('j1')
            if job and job.state == 'matchkey_ok':
                break
            time.sleep(0.02)
        self.assertEqual(handler.pushes, [])
        status = self.ask({'op': 'status', 'id': 'j1'})[0]
        self.assertEqual((status['state'], status['states']), ('matchkey_ok', ['queued', 'matchkey_ok']))
        self.assertEqual(self.states(self.ask({'op': 'start', 'id': 'j1'})), ['started'])
        reader.join(5)
        self.assertEqual(self.states(replies), ['queued', 'matchkey_ok', 'pushed'])
        self.assertEqual(len(handler.pushes), 1)

    def test_held_join_times_out_without_start(self):
        handler = FakeHandler()
        self.start(fake_lobby(handler), fetch=lambda ip, port, pw: (SESSION[1], SESSION[0]), hold_seconds=0.2)
        replies = self.ask({'op': 'join', 'host': '10.0.0.5', 'port': 28962, 'hold': True})
        self.assertEqual(self.states(replies), ['queued', 'matchkey_ok', 'failed'])
        self.assertEqual(handler.pushes, [])

    def test_cancel_a_held_join(self):
        handler = FakeHandler()
        self.start(fake_lobby(handler), fetch=lambda ip, port, pw: (SESSION[1], SESSION[0]))
        replies = []
        reader = threading.Thread(target=lambda: replies.extend(
            self.ask({'op': 'join', 'host': '10.0.0.5', 'port': 28962, 'hold': True})))
        reader.start()
        for _ in range(100):
            job = self.server.jobs.get('j1')
            if job and job.state == 'matchkey_ok':
                break
            time.sleep(0.02)
        self.assertEqual(self.states(self.ask({'op': 'cancel', 'id': 'j1'})), ['cancelled'])
        reader.join(5)
        self.assertEqual(self.states(replies)[-1], 'cancelled')
        self.assertEqual(handler.pushes, [])

    def test_unknown_job(self):
        self.start(fake_lobby())
        for op in ('start', 'cancel', 'status'):
            self.assertEqual(self.ask({'op': op, 'id': 'j99'})[0]['reason'], 'no such job')

    def test_refusal_from_a_real_server_arrives_fast(self):
        from tests.test_matchkey import FakeServer
        server = FakeServer(lambda request: b'\xff\xff\xff\xffmatchkey refused')
        server.start()
        self.addCleanup(server.close)
        self.start(fake_lobby(FakeHandler()))
        started = time.monotonic()
        replies = self.ask({'op': 'join', 'host': '127.0.0.1', 'port': server.port, 'password': 'wrong'})
        self.assertEqual(self.states(replies), ['queued', 'refused'])
        self.assertLess(time.monotonic() - started, 2.0)

    def test_custom_game_marks_the_next_room(self):
        lobby_ns = fake_lobby(FakeHandler())
        lobby_ns.custom_games = object()            # --game-server auto
        lobby_ns.private_record = {'server': ('127.0.0.1', 28970), 'active': True, 'job': None}
        self.start(lobby_ns)
        replies = []
        reader = threading.Thread(target=lambda: replies.extend(self.ask(
            {'op': 'custom_game', 'map': 'mp_overgrown', 'mode': 'dm'})))
        reader.start()
        record = None
        for _ in range(100):
            record = control.custom_record(lobby_ns)
            if record:
                break
            time.sleep(0.02)
        self.assertEqual(record['choice'], ('mp_overgrown', 'dm'))
        self.assertFalse(lobby_ns.private_record['active'])       # a devmap record stops steering rooms
        record['job'].add('prepared', map='mp_overgrown', mode='dm')
        record['job'].add('pushed', host='127.0.0.1:28971')
        reader.join(5)
        self.assertEqual(self.states(replies), ['queued', 'prepared', 'pushed'])
        self.assertIsNone(control.custom_record(lobby_ns))        # only the one room

    def test_custom_game_needs_a_server_and_a_mode(self):
        self.start(fake_lobby(FakeHandler()))
        self.assertEqual(self.states(self.ask({'op': 'custom_game', 'map': 'mp_nuked', 'mode': 'war'})), ['failed'])
        self.assertEqual(self.states(self.ask({'op': 'custom_game', 'map': 'mp_nuked'})), ['failed'])
        self.assertEqual(self.states(self.ask({'op': 'custom_game', 'map': 'mp_nuked', 'mode': 'zsurv'})),
                         ['unsupported_mode'])

    def test_a_join_cancels_a_pending_custom_game(self):
        lobby_ns = fake_lobby(FakeHandler())
        lobby_ns.custom_games = object()
        self.start(lobby_ns, fetch=lambda ip, port, pw: (SESSION[1], SESSION[0]))
        replies = []
        reader = threading.Thread(target=lambda: replies.extend(self.ask(
            {'op': 'custom_game', 'map': 'mp_nuked', 'mode': 'war'})))
        reader.start()
        for _ in range(100):
            if control.custom_record(lobby_ns):
                break
            time.sleep(0.02)
        self.ask({'op': 'join', 'host': '10.0.0.5', 'port': 28962})
        reader.join(5)
        self.assertEqual(self.states(replies), ['queued', 'cancelled'])

    def test_host_private_reports_prepared_and_pushed(self):
        lobby_ns = fake_lobby(FakeHandler())
        self.start(lobby_ns)
        replies = []
        reader = threading.Thread(target=lambda: replies.extend(self.ask(
            {'op': 'host_private', 'host': '127.0.0.1', 'port': 28970, 'rcon_password': 'secret',
             'map': 'mp_nuked', 'mode': 'war'})))
        reader.start()
        for _ in range(100):
            if lobby_ns.private_record:
                break
            time.sleep(0.02)
        record = lobby_ns.private_record
        self.assertEqual((record['server'], record['password'], record['choice'], record['active']),
                         (('127.0.0.1', 28970), 'secret', ('mp_nuked', 'war'), True))
        handler = types.SimpleNamespace(server=lobby_ns)
        job = lobby.LobbyHandler._private_job(handler, ('127.0.0.1', 28970))
        self.assertIsNotNone(job)
        self.assertIsNone(lobby.LobbyHandler._private_job(handler, ('127.0.0.1', 28962)))
        job.add('prepared', map='mp_nuked', mode='war')
        job.add('pushed', host='127.0.0.1:28970')
        reader.join(5)
        self.assertEqual(self.states(replies), ['queued', 'prepared', 'pushed'])
        self.assertNotIn('secret', json.dumps(replies))

    def test_host_private_times_out(self):
        self.start(fake_lobby(), private_seconds=0.2)
        replies = self.ask({'op': 'host_private', 'host': '127.0.0.1', 'port': 28970, 'map': 'mp_nuked',
                            'mode': 'war'})
        self.assertEqual(self.states(replies), ['queued', 'failed'])

    def test_newer_host_private_cancels_the_older(self):
        lobby_ns = fake_lobby()
        self.start(lobby_ns, private_seconds=5.0)
        first = []
        reader = threading.Thread(target=lambda: first.extend(self.ask(
            {'op': 'host_private', 'host': '127.0.0.1', 'port': 28970, 'map': 'mp_nuked', 'mode': 'war'})))
        reader.start()
        for _ in range(100):
            if lobby_ns.private_record:
                break
            time.sleep(0.02)
        second = threading.Thread(target=lambda: self.ask(
            {'op': 'host_private', 'host': '127.0.0.1', 'port': 28971, 'map': 'mp_dome', 'mode': 'dm'}), daemon=True)
        second.start()
        reader.join(5)
        self.assertEqual(self.states(first)[-1], 'cancelled')
        lobby_ns.private_record['job'].add('cancelled')


class PrivateRecordTests(unittest.TestCase):
    """A join makes the devmap record inactive without deleting private_server.txt."""

    def handler(self, lobby_ns):
        return types.SimpleNamespace(server=lobby_ns)

    def test_active_record_wins_and_join_deactivates_it(self):
        lobby_ns = fake_lobby()
        lobby_ns.private_record = {'server': ('127.0.0.1', 28970), 'password': 'pw', 'choice': ('mp_nuked', 'war'),
                                   'job': None, 'active': True, 'time': time.time()}
        h = self.handler(lobby_ns)
        with mock.patch.object(mm, 'query_status', return_value={'mapname': 'mp_nuked'}), \
                mock.patch.object(lobby, 'PRIVATE_SERVER', Path('no-such-private.txt')):
            self.assertEqual(lobby.LobbyHandler._private_override(h),
                             (('127.0.0.1', 28970), 'pw', ('mp_nuked', 'war')))
            control.deactivate_private(lobby_ns)
            self.assertIsNone(lobby.LobbyHandler._private_override(h))
            self.assertIsNotNone(lobby_ns.private_record)          # kept, only inactive

    def test_file_counts_only_when_newer_than_the_last_join(self):
        lobby_ns = fake_lobby()
        h = self.handler(lobby_ns)
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'private_server.txt'
            path.write_text('127.0.0.1 28970 pw mp_nuked war\n', encoding='utf-8')
            with mock.patch.object(lobby, 'PRIVATE_SERVER', path), \
                    mock.patch.object(mm, 'query_status', return_value={'mapname': 'mp_nuked'}):
                self.assertEqual(lobby.LobbyHandler._private_override(h)[0], ('127.0.0.1', 28970))
                time.sleep(0.05)
                control.deactivate_private(lobby_ns)
                self.assertIsNone(lobby.LobbyHandler._private_override(h))
                self.assertTrue(path.exists())                      # a join no longer deletes it
                time.sleep(0.05)
                path.write_text('127.0.0.1 28971 pw mp_dome dm\n', encoding='utf-8')   # devmap again
                self.assertEqual(lobby.LobbyHandler._private_override(h)[0], ('127.0.0.1', 28971))


if __name__ == '__main__':
    unittest.main()


class HostRecordTests(unittest.TestCase):
    def test_host_record_uses_map_and_the_join_password(self):
        lobby_ns = fake_lobby()
        job = control.Job('h1', 'host_private')
        threading.Thread(target=control.run_host_private, args=(job, lobby_ns, {
            'host': '127.0.0.1', 'port': 28970, 'rcon_password': 'r', 'join_password': 'joinme', 'cheats': False,
            'map': 'mp_nuked', 'mode': 'war'}), kwargs={'timeout': 0.3}, daemon=True).start()
        for _ in range(100):
            if lobby_ns.private_record:
                break
            time.sleep(0.01)
        handler = types.SimpleNamespace(server=lobby_ns)
        self.assertEqual(lobby.LobbyHandler._private_settings(handler, ('127.0.0.1', 28970)), ('map', 'joinme'))
        self.assertEqual(lobby.LobbyHandler._private_settings(handler, ('127.0.0.1', 28971)), ('devmap', ''))

    def test_devmap_record_defaults_to_cheats(self):
        lobby_ns = fake_lobby()
        lobby_ns.private_record = {'server': ('127.0.0.1', 28970), 'password': '', 'choice': None, 'job': None,
                                   'active': True, 'time': 0}
        handler = types.SimpleNamespace(server=lobby_ns)
        self.assertEqual(lobby.LobbyHandler._private_settings(handler, ('127.0.0.1', 28970)), ('devmap', ''))


class PrivateRecordLifetimeTests(unittest.TestCase):
    def test_record_stops_steering_rooms_once_its_room_started(self):
        lobby_ns = fake_lobby()
        job = control.Job('h1', 'host_private')
        t = threading.Thread(target=control.run_host_private, args=(job, lobby_ns, {
            'host': '127.0.0.1', 'port': 28970, 'map': 'mp_nuked', 'mode': 'war', 'cheats': False}),
            kwargs={'timeout': 5}, daemon=True)
        t.start()
        for _ in range(100):
            if lobby_ns.private_record:
                break
            time.sleep(0.01)
        self.assertTrue(lobby_ns.private_record['active'])
        job.add('pushed', host='127.0.0.1:28970')
        t.join(5)
        self.assertFalse(lobby_ns.private_record['active'])
        handler = types.SimpleNamespace(server=lobby_ns)
        with mock.patch.object(lobby, 'PRIVATE_SERVER', Path('no-such-private.txt')),                 mock.patch.object(mm, 'query_status', return_value={'mapname': 'mp_nuked'}):
            self.assertIsNone(lobby.LobbyHandler._private_override(handler))

    def test_record_stops_after_a_failed_host(self):
        lobby_ns = fake_lobby()
        job = control.Job('h2', 'host_private')
        control.run_host_private(job, lobby_ns, {'host': '127.0.0.1', 'port': 28970, 'map': 'mp_nuked',
                                                 'mode': 'war'}, timeout=0.1)
        self.assertEqual(job.state, 'failed')
        self.assertFalse(lobby_ns.private_record['active'])


class OwnedRconProxyTests(unittest.TestCase):
    def setUp(self):
        self.udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.udp.bind(('127.0.0.1', 0))
        self.udp_addr = self.udp.getsockname()
        self.addCleanup(self.udp.close)
        self.received = []

    def _serve_udp_once(self, *replies):
        def worker():
            try:
                data, peer = self.udp.recvfrom(4096)
                self.received.append(data)
                for chunk in replies:
                    self.udp.sendto(chunk, peer)
            except OSError:
                pass
        t = threading.Thread(target=worker, daemon=True)
        t.start()
        return t

    def _start_control(self, lobby_ns):
        server = control.make_control_server(lobby_ns, port=0)
        t = threading.Thread(target=server.serve_forever, daemon=True)
        t.start()
        self.addCleanup(lambda: (server.shutdown(), server.server_close()))
        return server.server_address[1]

    def test_proxies_rcon_to_owned_custom_server_without_leaking_password(self):
        secret_pw = 's3cr3t_custom_pw'
        custom = types.SimpleNamespace(
            addr=self.udp_addr,
            password=secret_pw,
            alive=lambda: True,
            owns=lambda a: tuple(a) == self.udp_addr,
        )
        handler = FakeHandler()
        handler.match_server = self.udp_addr
        lobby_ns = fake_lobby(handler)
        lobby_ns.custom_games = custom
        lobby_ns.rcon_password = 'fallback_unused'
        port = self._start_control(lobby_ns)

        t = self._serve_udp_once(
            b'\xff\xff\xff\xffprint\nendgame: the match ends on the next script frame\n'
        )
        replies = control.request(port, {'op': 'rcon', 'cmd': 'endgame', 'wait_ms': 1000})
        t.join(2)

        self.assertEqual(len(replies), 1)
        self.assertEqual(replies[0]['state'], 'ok')
        self.assertTrue(replies[0]['got'])
        self.assertEqual(replies[0]['target'], '%s:%d' % self.udp_addr)
        self.assertIn('endgame: the match ends', replies[0]['reply'])
        self.assertNotIn(secret_pw, json.dumps(replies))
        self.assertNotIn(secret_pw, json.dumps(lobby_ns.events))
        self.assertEqual(self.received, [('\xff\xff\xff\xffrcon %s endgame\n' % secret_pw).encode('latin-1')])

    def test_skips_idle_warm_worker_when_connected_to_external_server(self):
        custom = types.SimpleNamespace(
            addr=self.udp_addr,
            password='warm_worker_pw',
            alive=lambda: True,
            owns=lambda a: tuple(a) == self.udp_addr,
        )
        handler = FakeHandler()
        handler.match_server = ('203.0.113.10', 28962)
        lobby_ns = fake_lobby(handler)
        lobby_ns.custom_games = custom
        port = self._start_control(lobby_ns)

        replies = control.request(port, {'op': 'rcon', 'cmd': 'status'})
        self.assertEqual(replies, [{'state': 'no_owned_server'}])

    def test_rejects_multiline_or_empty_rcon_commands(self):
        lobby_ns = fake_lobby(FakeHandler())
        port = self._start_control(lobby_ns)
        for bad in ('', 'status\nquit', 'status\rquit', 'x' * 2000, None):
            replies = control.request(port, {'op': 'rcon', 'cmd': bad})
            self.assertEqual(replies[0]['state'], 'failed', bad)


class ControlLifecycleTests(unittest.TestCase):
    def test_health_and_shutdown_ops(self):
        stopped = threading.Event()
        lobby_ns = fake_lobby(FakeHandler())
        server = control.make_control_server(
            lobby_ns,
            port=0,
            on_shutdown=stopped.set,
            health_info=lambda: {'ready': True, 'auth_port': 8443, 'lobby_port': 3075},
        )
        self.assertTrue(server.allow_reuse_address)
        t = threading.Thread(target=server.serve_forever, daemon=True)
        t.start()
        self.addCleanup(lambda: (server.shutdown(), server.server_close()))
        port = server.server_address[1]

        health = control.request(port, {'op': 'health'})[0]
        self.assertEqual(health['state'], 'ok')
        self.assertTrue(health['ready'])
        self.assertEqual(health['auth_port'], 8443)
        self.assertEqual(health['lobby_port'], 3075)
        self.assertTrue(health['lobby_connected'])
        self.assertIsInstance(health['pid'], int)

        reply = control.request(port, {'op': 'shutdown'})[0]
        self.assertEqual(reply['state'], 'shutting_down')
        self.assertTrue(stopped.wait(2.0))
