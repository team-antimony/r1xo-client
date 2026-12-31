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
LOBBY_CHAT_MSG_CALLBACK = 507
LOBBY_CREATED_CALLBACK = 513
GAME_LOBBY_JOIN_REQUESTED_CALLBACK = 333
PERSONA_STATE_CHANGE_CALLBACK = 304
STEAM_API_CALL_COMPLETED_CALLBACK = 703
NETWORKING_MESSAGES_SESSION_REQUEST_CALLBACK = 1251
NETWORKING_MESSAGES_SESSION_FAILED_CALLBACK = 1252
RELAY_NETWORK_STATUS_CALLBACK = 1281

# ESteamNetworkingIdentityType / k_nSteamNetworkingSend_*
NETWORKING_IDENTITY_TYPE_STEAM_ID = 16
SEND_UNRELIABLE = 0
SEND_NO_NAGLE = 1
SEND_NO_DELAY = 4
SEND_UNRELIABLE_NO_DELAY = SEND_UNRELIABLE | SEND_NO_NAGLE | SEND_NO_DELAY
SEND_RELIABLE = 8
SEND_AUTO_RESTART_BROKEN_SESSION = 32
MAX_LOBBY_CHAT_BYTES = 1024
MAX_PING_LOCATION_STRING = 1024

# ESteamNetworkingAvailability
NETWORKING_AVAIL_CANNOT_TRY = -102
NETWORKING_AVAIL_FAILED = -101
NETWORKING_AVAIL_PREVIOUSLY = -100
NETWORKING_AVAIL_RETRYING = -10
NETWORKING_AVAIL_UNKNOWN = 0
NETWORKING_AVAIL_NEVER_TRIED = 1
NETWORKING_AVAIL_WAITING = 2
NETWORKING_AVAIL_ATTEMPTING = 3
NETWORKING_AVAIL_CURRENT = 100

NETWORKING_AVAIL_NAMES = {
    NETWORKING_AVAIL_CANNOT_TRY: 'cannot_try',
    NETWORKING_AVAIL_FAILED: 'failed',
    NETWORKING_AVAIL_PREVIOUSLY: 'previously',
    NETWORKING_AVAIL_RETRYING: 'retrying',
    NETWORKING_AVAIL_UNKNOWN: 'unknown',
    NETWORKING_AVAIL_NEVER_TRIED: 'never_tried',
    NETWORKING_AVAIL_WAITING: 'waiting',
    NETWORKING_AVAIL_ATTEMPTING: 'attempting',
    NETWORKING_AVAIL_CURRENT: 'current',
}

# ESteamNetworkingConnectionState
CONNECTION_STATE_NAMES = {
    0: 'none',
    1: 'connecting',
    2: 'finding_route',
    3: 'connected',
    4: 'closed_by_peer',
    5: 'problem_detected_locally',
    -1: 'fin_wait',
    -2: 'linger',
    -3: 'dead',
}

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


class LobbyChatMsg(ctypes.Structure):
    """LobbyChatMsg_t: CSteamID lobby, CSteamID user, uint8 type, uint32 chat id."""
    _fields_ = [
        ('m_ulSteamIDLobby', ctypes.c_uint64),
        ('m_ulSteamIDUser', ctypes.c_uint64),
        ('m_eChatEntryType', ctypes.c_uint8),
        ('m_iChatID', ctypes.c_uint32),
    ]


class SteamNetworkingIdentity(ctypes.Structure):
    """SteamNetworkingIdentity (#pragma pack(1), 136 bytes)."""
    _pack_ = 1
    _fields_ = [
        ('m_eType', ctypes.c_int32),
        ('m_cbSize', ctypes.c_int32),
        ('m_steamID64', ctypes.c_uint64),
        ('_pad', ctypes.c_uint8 * 120),
    ]

    @classmethod
    def from_steam_id(cls, steam_id):
        ident = cls()
        ident.m_eType = NETWORKING_IDENTITY_TYPE_STEAM_ID
        ident.m_cbSize = 8
        ident.m_steamID64 = int(steam_id)
        return ident


