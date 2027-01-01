"""QA protocol 210 lobby handshake."""
from dataclasses import dataclass, field
import hashlib
import hmac
import json
import os
from pathlib import Path
import struct
import time

from .rooms import (CHANNEL_SERVICE, CREATE_CHANNEL_TASK, SEND_MESSAGE_TASK, build_channel_record, schedule_start,
                    start_countdown)
from .storage import PUBLISHER_FILE_TASK, STORAGE_SERVICE, publisher_file_reply
from .dwprofiles import GET_PUBLIC_INFOS_TASK, PROFILES_SERVICE, SET_PUBLIC_INFO_TASK, DwProfileStore
from . import secure319

ROOM_CHANNEL_BASE = 69420

# Real publisher files (playlists, configs) go here; missing ones are served empty.
PUBLISHER_ROOT = Path(__file__).resolve().parent.parent / 'publisher'
# The 3.19.26.22 client's publisher files; MOTD.info is generated (motd.py) unless a real one is placed here.
PUBLISHER_ROOT_319 = PUBLISHER_ROOT / '319'
# Create this file (optionally "ip port") to push a dwRoomMessageStartGame to the client.
STARTGAME_TRIGGER = Path(__file__).resolve().parent.parent / 'startgame.trigger'
# written by the client's `devmap`: "ip port rcon_password [map mode]" of its private cheats server (see private_override)
PRIVATE_SERVER = Path(__file__).resolve().parent.parent / 'private_server.txt'
STARTGAME_SENDER_ID = 69420
# dwRoomMessageText and dwRoomSpyMessageText (3.19 sub_62B870)
ROOM_TEXT_TYPE_IDS = (2, 44)
# Same session id as the 1.1.13 lobby, so the sh1x server's default codol_securityId matches.
STARTGAME_SESSION_ID = bytes([70, 0, 0, 0, 0, 0, 0, 0])
SECURITY_KEY_FILE = Path(__file__).resolve().parent.parent / 'state' / 'securitykey.bin'
# 3.19 public profiles (classes, loadouts) kept per user, see dwprofiles.py. A fresh login can use a
# local, untracked 3.19 profile record as its class seed; R1_PROFILE_SEED overrides the path.
PUBLIC_PROFILE_SEED = Path(os.environ.get('R1_PROFILE_SEED')
                           or Path(__file__).resolve().parent.parent.parent / 'data' / '319'
                           / 'playerdata_seed.bin')
DW_PROFILES = DwProfileStore(Path(__file__).resolve().parent.parent / 'state' / 'dwprofiles',
                             seed_path=PUBLIC_PROFILE_SEED)
# 3.19 secure playerdata (rank, unlock gates) served with 8/2, see secure319.py. The files are the game
# server's own mpdata_s.<uid>, from the directory it gets as codol_profilePath; R1_SECURE_PROFILES points
# this at a server home elsewhere.
SECURE_PROFILES_DIR = Path(os.environ.get('R1_SECURE_PROFILES')
                           or Path(__file__).resolve().parent.parent / 'state' / 'profiles')
# The client's own mp/coMapList.csv and mp/unlockFlags.csv (data/319/tables, as catalog319.py reads them).
TABLES_DIR = Path(__file__).resolve().parent.parent.parent / 'data' / '319' / 'tables'
# 3.19 wallet, inventory and purchases (service 80), see store319.py; opened on first use
STORE_319_PATH = Path(__file__).resolve().parent.parent / 'state' / 'store319.sqlite'
_store_319 = None
_economy_319 = None
ECONOMY_API_URL = ''
ECONOMY_API_SECRET = ''
ECONOMY_MODE = os.environ.get('R1_ECONOMY_MODE', 'unlock_all')
SUPPLY_DROPS_ENABLED = os.environ.get('R1_SUPPLY_DROPS', '1') != '0'


def store_319():
    global _store_319
    if _store_319 is None:
        from .store319 import Store319
        _store_319 = Store319(
            STORE_319_PATH,
            persistent=True,
            infinite_currency=(ECONOMY_MODE == 'unlock_all'),
        )
    return _store_319


def economy_319():
    """Shared EconomyService over STORE_319_PATH for Demonware, spool ingestion, and HTTP API."""
    global _economy_319
    if _economy_319 is None:
        from economy import EconomyService, SqliteEconomyRepository
        from economy.tables import build_default_supply_pools
        from .store319 import DEFAULT_GRANT_TYPES, UNRESOLVABLE_ITEMS, blocked_item_ids, grant_items, marketplace_rows
        st = store_319()
        rows = marketplace_rows(st.items_csv)
        pools = build_default_supply_pools(rows, unresolvable=UNRESOLVABLE_ITEMS)
        def _sync_mpdata(user_id, prog):
            secure319.apply_progression_to_mpdata(user_id, prog, profiles_dir=SECURE_PROFILES_DIR)

        repo = SqliteEconomyRepository(STORE_319_PATH, persistent=True)
        _economy_319 = EconomyService(
            repo,
            mode=ECONOMY_MODE,
            catalog_provider=st.catalog,
            seed_items_provider=lambda: grant_items(st.items_csv, DEFAULT_GRANT_TYPES),
            blocked_items_provider=lambda: blocked_item_ids(st.items_csv),
            supply_pools=pools,
            supply_drops_enabled=SUPPLY_DROPS_ENABLED,
            on_progression_updated=_sync_mpdata,
        )
    return _economy_319


