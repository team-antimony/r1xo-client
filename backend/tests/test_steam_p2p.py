import ctypes
import socket
import unittest
from collections import deque

from local_auth.steam.client import SteamService
from local_auth.steam.invites import InviteError, validate_join_request
from local_auth.steam.loader import (LOBBY_CHAT_MSG_CALLBACK, LOBBY_CREATED_CALLBACK,
                                     NETWORKING_IDENTITY_TYPE_STEAM_ID,
                                     NETWORKING_MESSAGES_SESSION_REQUEST_CALLBACK, RESULT_OK,
                                     SEND_AUTO_RESTART_BROKEN_SESSION, SEND_RELIABLE,
                                     SEND_UNRELIABLE_NO_DELAY, LobbyChatMsg, LobbyCreated,
                                     SteamNetworkingIdentity, SteamNetworkingMessage,
                                     SteamNetworkingMessagesSessionRequest)
from local_auth.steam.lobby import (BUILD_KEY, CHANNEL_KEY, HOST_STEAMID_KEY, MODE_KEY, PORT_KEY,
                                    LobbySession)
from local_auth.steam.p2p import (P2PClientRelay, P2PHostRelay, decode_lobby_signal,
                                  encode_lobby_signal)


class FakeP2PBus:
    """In-memory Steam Networking Messages switch routing bytes between FakeP2PEndpoint peers."""

    def __init__(self):
        self.queues = {}
        self.closed = []
        self.accepted = []

    def send(self, sender, target, data, channel):
        self.queues.setdefault((int(target), int(channel)), deque()).append((int(sender), bytes(data)))
        return True

    def recv(self, receiver, channel, max_messages):
        q = self.queues.get((int(receiver), int(channel)))
        if not q:
            return []
        out = []
        for _ in range(min(max_messages, len(q))):
            out.append(q.popleft())
        return out


class FakeP2PEndpoint:
    def __init__(self, bus, steam_id):
        self.bus = bus
        self.steam_id = int(steam_id)

    def send_p2p_message(self, target, data, channel=0, flags=0):
        return self.bus.send(self.steam_id, target, data, channel)

    def receive_p2p_messages(self, channel=0, max_messages=32):
        return self.bus.recv(self.steam_id, channel, max_messages)

    def accept_p2p_session(self, peer_id):
        self.bus.accepted.append((self.steam_id, int(peer_id)))
        return True

    def close_p2p_session(self, peer_id):
        self.bus.closed.append((self.steam_id, int(peer_id)))
        return True


class StructLayoutTests(unittest.TestCase):
    def test_steam_networking_abi_sizes_and_offsets(self):
        self.assertEqual(ctypes.sizeof(SteamNetworkingIdentity), 136)
        self.assertEqual(ctypes.sizeof(SteamNetworkingMessagesSessionRequest), 136)
        self.assertEqual(ctypes.sizeof(SteamNetworkingMessage), 216)
        self.assertEqual(SteamNetworkingIdentity.m_eType.offset, 0)
        self.assertEqual(SteamNetworkingIdentity.m_cbSize.offset, 4)
        self.assertEqual(SteamNetworkingIdentity.m_steamID64.offset, 8)
        self.assertEqual(SteamNetworkingMessage.m_pData.offset, 0)
        self.assertEqual(SteamNetworkingMessage.m_cbSize.offset, 8)
        self.assertEqual(SteamNetworkingMessage.m_identityPeer.offset, 16)
        self.assertEqual(SteamNetworkingMessage.m_pfnRelease.offset, 184)
        self.assertEqual(SEND_UNRELIABLE_NO_DELAY, 5)
        self.assertEqual(SEND_RELIABLE, 8)
        self.assertEqual(SEND_AUTO_RESTART_BROKEN_SESSION, 32)
        ident = SteamNetworkingIdentity.from_steam_id(76561198000000001)
        self.assertEqual(ident.m_eType, NETWORKING_IDENTITY_TYPE_STEAM_ID)
        self.assertEqual(ident.m_cbSize, 8)
        self.assertEqual(ident.m_steamID64, 76561198000000001)


