"""Steamworks C flat API loader and the small ABI subset r1xo uses.

The backend's Python is 64-bit, so this loads the SDK's ``steam_api64.dll`` with
``ctypes.WinDLL`` and calls the versioned flat exports (``SteamAPI_ISteamUser_*``
and friends). It never loads the game's 32-bit ``steam_api.dll``.

Every typedef here mirrors ``steam_api_flat.h`` from the official SDK. The
callback ids are the SDK's ``k_iCallback`` constants and do not change between
releases; ``validate_sdk_json`` can compare the resolved export names against a
user-supplied ``steam_api.json`` without shipping any Valve file.
"""
import ctypes
import json
import os
import struct
from pathlib import Path

DLL_NAME = 'steam_api64.dll'
PE_MACHINE_I386 = 0x14C
PE_MACHINE_AMD64 = 0x8664

# k_iCallback values (steam_api_flat.h / steamclient public headers).
LOBBY_ENTER_CALLBACK = 504
LOBBY_DATA_UPDATE_CALLBACK = 505
LOBBY_CREATED_CALLBACK = 513
GAME_LOBBY_JOIN_REQUESTED_CALLBACK = 333
PERSONA_STATE_CHANGE_CALLBACK = 304
STEAM_API_CALL_COMPLETED_CALLBACK = 703

# EFriendFlags / EPersonaState
FRIEND_FLAG_IMMEDIATE = 4
PERSONA_STATE_OFFLINE = 0

# ELobbyType
LOBBY_TYPE_FRIENDS_ONLY = 1
# EResult / EChatRoomEnterResponse
RESULT_OK = 1
CHAT_ROOM_ENTER_RESPONSE_SUCCESS = 1

MAX_LOBBY_DATA = 1024


class SteamUnavailable(Exception):
    """The adapter cannot start; ``reason`` is safe to log (no secrets)."""

    def __init__(self, reason):
        super().__init__(reason)
        self.reason = str(reason)


class CallbackMsg(ctypes.Structure):
    """CallbackMsg_t: HSteamUser, int, uint8*, int."""
    _fields_ = [
        ('m_hSteamUser', ctypes.c_int32),
        ('m_iCallback', ctypes.c_int32),
        ('m_pubParam', ctypes.POINTER(ctypes.c_ubyte)),
        ('m_cubParam', ctypes.c_int32),
    ]


class LobbyCreated(ctypes.Structure):
    """LobbyCreated_t: EResult, CSteamID."""
    _fields_ = [
        ('m_eResult', ctypes.c_int32),
        ('m_ulSteamIDLobby', ctypes.c_uint64),
    ]


class GameLobbyJoinRequested(ctypes.Structure):
    """GameLobbyJoinRequested_t: CSteamID lobby, CSteamID friend."""
    _fields_ = [
        ('m_steamIDLobby', ctypes.c_uint64),
        ('m_steamIDFriend', ctypes.c_uint64),
    ]


class LobbyDataUpdate(ctypes.Structure):
    """LobbyDataUpdate_t: CSteamID lobby, CSteamID member, bool."""
    _fields_ = [
        ('m_ulSteamIDLobby', ctypes.c_uint64),
        ('m_ulSteamIDMember', ctypes.c_uint64),
        ('m_bSuccess', ctypes.c_uint8),
    ]


class LobbyEnter(ctypes.Structure):
    """LobbyEnter_t: CSteamID lobby, uint32 permissions, bool locked, uint32 response."""
    _fields_ = [
        ('m_ulSteamIDLobby', ctypes.c_uint64),
        ('m_rgfChatPermissions', ctypes.c_uint32),
        ('m_bLocked', ctypes.c_uint8),
        ('m_EChatRoomEnterResponse', ctypes.c_uint32),
    ]


class SteamAPICallCompleted(ctypes.Structure):
    """SteamAPICallCompleted_t: SteamAPICall_t, int callback id, uint32 param size."""
    _fields_ = [
        ('m_hAsyncCall', ctypes.c_uint64),
        ('m_iCallback', ctypes.c_int32),
        ('m_cubParam', ctypes.c_uint32),
    ]


