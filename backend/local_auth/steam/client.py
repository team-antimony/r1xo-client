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
from .loader import (CHAT_ROOM_ENTER_RESPONSE_SUCCESS, GAME_LOBBY_JOIN_REQUESTED_CALLBACK,
                     LOBBY_CREATED_CALLBACK, LOBBY_ENTER_CALLBACK, PERSONA_STATE_CHANGE_CALLBACK,
                     STEAM_API_CALL_COMPLETED_CALLBACK, GameLobbyJoinRequested, LobbyEnter,
                     SteamAPICallCompleted, SteamApi, SteamUnavailable, find_steam_api,
                     write_steam_appid)
from .lobby import BUILD_KEY, CHANNEL_KEY, CONNECT_KEY, LobbySession, decode
from .presence import Presence

QUEUE_DEPTH = 32
FRAME_SECONDS = 0.01
CALLBACKS_PER_FRAME = 32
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
    def __init__(self, *, mode='auto', app_id=None, sdk_dir=None, extra_dirs=(), build='',
                 channel='unknown', connect_line='', account_id=None, game_lobby=None, workdir=None,
                 api_factory=None, join_router=None, event=None,
                 startup_timeout=STARTUP_TIMEOUT, frame_seconds=FRAME_SECONDS):
        self.mode = parse_mode(mode)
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
            self.identity = {
                'steam_id': str(api.steam_id),
                'persona': api.persona,
                'account_id': str(self.account_id) if self.account_id is not None else None,
            }
            api.manual_dispatch_init()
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
            if self._presence_dirty:
                self._presence_dirty = False
                self._presence.apply(api)
            now = time.monotonic()
            if self._pending_joins:
                self._expire_pending_joins(now)
            if now >= self._friends_next:
                self._refresh_friends(api)
                self._friends_next = time.monotonic() + 10.0
            self._stop.wait(self.frame_seconds)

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
        try:
            if response != CHAT_ROOM_ENTER_RESPONSE_SUCCESS:
                self.event('steam_invite_refused', lobby=str(lobby_id), friend=str(friend_id),
                           reason='JoinLobby failed (response %d)' % response)
                return
            self._validate_and_route_join(api, lobby_id, friend_id)
        finally:
            if not self.lobby or lobby_id != self.lobby.lobby_id:
                try:
                    api.leave_lobby(lobby_id)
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
            return
        self.event('steam_invite', lobby=str(lobby_id), friend=str(friend_id),
                   target='%s:%d' % (request['host'], request['port']))
        if self.game_lobby is None:
            self.event('steam_invite_refused', reason='no lobby in this backend')
            return
        self.join_router(self.game_lobby, request, event=self.event)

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
        if api is not None:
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


def start_steam(*, mode='auto', app_id=None, sdk_dir=None, extra_dirs=(), build='', channel='unknown',
                connect_line='', account_id=None, game_lobby=None, workdir=None, event=None):
    """Construct and start the adapter; returns the service (inspectable, never blocking)."""
    service = SteamService(mode=mode, app_id=app_id, sdk_dir=sdk_dir, extra_dirs=extra_dirs, build=build,
                           channel=channel, connect_line=connect_line, account_id=account_id,
                           game_lobby=game_lobby, workdir=workdir, event=event)
    service.start()
    return service