class LobbySignalTests(unittest.TestCase):
    def test_encode_decode_roundtrip_and_sanitization(self):
        raw_ready = encode_lobby_signal('ready', ready=True)
        self.assertEqual(decode_lobby_signal(raw_ready), {'t': 'ready', 'v': True})

        raw_start = encode_lobby_signal('start', map='mp_crash', mode='war', port=28971)
        self.assertEqual(decode_lobby_signal(raw_start),
                         {'t': 'start', 'map': 'mp_crash', 'mode': 'war', 'port': 28971})

        raw_chat = encode_lobby_signal('chat', msg='gg\r\nnext map?')
        self.assertEqual(decode_lobby_signal(raw_chat), {'t': 'chat', 'msg': 'gg next map?'})

        raw_state = encode_lobby_signal('state', map='mp_nuked', mode='dom', status='loading')
        self.assertEqual(decode_lobby_signal(raw_state),
                         {'t': 'state', 'map': 'mp_nuked', 'mode': 'dom', 'status': 'loading'})

    def test_rejects_invalid_signals(self):
        with self.assertRaises(ValueError):
            encode_lobby_signal('exec', msg='quit')
        with self.assertRaises(ValueError):
            encode_lobby_signal('start', map='mp_crash', port=0)
        with self.assertRaises(ValueError):
            encode_lobby_signal('chat', msg='   ')
        self.assertIsNone(decode_lobby_signal(b'not json'))
        self.assertIsNone(decode_lobby_signal(b'{"t":"evil"}'))
        self.assertIsNone(decode_lobby_signal(b'x' * 2048))


class P2PRelayTests(unittest.TestCase):
    def test_host_and_client_relays_isolate_peers_and_enforce_allowlist(self):
        bus = FakeP2PBus()
        host_id, peer_a_id, peer_b_id, stranger_id = 1001, 2002, 2003, 9999
        allowed = {peer_a_id, peer_b_id}
        now = [100.0]

        server_sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        server_sock.bind(('127.0.0.1', 0))
        server_sock.settimeout(0.5)
        game_port = server_sock.getsockname()[1]

        client_a_sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        client_a_sock.bind(('127.0.0.1', 0))
        client_a_sock.settimeout(0.5)

        client_b_sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        client_b_sock.bind(('127.0.0.1', 0))
        client_b_sock.settimeout(0.5)

        host_relay = P2PHostRelay(
            FakeP2PEndpoint(bus, host_id), game_port,
            allow_peer=lambda sid: sid in allowed, peer_idle=10.0, clock=lambda: now[0],
        )
        relay_a = P2PClientRelay(FakeP2PEndpoint(bus, peer_a_id), host_id)
        relay_b = P2PClientRelay(FakeP2PEndpoint(bus, peer_b_id), host_id)
        try:
            # Unauthorized peer packet is dropped and its session closed.
            bus.send(stranger_id, host_id, b'\xff\xff\xff\xffgetinfo x', 0)
            host_relay.poll()
            self.assertEqual(host_relay.dropped_unauthorized, 1)
            self.assertIn((host_id, stranger_id), bus.closed)
            self.assertEqual(host_relay.peer_count(), 0)

            # Peer A and Peer B send UDP -> client relays -> P2P -> host relay -> server.
            client_a_sock.sendto(b'hello-from-a', relay_a.endpoint())
            client_b_sock.sendto(b'hello-from-b', relay_b.endpoint())
            relay_a.poll()
            relay_b.poll()
            host_relay.poll()

            pkt1, addr1 = server_sock.recvfrom(4096)
            pkt2, addr2 = server_sock.recvfrom(4096)
            seen = {pkt1: addr1, pkt2: addr2}
            self.assertEqual(set(seen.keys()), {b'hello-from-a', b'hello-from-b'})
            # Each peer has its own distinct loopback source port on the game server.
            self.assertNotEqual(seen[b'hello-from-a'], seen[b'hello-from-b'])

            # Server replies -> host relay -> P2P -> client relays -> clients.
            server_sock.sendto(b'reply-a', seen[b'hello-from-a'])
            server_sock.sendto(b'reply-b', seen[b'hello-from-b'])
            host_relay.poll()

            # Inject foreign packet into peer A's P2P inbox: client relay must drop it.
            bus.send(stranger_id, peer_a_id, b'spoofed', 0)
            relay_a.poll()
            relay_b.poll()
            self.assertEqual(relay_a.dropped_foreign, 1)
            self.assertEqual(client_a_sock.recvfrom(4096)[0], b'reply-a')
            self.assertEqual(client_b_sock.recvfrom(4096)[0], b'reply-b')

            # Idle peer eviction closes peer sockets cleanly.
            now[0] += 11.0
            host_relay.poll()
            self.assertEqual(host_relay.peer_count(), 0)
        finally:
            relay_a.close()
            relay_b.close()
            host_relay.close()
            client_a_sock.close()
            client_b_sock.close()
            server_sock.close()