# 3.19 daily challenge selection, rerolls and supply drops (service 139 task 4), see rewards319.py
REWARDS_319_PATH = Path(__file__).resolve().parent.parent / 'state' / 'rewards319.sqlite'
_rewards_319 = None


def rewards_319():
    global _rewards_319
    if _rewards_319 is None:
        from .rewards319 import Rewards319
        _rewards_319 = Rewards319(
            REWARDS_319_PATH, persistent=True,
            economy=economy_319(),
            supply_drops_enabled=SUPPLY_DROPS_ENABLED,
        )
    return _rewards_319


def ingest_pending_match_reports(event=None):
    """Fold any spooled match_report.q.*.json written by r1xo-server into the economy & progression store."""
    try:
        from economy.spool import consume_spool
        return consume_spool(SECURE_PROFILES_DIR, economy_319(), event=event)
    except Exception as exc:
        if event:
            event('match_report_spool_error', reason=str(exc))
        return []


# 3.19 friends, presence, notices, instant messages and name lookup, see friends319.py
FRIENDS_319_PATH = Path(__file__).resolve().parent.parent / 'state' / 'friends319.sqlite'
_friends_319 = None


def friends_319(server=None):
    """The friends store; `server` (the LobbyServer) tells it who is connected."""
    global _friends_319
    if _friends_319 is None:
        from .friends319 import Friends319
        _friends_319 = Friends319(FRIENDS_319_PATH, persistent=True)
    if server is not None:
        _friends_319.is_online = lambda user_id: user_id in getattr(server, 'sessions', {})
    return _friends_319


TICK_SECONDS = 2

# The fallback a third-party 3.19 platform (Ember Forge, codol-platform.exe sub_1400010F0 through
# compat_connection_dispatch) uses for (service, task) pairs it has no handler for, observed on the wire. Pairs
# in FALLBACK_EMPTY get an empty success (u64 txn, u32 0, u8 task, u32 0), which is what build_task_reply
# already sends with no results; FALLBACK_ERROR pairs get "u64 txn, u32 1000". That platform sends nothing for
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
    """The (security id, security key) a StartGame to ip:port carries, or None when the join cannot go ahead."""
    return match_session_result(ip, port, password, event, fetch=fetch)[1]