def pe_machine(path):
    """The PE COFF machine of ``path`` (0x8664 x64, 0x14C x86), or None."""
    try:
        with open(path, 'rb') as stream:
            head = stream.read(64)
            if len(head) < 64 or head[:2] != b'MZ':
                return None
            offset = struct.unpack_from('<I', head, 0x3C)[0]
            stream.seek(offset)
            coff = stream.read(6)
    except OSError:
        return None
    if len(coff) < 6 or coff[:4] != b'PE\0\0':
        return None
    return struct.unpack_from('<H', coff, 4)[0]


def find_steam_api(sdk_dir=None, extra_dirs=(), environ=None):
    """Locate ``steam_api64.dll``; the first existing candidate is returned.

    ``sdk_dir`` may be a directory or the DLL itself. ``extra_dirs`` is searched
    after the environment's ``STEAM_SDK_DIR``. Nothing is guessed from a running
    Steam client and nothing is copied.
    """
    environ = os.environ if environ is None else environ
    candidates = []
    for entry in (sdk_dir, environ.get('STEAM_SDK_DIR')):
        if not entry:
            continue
        path = Path(entry)
        candidates.append(path if path.suffix.lower() == '.dll' else path / DLL_NAME)
    for entry in extra_dirs:
        if entry:
            path = Path(entry)
            candidates.append(path if path.suffix.lower() == '.dll' else path / DLL_NAME)
    for candidate in candidates:
        try:
            if candidate.is_file():
                return str(candidate)
        except OSError:
            continue
    return None


def load_library(path):
    """Load the x64 Steamworks DLL after checking its PE machine."""
    machine = pe_machine(path)
    if machine is None:
        raise SteamUnavailable('not a PE file: %s' % path)
    if machine != PE_MACHINE_AMD64:
        raise SteamUnavailable('%s is a %s-bit DLL, not x86-64'
                               % (Path(path).name, '32' if machine == PE_MACHINE_I386 else 'unknown'))
    try:
        return ctypes.WinDLL(str(path))
    except OSError as exc:
        raise SteamUnavailable('cannot load %s: %s' % (Path(path).name, exc))


def _bind(library, name, restype, argtypes):
    try:
        function = getattr(library, name)
    except AttributeError:
        raise SteamUnavailable('missing export %s' % name)
    function.restype = restype
    function.argtypes = argtypes
    return function


def _bind_first(library, names, restype):
    for name in names:
        try:
            return _bind(library, name, restype, [])
        except SteamUnavailable:
            continue
    raise SteamUnavailable('missing export %s' % names[0])