class SteamNetworkingMessage(ctypes.Structure):
    """SteamNetworkingMessage_t (x86-64 MSVC ABI, 216 bytes)."""
    _fields_ = [
        ('m_pData', ctypes.c_void_p),
        ('m_cbSize', ctypes.c_int32),
        ('m_conn', ctypes.c_uint32),
        ('m_identityPeer', SteamNetworkingIdentity),
        ('m_nConnUserData', ctypes.c_int64),
        ('m_usecTimeReceived', ctypes.c_int64),
        ('m_nMessageNumber', ctypes.c_int64),
        ('m_pfnFreeData', ctypes.c_void_p),
        ('m_pfnRelease', ctypes.c_void_p),
        ('m_nChannel', ctypes.c_int32),
        ('m_nFlags', ctypes.c_int32),
        ('m_nUserData', ctypes.c_int64),
        ('m_idxLane', ctypes.c_uint16),
        ('m_pad1__', ctypes.c_uint16),
    ]


class SteamNetworkingMessagesSessionRequest(ctypes.Structure):
    """SteamNetworkingMessagesSessionRequest_t: SteamNetworkingIdentity m_identityRemote."""
    _fields_ = [('m_identityRemote', SteamNetworkingIdentity)]


class SteamNetConnectionInfo(ctypes.Structure):
    """SteamNetConnectionInfo_t (x86-64 MSVC ABI, 696 bytes)."""
    _fields_ = [
        ('m_identityRemote', SteamNetworkingIdentity),
        ('m_nUserData', ctypes.c_int64),
        ('m_hListenSocket', ctypes.c_uint32),
        ('m_addrRemote', ctypes.c_uint8 * 18),
        ('m__pad1', ctypes.c_uint16),
        ('m_idPOPRemote', ctypes.c_uint32),
        ('m_idPOPRelay', ctypes.c_uint32),
        ('m_eState', ctypes.c_int32),
        ('m_eEndReason', ctypes.c_int32),
        ('m_szEndDebug', ctypes.c_char * 128),
        ('m_szConnectionDescription', ctypes.c_char * 128),
        ('m_nFlags', ctypes.c_int32),
        ('reserved', ctypes.c_uint32 * 63),
    ]


class SteamNetworkingMessagesSessionFailed(ctypes.Structure):
    """SteamNetworkingMessagesSessionFailed_t (k_iCallback = 1252, 696 bytes)."""
    _fields_ = [('m_info', SteamNetConnectionInfo)]


class SteamNetConnectionRealTimeStatus(ctypes.Structure):
    """SteamNetConnectionRealTimeStatus_t (x86-64 MSVC ABI, 120 bytes)."""
    _fields_ = [
        ('m_eState', ctypes.c_int32),
        ('m_nPing', ctypes.c_int32),
        ('m_flConnectionQualityLocal', ctypes.c_float),
        ('m_flConnectionQualityRemote', ctypes.c_float),
        ('m_flOutPacketsPerSec', ctypes.c_float),
        ('m_flOutBytesPerSec', ctypes.c_float),
        ('m_flInPacketsPerSec', ctypes.c_float),
        ('m_flInBytesPerSec', ctypes.c_float),
        ('m_nSendRateBytesPerSecond', ctypes.c_int32),
        ('m_cbPendingUnreliable', ctypes.c_int32),
        ('m_cbPendingReliable', ctypes.c_int32),
        ('m_cbSentUnackedReliable', ctypes.c_int32),
        ('m_usecQueueTime', ctypes.c_int64),
        ('m_usecMaxJitter', ctypes.c_int32),
        ('reserved', ctypes.c_uint32 * 15),
    ]


class SteamRelayNetworkStatus(ctypes.Structure):
    """SteamRelayNetworkStatus_t (k_iCallback = 1281, 272 bytes)."""
    _fields_ = [
        ('m_eAvail', ctypes.c_int32),
        ('m_bPingMeasurementInProgress', ctypes.c_int32),
        ('m_eAvailNetworkConfig', ctypes.c_int32),
        ('m_eAvailAnyRelay', ctypes.c_int32),
        ('m_debugMsg', ctypes.c_char * 256),
    ]


