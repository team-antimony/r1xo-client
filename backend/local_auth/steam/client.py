"""The Steam worker: one thread, a bounded command queue, manual dispatch.

Nothing on the lobby/control/game threads calls Steam. ``start()`` spawns the
worker and returns; ``wait_ready`` (tests, tooling) observes initialization.
The worker loads ``steam_api64.dll``, calls ``SteamAPI_Init``, pumps
``SteamAPI_ManualDispatch_RunFrame`` and drains callbacks. A join intent is
validated and handed to ``control.run_join`` on its own thread.
"""
import queue
import threading
import time
from pathlib import Path

from .invites import InviteError, read_join_request, route_join
from .loader import (CHAT_ROOM_ENTER_RESPONSE_SUCCESS, CONNECTION_STATE_NAMES,
                     GAME_LOBBY_JOIN_REQUESTED_CALLBACK, LOBBY_CHAT_MSG_CALLBACK,
                     LOBBY_CREATED_CALLBACK, LOBBY_ENTER_CALLBACK,
                     NETWORKING_IDENTITY_TYPE_STEAM_ID,
                     NETWORKING_MESSAGES_SESSION_FAILED_CALLBACK,
                     NETWORKING_MESSAGES_SESSION_REQUEST_CALLBACK,
                     PERSONA_STATE_CHANGE_CALLBACK, RELAY_NETWORK_STATUS_CALLBACK,
                     STEAM_API_CALL_COMPLETED_CALLBACK, GameLobbyJoinRequested, LobbyChatMsg,
                     LobbyEnter, SteamAPICallCompleted, SteamApi,
                     SteamNetworkingMessagesSessionFailed, SteamNetworkingMessagesSessionRequest,
                     SteamRelayNetworkStatus, SteamUnavailable, decode_pop_id,
                     decode_relay_status, find_steam_api, write_steam_appid)
from .lobby import BUILD_KEY, CHANNEL_KEY, CONNECT_KEY, LobbySession, decode
from .p2p import P2PClientRelay, P2PHostRelay, decode_lobby_signal, encode_lobby_signal
from .presence import Presence

QUEUE_DEPTH = 32
FRAME_SECONDS = 0.01
CALLBACKS_PER_FRAME = 32
STATS_POLL_SECONDS = 2.0
DEFAULT_APP_ID = 42750  # Call of Duty: Modern Warfare 3 Dedicated Server; free in every Steam library
DEV_APP_ID = 480
STARTUP_TIMEOUT = 15.0
JOIN_TIMEOUT = 15.0


def parse_mode(value):
    """'auto' | 'on' | 'off' from the config/env spelling."""
    text = str(value or 'auto').strip().lower()
    if text in ('0', 'off', 'false', 'no', 'disabled'):
        return 'off'
    if text in ('1', 'on', 'true', 'yes', 'enabled'):
        return 'on'
    return 'auto'