class P2PInviteAndServiceTests(unittest.TestCase):
    def test_validate_p2p_join_request(self):
        good = {
            BUILD_KEY: '0.8.0',
            CHANNEL_KEY: 'dev',
            MODE_KEY: 'p2p',
            HOST_STEAMID_KEY: '76561198000000010',
            PORT_KEY: '28971',
        }
        req = validate_join_request(
            lobby_data=good, build='0.8.0', channel='dev',
            lobby_id=555, friend_id=76561198000000010, owner_id=76561198000000010,
        )
        self.assertEqual(req['mode'], 'p2p')
        self.assertEqual(req['host_steam_id'], 76561198000000010)
        self.assertEqual(req['remote_port'], 28971)

        with self.assertRaises(InviteError):
            validate_join_request(
                lobby_data={**good, HOST_STEAMID_KEY: '999999'},
                build='0.8.0', channel='dev',
                lobby_id=555, friend_id=76561198000000010, owner_id=76561198000000010,
            )

    def test_service_routes_p2p_invite_and_handles_session_and_signal(self):
        events = []
        routed = []
        accepted = []
        host_sid = 76561198000000010
        peer_sid = 76561198000000020

        class StubApi:
            steam_id = peer_sid
            persona = 'Joiner'

            def has_p2p(self): return True
            def init_relay_network_access(self): return True
            def accept_p2p_session(self, sid): accepted.append(int(sid)); return True
            def close_p2p_session(self, sid): return True
            def send_p2p_message(self, *a, **kw): return True
            def receive_p2p_messages(self, *a, **kw): return []
            def lobby_owner(self, lobby_id): return host_sid
            def lobby_members(self, lobby_id): return [host_sid, peer_sid]
            def get_lobby_data(self, lobby_id, key):
                return {
                    BUILD_KEY: '0.8.0',
                    CHANNEL_KEY: 'dev',
                    MODE_KEY: 'p2p',
                    HOST_STEAMID_KEY: str(host_sid),
                    PORT_KEY: '28971',
                }.get(key, '')
            def set_lobby_data(self, *a, **kw): return True
            def get_lobby_chat_entry(self, lobby_id, chat_id):
                return host_sid, encode_lobby_signal('ready', ready=True), 1

        api = StubApi()
        svc = SteamService(
            mode='on', build='0.8.0', channel='dev', game_lobby=object(),
            join_router=lambda lobby, req, event=None: routed.append(req),
            event=lambda kind, **fields: events.append((kind, fields)),
        )
        svc.lobby = LobbySession(api, build='0.8.0', channel='dev')
        svc.lobby.on_created(bytes(LobbyCreated(RESULT_OK, 777)))

        try:
            svc._validate_and_route_join(api, 777, host_sid)
            self.assertEqual(len(routed), 1)
            self.assertEqual(routed[0]['mode'], 'p2p')
            self.assertEqual(routed[0]['host'], '127.0.0.1')
            self.assertEqual(routed[0]['port'], svc._p2p_client.local_port)
            self.assertIn(host_sid, accepted)

            # Session request from unauthorized stranger is refused.
            stranger_req = SteamNetworkingMessagesSessionRequest()
            stranger_req.m_identityRemote = SteamNetworkingIdentity.from_steam_id(99999)
            svc._callback(api, NETWORKING_MESSAGES_SESSION_REQUEST_CALLBACK, bytes(stranger_req))
            self.assertTrue(any(k == 'steam_p2p_session_refused' for k, _ in events))

            # Lobby chat signaling decodes into steam_lobby_signal event.
            chat = LobbyChatMsg(777, host_sid, 1, 42)
            svc._callback(api, LOBBY_CHAT_MSG_CALLBACK, bytes(chat))
            sigs = [f['signal'] for k, f in events if k == 'steam_lobby_signal']
            self.assertEqual(sigs, [{'t': 'ready', 'v': True}])
        finally:
            svc._stop_p2p_client()
            svc._stop_p2p_host()

    def test_p2p_mode_off_disables_relay_without_disabling_steam(self):
        events = []
        svc = SteamService(
            mode='on', p2p_mode='0', build='0.8.0', channel='dev',
            event=lambda kind, **fields: events.append((kind, fields)),
        )
        svc.state = 'ready'
        self.assertEqual(svc.p2p_mode, 'off')
        self.assertFalse(svc.start_p2p_host(28971, map_name='mp_crash', gametype='war'))
        self.assertFalse(svc.join_p2p_host(76561198000000010))
        self.assertEqual(svc.status()['p2p_mode'], 'off')
        self.assertFalse(svc.status()['p2p_host'])

    def test_custom_server_lifecycle_hooks_fire_on_start_reuse_and_stop(self):
        import os
        import tempfile
        from local_auth import custom_server as cs
        from test_custom_server import World

        calls = []
        w = World(boot=1)
        with tempfile.TemporaryDirectory() as tmp:
            launcher = os.path.join(tmp, 'launch.cmd')
            with open(launcher, 'w', encoding='ascii') as f:
                f.write('@echo off\n')
            mgr = cs.CustomGameServers(
                launcher, port=28971, idle=10.0, orphan=5.0, watch=False,
                spawn=w.spawn, status=w.status, players=lambda _a: w.players,
                rcon=w.rcon, connected=lambda: w.connected,
                clock=lambda: w.now, sleep=w.sleep,
                on_start=lambda port, map_name, mode, state: calls.append(('start', port, map_name, mode, state)),
                on_stop=lambda reason: calls.append(('stop', reason)),
            )
            try:
                mgr.ensure('mp_crash', 'war')
                self.assertEqual(calls[-1], ('start', 28971, 'mp_crash', 'war', 'started'))
                mgr.ensure('mp_crash', 'war')
                self.assertEqual(calls[-1], ('start', 28971, 'mp_crash', 'war', 'reused'))
                w.now += 15.0
                mgr.check()
                self.assertEqual(calls[-1][0], 'stop')
            finally:
                mgr.close()

    def test_peer_leave_revokes_relay_session(self):
        bus = FakeP2PBus()
        host_id, peer_id = 1001, 2002
        allowed = {peer_id}
        server_sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        server_sock.bind(('127.0.0.1', 0))
        server_sock.settimeout(0.5)
        relay = P2PHostRelay(FakeP2PEndpoint(bus, host_id), server_sock.getsockname()[1],
                             allow_peer=lambda sid: sid in allowed)
        try:
            bus.send(peer_id, host_id, b'ping', 0)
            relay.poll()
            self.assertEqual(server_sock.recvfrom(4096)[0], b'ping')
            # Peer leaves lobby -> next packet is rejected & session closed.
            allowed.clear()
            bus.send(peer_id, host_id, b'after-leave', 0)
            relay.poll()
            self.assertEqual(relay.dropped_unauthorized, 1)
            self.assertIn((host_id, peer_id), bus.closed)
        finally:
            relay.close()
            server_sock.close()