class SteamNetworkPingLocation(ctypes.Structure):
    """SteamNetworkPingLocation_t (opaque 512-byte ping location blob)."""
    _fields_ = [('m_data', ctypes.c_uint8 * 512)]


_RELEASE_MSG_FN = ctypes.CFUNCTYPE(None, ctypes.c_void_p)
_WARNING_HOOK_FN = ctypes.CFUNCTYPE(None, ctypes.c_int32, ctypes.c_char_p)


def decode_pop_id(pop_id):
    """Decode a SteamNetworkingPOPID (big-endian 3-4 ASCII code) -> str."""
    value = int(pop_id or 0)
    if value <= 0:
        return ''
    chars = []
    for shift in (24, 16, 8, 0):
        ch = (value >> shift) & 0xFF
        if 32 <= ch < 127:
            chars.append(chr(ch))
    return ''.join(chars)


def decode_relay_status(status):
    """Convert a SteamRelayNetworkStatus struct into a plain diagnostic dict."""
    avail = int(status.m_eAvail)
    debug = bytes(status.m_debugMsg).split(b'\x00', 1)[0].decode('utf-8', 'replace')
    return {
        'avail': avail,
        'avail_name': NETWORKING_AVAIL_NAMES.get(avail, 'unknown'),
        'ping_in_progress': bool(status.m_bPingMeasurementInProgress),
        'avail_config': int(status.m_eAvailNetworkConfig),
        'avail_any_relay': int(status.m_eAvailAnyRelay),
        'debug': debug,
    }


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