def match_session_result(ip, port, password, event, *, fetch=None):
    """-> (state, (security id, security key) or None, reason). state: matchkey_ok, refused (wrong join password),
    unreachable (no answer), failed (the server hands out no key).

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
        kind = getattr(exc, 'kind', 'refused')
        return ('refused' if kind == 'refused' else 'failed'), None, str(exc)
    except OSError as exc:
        reply = None
        event('matchkey_unreachable', host=f'{ip}:{port}', reason=str(exc))
    if reply is not None:
        key, session_id = reply
        event('matchkey_received', host=f'{ip}:{port}')
        return 'matchkey_ok', (session_id, key), None
    if not _is_loopback(ip):
        event('startgame_no_matchkey', host=f'{ip}:{port}')
        print(f'r1-mod backend: {ip}:{port} did not answer getmatchkey (not an r1-server, or not reachable); '
              'join not started', flush=True)
        return 'unreachable', None, '%s:%d did not answer (down, firewalled, or not an r1-server)' % (ip, port)
    security_key = secrets.token_bytes(16)
    SECURITY_KEY_FILE.parent.mkdir(exist_ok=True)
    SECURITY_KEY_FILE.write_bytes(security_key)
    return 'matchkey_ok', (STARTGAME_SESSION_ID, security_key), None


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


def _reset_match_state(handler, keep_server=False):
    """Forget the previous room's match: prepared map, search host id and a pending start countdown must not
    carry into the next room; so must its server (chat was still forwarded there) unless keep_server."""
    if not keep_server:
        handler.match_server = None
        handler.ds_host = None
    handler.prepared = None
    handler.start_at = None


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
            # the control channel (control.py) sends its StartGame pushes through the newest game connection
            with self.server.sessions_lock:
                self.server.active = self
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
                    if task in (130, 203, 230):
                        ingest_pending_match_reports(event)
                    store_reply = store_319().handle(task, args, user_id=player.user_id,
                                                     transaction_id=transaction_id)
                    if store_reply is not None:
                        raw_body, note = store_reply
                        event('store_reply', player=player.name, task=task, bytes=len(raw_body), **note)
                elif service == 139 and task == 4 and self.client_version == 220:
                    from .frames import w_u32
                    from .rewards319 import PUSH_REWARD_EVENTS
                    raw_body, note = rewards_319().handle(args, user_id=player.user_id,
                                                          transaction_id=transaction_id)
                    reward_push = note.pop('_push', None)
                    if reward_push is not None:
                        ds_pushes.append((0x02, w_u32(PUSH_REWARD_EVENTS) + reward_push))
                    event('reward_events_reply', player=player.name, bytes=len(raw_body),
                          pushed=reward_push is not None, **note)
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
                    # Returning to menus (68/3 status == 1) clears a match join line from Steam presence/lobby.
                    if (service, task) == (68, 3) and note.get('status') == 1:
                        steam = getattr(self.server, 'steam', None)
                        if steam is not None:
                            steam.set_connect(getattr(self.server, 'steam_default_connect', ''))
                elif self.client_version == 220 and (service, task) in MM319_TASKS:
                    results, ds_pushes = self._matchmaking_319(service, task, args, player, event)
                elif service == 71 and task == 4:
                    results = (w_str(build_register_codoid_result(player)),)
                elif service == STORAGE_SERVICE and task == PUBLISHER_FILE_TASK:
                    # 3.19 files (configs_s.info is encrypted with the 3.19 client's key) live apart from QA's.
                    root = PUBLISHER_ROOT_319 if self.client_version == 220 else PUBLISHER_ROOT
                    generate = None
                    prefer_generated = ()
                    if self.client_version == 220:
                        from .motd import BROADCAST_NAME, MOTD_NAME, debug_broadcast, debug_motd
                        from .publisher319 import PUBLISHER_319_GENERATORS
                        generate = dict(PUBLISHER_319_GENERATORS)
                        eco = economy_319()
                        if eco.supply_drops_enabled:
                            from .publisher319 import build_market_ui_with_pools
                            doc = store_319().catalog_document()
                            generate['market_ui.info'] = lambda _eco=eco, _doc=doc: build_market_ui_with_pools(
                                tags=_doc.get('tags') if isinstance(_doc, dict) else None,
                                supply_pools=_eco.supply_pools,
                            )
                            prefer_generated = ('market_ui.info',)
                        generate[MOTD_NAME] = lambda: debug_motd(
                            player=player, client_version=self.client_version,
                            game_server=self.server.game_server or (
                                'on demand' if custom_games(self.server) else None))
                        generate[BROADCAST_NAME] = debug_broadcast
                    results, note = publisher_file_reply(
                        args, root, generate=generate, prefer_generated=prefer_generated)
                    event('publisher_file_served', player=player.name, **note)
                elif service == PROFILES_SERVICE and getattr(self, 'client_version', 210) == 220 and \
                        task in (GET_PUBLIC_INFOS_TASK, SET_PUBLIC_INFO_TASK, secure319.GET_SECURE_TASK):
                    if task == SET_PUBLIC_INFO_TASK:
                        note = DW_PROFILES.save(player.user_id, args)
                        event('profile_saved', player=player.name, **note)
                    elif task == secure319.GET_SECURE_TASK:
                        ingest_pending_match_reports(event)
                        results, note = secure319.handle(args, player.user_id,
                                                         profiles_dir=SECURE_PROFILES_DIR,
                                                         tables_dir=TABLES_DIR,
                                                         item_names=store_319().grant_item_names(),
                                                         unlock_all_flags=(ECONOMY_MODE == 'unlock_all'))
                        event('secure_profile_served', player=player.name, **note)
                    else:
                        results, note = DW_PROFILES.results(args)
                        event('profile_served', player=player.name, **note)
                elif service == CHANNEL_SERVICE and task == CREATE_CHANNEL_TASK:
                    self.channel_id += 1
                    # a new room starts with no map / mode picked: an older room's choice must not carry over
                    # (it sent a Dwarf room to Nuketown on 2026-11-17)
                    self.room_choice = None
                    _reset_match_state(self)
                    results = (build_channel_record(self.channel_id),)
                    event('room_channel_created', player=player.name, channel_id=self.channel_id)
                    # --room-autostart (a StartGame push ~3 s after the room's channel) is no longer used for 3.19:
                    # that client starts the match itself through the server search and server messages
                    # (matchmaking319.py), and an early push sent it to whatever map the server had loaded.
                    if getattr(self.server, 'room_autostart', None) is not None and self.client_version == 220:
                        event('room_autostart_ignored', player=player.name, channel_id=self.channel_id)
                elif service == CHANNEL_SERVICE and task == SEND_MESSAGE_TASK and custom_games(self.server) \
                        and not self.server.game_server:
                    # custom games on a server started for the room: the 3.19 room's own server search (21/5)
                    # starts it and the match; nothing to schedule here (the room messages are relayed below)
                    pass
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
                                # the room's own map / mode (the 21/12 session record can lag behind it).
                                # Never spawn the on-demand server here: wait until the player hits Ready (21/5).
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
                                match = getattr(self, 'match_server', None)
                                job = self._private_job(match) if match else None
                                pending = custom_record(self.server)
                                if job is None and pending and match:
                                    job = pending.get('job')
                                if job is None and match:
                                    job = getattr(self, '_custom_job', None)
                                    self._custom_job = None
                                if job:
                                    job.add('pushed', host='%s:%d' % tuple(match))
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
                                sent = forward_chat(match, rcon_password_for(self.server, match), player.name, *chat)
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
            with self.server.sessions_lock:
                if getattr(self.server, 'active', None) is self:
                    self.server.active = None
                    steam_svc = getattr(self.server, 'steam', None)
                    if steam_svc is not None and hasattr(steam_svc, 'stop_p2p_client'):
                        steam_svc.stop_p2p_client()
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
                pushes = []
                if self._private_override() or custom_record(self.server):
                    # the player's `devmap` / `map` room: answer as if Ready was pressed (the room's own start path, which
                    # searches, preloads the mode's zones and joins), so no Start press is needed
                    pushes.append(mm.build_room_push_319(mm.READY_CONSENT, sender_id=getattr(player, 'user_id', 0),
                                                         sender_name=player.name,
                                                         channel=getattr(self, 'channel_id', 0)))
                    event('room_ready_consent', player=player.name, private=True)
                return (w_blob(secrets.token_bytes(8)),), pushes
            return (), []
        if service == mm.SESSION_SERVICE and task == mm.DELETE_TASK:
            self.room_session = None
            self.room_choice = None
            # the delete arrives while the match is starting: keep match_server (in-match chat goes there)
            _reset_match_state(self, keep_server=True)
            event('room_session_deleted', player=player.name)
            return (), []
        if service == mm.SESSION_SERVICE and task == mm.SEARCH_TASK:
            room = getattr(self, 'room_session', None)
            if room is None:
                # Quick Play searches a playlist (FIND_LOBBIES_BY_PLAYLIST) before any room session
                # is advertised; the playlist id rides in the search query (0x64, seventh i32).
                search = mm.parse_search(args)
                playlist = search.get('playlist') if search else None
                if playlist:
                    room = {'capacity': 12, 'map_crc': 0xFFFFFFFF, 'mode_crc': 0xFFFFFFFF,
                            'playlist': playlist, 'channel': getattr(self, 'channel_id', 0)}
                    event('room_search_playlist', player=player.name, playlist=playlist,
                          query_type=search.get('query_type'))
            if room is None or not (self.server.game_server or custom_games(self.server)):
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
            private = self._private_override()
            rcon_password = rcon_password_for(self.server, match, private) if match else self.server.rcon_password
            start = mm.parse_mmstart(text)
            devmap = bool(private and private[0] == match and private[2])
            if devmap:
                # the devmap room's start names the room's default map: the server stays on the devmap's
                start = dict(start, map=private[2][0], gametype=private[2][1])
            custom = custom_games(self.server)
            prepared = getattr(self, 'prepared', None)
            choice = getattr(self, 'room_choice', None)
            private_server = bool(private and tuple(private[0]) == tuple(match))
            if choice and prepared and tuple(choice) != tuple(prepared) and not devmap and not private_server:
                # The room changed its map / mode after the search had already put the owned server on the
                # old one (Ready on mp_killhouse_sh, then mp_raid in the room settings). The client loads the
                # room's current map, so move the server there before its StartGame; otherwise it loads
                # mp_raid while the server loads mp_killhouse_sh (live 2026-12-04).
                map_name, mode = choice
                if mode in mm.UNSUPPORTED_MODES:
                    event('match_start_refused', player=player.name, host='%s:%d' % match if match else None,
                          gametype=mode, map=map_name)
                    return (), []
                try:
                    if custom and match and custom.owns(match):
                        room_opts = getattr(self.server, 'custom_room_options', None) or {}
                        (ip, port), rcon_password, state = custom.ensure(map_name, mode,
                                                                        cheats=bool(room_opts.get('cheats')))
                        match = (ip, port)
                    else:
                        state = mm.prepare_server(match, rcon_password, map_name, mode, map_command='map')
                    if state in ('timeout', 'failed'):
                        raise RuntimeError('the server could not load %s (%s)' % (map_name, state))
                except RuntimeError as exc:
                    event('match_start_room_choice_failed', player=player.name, map=map_name, mode=mode,
                          reason=str(exc))
                    return (), []
                prepared = self.prepared = (map_name, mode)
                start = dict(start, map=map_name, gametype=mode)  # the server now runs the room's current one
                event('match_start_followed_room_choice', player=player.name, map=map_name, mode=mode,
                      host='%s:%d' % match)
            if custom and match and custom.owns(match) and prepared:
                # the room's own server was started on the map the search answered with, which the client
                # preloaded; a room made without the menu names its default map here (mp_crash_tropical)
                start = dict(start, map=prepared[0], gametype=prepared[1])
            if start['gametype'] in mm.UNSUPPORTED_MODES:
                event('match_start_refused', player=player.name, host='%s:%d' % match if match else None,
                      gametype=start['gametype'], map=start['map'])
                return (), []
            if match and not self._owned(match, private):
                # a shared server: its map, mode and limits belong to the players already on it
                event('match_start_not_owned', player=player.name, host='%s:%d' % match,
                      gametype=start['gametype'], map=start['map'])
                return (), []
            loaded = getattr(self, 'prepared', None) == (start['map'], start['gametype'])
            commands = mm.mmstart_commands(start, load_map=not loaded)
            room_opts = dict(getattr(self.server, 'custom_room_options', None) or {})
            # Retail "AI Toggle" (CreateRoomOptionsList.BOTS_ADD_ALL, sv_post_options+0x30):
            # when On and neither Bot Count nor Bot Auto-Fill is set, fill the room with bots.
            if (start.get('options') or {}).get('bots_add_all') and not room_opts.get('bots') and not room_opts.get('botfill'):
                raw_cap = str(start.get('numbered', {}).get(3265, ''))
                cap = int(raw_cap) if raw_cap.isdigit() else 12
                room_opts['botfill'] = max(2, min(18, cap))
            # Apply R1 room options before any trailing fast_restart so init-time dvars take effect together.
            r1_cmds = room_option_commands(room_opts, gametype=start.get('gametype'))
            if commands and commands[-1] == 'fast_restart':
                commands[-1:-1] = r1_cmds
            else:
                commands.extend(r1_cmds)
            sent = [mm.send_rcon(match, rcon_password, line) for line in commands] if match else []
            event('match_start_applied', player=player.name, host='%s:%d' % match if match else None,
                  gametype=start['gametype'], map=start['map'], timelimit=start['timelimit'],
                  scorelimit=start['scorelimit'], commands=commands, sent=sum(sent))
            steam_svc = getattr(self.server, 'steam', None)
            if (steam_svc is not None and custom and match and custom.owns(match)
                    and hasattr(steam_svc, 'send_lobby_signal')):
                try:
                    steam_svc.send_lobby_signal('state', map=start['map'], mode=start['gametype'], status='in_game')
                except ValueError:
                    pass
        return (), []

    def _owned(self, server_addr, private=None):
        """True for a server this backend may move to another map or mode: the player's devmap / host server, the
        Zombies server (--zm-game-server), and --game-server unless started with --shared-game-server. A shared server
        gets no map, devmap or limit commands; a room for another map than it runs gets no server."""
        server_addr = tuple(server_addr)
        if private and tuple(private[0]) == server_addr:
            return True
        custom = custom_games(self.server)
        if custom and custom.owns(server_addr):
            return True
        zm = getattr(self.server, 'zm_game_server', None)
        if zm and tuple(zm) == server_addr:
            return True
        game = getattr(self.server, 'game_server', None)
        return bool(game and tuple(game) == server_addr and getattr(self.server, 'prepare_game_server', True))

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
            custom = custom_games(self.server)
            # with no fixed --game-server the room gets a server of its own (custom_server.py), decided below
            ip, port = self.server.game_server or custom.addr
            on_demand = not self.server.game_server
            rcon_password, map_command = self.server.rcon_password, 'map'
            private_join_password = ''
            private = self._private_override()
            if private:
                # the player's own `devmap` server: its password, and `devmap` so a map change keeps sv_cheats 1
                # (a `host` match: `map`, no cheats)
                (ip, port), rcon_password = private[0], private[1]
                map_command, private_join_password = self._private_settings((ip, port))
                on_demand = False
                event('private_server_used', player=player.name, host='%s:%d' % (ip, port))
            maps, modes = mm.names_from_playlists(PUBLISHER_ROOT_319 / 'mp_playlists_shipRetail_release.info')
            map_name = mm.name_for_crc(room['map_crc'], maps | set(mm.KNOWN_MAPS))
            mode = mm.name_for_crc(room['mode_crc'], modes | set(mm.KNOWN_MODES) | set(mm.UNSUPPORTED_MODES))
            choice = getattr(self, 'room_choice', None)
            from .control import consume_custom_record
            pending = None if private else consume_custom_record(self.server)
            self._custom_job = pending.get('job') if pending else None
            if pending:
                # the console's `map <map> [mode]`: its room names its default map and no mode
                choice = pending['choice']
            if private and private[2]:
                choice = private[2]
            if choice:
                # the room settings message names them; it is current when the session record is not
                map_name, mode = choice
            if not (map_name and mode) and room.get('playlist'):
                # A PvE room (Zombie Siege) advertises map "any" and a mode crc no name matches, but names its
                # playlist: Factory - Normal is 244, which plays zm_factory_sh / zm. Taken before the "whatever
                # the server runs" fallback below, which sent a Zombie Siege room to the multiplayer server
                # (live 2026-11-18). The same holds for a PvP room on a local-AI playlist (map "any", unknown
                # mode crc): the playlist names its own script gametype, so resolve it for every mode a server
                # can run; unsupported modes are refused further down as before.
                picked = mm.playlist_choice(PUBLISHER_ROOT_319 / 'mp_playlists_shipRetail_release.info',
                                            room['playlist'])
                if picked and picked[1] in mm.KNOWN_MODES:
                    map_name, mode = picked
                    event('room_playlist_resolved', player=player.name, playlist=room['playlist'],
                          map=map_name, mode=mode)
            self.prepared = None
            if not (map_name and mode) and not on_demand:
                # The room names no map we can resolve: with Ember Forge's playlist a fresh room advertises map
                # 0xFFFFFFFF ("any") and a mode CRC that is no gametype or script name. Start on what the server
                # already runs rather than refuse the match. (A server started for the room has nothing to fall
                # back on: no server rather than a guessed map, which the client would not load.)
                current = mm.query_status((ip, port)) or {}
                if not map_name and current.get('mapname'):
                    map_name = current['mapname']
                if not mode and current.get('g_gametype'):
                    mode = current['g_gametype']
                if map_name and mode:
                    event('room_map_fallback', player=player.name, map=map_name, mode=mode,
                          map_crc=room['map_crc'], mode_crc=room['mode_crc'])
            if mode in mm.UNSUPPORTED_MODES:
                # no server runs it: answering with one would end the join in error 181 (see UNSUPPORTED_MODES).
                # After the fallback above: a mode taken from what 28962 happens to run counts too
                event('room_mode_unsupported', player=player.name, map=map_name, mode=mode)
                raise RuntimeError('no server runs gametype %s' % mode)
            zm_server = getattr(self.server, 'zm_game_server', None)
            zombies = bool(map_name and mode and (mode == 'zm' or map_name.startswith('zm_')))
            if zm_server and zombies:
                # Zombies goes to its own codoMP_319 (--zm-game-server: zm zones, per-map 3.19 tables), so the
                # multiplayer server keeps its map and match
                ip, port = zm_server
                on_demand = False
                # That server runs the map it was started with: an rcon `map` to another zm map wedges
                # codoMP_319 (measured 2026-12-03), so never send one for a mismatch. A "Random Map" Zombie
                # Siege room (map_crc 0xFFFFFFFF) plays what the server already runs; a room that named a
                # different map gets no server instead of a map change that would hang it.
                current = mm.query_status((ip, port)) or {}
                server_map = current.get('mapname')
                if not server_map:
                    event('zm_server_unreachable', player=player.name, host='%s:%d' % (ip, port))
                    raise RuntimeError('the ZM server %s:%d is not answering' % (ip, port))
                if room.get('map_crc') == 0xFFFFFFFF:
                    if server_map != map_name:
                        event('zm_server_map_used', player=player.name, room_map=map_name, map=server_map)
                    map_name, mode = server_map, current.get('g_gametype') or mode
                elif server_map != map_name:
                    event('zm_server_map_mismatch', player=player.name, host='%s:%d' % (ip, port),
                          room_map=map_name, map=server_map)
                    raise RuntimeError('the ZM server runs %s, the room picked %s' % (server_map, map_name))
            # Note: when no fixed game_zm_server is configured, on_demand custom.ensure() cold-starts the
            # exact zm_* / za_* map & mode chosen in the menu (the server auto-selects its zone category).
            owned = self._owned((ip, port), private)
            if on_demand and map_name and mode:
                # the room's own server: started (or reused) with the room's map and mode
                started = time.monotonic()
                room_opts = getattr(self.server, 'custom_room_options', None) or {}
                try:
                    (ip, port), rcon_password, state = custom.ensure(map_name, mode, cheats=bool(room_opts.get('cheats')))
                except RuntimeError as exc:
                    event('server_prepared', player=player.name, host='%s:%d' % custom.addr, map=map_name, mode=mode,
                          state='failed', reason=str(exc), seconds=round(time.monotonic() - started, 1))
                    raise
                event('server_prepared', player=player.name, host='%s:%d' % (ip, port), map=map_name, mode=mode,
                      state=state, on_demand=True, seconds=round(time.monotonic() - started, 1))
                self.prepared = (map_name, mode)
                if pending and pending.get('job'):
                    pending['job'].add('prepared', map=map_name, mode=mode, host='%s:%d' % (ip, port))
            elif map_name and mode and not owned:
                # A shared server: no map change. The room's own start loads the ROOM's map on the client (the
                # session record's map does not change that: live 2026-11-26, mp_afghan room -> 28962 on mp_raid ->
                # WIN_MAPBSP_ERROR), so a room for another map than the server runs gets no server at all.
                current = mm.query_status((ip, port)) or {}
                if not (current.get('mapname') and current.get('g_gametype')):
                    raise RuntimeError('shared server %s:%d did not answer getstatus' % (ip, port))
                if current['mapname'] != map_name:
                    event('room_map_differs_shared_server', player=player.name, host='%s:%d' % (ip, port),
                          room_map=map_name, room_mode=mode, map=current['mapname'], mode=current['g_gametype'])
                    raise RuntimeError('shared server %s:%d runs %s, the room picked %s' % (
                        ip, port, current['mapname'], map_name))
                self.prepared = (map_name, mode)
            elif map_name and mode:
                started = time.monotonic()
                state = mm.prepare_server((ip, port), rcon_password, map_name, mode, map_command=map_command)
                event('server_prepared', player=player.name, host='%s:%d' % (ip, port), map=map_name, mode=mode,
                      state=state, seconds=round(time.monotonic() - started, 1))
                job = self._private_job((ip, port)) if private else None
                if state in ('timeout', 'failed'):
                    # the server is not on the room's map: no server rather than the wrong map (the client dies
                    # with WIN_MAPBSP_ERROR on a map it does not have)
                    if job:
                        job.add('failed', reason='the private server could not load %s (%s)' % (map_name, state))
                    raise RuntimeError('server could not load %s (%s)' % (map_name, state))
                self.prepared = (map_name, mode)
                if job is None and pending:
                    job = pending.get('job')
                if job:
                    job.add('prepared', map=map_name, mode=mode)
            else:
                # a map or mode we cannot name cannot be put on the server first
                raise RuntimeError('unknown room map/mode crc %d/%d' % (room['map_crc'], room['mode_crc']))
            join_password = getattr(self.server, 'join_password', '')
            if private and (ip, port) == tuple(private[0]) and private_join_password:
                join_password = private_join_password
            session = match_session(ip, port, join_password, event)
            if session is not None:
                session_id, security_key = session
                self.ds_host = int.from_bytes(secrets.token_bytes(8), 'little')
                self.match_server = (ip, port)
                result_map_crc, result_mode_crc = room['map_crc'], room['mode_crc']
                if map_name and result_map_crc == 0xFFFFFFFF:
                    result_map_crc = mm.name_crc(map_name)
                if mode and result_mode_crc == 0xFFFFFFFF:
                    result_mode_crc = mm.name_crc(mode)
                results = (mm.build_session_result(ip, port, session_id, security_key, self.ds_host,
                                                   capacity=room['capacity'], map_crc=result_map_crc,
                                                   mode_crc=result_mode_crc),)
                event('server_search_answered', player=player.name, host='%s:%d' % (ip, port),
                      session_id=session_id.hex(), map=map_name, mode=mode)
        except Exception as exc:                # never leave the client's search unanswered
            event('server_search_failed', player=player.name, reason=repr(exc))
            results = ()
            pending = custom_record(self.server)
            job = pending.get('job') if pending else getattr(self, '_custom_job', None)
            self._custom_job = None
            if job:
                job.add('failed', reason=str(exc))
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

    def _private_override(self):
        """The devmap private server rooms start on -> ((ip, port), rcon password, (map, mode) or None), or None.
        Set by the control channel's host_private (control.py); private_server.txt is the older clients' way and is
        honoured only when it is newer than the last explicit join, which no longer deletes it."""
        from . import matchmaking319 as mm
        server = self.server
        lock = getattr(server, 'private_lock', None)
        if lock is not None:
            with lock:
                record = server.private_record
                inactive_since = server.private_inactive_since
            if record and record['active']:
                if mm.query_status(record['server'], 1.0):
                    return record['server'], record['password'], record['choice']
                return None
        else:
            inactive_since = 0
        try:
            if PRIVATE_SERVER.stat().st_mtime <= inactive_since:
                return None
        except OSError:
            return None
        return mm.private_override(PRIVATE_SERVER)

    def _private_settings(self, server_addr):
        """(map command, join password) for the private server at server_addr: devmap and no password for a devmap
        (or private_server.txt), map and the server's r1_joinPassword for a `host` match."""
        lock = getattr(self.server, 'private_lock', None)
        if lock is not None:
            with lock:
                record = self.server.private_record
            if record and record['active'] and tuple(record['server']) == tuple(server_addr):
                return ('devmap' if record.get('cheats', True) else 'map'), record.get('join_password', '')
        return 'devmap', ''

    def _private_job(self, server_addr):
        """The host_private job of the active private record when it is for server_addr, else None."""
        lock = getattr(self.server, 'private_lock', None)
        if lock is None:
            return None
        with lock:
            record = self.server.private_record
        if record and record['active'] and tuple(record['server']) == tuple(server_addr):
            return record.get('job')
        return None

    def push_startgame(self, ip, port, session, event, job=None):
        """Send a StartGame room push for ip:port with the session from match_session_result. Thread safe."""
        from .rooms import QA_ADDR_SLOTS, RETAIL_319_ADDR_SLOTS, build_room_push, build_startgame_record
        session_id, security_key = session
        player = getattr(self, 'player_name', None)
        slots = RETAIL_319_ADDR_SLOTS if getattr(self, 'client_version', 210) == 220 else QA_ADDR_SLOTS
        record = build_startgame_record(ip, port, session_id, security_key, slots=slots)
        inner_type, application = build_room_push(record, sender_id=STARTGAME_SENDER_ID,
                                                  sender_name='CODOL', room_id=self.channel_id)
        frame = self._send(inner_type, application)
        self.match_server = (ip, port)
        steam = getattr(self.server, 'steam', None)
        if steam is not None and ip and str(ip).lower() not in ('127.0.0.1', '::1', 'localhost'):
            steam.set_connect('connect %s:%d' % (ip, int(port)))
        event('room_startgame_pushed', player=player, host=f'{ip}:{port}', job=job.id if job else None,
              session_id=session_id.hex(), security_key=security_key.hex(),
              record_hex=record.hex(), frame_bytes=len(frame))

    def _send_queued_startgame(self, player, event):
        """Send a StartGame room push when the room's start countdown has ended (to --game-server) or
        STARTGAME_TRIGGER exists ("ip port [password]", default 127.0.0.1 28960; the file is consumed). The trigger is
        the fallback of clients that cannot reach the control channel (control.py).
        """
        password = getattr(self.server, 'join_password', '')
        self.player_name = player.name
        if STARTGAME_TRIGGER.exists():
            try:
                stale = time.time() - STARTGAME_TRIGGER.stat().st_mtime > 60
            except OSError:
                stale = True
            target = STARTGAME_TRIGGER.read_text(encoding='utf-8').split(maxsplit=2)
            STARTGAME_TRIGGER.unlink()
            # an explicit target is not the devmap server: its override must not steer this room too (the file
            # stays; it counts again once devmap rewrites it)
            from .control import deactivate_private
            deactivate_private(self.server)
            if stale:
                event('startgame_trigger_stale', player=player.name)
                return
            event('startgame_trigger_used', player=player.name)
            ip, port = (target[0], int(target[1])) if len(target) >= 2 else ('127.0.0.1', 28960)
            if len(target) == 3:
                password = target[2].strip()
        elif self.start_at is not None and time.monotonic() >= self.start_at:
            ip, port = self.server.game_server
        else:
            return
        self.start_at = None
        session = match_session(ip, port, password, event)
        if session is None:
            return
        self.push_startgame(ip, port, session, event)


