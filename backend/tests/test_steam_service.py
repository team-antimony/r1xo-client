import ctypes
import tempfile
import time
import unittest
from pathlib import Path

from local_auth.steam.client import SteamService
from local_auth.steam.loader import (GameLobbyJoinRequested, LobbyCreated, LobbyEnter,
                                     SteamAPICallCompleted, SteamUnavailable)

BUILD = '0.1.0-dev.39'
CHANNEL = 'dev'
STEAM_ID = 76561198000000001
FRIEND = 76561198000000002
LOBBY = 4242


def payload(struct_object):
    return bytes(struct_object)


def make_dll(tmp):
    path = Path(tmp) / 'steam_api64.dll'
    path.write_bytes(b'MZ')
    return str(tmp)


class FakeApi:
    def __init__(self, *, callbacks=(), init_error=None, init_delay=0.0, owner=FRIEND):
        self.steam_id = STEAM_ID
        self.persona = 'Tester'
        self.callbacks = list(callbacks)
        self.init_error = init_error
        self.init_delay = init_delay
        self.owner = owner
        self.presence = {}
        self.cleared = []
        self.data = {}
        self.invites = []
        self.leaves = []
        self.shutdown_called = False

    def init(self):
        if self.init_delay:
            time.sleep(self.init_delay)
        if self.init_error:
            raise SteamUnavailable(self.init_error)
        return self

    def manual_dispatch_init(self):
        pass

    def run_frame(self):
        pass

    def next_callback(self):
        return self.callbacks.pop(0) if self.callbacks else None

    def set_presence(self, key, value):
        self.presence[key] = value
        return True

    def clear_presence(self, key):
        self.cleared.append(key)

    def create_lobby(self, lobby_type, max_members):
        return 7

    def set_lobby_data(self, lobby_id, key, value):
        self.data[(int(lobby_id), key)] = value
        return True

    def get_lobby_data(self, lobby_id, key):
        return self.data.get((int(lobby_id), key), '')

    def leave_lobby(self, lobby_id):
        self.leaves.append(int(lobby_id))

    def invite_user(self, lobby_id, friend_id):
        self.invites.append((int(lobby_id), int(friend_id)))
        return True

    def lobby_owner(self, lobby_id):
        return self.owner

    def lobby_members(self, lobby_id):
        return [STEAM_ID, self.owner]

    def friend_list(self):
        return [{'steam_id': FRIEND, 'name': 'Friend', 'online': True}]

    def shutdown(self):
        self.shutdown_called = True


class ServiceTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)

    def service(self, api=None, **options):
        events = []
        options.setdefault('mode', 'auto')
        options.setdefault('app_id', 480)
        options.setdefault('build', BUILD)
        options.setdefault('channel', CHANNEL)
        options.setdefault('workdir', self.tmp.name)
        service = SteamService(api_factory=lambda path: api or FakeApi(), event=lambda name, **kw: events.append((name, kw)),
                               **options)
        self.addCleanup(service.stop, 1.0)
        service.events = events
        return service

    def test_off_is_offline_without_a_dll(self):
        service = self.service(mode='0')
        self.assertFalse(service.start())
        self.assertEqual(service.state, 'off')
        self.assertTrue(service.ready.is_set())
        self.assertFalse(service.invite(FRIEND))
        self.assertEqual(service.status()['mode'], 'off')

    def test_empty_app_id_defaults_to_mw3_dedicated_server(self):
        sdk = make_dll(self.tmp.name)
        api = FakeApi(callbacks=[(513, payload(LobbyCreated(m_eResult=1, m_ulSteamIDLobby=LOBBY)))])
        service = self.service(app_id=None, api=api, sdk_dir=sdk)
        self.assertEqual(service.status()['app_id'], '42750')
        self.assertTrue(service.start())
        self.assertTrue(service.wait_ready(2.0))
        self.assertEqual(Path(self.tmp.name, 'steam_appid.txt').read_text(encoding='ascii'), '42750\n')
        self.assertTrue(service.stop())
        self.assertFalse(Path(self.tmp.name, 'steam_appid.txt').exists())

    def test_existing_steam_appid_file_is_restored_on_shutdown(self):
        sdk = make_dll(self.tmp.name)
        existing = Path(self.tmp.name, 'steam_appid.txt')
        existing.write_text('480\n', encoding='ascii')
        api = FakeApi(callbacks=[(513, payload(LobbyCreated(m_eResult=1, m_ulSteamIDLobby=LOBBY)))])
        service = self.service(app_id='', api=api, sdk_dir=sdk)
        self.assertTrue(service.start())
        self.assertTrue(service.wait_ready(2.0))
        self.assertEqual(existing.read_text(encoding='ascii'), '42750\n')
        self.assertTrue(service.stop())
        self.assertEqual(existing.read_text(encoding='ascii'), '480\n')

    def test_missing_dll_is_reported(self):
        service = self.service(sdk_dir=str(Path(self.tmp.name) / 'empty'))
        self.assertTrue(service.start())
        self.assertFalse(service.wait_ready(2.0))
        self.assertIn('steam_api64.dll', service.reason)

    def test_init_failure_is_soft(self):
        sdk = make_dll(self.tmp.name)
        service = self.service(api=FakeApi(init_error='SteamAPI_Init returned false'), sdk_dir=sdk)
        self.assertTrue(service.start())
        self.assertFalse(service.wait_ready(2.0))
        self.assertIn('Init returned false', service.reason)

    def test_identity_lobby_presence_and_shutdown(self):
        sdk = make_dll(self.tmp.name)
        created = payload(LobbyCreated(m_eResult=1, m_ulSteamIDLobby=LOBBY))
        api = FakeApi(callbacks=[(513, created)])
        service = self.service(api=api, sdk_dir=sdk, account_id=987654, connect_line='connect 1.2.3.4:28960')
        self.assertTrue(service.start())
        self.assertTrue(service.wait_ready(2.0))
        deadline = time.monotonic() + 2
        while service.lobby.lobby_id != LOBBY and time.monotonic() < deadline:
            time.sleep(0.01)
        self.assertEqual(service.identity, {'steam_id': str(STEAM_ID), 'persona': 'Tester',
                                            'account_id': '987654'})
        self.assertEqual(api.data[(LOBBY, 'r1xo')], BUILD)
        self.assertEqual(api.data[(LOBBY, 'r1xo_channel')], CHANNEL)
        self.assertEqual(api.data[(LOBBY, 'connect')], 'connect 1.2.3.4:28960')
        self.assertEqual(api.presence, {'r1xo': BUILD, 'r1xo_channel': CHANNEL,
                                         'connect': 'connect 1.2.3.4:28960'})
        deadline = time.monotonic() + 2
        while not service.friend_list() and time.monotonic() < deadline:
            time.sleep(0.01)
        self.assertEqual(service.friend_list(), [{'steam_id': FRIEND, 'name': 'Friend', 'online': True}])
        self.assertEqual(service.status()['friends'], 1)
        self.assertEqual(Path(self.tmp.name, 'steam_appid.txt').read_text(encoding='ascii'), '480\n')
        self.assertTrue(service.stop())
        self.assertEqual(api.leaves, [LOBBY])
        self.assertTrue(api.shutdown_called)
        self.assertEqual(sorted(api.cleared), ['connect', 'r1xo', 'r1xo_channel'])
        self.assertFalse(Path(self.tmp.name, 'steam_appid.txt').exists())

    def test_join_request_is_validated_and_routed(self):
        sdk = make_dll(self.tmp.name)
        routed = []

        def router(lobby, request, *, event=None):
            routed.append((lobby, request))

        api = FakeApi(callbacks=[
            (513, payload(LobbyCreated(m_eResult=1, m_ulSteamIDLobby=LOBBY))),
            (333, payload(GameLobbyJoinRequested(m_steamIDLobby=4444, m_steamIDFriend=FRIEND))),
        ])
        api.data[(4444, 'r1xo')] = BUILD
        api.data[(4444, 'r1xo_channel')] = CHANNEL
        api.data[(4444, 'connect')] = 'connect 1.2.3.4:28960'
        marker = object()
        service = self.service(api=api, sdk_dir=sdk, game_lobby=marker, join_router=router)
        self.assertTrue(service.start())
        self.assertTrue(service.wait_ready(2.0))
        deadline = time.monotonic() + 2
        while not routed and time.monotonic() < deadline:
            time.sleep(0.01)
        self.assertEqual(len(routed), 1)
        self.assertIs(routed[0][0], marker)
        self.assertEqual((routed[0][1]['host'], routed[0][1]['port']), ('1.2.3.4', 28960))

    def test_wrong_build_join_is_refused_without_routing(self):
        sdk = make_dll(self.tmp.name)
        routed = []
        api = FakeApi(callbacks=[
            (513, payload(LobbyCreated(m_eResult=1, m_ulSteamIDLobby=LOBBY))),
            (333, payload(GameLobbyJoinRequested(m_steamIDLobby=4444, m_steamIDFriend=FRIEND))),
        ])
        api.data[(4444, 'r1xo')] = '0.1.0-dev.40'
        api.data[(4444, 'r1xo_channel')] = CHANNEL
        api.data[(4444, 'connect')] = 'connect 1.2.3.4:28960'
        service = self.service(api=api, sdk_dir=sdk, game_lobby=object(), join_router=lambda *a, **k: routed.append(a))
        self.assertTrue(service.start())
        self.assertTrue(service.wait_ready(2.0))
        deadline = time.monotonic() + 1
        while time.monotonic() < deadline:
            if any(name == 'steam_invite_refused' for name, _ in service.events):
                break
            time.sleep(0.01)
        self.assertEqual(routed, [])
        self.assertTrue(any(name == 'steam_invite_refused' for name, _ in service.events))

    def test_command_queue_is_bounded_while_initializing(self):
        sdk = make_dll(self.tmp.name)
        service = self.service(api=FakeApi(init_delay=0.3), sdk_dir=sdk)
        self.assertTrue(service.start())
        accepted = [service.invite(FRIEND) for _ in range(40)]
        self.assertEqual(accepted.count(True), 32)
        self.assertEqual(accepted.count(False), 8)
        self.assertTrue(service.wait_ready(2.0))

    def test_initialization_timeout_gives_up(self):
        sdk = make_dll(self.tmp.name)
        service = self.service(api=FakeApi(init_delay=0.4), sdk_dir=sdk, startup_timeout=0.05)
        self.assertTrue(service.start())
        self.assertFalse(service.wait_ready(1.0))
        self.assertEqual(service.state, 'unavailable')
        self.assertIn('timed out', service.reason)

    def test_manual_dispatch_call_result_and_remote_lobby_join_flow(self):
        sdk = make_dll(self.tmp.name)
        routed = []

        class AsyncFakeApi(FakeApi):
            def __init__(self):
                super().__init__()
                self.joined = []
                self.call_results = {
                    7: (payload(LobbyCreated(m_eResult=1, m_ulSteamIDLobby=LOBBY)), False),
                    99: (payload(LobbyEnter(m_ulSteamIDLobby=4444, m_rgfChatPermissions=0,
                                            m_bLocked=0, m_EChatRoomEnterResponse=1)), False),
                }
                self.callbacks = [
                    (703, payload(SteamAPICallCompleted(m_hAsyncCall=7, m_iCallback=513,
                                                        m_cubParam=ctypes.sizeof(LobbyCreated)))),
                    # Duplicate broadcast 513 should not double-emit steam_lobby.
                    (513, payload(LobbyCreated(m_eResult=1, m_ulSteamIDLobby=LOBBY))),
                    (333, payload(GameLobbyJoinRequested(m_steamIDLobby=4444, m_steamIDFriend=FRIEND))),
                ]

            def get_api_call_result(self, async_call, callback_id, size):
                return self.call_results.get(async_call)

            def join_lobby(self, lobby_id):
                self.joined.append(int(lobby_id))
                # Populate lobby metadata/owner only after JoinLobby (matching real Steamworks).
                self.data[(4444, 'r1xo')] = BUILD
                self.data[(4444, 'r1xo_channel')] = CHANNEL
                self.data[(4444, 'connect')] = 'connect 5.6.7.8:28961'
                self.callbacks.append((703, payload(SteamAPICallCompleted(
                    m_hAsyncCall=99, m_iCallback=504, m_cubParam=ctypes.sizeof(LobbyEnter)))))
                return 99

        api = AsyncFakeApi()
        service = self.service(api=api, sdk_dir=sdk, game_lobby=object(),
                               join_router=lambda lobby, req, *, event=None: routed.append(req))
        self.assertTrue(service.start())
        self.assertTrue(service.wait_ready(2.0))
        deadline = time.monotonic() + 2
        while not routed and time.monotonic() < deadline:
            time.sleep(0.01)
        self.assertEqual(api.joined, [4444])
        self.assertEqual(len(routed), 1)
        self.assertEqual((routed[0]['host'], routed[0]['port']), ('5.6.7.8', 28961))
        # Temporary remote lobby is left after reading/routing, while our own lobby remains.
        self.assertIn(4444, api.leaves)
        self.assertEqual(service.lobby.lobby_id, LOBBY)
        lobby_events = [e for e in service.events if e[0] == 'steam_lobby']
        self.assertEqual(len(lobby_events), 1)

    def test_remote_lobby_join_call_failure_refuses_immediately(self):
        sdk = make_dll(self.tmp.name)
        routed = []

        class NoCallApi(FakeApi):
            def __init__(self):
                super().__init__(callbacks=[
                    (513, payload(LobbyCreated(m_eResult=1, m_ulSteamIDLobby=LOBBY))),
                    (333, payload(GameLobbyJoinRequested(m_steamIDLobby=5555, m_steamIDFriend=FRIEND))),
                ])

            def join_lobby(self, lobby_id):
                return 0

        api = NoCallApi()
        service = self.service(api=api, sdk_dir=sdk, game_lobby=object(),
                               join_router=lambda *a, **k: routed.append(a))
        self.assertTrue(service.start())
        self.assertTrue(service.wait_ready(2.0))
        deadline = time.monotonic() + 2
        while time.monotonic() < deadline:
            if any(name == 'steam_invite_refused' for name, _ in service.events):
                break
            time.sleep(0.01)
        self.assertEqual(routed, [])
        refused = [kw for name, kw in service.events if name == 'steam_invite_refused']
        self.assertTrue(refused and 'no async call' in refused[0]['reason'])

    def test_remote_lobby_enter_failure_refuses_and_leaves(self):
        sdk = make_dll(self.tmp.name)
        routed = []

        class FailEnterApi(FakeApi):
            def __init__(self):
                super().__init__()
                self.callbacks = [
                    (513, payload(LobbyCreated(m_eResult=1, m_ulSteamIDLobby=LOBBY))),
                    (333, payload(GameLobbyJoinRequested(m_steamIDLobby=5555, m_steamIDFriend=FRIEND))),
                ]

            def join_lobby(self, lobby_id):
                self.callbacks.append((504, payload(LobbyEnter(
                    m_ulSteamIDLobby=5555, m_rgfChatPermissions=0, m_bLocked=0,
                    m_EChatRoomEnterResponse=2))))
                return 100

        api = FailEnterApi()
        service = self.service(api=api, sdk_dir=sdk, game_lobby=object(),
                               join_router=lambda *a, **k: routed.append(a))
        self.assertTrue(service.start())
        self.assertTrue(service.wait_ready(2.0))
        deadline = time.monotonic() + 2
        while time.monotonic() < deadline:
            if any(name == 'steam_invite_refused' for name, _ in service.events):
                break
            time.sleep(0.01)
        self.assertEqual(routed, [])
        self.assertIn(5555, api.leaves)
        refused = [kw for name, kw in service.events if name == 'steam_invite_refused']
        self.assertTrue(refused and 'JoinLobby failed' in refused[0]['reason'])

    def test_set_connect_updates_and_clears_only_connect(self):
        sdk = make_dll(self.tmp.name)
        api = FakeApi(callbacks=[(513, payload(LobbyCreated(m_eResult=1, m_ulSteamIDLobby=LOBBY)))])
        service = self.service(api=api, sdk_dir=sdk)
        self.assertTrue(service.start())
        self.assertTrue(service.wait_ready(2.0))
        deadline = time.monotonic() + 2
        while service.lobby.lobby_id != LOBBY and time.monotonic() < deadline:
            time.sleep(0.01)
        self.assertTrue(service.set_connect('connect 9.8.7.6:28960'))
        deadline = time.monotonic() + 2
        while api.data.get((LOBBY, 'connect')) != 'connect 9.8.7.6:28960' and time.monotonic() < deadline:
            time.sleep(0.01)
        self.assertEqual(api.presence.get('connect'), 'connect 9.8.7.6:28960')
        self.assertTrue(service.set_connect(''))
        deadline = time.monotonic() + 2
        while 'connect' not in api.cleared and time.monotonic() < deadline:
            time.sleep(0.01)
        self.assertEqual(api.data.get((LOBBY, 'connect')), '')
        self.assertEqual(api.cleared, ['connect'])


if __name__ == '__main__':
    unittest.main()