class SteamService:
    def __init__(self, *, mode='auto', p2p_mode='auto', app_id=None, sdk_dir=None, extra_dirs=(), build='',
                 channel='unknown', connect_line='', account_id=None, game_lobby=None, workdir=None,
                 api_factory=None, join_router=None, event=None,
                 startup_timeout=STARTUP_TIMEOUT, frame_seconds=FRAME_SECONDS):
        self.mode = parse_mode(mode)
        self.p2p_mode = parse_mode(p2p_mode)
        app = '' if app_id is None else str(app_id).strip()
        self.app_id = app or str(DEFAULT_APP_ID)
        self.sdk_dir = sdk_dir
        self.extra_dirs = tuple(extra_dirs or ())
        self.build = str(build or 'unknown')
        self.channel = str(channel or 'unknown')
        self.connect_line = connect_line
        self.account_id = account_id
        self.game_lobby = game_lobby
        self.workdir = workdir
        self.api_factory = api_factory or (lambda path: SteamApi.load(path))
        self.join_router = join_router or route_join
        self.event = event or (lambda *args, **kwargs: None)
        self.startup_timeout = float(startup_timeout)
        self.frame_seconds = float(frame_seconds)

        self.state = 'off'
        self.reason = 'not started'
        self.ready = threading.Event()
        self.identity = None
        self.lobby = None
        self._api = None
        self._presence = Presence()
        self._thread = None
        self._watchdog = None
        self._stop = threading.Event()
        self._lock = threading.Lock()
        self._commands = queue.Queue(maxsize=QUEUE_DEPTH)
        self._appid_path = None
        self._appid_created = False
        self._appid_previous = None
        self._dropped = 0
        self._presence_dirty = False
        self._friends = []
        self._friends_lock = threading.Lock()
        self._friends_next = 0.0
        self._friends_error = None
        self._pending_joins = {}                # lobby_id -> (friend_id, deadline)
        self._p2p_host = None
        self._p2p_client = None
        self._p2p_lobby_id = 0
        self._joined_p2p_lobby_id = 0
        self._relay_status = None
        self._p2p_estimated_ping_ms = None
        self._p2p_peer_stats = {}
        self._p2p_client_stats = None
        self._stats_next = 0.0

    # -- public surface ----------------------------------------------------
    def start(self):
        """Spawn the worker. -> False only when the configuration is off."""
        if self.mode == 'off':
            # the launcher already wrote its one steam: line; off stays exactly like today
            self.state = 'off'
            self.reason = 'steam=0'
            self.ready.set()
            return False
        self.state = 'starting'
        self.reason = 'starting'
        self._thread = threading.Thread(target=self._run, name='steam', daemon=True)
        self._watchdog = threading.Thread(target=self._deadline, name='steam-deadline', daemon=True)
        self._thread.start()
        self._watchdog.start()
        return True

    def wait_ready(self, timeout=None):
        """Block until initialization succeeded/failed; -> state == 'ready'."""
        self.ready.wait(self.startup_timeout if timeout is None else timeout)
        return self.state == 'ready'

    def invite(self, friend_id):
        """Queue InviteUserToLobby on the worker; -> False when off/full."""
        return self._enqueue(('invite', friend_id))

    def set_connect(self, line):
        """Queue a join-line change (presence + lobby data); -> False when off/full."""
        return self._enqueue(('connect', line))

    def start_p2p_host(self, game_port, *, map_name='', gametype=''):
        """Expose a local custom-room server on 127.0.0.1:<game_port> over Steam P2P."""
        if self.p2p_mode == 'off':
            return False
        return self._enqueue(('p2p_host_start', int(game_port), str(map_name or ''), str(gametype or '')))

    def stop_p2p_host(self):
        """Tear down the Steam P2P host relay and clear lobby P2P metadata."""
        return self._enqueue(('p2p_host_stop',))

    def join_p2p_host(self, host_steam_id):
        """Open a local loopback UDP relay pointing at ``host_steam_id`` over Steam P2P."""
        if self.p2p_mode == 'off':
            return False
        return self._enqueue(('p2p_client_start', int(host_steam_id)))

    def stop_p2p_client(self):
        """Tear down the active Steam P2P client relay."""
        return self._enqueue(('p2p_client_stop',))

    def send_lobby_signal(self, kind, **fields):
        """Queue a validated JSON signaling message over Steam lobby chat."""
        raw = encode_lobby_signal(kind, **fields)
        return self._enqueue(('lobby_signal', raw))

    def friend_list(self):
        """The last Steam friend snapshot (worker-refreshed, no SDK call on this thread)."""
        with self._friends_lock:
            return [dict(row) for row in self._friends]

    def invite_friend(self, friend_id, payload=None):
        """Queue InviteUserToLobby for a Steam friend id (an mminvite blob is not needed)."""
        return self.invite(int(friend_id))

    def stop(self, timeout=5.0):
        self._stop.set()
        self._enqueue(('stop',))
        thread = self._thread
        if thread is not None and thread.is_alive():
            thread.join(timeout)
        return not (thread is not None and thread.is_alive())

    def status(self):
        with self._friends_lock:
            friend_count = len(self._friends)
        with self._lock:
            return {
                'mode': self.mode,
                'p2p_mode': self.p2p_mode,
                'state': self.state,
                'reason': self.reason,
                'app_id': self.app_id,
                'build': self.build,
                'channel': self.channel,
                'identity': dict(self.identity) if self.identity else None,
                'lobby': str(self.lobby.lobby_id) if self.lobby and self.lobby.lobby_id else None,
                'connect': self._current_connect(),
                'friends': friend_count,
                'dropped': self._dropped,
                'p2p_host': self._p2p_host is not None,
                'p2p_peers': self._p2p_host.peer_count() if self._p2p_host is not None else 0,
                'p2p_client_port': self._p2p_client.local_port if self._p2p_client is not None else None,
                'p2p_estimated_ping_ms': self._p2p_estimated_ping_ms,
                'p2p_peer_stats': dict(self._p2p_peer_stats),
                'p2p_client_stats': dict(self._p2p_client_stats) if self._p2p_client_stats else None,
                'relay_status': dict(self._relay_status) if self._relay_status else None,
            }

    def _current_connect(self):
        line = self.connect_line() if callable(self.connect_line) else self.connect_line
        return str(line or '')

    # -- worker ------------------------------------------------------------
    def _log(self, text):
        self.event('steam', message=text)

    def _fail(self, reason):
        with self._lock:
            if self.state == 'unavailable':
                return
            self.state = 'unavailable'
            self.reason = str(reason)
        self._log('steam: unavailable: %s' % reason)
        self.ready.set()

    def _deadline(self):
        if self.ready.wait(self.startup_timeout):
            return
        with self._lock:
            if self.state != 'starting':
                return
        self._fail('initialization timed out after %.0f s' % self.startup_timeout)

    def _run(self):
        api = None
        try:
            try:
                app_id = int(str(self.app_id).strip())
            except (TypeError, ValueError):
                raise SteamUnavailable('steam app id is not a number')
            path = find_steam_api(self.sdk_dir, extra_dirs=self.extra_dirs)
            if not path:
                raise SteamUnavailable('steam_api64.dll not found (set steam_sdk_dir in r1xo.ini)')
            api = self.api_factory(path)
            self._api = api
            if app_id == DEV_APP_ID:
                self._log('steam: app id 480 (Spacewar, development only)')
            elif app_id == DEFAULT_APP_ID:
                self._log('steam: app id 42750 (MW3 dedicated server base)')
            if self.workdir:
                appid_file = Path(self.workdir) / 'steam_appid.txt'
                try:
                    self._appid_previous = appid_file.read_text(encoding='ascii')
                except OSError:
                    self._appid_previous = None
                self._appid_path, self._appid_created = write_steam_appid(self.workdir, app_id)
            api.init()
            if hasattr(api, 'set_warning_message_hook'):
                api.set_warning_message_hook(self._on_sdk_warning)
            self.identity = {
                'steam_id': str(api.steam_id),
                'persona': api.persona,
                'account_id': str(self.account_id) if self.account_id is not None else None,
            }
            api.manual_dispatch_init()
            if (self.p2p_mode != 'off' and hasattr(api, 'has_p2p') and api.has_p2p()
                    and hasattr(api, 'init_relay_network_access')):
                api.init_relay_network_access()
                if hasattr(api, 'get_relay_network_status'):
                    relay_info = api.get_relay_network_status()
                    if relay_info:
                        with self._lock:
                            self._relay_status = relay_info
            self._presence.set(BUILD_KEY, self.build)
            self._presence.set(CHANNEL_KEY, self.channel)
            self._presence.set(CONNECT_KEY, self._current_connect())
            self.lobby = LobbySession(api, build=self.build, channel=self.channel,
                                      connect=self._current_connect())
            self.lobby.create()
            self._presence.apply(api)
            with self._lock:
                if self.state == 'unavailable':
                    self._shutdown(api)
                    return
                self.state = 'ready'
                self.reason = 'ready'
            self.ready.set()
            self._log('steam: %s (%s) app %d' % (api.persona or 'player', api.steam_id, app_id))
            self.event('steam_identity', steam_id=str(api.steam_id), persona=api.persona,
                       account_id=self.identity['account_id'], build=self.build, channel=self.channel)
            self._loop(api)
        except SteamUnavailable as exc:
            self._fail(exc.reason)
            self._shutdown(api)
            return
        except Exception as exc:                       # a broken SDK call must not kill the backend
            self._fail('steam error: %r' % exc)
            self._shutdown(api)
            return
        self._shutdown(api)

    def _loop(self, api):
        while not self._stop.is_set():
            self._drain_commands(api)
            try:
                api.run_frame()
            except Exception as exc:
                self._fail('manual dispatch failed: %r' % exc)
                return
            for _ in range(CALLBACKS_PER_FRAME):
                try:
                    message = api.next_callback()
                except Exception as exc:
                    self._fail('callback pump failed: %r' % exc)
                    return
                if message is None:
                    break
                self._callback(api, message[0], message[1])
                if self._stop.is_set():
                    break
            if self._p2p_host is not None:
                self._p2p_host.poll()
            if self._p2p_client is not None:
                self._p2p_client.poll()
            if self._presence_dirty:
                self._presence_dirty = False
                self._presence.apply(api)
            now = time.monotonic()
            if self._pending_joins:
                self._expire_pending_joins(now)
            if now >= self._friends_next:
                self._refresh_friends(api)
                self._friends_next = time.monotonic() + 10.0
            if (self._p2p_host is not None or self._p2p_client is not None) and now >= self._stats_next:
                self._refresh_p2p_stats()
                self._stats_next = now + STATS_POLL_SECONDS
            sleep_for = 0.001 if (self._p2p_host is not None or self._p2p_client is not None) else self.frame_seconds
            self._stop.wait(sleep_for)

    def _on_sdk_warning(self, severity, message):
        clean = ' '.join(str(message or '').split())[:300]
        if clean:
            self.event('steam_sdk_warning', severity=int(severity), message=clean)

    def _refresh_p2p_stats(self):
        host_stats = self._p2p_host.peer_stats() if self._p2p_host is not None else {}
        client_stats = self._p2p_client.connection_stats() if self._p2p_client is not None else None
        with self._lock:
            self._p2p_peer_stats = host_stats
            self._p2p_client_stats = client_stats

    def _expire_pending_joins(self, now):
        expired = [lid for lid, (_, deadline) in self._pending_joins.items() if now >= deadline]
        for lid in expired:
            friend_id, _ = self._pending_joins.pop(lid)
            self.event('steam_invite_refused', lobby=str(lid), friend=str(friend_id),
                       reason='lobby join timed out')

    def _refresh_friends(self, api):
        try:
            rows = api.friend_list()
        except Exception as exc:                  # a friend query must not stop the adapter
            if self._friends_error != repr(exc):
                self._friends_error = repr(exc)
                self.event('steam_friends_error', reason=str(exc))
            return
        self._friends_error = None
        with self._friends_lock:
            self._friends = rows

    def _callback(self, api, callback_id, payload):
        if callback_id == STEAM_API_CALL_COMPLETED_CALLBACK:
            completed = decode(SteamAPICallCompleted, payload)
            if completed is None:
                return
            getter = getattr(api, 'get_api_call_result', None)
            if getter is None:
                return
            result = getter(int(completed.m_hAsyncCall), int(completed.m_iCallback), int(completed.m_cubParam))
            if result is None:
                return
            inner_payload, failed = result
            if failed:
                if int(completed.m_iCallback) == LOBBY_CREATED_CALLBACK and self.lobby is not None:
                    self._fail('CreateLobby async call failed')
                return
            self._callback(api, int(completed.m_iCallback), inner_payload)
            return
        if callback_id == LOBBY_CREATED_CALLBACK and self.lobby is not None:
            prev_id = self.lobby.lobby_id
            if self.lobby.on_created(payload):
                if self.lobby.lobby_id != prev_id:
                    self.event('steam_lobby', lobby=str(self.lobby.lobby_id), build=self.build,
                               channel=self.channel)
                    self._presence_dirty = True
            else:
                self._fail(self.lobby.error or 'lobby creation failed')
        elif callback_id == GAME_LOBBY_JOIN_REQUESTED_CALLBACK:
            requested = decode(GameLobbyJoinRequested, payload)
            if requested is None:
                self.event('steam_invite_refused', reason='short GameLobbyJoinRequested_t')
                return
            self._join_requested(api, int(requested.m_steamIDLobby), int(requested.m_steamIDFriend))
        elif callback_id == LOBBY_ENTER_CALLBACK:
            entered = decode(LobbyEnter, payload)
            if entered is None:
                return
            self._lobby_entered(api, int(entered.m_ulSteamIDLobby), int(entered.m_EChatRoomEnterResponse))
        elif callback_id == PERSONA_STATE_CHANGE_CALLBACK:
            # Debounce friend refresh to 0.5 s instead of waiting up to 10 s for the poll interval.
            self._friends_next = min(self._friends_next, time.monotonic() + 0.5)
        elif callback_id == NETWORKING_MESSAGES_SESSION_REQUEST_CALLBACK:
            req = decode(SteamNetworkingMessagesSessionRequest, payload)
            if req is not None and req.m_identityRemote.m_eType == NETWORKING_IDENTITY_TYPE_STEAM_ID:
                self._on_p2p_session_request(api, int(req.m_identityRemote.m_steamID64))
        elif callback_id == NETWORKING_MESSAGES_SESSION_FAILED_CALLBACK:
            failed = decode(SteamNetworkingMessagesSessionFailed, payload)
            if failed is not None:
                self._on_p2p_session_failed(failed)
        elif callback_id == RELAY_NETWORK_STATUS_CALLBACK:
            relay_cb = decode(SteamRelayNetworkStatus, payload)
            if relay_cb is not None:
                info = decode_relay_status(relay_cb)
                with self._lock:
                    self._relay_status = info
                self.event('steam_relay_status', **info)
        elif callback_id == LOBBY_CHAT_MSG_CALLBACK:
            msg = decode(LobbyChatMsg, payload)
            if msg is not None and hasattr(api, 'get_lobby_chat_entry'):
                entry = api.get_lobby_chat_entry(int(msg.m_ulSteamIDLobby), int(msg.m_iChatID))
                if entry is not None:
                    sender_id, raw, _entry_type = entry
                    signal = decode_lobby_signal(raw)
                    if signal is not None:
                        self.event('steam_lobby_signal', lobby=str(int(msg.m_ulSteamIDLobby)),
                                   sender=str(sender_id), signal=signal)

    def _join_requested(self, api, lobby_id, friend_id):
        our_lobby = self.lobby.lobby_id if self.lobby else 0
        # For a remote lobby on real Steam, GetLobbyData and GetLobbyOwner require entering the lobby first.
        if (not our_lobby or lobby_id != our_lobby) and hasattr(api, 'join_lobby'):
            try:
                call = api.join_lobby(lobby_id)
            except Exception as exc:
                self.event('steam_invite_refused', lobby=str(lobby_id), friend=str(friend_id),
                           reason='JoinLobby failed: %r' % exc)
                return
            if not call:
                self.event('steam_invite_refused', lobby=str(lobby_id), friend=str(friend_id),
                           reason='JoinLobby returned no async call')
                return
            self._pending_joins[lobby_id] = (friend_id, time.monotonic() + JOIN_TIMEOUT)
            return
        self._validate_and_route_join(api, lobby_id, friend_id)

    def _lobby_entered(self, api, lobby_id, response):
        pending = self._pending_joins.pop(lobby_id, None)
        if pending is None:
            return
        friend_id, _ = pending
        keep_lobby = False
        try:
            if response != CHAT_ROOM_ENTER_RESPONSE_SUCCESS:
                self.event('steam_invite_refused', lobby=str(lobby_id), friend=str(friend_id),
                           reason='JoinLobby failed (response %d)' % response)
                return
            keep_lobby = bool(self._validate_and_route_join(api, lobby_id, friend_id))
        finally:
            if not keep_lobby and (not self.lobby or lobby_id != self.lobby.lobby_id):
                try:
                    api.leave_lobby(lobby_id)
                except Exception:
                    pass

    def _is_lobby_member(self, api, steam_id):
        if self.lobby is None or not self.lobby.lobby_id:
            return False
        try:
            return int(steam_id) in api.lobby_members(self.lobby.lobby_id)
        except Exception:
            return False

    def _on_p2p_session_request(self, api, peer_id):
        allowed = False
        if self._p2p_client is not None and peer_id == self._p2p_client.host_steam_id:
            allowed = True
        elif self._p2p_host is not None and self._p2p_host.is_allowed(peer_id):
            allowed = True
        if allowed and hasattr(api, 'accept_p2p_session'):
            api.accept_p2p_session(peer_id)
            self.event('steam_p2p_session_accepted', peer=str(peer_id))
        else:
            self.event('steam_p2p_session_refused', peer=str(peer_id))

    def _on_p2p_session_failed(self, failed):
        info = failed.m_info
        peer_id = (int(info.m_identityRemote.m_steamID64)
                   if info.m_identityRemote.m_eType == NETWORKING_IDENTITY_TYPE_STEAM_ID else 0)
        state = int(info.m_eState)
        reason = int(info.m_eEndReason)
        debug = bytes(info.m_szEndDebug).split(b'\x00', 1)[0].decode('utf-8', 'replace')
        pop_relay = decode_pop_id(info.m_idPOPRelay)
        if peer_id and self._p2p_host is not None:
            self._p2p_host.drop_peer(peer_id)
        self.event('steam_p2p_session_failed', peer=str(peer_id), state=state,
                   state_name=CONNECTION_STATE_NAMES.get(state, 'unknown'),
                   reason=reason, debug=debug, pop_relay=pop_relay)

    def _start_p2p_host(self, api, game_port, map_name, gametype):
        if self.p2p_mode == 'off':
            self.event('steam_p2p_unavailable', role='host', reason='steam_p2p=0')
            return
        if not (hasattr(api, 'has_p2p') and api.has_p2p()):
            self.event('steam_p2p_unavailable', role='host', reason='ISteamNetworkingMessages not available')
            return
        self._stop_p2p_host()
        self._p2p_host = P2PHostRelay(
            api, game_port,
            allow_peer=lambda sid: self._is_lobby_member(api, sid),
        )
        ping_loc = ''
        if hasattr(api, 'get_local_ping_location_string'):
            try:
                ping_loc = api.get_local_ping_location_string() or ''
            except Exception:
                ping_loc = ''
        if self.lobby is not None and self.lobby.lobby_id:
            self.lobby.publish_p2p_room(api.steam_id, game_port, map_name=map_name,
                                        gametype=gametype, ping_loc=ping_loc)
            self._p2p_lobby_id = self.lobby.lobby_id
        self.event('steam_p2p_host_ready', game_port=int(game_port), map=map_name,
                   gametype=gametype, has_ping_loc=bool(ping_loc))

    def _stop_p2p_host(self):
        if self._p2p_host is not None:
            self._p2p_host.close()
            self._p2p_host = None
        with self._lock:
            self._p2p_peer_stats = {}
        if self.lobby is not None and self._p2p_lobby_id:
            try:
                self.lobby.clear_p2p_room()
            except Exception:
                pass
            self._p2p_lobby_id = 0

    def _start_p2p_client(self, api, host_steam_id, *, lobby_id=0):
        if self.p2p_mode == 'off':
            self.event('steam_p2p_unavailable', role='client', reason='steam_p2p=0')
            return None
        if not (hasattr(api, 'has_p2p') and api.has_p2p()):
            self.event('steam_p2p_unavailable', role='client', reason='ISteamNetworkingMessages not available')
            return None
        self._stop_p2p_client(api)
        self._p2p_client = P2PClientRelay(api, host_steam_id)
        if lobby_id and (not self.lobby or int(lobby_id) != self.lobby.lobby_id):
            self._joined_p2p_lobby_id = int(lobby_id)
        if hasattr(api, 'accept_p2p_session'):
            api.accept_p2p_session(host_steam_id)
        self.event('steam_p2p_client_ready', host=str(int(host_steam_id)), port=self._p2p_client.local_port)
        return self._p2p_client.local_port

    def _stop_p2p_client(self, api=None):
        if self._p2p_client is not None:
            self._p2p_client.close()
            self._p2p_client = None
        joined_lobby = self._joined_p2p_lobby_id
        self._joined_p2p_lobby_id = 0
        with self._lock:
            self._p2p_client_stats = None
            self._p2p_estimated_ping_ms = None
        target_api = api or self._api
        if joined_lobby and target_api is not None and hasattr(target_api, 'leave_lobby'):
            try:
                target_api.leave_lobby(joined_lobby)
            except Exception:
                pass

    def _validate_and_route_join(self, api, lobby_id, friend_id):
        try:
            request = read_join_request(api, lobby_id, build=self.build, channel=self.channel,
                                        friend_id=friend_id,
                                        our_lobby_id=self.lobby.lobby_id if self.lobby else 0)
        except InviteError as exc:
            self.event('steam_invite_refused', lobby=str(lobby_id), friend=str(friend_id),
                       reason=str(exc))
            return False
        keep_lobby = False
        est_ping = None
        if request.get('mode') == 'p2p':
            local_port = self._start_p2p_client(api, request['host_steam_id'], lobby_id=lobby_id)
            if local_port is None:
                self.event('steam_invite_refused', lobby=str(lobby_id), friend=str(friend_id),
                           reason='Steam P2P relay unavailable')
                return False
            keep_lobby = True
            ping_loc = request.get('ping_loc') or ''
            if ping_loc and hasattr(api, 'estimate_ping_to_location_string'):
                try:
                    ping_val = int(api.estimate_ping_to_location_string(ping_loc))
                    if ping_val >= 0:
                        est_ping = ping_val
                except Exception:
                    est_ping = None
            with self._lock:
                self._p2p_estimated_ping_ms = est_ping
            request = dict(request)
            request['host'] = '127.0.0.1'
            request['port'] = local_port
        invite_fields = {
            'lobby': str(lobby_id),
            'friend': str(friend_id),
            'target': '%s:%d' % (request['host'], request['port']),
            'mode': request.get('mode', 'direct'),
        }
        if est_ping is not None:
            invite_fields['estimated_ping_ms'] = est_ping
        self.event('steam_invite', **invite_fields)
        if self.game_lobby is None:
            if keep_lobby:
                self._stop_p2p_client(api)
            self.event('steam_invite_refused', reason='no lobby in this backend')
            return False
        self.join_router(self.game_lobby, request, event=self.event)
        return keep_lobby

    def _drain_commands(self, api):
        for _ in range(QUEUE_DEPTH):
            try:
                command = self._commands.get_nowait()
            except queue.Empty:
                return
            kind = command[0]
            if kind == 'invite' and self.lobby is not None:
                try:
                    ok = self.lobby.invite(command[1])
                except SteamUnavailable as exc:
                    ok = False
                    self.event('steam_invite_sent', ok=False, reason=str(exc))
                else:
                    self.event('steam_invite_sent', ok=bool(ok), friend=str(command[1]))
            elif kind == 'connect':
                line = str(command[1] or '')
                self._presence.set(CONNECT_KEY, line)
                self._presence_dirty = True
                if self.lobby is not None:
                    self.lobby.set_connect(line)
            elif kind == 'p2p_host_start':
                self._start_p2p_host(api, command[1], command[2], command[3])
            elif kind == 'p2p_host_stop':
                self._stop_p2p_host()
            elif kind == 'p2p_client_start':
                self._start_p2p_client(api, command[1])
            elif kind == 'p2p_client_stop':
                self._stop_p2p_client(api)
            elif kind == 'lobby_signal' and self.lobby is not None and self.lobby.lobby_id:
                if hasattr(api, 'send_lobby_chat_msg'):
                    api.send_lobby_chat_msg(self.lobby.lobby_id, command[1])
            elif kind == 'stop':
                self._stop.set()
                return

    def _enqueue(self, command):
        if self.state in ('off', 'unavailable', 'stopped'):
            self._dropped += 1
            return False
        try:
            self._commands.put_nowait(command)
            return True
        except queue.Full:
            self._dropped += 1
            self.event('steam_command_dropped', kind=command[0], dropped=self._dropped)
            return False

    def _shutdown(self, api):
        self._stop_p2p_client(api)
        self._stop_p2p_host()
        if api is not None:
            if hasattr(api, 'set_warning_message_hook'):
                try:
                    api.set_warning_message_hook(None)
                except Exception:
                    pass
            try:
                self._presence.clear(api)
                if hasattr(api, 'clear_all_presence'):
                    api.clear_all_presence()
            except Exception:
                pass
            if self.lobby is not None:
                try:
                    self.lobby.leave()
                except Exception:
                    pass
            try:
                api.shutdown()
            except Exception:
                pass
        if self._appid_created and self._appid_path:
            try:
                if self._appid_previous is None:
                    Path(self._appid_path).unlink()
                else:
                    Path(self._appid_path).write_text(self._appid_previous, encoding='ascii')
            except OSError:
                pass
        with self._lock:
            if self.state != 'unavailable':
                self.state = 'stopped'
                self.reason = 'stopped'
        self.ready.set()


def start_steam(*, mode='auto', p2p_mode='auto', app_id=None, sdk_dir=None, extra_dirs=(), build='',
                channel='unknown', connect_line='', account_id=None, game_lobby=None, workdir=None, event=None):
    """Construct and start the adapter; returns the service (inspectable, never blocking)."""
    service = SteamService(mode=mode, p2p_mode=p2p_mode, app_id=app_id, sdk_dir=sdk_dir, extra_dirs=extra_dirs,
                           build=build, channel=channel, connect_line=connect_line, account_id=account_id,
                           game_lobby=game_lobby, workdir=workdir, event=event)
    service.start()
    return service