class LobbyServer(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True

    def __init__(self, *args, **kwargs):
        super().__init__(*args, **kwargs)
        self.sessions = {}                  # user id -> LobbyHandler of a connected 3.19 player
        self.sessions_lock = threading.Lock()
        self.active = None                  # newest authenticated game connection (control channel pushes)
        self.custom_games = None            # custom_server.CustomGameServers with --game-server auto
        self.control = None                 # control.ControlServer, when one runs
        self.steam = None                   # steam.SteamService, when enabled
        self.steam_default_connect = ''
        # devmap private server (control.py host_private): rooms start there while active; an explicit join only
        # makes it inactive (private_inactive_since also outranks an older private_server.txt)
        self.private_lock = threading.Lock()
        self.private_record = None
        self.private_inactive_since = 0.0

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


def custom_record(server):
    """The console's pending `map <map> [mode]` ({'choice', 'job'}, control.py custom_game) or None."""
    from .control import custom_record as record
    return record(server)


def custom_games(server):
    """The on-demand custom game server manager (custom_server.py, --game-server auto) of a lobby server, or None."""
    return getattr(server, 'custom_games', None)


_PVE_NO_MP_BOTS_MODES = frozenset(('coop', 'survival', 'zm', 'zarena', 'zhunt'))


def room_option_commands(opts, gametype=None):
    """Server commands for the custom room menu's Advanced Options.

    Shared by the StartGame path (mmstart) and by live updates to an already
    running owned private / custom server, so both see the same settings.
    """
    commands = []
    if not opts:
        return commands
    is_pve = bool(gametype and str(gametype).lower() in _PVE_NO_MP_BOTS_MODES)
    if 'cheats' in opts:
        commands.append('set sv_cheats %d' % (1 if opts['cheats'] else 0))
    if is_pve:
        commands.append('set scr_codol_bots 0')
        commands.append('set scr_codol_botfill 0')
    else:
        if 'bots' in opts:
            commands.append('set scr_codol_bots %d' % int(opts['bots']))
        if 'botfill' in opts:
            commands.append('set scr_codol_botfill %d' % int(opts['botfill']))
        if opts.get('bot_difficulty') in ('recruit', 'regular', 'hardened', 'veteran'):
            commands.append('set sv_botDifficulty %s' % opts['bot_difficulty'])
    if 'legacy' in opts:
        # one room switch, four server dvars (the admin-facing switch names)
        legacy = 1 if opts['legacy'] else 0
        for dvar in ('bg_legacyTimings', 'bg_legacyAnims', 'bg_legacyDoubleTap', 'bg_weaponSwapStyle'):
            commands.append('set %s %d' % (dvar, legacy))
    return commands


def rcon_password_for(server, server_addr, private=None):
    """The rcon password of server_addr: the custom game server's own, the devmap / host server's, or --game-server's."""
    custom = custom_games(server)
    if custom and server_addr is not None and custom.owns(server_addr):
        return custom.password
    if private and server_addr is not None and tuple(private[0]) == tuple(server_addr):
        return private[1]
    return server.rcon_password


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


def load_room_options(path):
    """The Advanced Options saved beside the profile database, or {} (unknown keys dropped)."""
    if not path:
        return {}
    try:
        raw = json.loads(Path(path).read_text('utf-8'))
    except (OSError, ValueError):
        return {}
    if not isinstance(raw, dict):
        return {}
    try:
        opts = {}
        for key in ('cheats', 'legacy'):
            if key in raw:
                opts[key] = 1 if int(raw[key]) else 0
        if 'bots' in raw:
            opts['bots'] = max(0, min(17, int(raw['bots'])))
        if 'botfill' in raw:
            opts['botfill'] = max(0, min(18, int(raw['botfill'])))
        if raw.get('bot_difficulty') in ('recruit', 'regular', 'hardened', 'veteran'):
            opts['bot_difficulty'] = raw['bot_difficulty']
        return opts
    except (TypeError, ValueError):
        return {}


def save_room_options(path, opts):
    """Persist the Advanced Options so a backend restart keeps the room's server settings."""
    if not path or not opts:
        return
    try:
        p = Path(path)
        p.parent.mkdir(parents=True, exist_ok=True)
        tmp = p.with_suffix(p.suffix + '.tmp')
        tmp.write_text(json.dumps(opts, sort_keys=True), 'utf-8')
        tmp.replace(p)
    except OSError:
        pass


def make_lobby_server(auth, *, port=3074, event=None, game_server=('127.0.0.1', 28960), join_password='',
                      rcon_password='r1modlocal', options_path=None):
    """game_server: (ip, port) a room is sent to when its host starts the match; None = only
    startgame.trigger starts one. join_password: sent with getmatchkey when the trigger names none."""
    server = LobbyServer(('127.0.0.1', port), LobbyHandler)
    server.auth = auth
    server.game_server = game_server
    server.join_password = join_password
    server.rcon_password = rcon_password
    server.event = event or (lambda *args, **kwargs: None)
    server.room_options_path = options_path
    server.custom_room_options = load_room_options(options_path)
    return server

