import ctypes
import json
import struct
import tempfile
import unittest
from pathlib import Path

from local_auth import steam
from local_auth.steam.loader import (CallbackMsg, GameLobbyJoinRequested, LobbyCreated, LobbyEnter,
                                     SteamAPICallCompleted, SteamApi, SteamUnavailable, find_steam_api,
                                     load_library, pe_machine, validate_sdk_json, write_steam_appid)

FLAT_EXPORTS = [
    'SteamAPI_Init', 'SteamAPI_Shutdown', 'SteamAPI_GetHSteamPipe',
    'SteamAPI_ManualDispatch_Init', 'SteamAPI_ManualDispatch_RunFrame',
    'SteamAPI_ManualDispatch_GetNextCallback', 'SteamAPI_ManualDispatch_FreeLastCallback',
    'SteamAPI_ManualDispatch_GetAPICallResult',
    'SteamAPI_SteamUser_v023', 'SteamAPI_SteamFriends_v018', 'SteamAPI_SteamMatchmaking_v009',
    'SteamAPI_ISteamUser_GetSteamID', 'SteamAPI_ISteamFriends_GetPersonaName',
    'SteamAPI_ISteamFriends_GetFriendCount', 'SteamAPI_ISteamFriends_GetFriendByIndex',
    'SteamAPI_ISteamFriends_GetFriendPersonaName', 'SteamAPI_ISteamFriends_GetFriendPersonaState',
    'SteamAPI_ISteamFriends_SetRichPresence', 'SteamAPI_ISteamFriends_ClearRichPresence',
    'SteamAPI_ISteamMatchmaking_CreateLobby', 'SteamAPI_ISteamMatchmaking_JoinLobby',
    'SteamAPI_ISteamMatchmaking_RequestLobbyData', 'SteamAPI_ISteamMatchmaking_LeaveLobby',
    'SteamAPI_ISteamMatchmaking_SetLobbyData', 'SteamAPI_ISteamMatchmaking_GetLobbyData',
    'SteamAPI_ISteamMatchmaking_InviteUserToLobby', 'SteamAPI_ISteamMatchmaking_GetLobbyOwner',
    'SteamAPI_ISteamMatchmaking_GetNumLobbyMembers',
    'SteamAPI_ISteamMatchmaking_GetLobbyMemberByIndex',
]


def write_pe(path, machine):
    head = bytearray(0x46)
    head[0:2] = b'MZ'
    struct.pack_into('<I', head, 0x3C, 0x40)
    head[0x40:0x44] = b'PE\0\0'
    struct.pack_into('<H', head, 0x44, machine)
    Path(path).write_bytes(bytes(head))


class Export:
    def __init__(self, result=None):
        self.result = result
        self.restype = None
        self.argtypes = None

    def __call__(self, *args):
        return self.result


class SequenceExport:
    def __init__(self, results):
        self.results = list(results)
        self.restype = None
        self.argtypes = None

    def __call__(self, *args):
        return self.results.pop(0) if self.results else 0


class Library:
    def __init__(self, names):
        self.exports = {name: Export(1) for name in names}

    def __getattr__(self, name):
        if name in self.exports:
            return self.exports[name]
        raise AttributeError(name)


