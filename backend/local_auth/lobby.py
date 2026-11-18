"""QA protocol 210 lobby handshake."""
from dataclasses import dataclass, field
import hashlib
import hmac
from pathlib import Path
import struct
import time

from .rooms import (CHANNEL_SERVICE, CREATE_CHANNEL_TASK, SEND_MESSAGE_TASK, build_channel_record, schedule_start,
                    start_countdown)
from .storage import PUBLISHER_FILE_TASK, STORAGE_SERVICE, publisher_file_reply
from .dwprofiles import GET_PUBLIC_INFOS_TASK, PROFILES_SERVICE, SET_PUBLIC_INFO_TASK, DwProfileStore

ROOM_CHANNEL_BASE = 69420

# Real publisher files (playlists, configs) go here; missing ones are served empty.
PUBLISHER_ROOT = Path(__file__).resolve().parent.parent / 'publisher'
# The 3.19.26.22 client's publisher files; MOTD.info is generated (motd.py) unless a real one is placed here.
PUBLISHER_ROOT_319 = PUBLISHER_ROOT / '319'
# Create this file (optionally "ip port") to push a dwRoomMessageStartGame to the client.
STARTGAME_TRIGGER = Path(__file__).resolve().parent.parent / 'startgame.trigger'
STARTGAME_SENDER_ID = 69420
# dwRoomMessageText and dwRoomSpyMessageText (3.19 sub_62B870)
ROOM_TEXT_TYPE_IDS = (2, 44)
# Same session id as the 1.1.13 lobby, so the sh1x server's default codol_securityId matches.
STARTGAME_SESSION_ID = bytes([70, 0, 0, 0, 0, 0, 0, 0])
SECURITY_KEY_FILE = Path(__file__).resolve().parent.parent / 'state' / 'securitykey.bin'
# 3.19 public profiles (classes, loadouts) kept per user, see dwprofiles.py.
DW_PROFILES = DwProfileStore(Path(__file__).resolve().parent.parent / 'state' / 'dwprofiles')
# 3.19 wallet, inventory and purchases (service 80), see store319.py; opened on first use
STORE_319_PATH = Path(__file__).resolve().parent.parent / 'state' / 'store319.sqlite'
_store_319 = None


def store_319():
    global _store_319
    if _store_319 is None:
        from .store319 import Store319
        _store_319 = Store319(STORE_319_PATH)
    return _store_319


# 3.19 daily challenge selection, rerolls and supply drops (service 139 task 4), see rewards319.py
REWARDS_319_PATH = Path(__file__).resolve().parent.parent / 'state' / 'rewards319.sqlite'
_rewards_319 = None


def rewards_319():
    global _rewards_319
    if _rewards_319 is None:
        from .rewards319 import Rewards319
        _rewards_319 = Rewards319(REWARDS_319_PATH)
    return _rewards_319


# 3.19 friends, presence, notices, instant messages and name lookup, see friends319.py
FRIENDS_319_PATH = Path(__file__).resolve().parent.parent / 'state' / 'friends319.sqlite'
_friends_319 = None


def friends_319(server=None):
    """The friends store; `server` (the LobbyServer) tells it who is connected."""
    global _friends_319
    if _friends_319 is None:
        from .friends319 import Friends319
        _friends_319 = Friends319(FRIENDS_319_PATH)
    if server is not None:
        _friends_319.is_online = lambda user_id: user_id in getattr(server, 'sessions', {})
    return _friends_319


TICK_SECONDS = 2

# Ember Forge's platform fallback for (service, task) pairs it has no handler for (codol-platform.exe
# sub_1400010F0, used by compat_connection_dispatch; ported under AGPL-3.0, credit: Ember Forge). Pairs in
# FALLBACK_EMPTY get an empty success (u64 txn, u32 0, u8 task, u32 0), which is what build_task_reply
# already sends with no results; FALLBACK_ERROR pairs get "u64 txn, u32 1000". Ember Forge sends nothing for
# any other unhandled pair; this backend keeps answering those with an empty success so the client never
# waits, but logs them as outside the table.
FALLBACK_EMPTY = frozenset(
    [(3, 46), (3, 48), (3, 53), (6, 5), (8, 1), (8, 2), (8, 3), (9, 5), (9, 14), (28, 4), (29, 10), (68, 3)] +
    [(71, task) for task in (3, 7, 10, 11, 13, 15, 18)] +
    [(80, task) for task in (70, 107, 119, 173, 174, 232)])
