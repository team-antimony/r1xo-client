"""Steam P2P UDP relay (ISteamNetworkingMessages) and lobby signaling helpers.

Bridges standard loopback UDP used by codoMP_319 / r1xo.dll over Valve's Steam
Datagram Relay (SDR) so friends can join a host's custom room with zero port
forwarding or public IP exposure.

All Steam SDK calls happen strictly on the caller's thread (the single Steam
worker thread in ``client.py``); loopback UDP sockets are non-blocking.
"""
import json
import re
import socket
import time

DEFAULT_CHANNEL = 0
MAX_PEERS = 18
MAX_DATAGRAM = 65507
DEFAULT_PEER_IDLE = 60.0
MAX_PACKETS_PER_POLL = 64
MAX_SIGNAL_BYTES = 1024

ALLOWED_SIGNAL_TYPES = ('ready', 'start', 'chat', 'state')
_CTL_RE = re.compile(r'[\r\n\x00-\x1f\x7f]+')


def _clean_text(value, limit=240):
    return _CTL_RE.sub(' ', str(value or '')).strip()[:limit]


def encode_lobby_signal(kind, **fields):
    """Encode a validated lobby signaling packet as compact UTF-8 JSON bytes."""
    kind = str(kind or '').strip().lower()
    if kind not in ALLOWED_SIGNAL_TYPES:
        raise ValueError('unsupported lobby signal type: %r' % (kind,))
    payload = {'t': kind}
    if kind == 'ready':
        payload['v'] = bool(fields.get('ready', fields.get('v', False)))
    elif kind == 'start':
        map_name = _clean_text(fields.get('map', ''), 64)
        mode = _clean_text(fields.get('mode', ''), 32)
        port = int(fields.get('port', 0) or 0)
        if not map_name or not (0 < port < 65536):
            raise ValueError('start signal requires map and valid port')
        payload['map'] = map_name
        payload['mode'] = mode
        payload['port'] = port
    elif kind == 'chat':
        msg = _clean_text(fields.get('msg', fields.get('text', '')), 240)
        if not msg:
            raise ValueError('chat signal requires non-empty message')
        payload['msg'] = msg
    elif kind == 'state':
        payload['map'] = _clean_text(fields.get('map', ''), 64)
        payload['mode'] = _clean_text(fields.get('mode', ''), 32)
        status = _clean_text(fields.get('status', 'lobby'), 24).lower()
        payload['status'] = status if status in ('lobby', 'loading', 'in_game') else 'lobby'
    raw = json.dumps(payload, separators=(',', ':'), ensure_ascii=False).encode('utf-8')
    if len(raw) > MAX_SIGNAL_BYTES:
        raise ValueError('lobby signal exceeds %d bytes' % MAX_SIGNAL_BYTES)
    return raw


def decode_lobby_signal(raw):
    """Decode and validate a lobby signaling payload -> dict or None."""
    if not raw or len(raw) > MAX_SIGNAL_BYTES:
        return None
    try:
        data = json.loads(bytes(raw).decode('utf-8').rstrip('\x00'))
    except (UnicodeDecodeError, ValueError):
        return None
    if not isinstance(data, dict):
        return None
    kind = str(data.get('t', '')).strip().lower()
    if kind not in ALLOWED_SIGNAL_TYPES:
        return None
    try:
        return json.loads(encode_lobby_signal(kind, **data).decode('utf-8'))
    except (TypeError, ValueError):
        return None