class SteamApi:
    """A thin, typed wrapper around the flat exports of one loaded library."""

    USER_ACCESSORS = ('SteamAPI_SteamUser_v023', 'SteamAPI_SteamUser_v022', 'SteamAPI_SteamUser_v021')
    FRIENDS_ACCESSORS = ('SteamAPI_SteamFriends_v018', 'SteamAPI_SteamFriends_v017',
                         'SteamAPI_SteamFriends_v016')
    MATCHMAKING_ACCESSORS = ('SteamAPI_SteamMatchmaking_v009', 'SteamAPI_SteamMatchmaking_v008')

    def __init__(self, library):
        self.library = library
        self.steam_id = 0
        self.persona = ''
        self._user = None
        self._friends = None
        self._matchmaking = None
        self._bind_exports()

    @classmethod
    def load(cls, path):
        return cls(load_library(path))

    def _bind_exports(self):
        lib = self.library
        self._init = _bind(lib, 'SteamAPI_Init', ctypes.c_bool, [])
        self._shutdown = _bind(lib, 'SteamAPI_Shutdown', None, [])
        self._get_pipe = _bind(lib, 'SteamAPI_GetHSteamPipe', ctypes.c_int32, [])
        self._dispatch_init = _bind(lib, 'SteamAPI_ManualDispatch_Init', None, [])
        self._run_frame = _bind(lib, 'SteamAPI_ManualDispatch_RunFrame', None, [ctypes.c_int32])
        self._next_callback = _bind(lib, 'SteamAPI_ManualDispatch_GetNextCallback', ctypes.c_bool,
                                    [ctypes.c_int32, ctypes.POINTER(CallbackMsg)])
        self._free_callback = _bind(lib, 'SteamAPI_ManualDispatch_FreeLastCallback', None, [ctypes.c_int32])
        self._get_api_call_result = _bind(
            lib, 'SteamAPI_ManualDispatch_GetAPICallResult', ctypes.c_bool,
            [ctypes.c_int32, ctypes.c_uint64, ctypes.c_void_p, ctypes.c_int32, ctypes.c_int32,
             ctypes.POINTER(ctypes.c_bool)])
        self._user_accessor = _bind_first(lib, self.USER_ACCESSORS, ctypes.c_void_p)
        self._friends_accessor = _bind_first(lib, self.FRIENDS_ACCESSORS, ctypes.c_void_p)
        self._matchmaking_accessor = _bind_first(lib, self.MATCHMAKING_ACCESSORS, ctypes.c_void_p)
        self._get_steam_id = _bind(lib, 'SteamAPI_ISteamUser_GetSteamID', ctypes.c_uint64,
                                   [ctypes.c_void_p])
        self._get_persona_name = _bind(lib, 'SteamAPI_ISteamFriends_GetPersonaName',
                                       ctypes.c_char_p, [ctypes.c_void_p])
        self._get_friend_count = _bind(lib, 'SteamAPI_ISteamFriends_GetFriendCount', ctypes.c_int32,
                                       [ctypes.c_void_p, ctypes.c_int32])
        self._get_friend_by_index = _bind(lib, 'SteamAPI_ISteamFriends_GetFriendByIndex',
                                          ctypes.c_uint64, [ctypes.c_void_p, ctypes.c_int32, ctypes.c_int32])
        self._get_friend_persona_name = _bind(lib, 'SteamAPI_ISteamFriends_GetFriendPersonaName',
                                              ctypes.c_char_p, [ctypes.c_void_p, ctypes.c_uint64])
        self._get_friend_persona_state = _bind(lib, 'SteamAPI_ISteamFriends_GetFriendPersonaState',
                                               ctypes.c_int32, [ctypes.c_void_p, ctypes.c_uint64])
        self._set_presence = _bind(lib, 'SteamAPI_ISteamFriends_SetRichPresence', ctypes.c_bool,
                                   [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_char_p])
        self._clear_presence = _bind(lib, 'SteamAPI_ISteamFriends_ClearRichPresence', None,
                                     [ctypes.c_void_p])
        self._create_lobby = _bind(lib, 'SteamAPI_ISteamMatchmaking_CreateLobby', ctypes.c_uint64,
                                   [ctypes.c_void_p, ctypes.c_int32, ctypes.c_int32])
        self._join_lobby = _bind(lib, 'SteamAPI_ISteamMatchmaking_JoinLobby', ctypes.c_uint64,
                                 [ctypes.c_void_p, ctypes.c_uint64])
        self._request_lobby_data = _bind(lib, 'SteamAPI_ISteamMatchmaking_RequestLobbyData', ctypes.c_bool,
                                         [ctypes.c_void_p, ctypes.c_uint64])
        self._leave_lobby = _bind(lib, 'SteamAPI_ISteamMatchmaking_LeaveLobby', None,
                                  [ctypes.c_void_p, ctypes.c_uint64])
        self._set_lobby_data = _bind(lib, 'SteamAPI_ISteamMatchmaking_SetLobbyData', ctypes.c_bool,
                                     [ctypes.c_void_p, ctypes.c_uint64, ctypes.c_char_p, ctypes.c_char_p])
        self._get_lobby_data = _bind(lib, 'SteamAPI_ISteamMatchmaking_GetLobbyData',
                                     ctypes.c_char_p, [ctypes.c_void_p, ctypes.c_uint64, ctypes.c_char_p])
        self._invite_user = _bind(lib, 'SteamAPI_ISteamMatchmaking_InviteUserToLobby', ctypes.c_bool,
                                  [ctypes.c_void_p, ctypes.c_uint64, ctypes.c_uint64])
        self._lobby_owner = _bind(lib, 'SteamAPI_ISteamMatchmaking_GetLobbyOwner', ctypes.c_uint64,
                                  [ctypes.c_void_p, ctypes.c_uint64])
        self._lobby_members = _bind(lib, 'SteamAPI_ISteamMatchmaking_GetNumLobbyMembers',
                                    ctypes.c_int32, [ctypes.c_void_p, ctypes.c_uint64])
        self._lobby_member = _bind(lib, 'SteamAPI_ISteamMatchmaking_GetLobbyMemberByIndex',
                                   ctypes.c_uint64, [ctypes.c_void_p, ctypes.c_uint64, ctypes.c_int32])

    # -- accessors ---------------------------------------------------------
    def steam_user(self):
        if self._user is None:
            self._user = self._user_accessor()
        return self._user

    def steam_friends(self):
        if self._friends is None:
            self._friends = self._friends_accessor()
        return self._friends

    def steam_matchmaking(self):
        if self._matchmaking is None:
            self._matchmaking = self._matchmaking_accessor()
        return self._matchmaking

    # -- lifecycle ---------------------------------------------------------
    def init(self):
        if not self._init():
            raise SteamUnavailable('SteamAPI_Init returned false (Steam is not running under this '
                                   'account, or the app id is not licensed)')
        self.steam_id = int(self._get_steam_id(self.steam_user()))
        name = self._get_persona_name(self.steam_friends())
        self.persona = name.decode('utf-8', 'replace') if name else ''
        return self

    def shutdown(self):
        self._shutdown()

    def pipe(self):
        return self._get_pipe()

    def manual_dispatch_init(self):
        self._dispatch_init()

    def run_frame(self):
        self._run_frame(self.pipe())

    def next_callback(self):
        """-> (callback id, bytes payload) or None when the queue is empty."""
        message = CallbackMsg()
        if not self._next_callback(self.pipe(), ctypes.byref(message)):
            return None
        try:
            size = int(message.m_cubParam)
            if size < 0 or size > 65536 or not message.m_pubParam:
                return int(message.m_iCallback), b''
            return int(message.m_iCallback), ctypes.string_at(message.m_pubParam, size)
        finally:
            self._free_callback(self.pipe())

    def get_api_call_result(self, async_call, callback_id, size):
        """Read a completed SteamAPICall_t payload -> (bytes, failed) or None."""
        size = int(size)
        if size <= 0 or size > 65536:
            return None
        buf = (ctypes.c_ubyte * size)()
        failed = ctypes.c_bool(False)
        ok = self._get_api_call_result(self.pipe(), int(async_call), buf, size, int(callback_id),
                                       ctypes.byref(failed))
        if not ok:
            return None
        return bytes(buf), bool(failed.value)

    # -- friends -----------------------------------------------------------
    def friend_list(self, limit=200):
        """Immediate Steam friends as [{'steam_id', 'name', 'online'}]; no game-launch filtering."""
        friends = self.steam_friends()
        count = int(self._get_friend_count(friends, FRIEND_FLAG_IMMEDIATE))
        rows = []
        for index in range(max(0, min(count, int(limit)))):
            steam_id = int(self._get_friend_by_index(friends, index, FRIEND_FLAG_IMMEDIATE))
            if not steam_id:
                continue
            name = self._get_friend_persona_name(friends, steam_id)
            state = int(self._get_friend_persona_state(friends, steam_id))
            rows.append({'steam_id': steam_id,
                         'name': name.decode('utf-8', 'replace') if name else 'player',
                         'online': state != PERSONA_STATE_OFFLINE})
        return rows

    # -- identity / presence ----------------------------------------------
    def set_presence(self, key, value):
        return bool(self._set_presence(self.steam_friends(), key.encode('utf-8'),
                                       value.encode('utf-8')))

    def clear_presence(self, key):
        # Steamworks deletes a single key via SetRichPresence(key, NULL); ClearRichPresence() clears all keys.
        self._set_presence(self.steam_friends(), key.encode('utf-8'), None)

    def clear_all_presence(self):
        self._clear_presence(self.steam_friends())

    # -- lobby -------------------------------------------------------------
    def create_lobby(self, lobby_type=LOBBY_TYPE_FRIENDS_ONLY, max_members=18):
        return int(self._create_lobby(self.steam_matchmaking(), int(lobby_type), int(max_members)))

    def join_lobby(self, lobby_id):
        return int(self._join_lobby(self.steam_matchmaking(), int(lobby_id)))

    def request_lobby_data(self, lobby_id):
        return bool(self._request_lobby_data(self.steam_matchmaking(), int(lobby_id)))

    def leave_lobby(self, lobby_id):
        self._leave_lobby(self.steam_matchmaking(), int(lobby_id))

    def set_lobby_data(self, lobby_id, key, value):
        return bool(self._set_lobby_data(self.steam_matchmaking(), int(lobby_id), key.encode('utf-8'),
                                         value.encode('utf-8')))

    def get_lobby_data(self, lobby_id, key):
        raw = self._get_lobby_data(self.steam_matchmaking(), int(lobby_id), key.encode('utf-8'))
        if not raw:
            return ''
        return raw[:MAX_LOBBY_DATA].decode('utf-8', 'replace')

    def invite_user(self, lobby_id, friend_id):
        return bool(self._invite_user(self.steam_matchmaking(), int(lobby_id), int(friend_id)))

    def lobby_owner(self, lobby_id):
        return int(self._lobby_owner(self.steam_matchmaking(), int(lobby_id)))

    def lobby_members(self, lobby_id):
        return [int(self._lobby_member(self.steam_matchmaking(), int(lobby_id), index))
                for index in range(max(0, int(self._lobby_members(self.steam_matchmaking(), int(lobby_id)))))]