FALLBACK_ERROR = {(10, 20): 1000}

# 3.19 room session, server search and server messages (matchmaking319.py)
MM319_TASKS = frozenset([(21, 1), (21, 3), (21, 5), (21, 12)])     # + 6/14 to the match server

def fallback_reply(service, task):
    """How Ember Forge answers an unhandled (service, task): ('empty', 0), ('error', code) or (None, 0)."""
    if (service, task) in FALLBACK_ERROR:
        return 'error', FALLBACK_ERROR[(service, task)]
    if (service, task) in FALLBACK_EMPTY:
        return 'empty', 0
    return None, 0


def _is_loopback(ip):
    return ip.startswith('127.') or ip in ('localhost', '::1')


def match_session(ip, port, password, event, *, fetch=None):
    """The (security id, security key) a StartGame to ip:port carries, or None when the join cannot go ahead.

    r1-server hands out its own match key (getmatchkey), which is what makes a server on another machine
    joinable. A loopback server that does not answer (an older build) gets today's local key instead: a fresh
    random key written to state/securitykey.bin, which that server reads through codol_securityKeyPath."""
    from .matchkey import MatchKeyRefused, fetch_match_key
    fetch = fetch or fetch_match_key
    try:
        reply = fetch(ip, port, password)
    except MatchKeyRefused as exc:
        event('startgame_refused', host=f'{ip}:{port}', reason=str(exc))
        print(f'r1-mod backend: {ip}:{port} refused the join: {exc}', flush=True)
        return None
    except OSError as exc:
        reply = None
        event('matchkey_unreachable', host=f'{ip}:{port}', reason=str(exc))
    if reply is not None:
        key, session_id = reply
        event('matchkey_received', host=f'{ip}:{port}')
        return session_id, key
    if not _is_loopback(ip):
        event('startgame_no_matchkey', host=f'{ip}:{port}')
        print(f'r1-mod backend: {ip}:{port} did not answer getmatchkey (not an r1-server, or not reachable); '
              'join not started', flush=True)
        return None
    security_key = secrets.token_bytes(16)
    SECURITY_KEY_FILE.parent.mkdir(exist_ok=True)
    SECURITY_KEY_FILE.write_bytes(security_key)
    return STARTGAME_SESSION_ID, security_key


@dataclass(frozen=True)
class Keys:
    c2s_mac: bytes = field(repr=False)
    s2c_mac: bytes = field(repr=False)
    c2s_aes: bytes = field(repr=False)
    s2c_aes: bytes = field(repr=False)


def make_server_header(initial, *, server_id, nonce):
    # QA's client sends (200, 200, 210, 210); the 3.19.26.22 client (210 .. 220) sends (200, 200, 210, 220). Both are
    # answered with protocol 210, which the 3.19 client's header check (0xBA3C70: 0xD2 <= version <= 0xDC) accepts.
    if len(initial) != 28 or struct.unpack_from('<3I', initial) != (200, 200, 210) or             struct.unpack_from('<I', initial, 12)[0] not in (210, 220):
        raise ValueError('Invalid initial header')
    if not 26 <= struct.unpack_from('<I', initial, 16)[0] <= 16 * 1024 * 1024:
        raise ValueError('Invalid receive-frame capacity')
    if len(server_id) != 8 or len(nonce) != 8:
        raise ValueError('Server ID and nonce must contain 8 bytes')
    return struct.pack('<I2sI8s8s', 22, b'\xab\x81', 210, server_id, nonce)