class P2PHostRelay:
    """Host-side bridge: Steam P2P peers <-> per-peer loopback UDP sockets -> local server.

    Each authorized remote SteamID64 gets its own ephemeral loopback UDP socket
    so codoMP_319 sees distinct client addresses without port collisions.
    """

    def __init__(self, api, game_port, *, channel=DEFAULT_CHANNEL, max_peers=MAX_PEERS,
                 peer_idle=DEFAULT_PEER_IDLE, allow_peer=None, clock=time.monotonic):
        port = int(game_port)
        if not (0 < port < 65536):
            raise ValueError('game_port out of range: %r' % (game_port,))
        self.api = api
        self.target = ('127.0.0.1', port)
        self.channel = int(channel)
        self.max_peers = max(1, int(max_peers))
        self.peer_idle = max(1.0, float(peer_idle))
        self.allow_peer = allow_peer
        self.clock = clock
        self._peers = {}             # steam_id64 -> [socket, last_seen]
        self.dropped_unauthorized = 0
        self.rx_p2p = 0
        self.tx_p2p = 0

    def is_allowed(self, steam_id):
        peer = int(steam_id)
        if not peer:
            return False
        if self.allow_peer is None:
            return True
        return bool(self.allow_peer(peer))

    def _peer_socket(self, steam_id, now):
        entry = self._peers.get(steam_id)
        if entry is not None:
            entry[1] = now
            return entry[0]
        if len(self._peers) >= self.max_peers:
            return None
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        sock.bind(('127.0.0.1', 0))
        sock.setblocking(False)
        self._peers[steam_id] = [sock, now]
        return sock

    def poll(self):
        """Drain inbound Steam P2P -> local server, then server replies -> Steam P2P."""
        now = self.clock()
        inbound = self.api.receive_p2p_messages(self.channel, MAX_PACKETS_PER_POLL)
        for peer_id, payload in inbound:
            peer_id = int(peer_id)
            if not payload or len(payload) > MAX_DATAGRAM:
                continue
            if not self.is_allowed(peer_id):
                self.dropped_unauthorized += 1
                try:
                    self.api.close_p2p_session(peer_id)
                except Exception:
                    pass
                continue
            sock = self._peer_socket(peer_id, now)
            if sock is None:
                continue
            try:
                sock.sendto(payload, self.target)
                self.rx_p2p += 1
            except OSError:
                pass

        for peer_id, entry in list(self._peers.items()):
            sock, last_seen = entry
            for _ in range(MAX_PACKETS_PER_POLL):
                try:
                    data, addr = sock.recvfrom(MAX_DATAGRAM)
                except (BlockingIOError, InterruptedError):
                    break
                except OSError:
                    break
                if addr[0] != '127.0.0.1' or not data:
                    continue
                entry[1] = now
                last_seen = now
                if self.api.send_p2p_message(peer_id, data, channel=self.channel):
                    self.tx_p2p += 1
            if (now - last_seen) >= self.peer_idle:
                self._remove_peer(peer_id)

    def _remove_peer(self, peer_id):
        entry = self._peers.pop(peer_id, None)
        if entry is not None:
            try:
                entry[0].close()
            except OSError:
                pass
            try:
                self.api.close_p2p_session(peer_id)
            except Exception:
                pass

    def drop_peer(self, peer_id):
        """Immediately evict a peer (e.g. on SteamNetworkingMessagesSessionFailed_t)."""
        peer = int(peer_id)
        if peer not in self._peers:
            return False
        self._remove_peer(peer)
        return True

    def peer_stats(self):
        """Return per-peer SDR connection telemetry from ISteamNetworkingMessages."""
        getter = getattr(self.api, 'get_session_connection_info', None)
        if getter is None:
            return {}
        out = {}
        for peer_id in list(self._peers):
            try:
                info = getter(peer_id)
            except Exception:
                continue
            if info:
                out[str(peer_id)] = info
        return out

    def close(self):
        for peer_id in list(self._peers):
            self._remove_peer(peer_id)

    def peer_count(self):
        return len(self._peers)


class P2PClientRelay:
    """Joiner-side bridge: local game client UDP <-> 127.0.0.1:<local_port> <-> host SteamID64."""

    def __init__(self, api, host_steam_id, *, channel=DEFAULT_CHANNEL, bind_port=0):
        host = int(host_steam_id)
        if not host:
            raise ValueError('host_steam_id must be non-zero')
        self.api = api
        self.host_steam_id = host
        self.channel = int(channel)
        self._sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self._sock.bind(('127.0.0.1', int(bind_port)))
        self._sock.setblocking(False)
        self.local_port = self._sock.getsockname()[1]
        self._client_addr = None
        self.rx_p2p = 0
        self.tx_p2p = 0
        self.dropped_foreign = 0

    def endpoint(self):
        return ('127.0.0.1', self.local_port)

    def connect_line(self):
        return 'connect 127.0.0.1:%d' % self.local_port

    def poll(self):
        """Forward local client UDP -> host Steam P2P, and host Steam P2P -> local client UDP."""
        for _ in range(MAX_PACKETS_PER_POLL):
            try:
                data, addr = self._sock.recvfrom(MAX_DATAGRAM)
            except (BlockingIOError, InterruptedError):
                break
            except OSError:
                break
            if addr[0] != '127.0.0.1' or not data:
                continue
            self._client_addr = addr
            if self.api.send_p2p_message(self.host_steam_id, data, channel=self.channel):
                self.tx_p2p += 1

        inbound = self.api.receive_p2p_messages(self.channel, MAX_PACKETS_PER_POLL)
        for peer_id, payload in inbound:
            if int(peer_id) != self.host_steam_id:
                self.dropped_foreign += 1
                continue
            if self._client_addr is None or not payload:
                continue
            try:
                self._sock.sendto(payload, self._client_addr)
                self.rx_p2p += 1
            except OSError:
                pass

    def connection_stats(self):
        """Return host SDR connection telemetry from ISteamNetworkingMessages, or None."""
        getter = getattr(self.api, 'get_session_connection_info', None)
        if getter is None:
            return None
        try:
            return getter(self.host_steam_id)
        except Exception:
            return None

    def close(self):
        try:
            self._sock.close()
        except OSError:
            pass
        try:
            self.api.close_p2p_session(self.host_steam_id)
        except Exception:
            pass