class LoaderTests(unittest.TestCase):
    def test_pe_machine(self):
        with tempfile.TemporaryDirectory() as tmp:
            x64 = Path(tmp) / 'x64.dll'
            x86 = Path(tmp) / 'x86.dll'
            write_pe(x64, 0x8664)
            write_pe(x86, 0x14C)
            self.assertEqual(pe_machine(x64), 0x8664)
            self.assertEqual(pe_machine(x86), 0x14C)
            self.assertIsNone(pe_machine(Path(tmp) / 'missing.dll'))
            (Path(tmp) / 'text.dll').write_text('not a PE')
            self.assertIsNone(pe_machine(Path(tmp) / 'text.dll'))

    def test_find_steam_api_order_and_absent(self):
        with tempfile.TemporaryDirectory() as tmp:
            first = Path(tmp) / 'first'
            second = Path(tmp) / 'second'
            first.mkdir()
            second.mkdir()
            (first / 'steam_api64.dll').write_bytes(b'')
            (second / 'steam_api64.dll').write_bytes(b'')
            self.assertEqual(find_steam_api(str(first), extra_dirs=(str(second),), environ={}),
                             str(first / 'steam_api64.dll'))
            self.assertEqual(find_steam_api(None, extra_dirs=(str(second),), environ={}),
                             str(second / 'steam_api64.dll'))
            self.assertEqual(find_steam_api(str(first / 'steam_api64.dll'), environ={}),
                             str(first / 'steam_api64.dll'))
            self.assertIsNone(find_steam_api(None, environ={}))

    def test_find_uses_environment(self):
        with tempfile.TemporaryDirectory() as tmp:
            (Path(tmp) / 'steam_api64.dll').write_bytes(b'')
            found = find_steam_api(None, environ={'STEAM_SDK_DIR': tmp})
            self.assertEqual(found, str(Path(tmp) / 'steam_api64.dll'))

    def test_bind_reports_missing_export(self):
        names = [name for name in FLAT_EXPORTS if name != 'SteamAPI_ISteamFriends_GetPersonaName']
        with self.assertRaises(SteamUnavailable) as caught:
            SteamApi(Library(names))
        self.assertIn('GetPersonaName', caught.exception.reason)

    def test_bind_success_and_accessors(self):
        api = SteamApi(Library(FLAT_EXPORTS))
        self.assertEqual(api.steam_user(), 1)
        self.assertEqual(api.steam_friends(), 1)
        self.assertEqual(api.pipe(), 1)

    def test_friend_list_shape(self):
        lib = Library(FLAT_EXPORTS)
        lib.exports['SteamAPI_ISteamFriends_GetFriendCount'] = Export(2)
        lib.exports['SteamAPI_ISteamFriends_GetFriendByIndex'] = SequenceExport([111, 222])
        lib.exports['SteamAPI_ISteamFriends_GetFriendPersonaName'] = SequenceExport([b'Alice', b'Bob'])
        lib.exports['SteamAPI_ISteamFriends_GetFriendPersonaState'] = SequenceExport([1, 0])
        api = SteamApi(lib)
        self.assertEqual(api.friend_list(), [
            {'steam_id': 111, 'name': 'Alice', 'online': True},
            {'steam_id': 222, 'name': 'Bob', 'online': False},
        ])

    def test_callback_structs_match_the_header_layout(self):
        # steam_api_flat.h: HSteamUser(int), int, uint8*, int; LobbyCreated: EResult + pad + CSteamID;
        # GameLobbyJoinRequested: two CSteamIDs.
        self.assertEqual(CallbackMsg.m_hSteamUser.offset, 0)
        self.assertEqual(CallbackMsg.m_iCallback.offset, 4)
        self.assertEqual(CallbackMsg.m_cubParam.offset, 16)
        self.assertEqual(ctypes.sizeof(CallbackMsg), 24)
        self.assertEqual(LobbyCreated.m_ulSteamIDLobby.offset, 8)
        self.assertEqual(GameLobbyJoinRequested.m_steamIDFriend.offset, 8)
        self.assertEqual(SteamAPICallCompleted.m_hAsyncCall.offset, 0)
        self.assertEqual(SteamAPICallCompleted.m_iCallback.offset, 8)
        self.assertEqual(SteamAPICallCompleted.m_cubParam.offset, 12)
        self.assertEqual(ctypes.sizeof(SteamAPICallCompleted), 16)
        self.assertEqual(LobbyEnter.m_ulSteamIDLobby.offset, 0)
        self.assertEqual(LobbyEnter.m_rgfChatPermissions.offset, 8)
        self.assertEqual(LobbyEnter.m_bLocked.offset, 12)
        self.assertEqual(LobbyEnter.m_EChatRoomEnterResponse.offset, 16)
        self.assertEqual(ctypes.sizeof(LobbyEnter), 24)

    def test_clear_presence_deletes_single_key_not_all(self):
        calls = []

        class RecordingExport(Export):
            def __init__(self, label):
                super().__init__(True)
                self.label = label

            def __call__(self, *args):
                calls.append((self.label, args))
                return True

        lib = Library(FLAT_EXPORTS)
        lib.exports['SteamAPI_ISteamFriends_SetRichPresence'] = RecordingExport('set')
        lib.exports['SteamAPI_ISteamFriends_ClearRichPresence'] = RecordingExport('clear_all')
        api = SteamApi(lib)
        api.clear_presence('connect')
        api.clear_all_presence()
        self.assertEqual(calls, [('set', (1, b'connect', None)), ('clear_all', (1,))])

    def test_load_library_refuses_32bit_and_non_pe(self):
        with tempfile.TemporaryDirectory() as tmp:
            x86 = Path(tmp) / 'steam_api.dll'
            write_pe(x86, 0x14C)
            with self.assertRaises(SteamUnavailable) as caught:
                load_library(x86)
            self.assertIn('32-bit', caught.exception.reason)
            bad = Path(tmp) / 'bad.dll'
            bad.write_text('hello', encoding='ascii')
            with self.assertRaises(SteamUnavailable):
                load_library(bad)

    def test_write_steam_appid_is_idempotent(self):
        with tempfile.TemporaryDirectory() as tmp:
            path, created = write_steam_appid(tmp, 480)
            self.assertTrue(created)
            self.assertEqual(path.read_text(encoding='ascii'), '480\n')
            path2, created2 = write_steam_appid(tmp, 480)
            self.assertFalse(created2)
            self.assertEqual(path2, path)

    def test_validate_sdk_json_reports_missing_exports(self):
        document = {'functions': [{'name': name} for name in FLAT_EXPORTS if name != 'SteamAPI_Init']}
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'steam_api.json'
            path.write_text(json.dumps(document), encoding='utf-8')
            self.assertEqual(validate_sdk_json(None, path), ['SteamAPI_Init'])
        self.assertTrue(hasattr(steam, 'start_steam'))

    def test_warning_hook_and_networking_utils_helpers(self):
        captured = []
        registered = []

        class WarningHookExport(Export):
            def __call__(self, iface, fn):
                registered.append((iface, fn))
                if fn:
                    fn(1, b'SDR relay config refreshed')

        lib = Library(FLAT_EXPORTS + [
            'SteamAPI_SteamUtils_v010',
            'SteamAPI_ISteamUtils_SetWarningMessageHook',
            'SteamAPI_SteamNetworkingUtils_SteamAPI_v004',
            'SteamAPI_ISteamNetworkingUtils_GetRelayNetworkStatus',
            'SteamAPI_ISteamNetworkingUtils_GetLocalPingLocation',
            'SteamAPI_ISteamNetworkingUtils_ConvertPingLocationToString',
            'SteamAPI_ISteamNetworkingUtils_ParsePingLocationString',
            'SteamAPI_ISteamNetworkingUtils_EstimatePingTimeBetweenTwoLocations',
        ])
        lib.exports['SteamAPI_ISteamUtils_SetWarningMessageHook'] = WarningHookExport()
        lib.exports['SteamAPI_ISteamNetworkingUtils_GetLocalPingLocation'] = Export(0.5)
        lib.exports['SteamAPI_ISteamNetworkingUtils_ParsePingLocationString'] = Export(True)
        lib.exports['SteamAPI_ISteamNetworkingUtils_EstimatePingTimeBetweenTwoLocations'] = Export(42)

        def _conv(_iface, _loc, buf, _cap):
            buf.value = b'iad=15,ord=32'

        lib.exports['SteamAPI_ISteamNetworkingUtils_ConvertPingLocationToString'] = Export()
        lib.exports['SteamAPI_ISteamNetworkingUtils_ConvertPingLocationToString'].__call__ = None
        lib.exports['SteamAPI_ISteamNetworkingUtils_ConvertPingLocationToString'] = type(
            'Conv', (Export,), {'__call__': staticmethod(_conv)}
        )()

        api = SteamApi(lib)
        self.assertTrue(api.set_warning_message_hook(lambda sev, msg: captured.append((sev, msg))))
        self.assertIsNotNone(api._warning_hook_ref)
        self.assertEqual(captured, [(1, 'SDR relay config refreshed')])
        self.assertTrue(api.set_warning_message_hook(None))
        self.assertIsNone(api._warning_hook_ref)

        self.assertEqual(api.get_local_ping_location_string(), 'iad=15,ord=32')
        self.assertEqual(api.estimate_ping_to_location_string('iad=20,ord=35'), 42)
        self.assertEqual(api.estimate_ping_to_location_string(''), -1)


if __name__ == '__main__':
    unittest.main()