def _expand(prk, label, size):
    output = previous = b''
    for counter in range(1, (size + 19) // 20 + 1):
        previous = hmac.digest(prk, previous + label + bytes([counter]), 'sha1')
        output += previous
    return output[:size]


def verify_client_auth(initial, header, packet, lookup, *, now=None, log=None):
    if len(packet) != 153 or packet[:6] != bytes.fromhex('95000000ab82'):
        raise ValueError('Invalid client-auth frame')
    if len(header) != 26 or header != make_server_header(initial, server_id=header[10:18], nonce=header[18:26]):
        raise ValueError('Invalid server transcript header')
    value = int.from_bytes(packet[6:145], 'little')
    if (value & 0xFF != 7 or (value >> 8) & 1 != 1 or
            (value >> 9) & 31 != 8 or (value >> 46) & 31 != 8 or value >> 1107):
        raise ValueError('Malformed client-auth body')
    title = (value >> 14) & 0xFFFFFFFF
    seed = (value >> 51) & 0xFFFFFFFF
    token = ((value >> 83) & ((1 << 1024) - 1)).to_bytes(128, 'little')
    session = lookup(token)
    now = time.time() if now is None else now
    if not session or session['expires'] <= now:
        raise ValueError('Unknown or expired local ticket')
    if title != session['title_id'] or seed != session['iv_seed']:
        raise ValueError('Ticket context mismatch')
    key = session['profile'].auth_key
    if len(key) != 24:
        raise ValueError('Session key must contain 24 bytes')
    transcript_hash = hashlib.sha1(initial[8:] + header + packet[:-8]).digest()
    prk = hmac.digest(transcript_hash, key, 'sha1')
    challenges = _expand(prk, b'CLIENTCHAL', 16)
    data = _expand(prk, b'BDDATA', 72)
    if not hmac.compare_digest(packet[-8:], challenges[:8]):
        raise ValueError('Client proof mismatch')
    reply = struct.pack('<I', 10) + b'\xab\x83' + challenges[8:]
    keys = Keys(data[:20], data[20:40], data[40:56], data[56:72])
    if log is not None:
        log('lobby_keys_derived', c2s_mac=keys.c2s_mac.hex(), s2c_mac=keys.s2c_mac.hex(),
            c2s_aes=keys.c2s_aes.hex(), s2c_aes=keys.s2c_aes.hex())
    return reply, keys, session['profile']


# TCP adapter. Post-auth service dispatch is deliberately not implemented yet.
import secrets
import socket
import socketserver
import threading


def _read_exact(conn, length):
    result = bytearray()
    while len(result) < length:
        chunk = conn.recv(length - len(result))
        if not chunk:
            raise EOFError('Peer closed')
        result.extend(chunk)
    return bytes(result)


def _read_frame(conn):
    prefix = _read_exact(conn, 4)
    length = struct.unpack('<I', prefix)[0]
    if length > 524288:
        raise ValueError('Lobby frame exceeds local limit')
    return prefix + _read_exact(conn, length)


class LobbyHandler(socketserver.BaseRequestHandler):
    def handle(self):
        event = self.server.event
        self.request.settimeout(15)
        try:
            initial = _read_exact(self.request, 28)
            header = make_server_header(initial, server_id=secrets.token_bytes(8), nonce=secrets.token_bytes(8))
            self.request.sendall(header)
            event('lobby_header_sent', protocol=210)
            client_auth = _read_frame(self.request)
            def lookup(token):
                with self.server.auth.session_lock:
                    return self.server.auth.sessions.get(token)
            reply, keys, player = verify_client_auth(initial, header, client_auth, lookup, log=event)
            # Log before sending so socket tests and observers see the state transition.
            event('lobby_authenticated', player=player.name, client_auth_size=len(client_auth))
            self.request.sendall(reply)
            expected_counter = 1
            self.keys = keys
            self.send_counter = 1
            self.send_lock = threading.Lock()
            transaction_id = 0
            # Short ticks so a queued start-game push goes out promptly; the keepalive
            # still fires after 20 s of silence and the idle close after 10 minutes.
            self.request.settimeout(TICK_SECONDS)
            idle_checks = 0
            # The client build: QA says protocol 210 in its opening header, 3.19.26.22 says 220.
            self.client_version = struct.unpack_from('<I', initial, 12)[0]
            # Room chat channels handed out by 11/13; the last one is where pushes go.
            self.channel_id = ROOM_CHANNEL_BASE
            # monotonic time at which the room's own start countdown ends (None: no start pending)
            self.start_at = None
            if self.client_version == 220:
                # friends and presence: this connection can now receive pushes from other players' threads
                friends_319(self.server).register(player.user_id, player.name)
                with self.server.sessions_lock:
                    self.server.sessions[player.user_id] = self
                self.registered_user = player.user_id
            while True:
                self._send_queued_startgame(player, event)
                try:
                    frame = _read_frame(self.request)
                except socket.timeout:
                    idle_checks += 1
                    if idle_checks >= 300:
                        event('lobby_idle_close', player=player.name)
                        break
                    if idle_checks % 10 == 0:
                        self._send_raw(bytes(4))
                        event('lobby_keepalive', player=player.name)
                    continue
                idle_checks = 0
                if frame == bytes(4):
                    self._send_raw(bytes(4))
                    continue
                if len(frame) < 50 or frame[4:6] != b'\xab\x85' or (len(frame) - 34) % 16:
                    raise ValueError('Malformed encrypted lobby frame')
                counter = struct.unpack_from('<I', frame, 6)[0]
                if counter != expected_counter:
                    raise ValueError('Lobby counter mismatch')
                from .frames import decode_client_data, encode_server_data, build_task_reply, parse_task
                inner_type, application = decode_client_data(frame, keys, expected_counter=expected_counter)
                expected_counter += 1
                event('lobby_data_verified', player=player.name, counter=counter,
                      frame_bytes=len(frame), dispatch_implemented=True)
                if inner_type != 0x86 or len(application) < 3:
                    raise ValueError('Unsupported client application envelope')
                service, task, args = parse_task(application)
                event('lobby_service_received', player=player.name, service=service, task=task,
                      application_bytes=len(application), args_bytes=len(args),
                      args_hex=args.hex())
                transaction_id += 1
                from .frames import build_register_codoid_result, w_str
                results = ()
                error = 0
                raw_body = None     # a handler that builds the whole reply body itself
                store_reply = None
                friend_pushes = []
                ds_pushes = []
                if service == 80 and self.client_version == 220:
                    store_reply = store_319().handle(task, args, user_id=player.user_id,
                                                     transaction_id=transaction_id)
                    if store_reply is not None:
                        raw_body, note = store_reply
                        event('store_reply', player=player.name, task=task, bytes=len(raw_body), **note)
                elif service == 139 and task == 4 and self.client_version == 220:
                    raw_body, note = rewards_319().handle(args, user_id=player.user_id,
                                                          transaction_id=transaction_id)
                    event('reward_events_reply', player=player.name, bytes=len(raw_body), **note)
                from .friends319 import HANDLED as FRIENDS_HANDLED
                if raw_body is not None:
                    pass                # answered above
                elif self.client_version == 220 and (service, task) == (6, 14) and self._to_match_server(args):
                    # a server message (mmbook / mmstart / mmban) to the server our search handed out; other 6/14
                    # messages go to players (friends319)
                    results, ds_pushes = self._matchmaking_319(service, task, args, player, event)
                elif self.client_version == 220 and (service, task) in FRIENDS_HANDLED:
                    results, error, friend_pushes, note = friends_319(self.server).handle(
                        service, task, args, user_id=player.user_id, name=player.name)
                    event('friends_reply', player=player.name, service=service, task=task, error=error,
                          results=len(results), pushes=len(friend_pushes), **note)
                elif self.client_version == 220 and (service, task) in MM319_TASKS:
                    results, ds_pushes = self._matchmaking_319(service, task, args, player, event)
                elif service == 71 and task == 4:
                    results = (w_str(build_register_codoid_result(player)),)
                elif service == STORAGE_SERVICE and task == PUBLISHER_FILE_TASK:
                    # 3.19 files (configs_s.info is encrypted with the 3.19 client's key) live apart from QA's.
                    root = PUBLISHER_ROOT_319 if self.client_version == 220 else PUBLISHER_ROOT
                    generate = None
                    if self.client_version == 220:
                        from .motd import BROADCAST_NAME, MOTD_NAME, debug_broadcast, debug_motd
                        generate = {MOTD_NAME: lambda: debug_motd(player=player, client_version=self.client_version,
                                                                  game_server=self.server.game_server),
                                    BROADCAST_NAME: debug_broadcast}
                    results, note = publisher_file_reply(args, root, generate=generate)
                    event('publisher_file_served', player=player.name, **note)
                elif service == PROFILES_SERVICE and getattr(self, 'client_version', 210) == 220 and                         task in (GET_PUBLIC_INFOS_TASK, SET_PUBLIC_INFO_TASK):
                    if task == SET_PUBLIC_INFO_TASK:
                        note = DW_PROFILES.save(player.user_id, args)
                        event('profile_saved', player=player.name, **note)
                    else:
                        results, note = DW_PROFILES.results(args)
                        event('profile_served', player=player.name, **note)
                elif service == CHANNEL_SERVICE and task == CREATE_CHANNEL_TASK:
                    self.channel_id += 1
                    # a new room starts with no map / mode picked: an older room's choice must not carry over
                    # (it sent a Dwarf room to Nuketown on 2026-11-17)
                    self.room_choice = None
                    results = (build_channel_record(self.channel_id),)
                    event('room_channel_created', player=player.name, channel_id=self.channel_id)
                    # --room-autostart (a StartGame push ~3 s after the room's channel) is no longer used for 3.19:
                    # that client starts the match itself through the server search and server messages
                    # (matchmaking319.py), and an early push sent it to whatever map the server had loaded.
                    if getattr(self.server, 'room_autostart', None) is not None and self.client_version == 220:
                        event('room_autostart_ignored', player=player.name, channel_id=self.channel_id)
                elif service == CHANNEL_SERVICE and task == SEND_MESSAGE_TASK and self.server.game_server:
                    # The room host starts the match by broadcasting StartCountingDown (0 s when every
                    # member is Ready or dw_autoStartGame's enter-room countdown ran out); a real
                    # matchmaking service then sends StartGame. Do that once the countdown ends, unless the
                    # host calls it off first (StartCountingDown -1).
                    seconds = start_countdown(args)
                    pending = self.start_at
                    self.start_at = schedule_start(pending, seconds, time.monotonic())
                    if seconds is not None and seconds < 0:
                        event('room_start_cancelled', player=player.name, channel_id=self.channel_id,
                              pending=pending is not None)
                    elif seconds is not None:
                        event('room_start_requested', player=player.name, channel_id=self.channel_id,
                              countdown=seconds, host='%s:%d' % self.server.game_server)
                else:
                    # Not handled here: answer the way Ember Forge's platform does (3.19 client only; QA keeps
                    # the plain empty success).
                    kind, code = fallback_reply(service, task)
                    if kind == 'error' and self.client_version == 220:
                        error = code
                    event('lobby_service_fallback', player=player.name, service=service, task=task,
                          fallback=kind or 'outside_table', error=error)
                echoes = []
                if service == CHANNEL_SERVICE and task == SEND_MESSAGE_TASK:
                    # In a match the 3.19 chat box (sub_5B57E0) sends its text through the Demonware room
                    # (dwRoomImp +76/+80: dwRoomMessageText, typeId 2, or the spy variant 44), not as a server
                    # "say": a room service delivers it back to the room's members, whose clients print it as
                    # chat. Without that the keybind chat went nowhere (console "say" still worked).
                    from .rooms import parse_room_messages
                    try:
                        room_channel, parts = parse_room_messages(args)
                    except ValueError:
                        room_channel, parts = self.channel_id, []
                    echoes = [m for type_id, m in parts if type_id in ROOM_TEXT_TYPE_IDS]
                    if self.client_version == 220:
                        from . import matchmaking319 as mm
                        flat = mm.flatten_room_parts(parts)
                        for type_id, m in flat:
                            if type_id == mm.CONFIG_TYPE_ID:
                                # the room's own map / mode (the 21/12 session record can lag behind it)
                                choice = mm.room_choice(m)
                                if choice:
                                    self.room_choice = choice
                                    event('room_choice', player=player.name, map=choice[0], mode=choice[1])
                            elif type_id == mm.STARTGAME_TYPE_ID:
                                # the host's StartGame (after mmstart/mmban): the room service delivers it to the
                                # members, the host included, and that is what makes the client join
                                ds_pushes.append(mm.build_room_push_319(m, sender_id=player.user_id,
                                                                        sender_name=player.name,
                                                                        channel=room_channel))
                                event('room_startgame_relayed', player=player.name, channel_id=room_channel,
                                      bytes=len(m))
                        if any(mm.is_ready_on(type_id, m) for type_id, m in flat):
                            # Ember Forge answers a Ready with this room message; the client then searches (21/5)
                            ds_pushes.append(mm.build_room_push_319(mm.READY_CONSENT, sender_id=player.user_id,
                                                                    sender_name=player.name,
                                                                    channel=room_channel))
                            event('room_ready_consent', player=player.name, channel_id=room_channel)
                    if echoes:
                        event('room_chat_relayed', player=player.name, channel_id=self.channel_id,
                              messages=len(echoes))
                    match = getattr(self, 'match_server', None)
                    if echoes and match:
                        # In a match the line goes to the game server as that player's own say (clientsay ->
                        # G_Say), so every player there, the server log and the chat hooks see it; then the
                        # room echo is left out so the sender does not read it twice.
                        for message in echoes:
                            chat = room_chat_text(message)
                            if chat:
                                sent = forward_chat(match, self.server.rcon_password, player.name, *chat)
                                event('room_chat_forwarded', player=player.name, host='%s:%d' % match,
                                      team=chat[1], sent=sent)
                        echoes = []
                reply_type, reply_body = build_task_reply(task, transaction_id=transaction_id, error=error,
                                                         results=results)
                if raw_body is not None:
                    reply_body = raw_body
                event('lobby_reply_built', player=player.name, service=service, task=task,
                      transaction_id=transaction_id, reply_type=reply_type,
                      reply_bytes=len(reply_body), reply_hex=reply_body[:512].hex())
                response = self._send(reply_type, reply_body)
                event('lobby_reply_sent', player=player.name, service=service, task=task,
                      transaction_id=transaction_id, frame_bytes=len(response))
                if echoes:
                    from .rooms import build_room_push
                    from .matchmaking319 import build_room_push_319
                    for message in echoes:
                        if self.client_version == 220:
                            push_type, push_app = build_room_push_319(message, sender_id=player.user_id,
                                                                      sender_name=player.name,
                                                                      channel=room_channel)
                        else:
                            push_type, push_app = build_room_push(message, sender_id=player.user_id,
                                                                  sender_name=player.name, room_id=self.channel_id)
                        self._send(push_type, push_app)
                for push_type, push_app in ds_pushes:
                    self._send(push_type, push_app)
                if friend_pushes:
                    self.server.deliver(friend_pushes, event)
        except EOFError:
            event('lobby_peer_closed')
        except (ValueError, OSError) as exc:
            event('lobby_closed', reason=str(exc))
        finally:
            user_id = getattr(self, 'registered_user', None)
            if user_id is not None:
                with self.server.sessions_lock:
                    if self.server.sessions.get(user_id) is self:
                        del self.server.sessions[user_id]
                # friends see this player go offline
                self.server.deliver(friends_319(self.server).disconnected(user_id), event)

    def _matchmaking_319(self, service, task, args, player, event):
        """3.19 room session (21/1, 21/12, 21/3), server search (21/5) and server messages (6/14) -> (results,
        pushes to send after the reply). The room's host search is answered with --game-server; see
        matchmaking319.py for the flow Ember Forge's platform showed."""
        from . import matchmaking319 as mm
        from .frames import w_blob
        if service == mm.SESSION_SERVICE and task in (mm.ADVERTISE_TASK, mm.UPDATE_TASK):
            session = mm.parse_session(args, task)
            if session is not None:
                self.room_session = session
            event('room_session_%s' % ('advertised' if task == mm.ADVERTISE_TASK else 'updated'),
                  player=player.name, parsed=session is not None, **(session or {}))
            if task == mm.ADVERTISE_TASK:
                return (w_blob(secrets.token_bytes(8)),), []
            return (), []
        if service == mm.SESSION_SERVICE and task == mm.DELETE_TASK:
            self.room_session = None
            event('room_session_deleted', player=player.name)
            return (), []
        if service == mm.SESSION_SERVICE and task == mm.SEARCH_TASK:
            room = getattr(self, 'room_session', None)
            if room is None or not self.server.game_server:
                # quick play / the room browser: nothing to offer
                event('server_search_empty', player=player.name, room=room is not None)
                return (), []
            # Like Ember Forge: load the room's map on the server first, answer once it runs it (the client shows
            # the room "starting" only then, and gives up ~30 s after searching). Answered inline: Ember Forge
            # handles one request per connection at a time, so the client's next requests wait behind this
            # answer; a later out-of-order answer was ignored by the client (2026-11-17 live test).
            return self._answer_server_search(dict(room), player, event), []
        # 6/14: a message to the server found above
        try:
            target, text = mm.parse_ds_message(args)
        except (ValueError, IndexError):
            event('server_message_unreadable', player=player.name, args_hex=args[:64].hex())
            return (), []
        command = text.split(' ', 1)[0]
        event('server_message', player=player.name, command=command, target=target, text=text[:400])
        if command == 'mmbook':
            return (), [mm.build_ds_push(target, 'mmbook accepted')]
        if command == 'mmstart':
            match = getattr(self, 'match_server', None) or self.server.game_server
            start = mm.parse_mmstart(text)
            loaded = getattr(self, 'prepared', None) == (start['map'], start['gametype'])
            commands = mm.mmstart_commands(start, load_map=not loaded)
            sent = [mm.send_rcon(match, self.server.rcon_password, line) for line in commands] if match else []
            event('match_start_applied', player=player.name, host='%s:%d' % match if match else None,
                  gametype=start['gametype'], map=start['map'], timelimit=start['timelimit'],
                  scorelimit=start['scorelimit'], commands=commands, sent=sum(sent))
        return (), []

    def _to_match_server(self, args):
        """True when 6/14 args address the host id of the server handed out by the last 21/5."""
        from . import matchmaking319 as mm
        host = getattr(self, 'ds_host', None)
        if host is None:
            return False
        try:
            return mm.parse_ds_message(args)[0] == host
        except (ValueError, IndexError):
            return False

    def _answer_server_search(self, room, player, event):
        """21/5: put the room's map and mode on --game-server, then -> the search results: that server's session,
        or none when it cannot be joined."""
        from . import matchmaking319 as mm
        results = ()
        try:
            ip, port = self.server.game_server
            maps, modes = mm.names_from_playlists(PUBLISHER_ROOT_319 / 'mp_playlists_shipRetail_release.info')
            map_name = mm.name_for_crc(room['map_crc'], maps | set(mm.KNOWN_MAPS))
            mode = mm.name_for_crc(room['mode_crc'], modes | set(mm.KNOWN_MODES))
            choice = getattr(self, 'room_choice', None)
            if choice:
                # the room settings message names them; it is current when the session record is not
                map_name, mode = choice
            self.prepared = None
            if not (map_name and mode):
                # The room names no map we can resolve: with Ember Forge's playlist a fresh room advertises map
                # 0xFFFFFFFF ("any") and a mode CRC that is no gametype or script name. Start on what the server
                # already runs rather than refuse the match.
                current = mm.query_status((ip, port)) or {}
                if not map_name and current.get('mapname'):
                    map_name = current['mapname']
                if not mode and current.get('g_gametype'):
                    mode = current['g_gametype']
                if map_name and mode:
                    event('room_map_fallback', player=player.name, map=map_name, mode=mode,
                          map_crc=room['map_crc'], mode_crc=room['mode_crc'])
            if map_name and mode:
                started = time.monotonic()
                state = mm.prepare_server((ip, port), self.server.rcon_password, map_name, mode)
                event('server_prepared', player=player.name, host='%s:%d' % (ip, port), map=map_name, mode=mode,
                      state=state, seconds=round(time.monotonic() - started, 1))
                if state in ('timeout', 'failed'):
                    # the server is not on the room's map: no server rather than the wrong map (the client dies
                    # with WIN_MAPBSP_ERROR on a map it does not have)
                    raise RuntimeError('server could not load %s (%s)' % (map_name, state))
                self.prepared = (map_name, mode)
            else:
                # a map or mode we cannot name cannot be put on the server first
                raise RuntimeError('unknown room map/mode crc %d/%d' % (room['map_crc'], room['mode_crc']))
            session = match_session(ip, port, getattr(self.server, 'join_password', ''), event)
            if session is not None:
                session_id, security_key = session
                self.ds_host = int.from_bytes(secrets.token_bytes(8), 'little')
                self.match_server = (ip, port)
                results = (mm.build_session_result(ip, port, session_id, security_key, self.ds_host,
                                                   capacity=room['capacity'], map_crc=room['map_crc'],
                                                   mode_crc=room['mode_crc']),)
                event('server_search_answered', player=player.name, host='%s:%d' % (ip, port),
                      session_id=session_id.hex(), map=map_name, mode=mode)
        except Exception as exc:                # never leave the client's search unanswered
            event('server_search_failed', player=player.name, reason=repr(exc))
            results = ()
        return results

    def _send_raw(self, data):
        with self.send_lock:
            self.request.sendall(data)

    def _send(self, inner_type, application):
        """Encrypt and send one server message with this connection's next send counter -> the frame. Safe to call
        from other threads (friend pushes)."""
        from .frames import encode_server_data
        with self.send_lock:
            frame = encode_server_data(inner_type, application, self.keys, send_counter=self.send_counter)
            self.send_counter += 1
            self.request.sendall(frame)
        return frame

    def push(self, push_type, payload):
        """A Demonware server push (inner type 2: u32 push type, payload) to this connection."""
        from .frames import w_u32
        return self._send(0x02, w_u32(push_type) + payload)

    def _send_queued_startgame(self, player, event):
        """Send a StartGame room push when the room's start countdown has ended (to --game-server) or
        STARTGAME_TRIGGER exists ("ip port [password]", default 127.0.0.1 28960; the file is consumed).
        """
        password = getattr(self.server, 'join_password', '')
        if STARTGAME_TRIGGER.exists():
            target = STARTGAME_TRIGGER.read_text(encoding='utf-8').split(maxsplit=2)
            STARTGAME_TRIGGER.unlink()
            ip, port = (target[0], int(target[1])) if len(target) >= 2 else ('127.0.0.1', 28960)
            if len(target) == 3:
                password = target[2].strip()
        elif self.start_at is not None and time.monotonic() >= self.start_at:
            ip, port = self.server.game_server
        else:
            return
        self.start_at = None
        from .rooms import QA_ADDR_SLOTS, RETAIL_319_ADDR_SLOTS, build_room_push, build_startgame_record
        session = match_session(ip, port, password, event)
        if session is None:
            return
        session_id, security_key = session
        slots = RETAIL_319_ADDR_SLOTS if getattr(self, 'client_version', 210) == 220 else QA_ADDR_SLOTS
        record = build_startgame_record(ip, port, session_id, security_key, slots=slots)
        inner_type, application = build_room_push(record, sender_id=STARTGAME_SENDER_ID,
                                                  sender_name='CODOL', room_id=self.channel_id)
        frame = self._send(inner_type, application)
        self.match_server = (ip, port)
        event('room_startgame_pushed', player=player.name, host=f'{ip}:{port}',
              session_id=session_id.hex(), security_key=security_key.hex(),
              record_hex=record.hex(), frame_bytes=len(frame))


class LobbyServer(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True

    def __init__(self, *args, **kwargs):
        super().__init__(*args, **kwargs)
        self.sessions = {}                  # user id -> LobbyHandler of a connected 3.19 player
        self.sessions_lock = threading.Lock()

    def deliver(self, pushes, event=None):
        """Send (recipient id, push type, payload) pushes to the recipients that are connected."""
        for user_id, push_type, payload in pushes:
            with self.sessions_lock:
                handler = self.sessions.get(user_id)
            if handler is None:
                continue
            try:
                handler.push(push_type, payload)
                if event:
                    event('friends_push', recipient=user_id, push_type=push_type, bytes=len(payload))
            except OSError:
                pass                        # the recipient's own thread closes it


def room_chat_text(message):
    """dwRoomMessageText (typeId 2 / 44) -> (text, team) or None. After the type-check bit and the 8-bit type comes
    the text as 8-bit characters up to a 0, then two u32s and a byte that is 1 for team chat (the chat box's
    room.say2team) and 0 for all chat; read from the client's own messages, 2026-11-17."""
    from .rooms import BitReader
    try:
        reader = BitReader(message)
        reader.bits(9)
        text = bytearray()
        while len(text) < 256:
            c = reader.bits(8)
            if not c:
                break
            text.append(c)
        reader.bits(32)
        reader.bits(32)
        team = reader.bits(8) == 1
    except (ValueError, IndexError):
        return None
    text = text.decode('utf-8', 'replace').replace('"', "'").replace(';', ',').strip()
    return (text, team) if text else None


def forward_chat(server, password, name, text, team):
    """rcon clientsay to the game server the player was sent to -> True if the packet went out."""
    import socket
    if not password:
        return False
    name = name.replace('"', '')
    line = 'rcon %s clientsay "%s" %d "%s"\n' % (password, name, 1 if team else 0, text)
    try:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
            sock.sendto(b'\xff\xff\xff\xff' + line.encode('utf-8'), server)
        return True
    except OSError:
        return False


def make_lobby_server(auth, *, port=3074, event=None, game_server=('127.0.0.1', 28960), join_password='',
                      rcon_password='r1modlocal'):
    """game_server: (ip, port) a room is sent to when its host starts the match; None = only
    startgame.trigger starts one. join_password: sent with getmatchkey when the trigger names none."""
    server = LobbyServer(('127.0.0.1', port), LobbyHandler)
    server.auth = auth
    server.game_server = game_server
    server.join_password = join_password
    server.rcon_password = rcon_password
    server.event = event or (lambda *args, **kwargs: None)
    return server