def _bind_optional(library, name, restype, argtypes):
    try:
        return _bind(library, name, restype, argtypes)
    except SteamUnavailable:
        return None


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
    NET_MESSAGES_ACCESSORS = ('SteamAPI_SteamNetworkingMessages_SteamAPI_v002',)
    NET_UTILS_ACCESSORS = ('SteamAPI_SteamNetworkingUtils_SteamAPI_v004',
                           'SteamAPI_SteamNetworkingUtils_SteamAPI_v003')
    UTILS_ACCESSORS = ('SteamAPI_SteamUtils_v010', 'SteamAPI_SteamUtils_v009')

    def __init__(self, library):
        self.library = library
        self.steam_id = 0
        self.persona = ''
        self._user = None
        self._friends = None
        self._matchmaking = None
        self._net_messages = None
        self._net_utils = None
        self._utils = None
        self._warning_hook_ref = None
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
        # Optional lobby chat + ISteamNetworkingMessages P2P exports (absent on older SDKs / minimal stubs).
        self._send_lobby_chat_msg = _bind_optional(
            lib, 'SteamAPI_ISteamMatchmaking_SendLobbyChatMsg', ctypes.c_bool,
            [ctypes.c_void_p, ctypes.c_uint64, ctypes.c_void_p, ctypes.c_int32])
        self._get_lobby_chat_entry = _bind_optional(
            lib, 'SteamAPI_ISteamMatchmaking_GetLobbyChatEntry', ctypes.c_int32,
            [ctypes.c_void_p, ctypes.c_uint64, ctypes.c_int32, ctypes.POINTER(ctypes.c_uint64),
             ctypes.c_void_p, ctypes.c_int32, ctypes.POINTER(ctypes.c_int32)])
        self._net_messages_accessor = None
        for name in self.NET_MESSAGES_ACCESSORS:
            self._net_messages_accessor = _bind_optional(lib, name, ctypes.c_void_p, [])
            if self._net_messages_accessor is not None:
                break
        self._net_send_msg = _bind_optional(
            lib, 'SteamAPI_ISteamNetworkingMessages_SendMessageToUser', ctypes.c_int32,
            [ctypes.c_void_p, ctypes.POINTER(SteamNetworkingIdentity), ctypes.c_void_p,
             ctypes.c_uint32, ctypes.c_int32, ctypes.c_int32])
        self._net_recv_msgs = _bind_optional(
            lib, 'SteamAPI_ISteamNetworkingMessages_ReceiveMessagesOnChannel', ctypes.c_int32,
            [ctypes.c_void_p, ctypes.c_int32, ctypes.POINTER(ctypes.c_void_p), ctypes.c_int32])
        self._net_accept_session = _bind_optional(
            lib, 'SteamAPI_ISteamNetworkingMessages_AcceptSessionWithUser', ctypes.c_bool,
            [ctypes.c_void_p, ctypes.POINTER(SteamNetworkingIdentity)])
        self._net_close_session = _bind_optional(
            lib, 'SteamAPI_ISteamNetworkingMessages_CloseSessionWithUser', ctypes.c_bool,
            [ctypes.c_void_p, ctypes.POINTER(SteamNetworkingIdentity)])
        self._net_get_conn_info = _bind_optional(
            lib, 'SteamAPI_ISteamNetworkingMessages_GetSessionConnectionInfo', ctypes.c_int32,
            [ctypes.c_void_p, ctypes.POINTER(SteamNetworkingIdentity),
             ctypes.POINTER(SteamNetConnectionInfo),
             ctypes.POINTER(SteamNetConnectionRealTimeStatus)])
        self._net_utils_accessor = None
        for name in self.NET_UTILS_ACCESSORS:
            self._net_utils_accessor = _bind_optional(lib, name, ctypes.c_void_p, [])
            if self._net_utils_accessor is not None:
                break
        self._net_init_relay = _bind_optional(
            lib, 'SteamAPI_ISteamNetworkingUtils_InitRelayNetworkAccess', None, [ctypes.c_void_p])
        self._net_relay_status = _bind_optional(
            lib, 'SteamAPI_ISteamNetworkingUtils_GetRelayNetworkStatus', ctypes.c_int32,
            [ctypes.c_void_p, ctypes.POINTER(SteamRelayNetworkStatus)])
        self._net_local_ping_loc = _bind_optional(
            lib, 'SteamAPI_ISteamNetworkingUtils_GetLocalPingLocation', ctypes.c_float,
            [ctypes.c_void_p, ctypes.POINTER(SteamNetworkPingLocation)])
        self._net_ping_loc_to_str = _bind_optional(
            lib, 'SteamAPI_ISteamNetworkingUtils_ConvertPingLocationToString', None,
            [ctypes.c_void_p, ctypes.POINTER(SteamNetworkPingLocation), ctypes.c_char_p, ctypes.c_int32])
        self._net_parse_ping_loc = _bind_optional(
            lib, 'SteamAPI_ISteamNetworkingUtils_ParsePingLocationString', ctypes.c_bool,
            [ctypes.c_void_p, ctypes.c_char_p, ctypes.POINTER(SteamNetworkPingLocation)])
        self._net_estimate_ping = _bind_optional(
            lib, 'SteamAPI_ISteamNetworkingUtils_EstimatePingTimeBetweenTwoLocations', ctypes.c_int32,
            [ctypes.c_void_p, ctypes.POINTER(SteamNetworkPingLocation),
             ctypes.POINTER(SteamNetworkPingLocation)])
        self._utils_accessor = None
        for name in self.UTILS_ACCESSORS:
            self._utils_accessor = _bind_optional(lib, name, ctypes.c_void_p, [])
            if self._utils_accessor is not None:
                break
        self._set_warning_hook = _bind_optional(
            lib, 'SteamAPI_ISteamUtils_SetWarningMessageHook', None,
            [ctypes.c_void_p, _WARNING_HOOK_FN])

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

    def send_lobby_chat_msg(self, lobby_id, data):
        if self._send_lobby_chat_msg is None:
            return False
        raw = bytes(data)
        if not raw or len(raw) > MAX_LOBBY_CHAT_BYTES:
            return False
        buf = ctypes.create_string_buffer(raw, len(raw))
        return bool(self._send_lobby_chat_msg(self.steam_matchmaking(), int(lobby_id), buf, len(raw)))

    def get_lobby_chat_entry(self, lobby_id, chat_id, max_bytes=MAX_LOBBY_CHAT_BYTES):
        if self._get_lobby_chat_entry is None:
            return None
        sender = ctypes.c_uint64(0)
        entry_type = ctypes.c_int32(0)
        cap = max(1, min(int(max_bytes), 4096))
        buf = (ctypes.c_ubyte * cap)()
        got = int(self._get_lobby_chat_entry(
            self.steam_matchmaking(), int(lobby_id), int(chat_id),
            ctypes.byref(sender), buf, cap, ctypes.byref(entry_type)))
        if got <= 0:
            return None
        return int(sender.value), bytes(buf[:got]), int(entry_type.value)

    # -- Steam P2P (ISteamNetworkingMessages) ------------------------------
    def has_p2p(self):
        return (self._net_messages_accessor is not None
                and self._net_send_msg is not None
                and self._net_recv_msgs is not None
                and self._net_accept_session is not None
                and self._net_close_session is not None)

    def steam_networking_messages(self):
        if self._net_messages is None and self._net_messages_accessor is not None:
            self._net_messages = self._net_messages_accessor()
        return self._net_messages

    def steam_networking_utils(self):
        if self._net_utils is None and self._net_utils_accessor is not None:
            self._net_utils = self._net_utils_accessor()
        return self._net_utils

    def steam_utils(self):
        if self._utils is None and self._utils_accessor is not None:
            self._utils = self._utils_accessor()
        return self._utils

    def set_warning_message_hook(self, callback):
        """Register or clear an ISteamUtils warning hook (Spacewar Main.cpp pattern)."""
        iface = self.steam_utils()
        if not iface or self._set_warning_hook is None:
            return False
        if callback is None:
            self._set_warning_hook(iface, _WARNING_HOOK_FN(0))
            self._warning_hook_ref = None
            return True

        def _trampoline(severity, raw_msg):
            try:
                text = raw_msg.decode('utf-8', 'replace') if raw_msg else ''
                callback(int(severity), text)
            except Exception:
                pass

        ref = _WARNING_HOOK_FN(_trampoline)
        self._warning_hook_ref = ref
        self._set_warning_hook(iface, ref)
        return True

    def init_relay_network_access(self):
        iface = self.steam_networking_utils()
        if not iface or self._net_init_relay is None:
            return False
        self._net_init_relay(iface)
        return True

    def get_relay_network_status(self):
        """Query SDR relay availability and diagnostic status -> dict or None."""
        iface = self.steam_networking_utils()
        if not iface or self._net_relay_status is None:
            return None
        details = SteamRelayNetworkStatus()
        self._net_relay_status(iface, ctypes.byref(details))
        return decode_relay_status(details)

    def get_local_ping_location_string(self):
        """Serialize local SDR ping location for lobby metadata -> str ('' if unavailable)."""
        iface = self.steam_networking_utils()
        if not iface or self._net_local_ping_loc is None or self._net_ping_loc_to_str is None:
            return ''
        loc = SteamNetworkPingLocation()
        age = float(self._net_local_ping_loc(iface, ctypes.byref(loc)))
        if age < 0.0:
            return ''
        buf = ctypes.create_string_buffer(MAX_PING_LOCATION_STRING)
        self._net_ping_loc_to_str(iface, ctypes.byref(loc), buf, MAX_PING_LOCATION_STRING)
        return buf.value.decode('utf-8', 'replace').strip()

    def estimate_ping_to_location_string(self, remote_location):
        """Estimate SDR ping (ms) from local host to a serialized remote ping location -> int or -1."""
        iface = self.steam_networking_utils()
        if (not iface or not remote_location or self._net_local_ping_loc is None
                or self._net_parse_ping_loc is None or self._net_estimate_ping is None):
            return -1
        local_loc = SteamNetworkPingLocation()
        if float(self._net_local_ping_loc(iface, ctypes.byref(local_loc))) < 0.0:
            return -1
        remote_loc = SteamNetworkPingLocation()
        raw = str(remote_location).strip().encode('utf-8')
        if not raw or not self._net_parse_ping_loc(iface, raw, ctypes.byref(remote_loc)):
            return -1
        return int(self._net_estimate_ping(iface, ctypes.byref(local_loc), ctypes.byref(remote_loc)))

    def get_session_connection_info(self, steam_id):
        """Query per-peer ISteamNetworkingMessages state, ping, quality, and SDR relay PoP."""
        iface = self.steam_networking_messages()
        if not iface or self._net_get_conn_info is None:
            return None
        ident = SteamNetworkingIdentity.from_steam_id(steam_id)
        info = SteamNetConnectionInfo()
        quick = SteamNetConnectionRealTimeStatus()
        state = int(self._net_get_conn_info(iface, ctypes.byref(ident),
                                            ctypes.byref(info), ctypes.byref(quick)))
        end_debug = bytes(info.m_szEndDebug).split(b'\x00', 1)[0].decode('utf-8', 'replace')
        return {
            'state': state,
            'state_name': CONNECTION_STATE_NAMES.get(state, 'unknown'),
            'ping_ms': int(quick.m_nPing),
            'quality_local': round(float(quick.m_flConnectionQualityLocal), 4),
            'quality_remote': round(float(quick.m_flConnectionQualityRemote), 4),
            'pop_relay': decode_pop_id(info.m_idPOPRelay),
            'pop_remote': decode_pop_id(info.m_idPOPRemote),
            'end_reason': int(info.m_eEndReason),
            'end_debug': end_debug,
        }

    def send_p2p_message(self, steam_id, data, channel=0,
                         flags=SEND_UNRELIABLE_NO_DELAY | SEND_AUTO_RESTART_BROKEN_SESSION):
        iface = self.steam_networking_messages()
        if not iface or self._net_send_msg is None:
            return False
        raw = bytes(data)
        if not raw:
            return False
        ident = SteamNetworkingIdentity.from_steam_id(steam_id)
        buf = ctypes.create_string_buffer(raw, len(raw))
        res = int(self._net_send_msg(iface, ctypes.byref(ident), buf, len(raw), int(flags), int(channel)))
        return res == RESULT_OK

    def receive_p2p_messages(self, channel=0, max_messages=32):
        iface = self.steam_networking_messages()
        if not iface or self._net_recv_msgs is None:
            return []
        cap = max(1, min(int(max_messages), 64))
        ptrs = (ctypes.c_void_p * cap)()
        count = int(self._net_recv_msgs(iface, int(channel), ptrs, cap))
        out = []
        for idx in range(max(0, min(count, cap))):
            ptr = ptrs[idx]
            if not ptr:
                continue
            msg = SteamNetworkingMessage.from_address(ptr)
            try:
                peer_id = int(msg.m_identityPeer.m_steamID64)
                size = int(msg.m_cbSize)
                if (msg.m_identityPeer.m_eType == NETWORKING_IDENTITY_TYPE_STEAM_ID
                        and peer_id and msg.m_pData and 0 < size <= 65536):
                    out.append((peer_id, ctypes.string_at(msg.m_pData, size)))
            finally:
                if msg.m_pfnRelease:
                    _RELEASE_MSG_FN(msg.m_pfnRelease)(ptr)
        return out

    def accept_p2p_session(self, steam_id):
        iface = self.steam_networking_messages()
        if not iface or self._net_accept_session is None:
            return False
        ident = SteamNetworkingIdentity.from_steam_id(steam_id)
        return bool(self._net_accept_session(iface, ctypes.byref(ident)))

    def close_p2p_session(self, steam_id):
        iface = self.steam_networking_messages()
        if not iface or self._net_close_session is None:
            return False
        ident = SteamNetworkingIdentity.from_steam_id(steam_id)
        return bool(self._net_close_session(iface, ctypes.byref(ident)))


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