def write_steam_appid(directory, app_id):
    """Write the development ``steam_appid.txt``; -> (path, created).

    It is created next to the calling executable/working directory because that
    is the documented dev mechanism. The caller removes it on shutdown only when
    ``created`` is true.
    """
    path = Path(directory) / 'steam_appid.txt'
    text = '%d\n' % int(app_id)
    try:
        existing = path.read_text(encoding='ascii')
    except OSError:
        existing = None
    if existing == text:
        return path, False
    path.write_text(text, encoding='ascii')
    return path, True


def validate_sdk_json(api, path):
    """Compare the resolved flat exports with an SDK's ``steam_api.json``.

    Only needed when a user brings an SDK; returns the list of export names
    missing from the JSON (empty = consistent). The JSON is read as data.
    """
    with open(path, 'r', encoding='utf-8') as stream:
        document = json.load(stream)
    names = {entry.get('name') for entry in document.get('functions', []) if isinstance(entry, dict)}
    wanted = [
        'SteamAPI_Init', 'SteamAPI_Shutdown', 'SteamAPI_GetHSteamPipe',
        'SteamAPI_ManualDispatch_Init', 'SteamAPI_ManualDispatch_RunFrame',
        'SteamAPI_ManualDispatch_GetNextCallback', 'SteamAPI_ManualDispatch_FreeLastCallback',
        'SteamAPI_ManualDispatch_GetAPICallResult',
        'SteamAPI_ISteamUser_GetSteamID', 'SteamAPI_ISteamFriends_GetPersonaName',
        'SteamAPI_ISteamFriends_GetFriendCount', 'SteamAPI_ISteamFriends_GetFriendByIndex',
        'SteamAPI_ISteamFriends_GetFriendPersonaName', 'SteamAPI_ISteamFriends_GetFriendPersonaState',
        'SteamAPI_ISteamFriends_SetRichPresence', 'SteamAPI_ISteamFriends_ClearRichPresence',
        'SteamAPI_ISteamMatchmaking_CreateLobby', 'SteamAPI_ISteamMatchmaking_JoinLobby',
        'SteamAPI_ISteamMatchmaking_RequestLobbyData', 'SteamAPI_ISteamMatchmaking_LeaveLobby',
        'SteamAPI_ISteamMatchmaking_SetLobbyData', 'SteamAPI_ISteamMatchmaking_GetLobbyData',
        'SteamAPI_ISteamMatchmaking_InviteUserToLobby',
        'SteamAPI_ISteamMatchmaking_GetLobbyOwner',
        'SteamAPI_ISteamMatchmaking_GetNumLobbyMembers',
        'SteamAPI_ISteamMatchmaking_GetLobbyMemberByIndex',
    ]
    return [name for name in wanted if name not in names]
