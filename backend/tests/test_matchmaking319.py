import struct
import types
import unittest
from unittest import mock

from local_auth import lobby
from local_auth import matchmaking319 as mm
from local_auth.frames import TAG_BLOB, TAG_STRING, TAG_UINT32, TAG_UINT64

# The 3.19.26.22 client's own requests, captured from its plaintext send path (2026-11-17).
# 21/1: advertise a 12-player cha room on mp_highrise, room channel 0xd0242a38009ba471.
ADVERTISE = bytes.fromhex(
    '130843000000ac192001fb5500ff00ff000000ff00ff000000ff00ff000000ff00ff000000ff00ff000000ff00ff000000ff00ff'
    '000000ff00ff000000ff00ff00007f000001fb55010800000000080c000000107465747261000a02000000000000001074657472'
    '610007abad92d607000000000700000000080000000007000000000700000000070000000013081000000070206c65ad4d070f31'
    'ca7878ca45de6907ff00000007000000000700000000070000000007e0f70cb507ffffffff07ffffffff0700000000070b000000'
    '0700000000070a1c41220a71a49b00382a24d00700000000070000000007000000000702000000070000000000')
# 21/12: the session updated to a 6-player dm room on mp_village.
UPDATE = bytes.fromhex(
    '130808000000f738a47ba05bc7920801000000130843000000ac192001fb5500ff00ff000000ff00ff000000ff00ff000000ff00'
    'ff000000ff00ff000000ff00ff000000ff00ff000000ff00ff000000ff00ff00007f000001fb550108000000000806000000107465'
    '747261000a02000000000000001074657472610007abad92d60700000000070000000008000000000700000000070000000007'
    '000000001308100000004d6e37fc74c0a221a059cc2ced1a14ae07ff00000007000000000700000000070000000007dd653668'
    '07ffffffff07ffffffff07000000000705000000070100000007b9a14b730a70a49b00382a24d0070000000007000000000700'
    '0000000702000000070000000000')
MMBOOK = bytes.fromhex('0a69dfa5d03806478a13081e0000001a0000006d6d626f6f6b2032373132204d385145656257582f48303d203000')
MMSTART = ('mmstart sv_resetServer; 2486 1; 3265 12; 2489 0; 2574 0; 2500 0; g_gametype cha;  2810 0; '
           'sv_post_options AACgQZYAAQEAAAAAAAAAAAAAAAAAADRCAACgQAAAoEBkAIgTAADIQgABAQAAAAECAAAAAQAAAAAAAAAAAAAAAA==; '
           'map mp_highrise; roomChatChannelID 14998159079067329649; ')

MP_HIGHRISE, CHA, MP_VILLAGE, DM = 3037525984, 574692362, 1748395485, 1934336441


def ds_args(target, text):
    data = text.encode()
    blob = struct.pack('<I', len(data)) + data
    return bytes([TAG_UINT64]) + struct.pack('<Q', target) + bytes([TAG_BLOB, TAG_UINT32]) + \
        struct.pack('<I', len(blob)) + blob


class SessionRecordTests(unittest.TestCase):
    def test_advertised_room(self):
        self.assertEqual(mm.parse_session(ADVERTISE, mm.ADVERTISE_TASK),
                         {'capacity': 12, 'map_crc': MP_HIGHRISE, 'mode_crc': CHA, 'channel': 0xd0242a38009ba471})

    def test_updated_room(self):
        self.assertEqual(mm.parse_session(UPDATE, mm.UPDATE_TASK),
                         {'capacity': 6, 'map_crc': MP_VILLAGE, 'mode_crc': DM, 'channel': 0xd0242a38009ba470})

    def test_garbage_is_none(self):
        self.assertIsNone(mm.parse_session(b'\x08\x01', mm.ADVERTISE_TASK))

    def test_search_result_layout(self):
        record = mm.build_session_result('127.0.0.1', 50168, b'S' * 8, b'K' * 16, 0x1122, capacity=12,
                                         map_crc=MP_HIGHRISE, mode_crc=CHA)
        values = mm.read_tagged(record)
        tags = [t for t, _ in values]
        # Ember Forge's 21/5 result: addr, id, u32 x3, name, host, name, i32 x3, u32, i32 x3, key, i32 x14, u64, i32 x5
        self.assertEqual(tags, [TAG_BLOB, TAG_BLOB] + [TAG_UINT32] * 3 + [TAG_STRING, TAG_UINT64, TAG_STRING]
                         + [7] * 3 + [TAG_UINT32] + [7] * 3 + [TAG_BLOB] + [7] * 11 + [TAG_UINT64] + [7] * 5)
        addr = values[0][1]
        self.assertEqual(len(addr), 67)
        self.assertEqual(addr[:6], bytes([127, 0, 0, 1]) + struct.pack('<H', 50168))
        self.assertEqual(addr[60:66], addr[:6])
        self.assertEqual(addr[6:60], bytes(54))
        self.assertEqual(values[1][1], b'S' * 8)
        self.assertEqual(values[3][1], 12)
        self.assertEqual(values[6][1], 0x1122)
        self.assertEqual(values[8][1], mm.GAME_ID)
        self.assertEqual(values[15][1], b'K' * 16)
        self.assertEqual(values[20][1], MP_HIGHRISE)
        self.assertEqual(values[26][1], CHA)


class ServerMessageTests(unittest.TestCase):
    def test_mmbook(self):
        target, text = mm.parse_ds_message(MMBOOK)
        self.assertEqual(target, 0x8a470638d0a5df69)
        self.assertEqual(text, 'mmbook 2712 M8QEebWX/H0= 0')

    def test_push(self):
        inner, app = mm.build_ds_push(7, 'mmbook accepted')
        self.assertEqual(inner, 0x02)
        values = mm.read_tagged(app)
        self.assertEqual(values[0], (TAG_UINT32, mm.DS_PUSH_TYPE))
        self.assertEqual(values[1], (TAG_UINT64, 7))
        self.assertEqual(values[3][1], struct.pack('<I', 15) + b'mmbook accepted')

    def test_mmstart(self):
        start = mm.parse_mmstart(MMSTART)
        self.assertEqual((start['gametype'], start['map'], start['timelimit'], start['scorelimit']),
                         ('cha', 'mp_highrise', 20.0, 150))
        self.assertEqual(start['numbered'][3265], '12')
        self.assertEqual(mm.mmstart_commands(start),
                         ['g_gametype cha', 'scr_cha_timelimit 20', 'map mp_highrise'])

    def test_mmstart_refuses_odd_names(self):
        start = mm.parse_mmstart('mmstart g_gametype dm; map mp_dome"quit')
        self.assertEqual(mm.mmstart_commands(start), [])


class RoomPushTests(unittest.TestCase):
    def test_ready_consent_matches_ember_forge(self):
        # the push Ember Forge sent right after "tetra" (user 2) went Ready, before the client's search
        inner, app = mm.build_room_push_319(mm.READY_CONSENT, sender_id=2, sender_name='tetra',
                                            channel=14998159079067329649)
        self.assertEqual(inner, 0x02)
        self.assertEqual(app.hex(), '08080000000a02000000000000001064475630636d453d000a71a49b00382a24d0130807000000'
                                    '030000000744080801000000')

    def test_ready_flag(self):
        from local_auth.rooms import parse_room_messages
        ready = bytes.fromhex('0a71a49b00382a24d01308100000000c000000020200000008000000800800080100000000')
        _, parts = parse_room_messages(ready)
        self.assertEqual(parts, [(16, bytes.fromhex('2002'))])
        self.assertTrue(mm.is_ready_on(*parts[0]))
        self.assertFalse(mm.is_ready_on(16, bytes.fromhex('2000')))
        self.assertFalse(mm.is_ready_on(15, bytes.fromhex('2002')))


class RoomMessageTests(unittest.TestCase):
    # client 11/4 room messages captured 2026-11-17: settings (dm on mp_dome) and the StartGame broadcast
    SETTINGS = bytes.fromhex(
        '0a72a49b00382a24d01308750000007100000002020000009c01000078206b036883fb227b6b2b03f80f6060a02ba3930b0300000098'
        '1900000000000000000000f807000000000009f2000808000000000000000000000000a01102000005020000052203409c0000401602'
        '0808000000081000000000000008001000000000000000000000000000000000000000000000000000000000000000000000000000'
        '0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000')

    def test_settings_name_map_and_mode(self):
        from local_auth.rooms import parse_room_messages
        _, parts = parse_room_messages(self.SETTINGS[:15 + 0x71 + 4])
        flat = mm.flatten_room_parts(parts)
        self.assertEqual([t for t, _ in flat], [15])
        self.assertEqual(mm.room_choice(flat[0][1]), ('mp_dome', 'dm'))


class HandlerTests(unittest.TestCase):
    def setUp(self):
        self.events = []
        server = types.SimpleNamespace(game_server=('127.0.0.1', 28963), join_password='', rcon_password='pw')
        self.sent = []
        self.handler = types.SimpleNamespace(server=server, _send=lambda t, body: self.sent.append((t, body)))
        self.handler._answer_server_search = \
            lambda *a: lobby.LobbyHandler._answer_server_search(self.handler, *a)
        self.player = types.SimpleNamespace(name='tetra')

    def call(self, service, task, args):
        return lobby.LobbyHandler._matchmaking_319(self.handler, service, task, args, self.player,
                                                   lambda name, **kw: self.events.append((name, kw)))

    def search(self, prepare='loaded'):
        """21/5 with the background answer run inline -> the reply's result records."""
        with mock.patch.object(mm, 'prepare_server', return_value=prepare) as prepared, \
                mock.patch.object(lobby, 'match_session', return_value=(b'I' * 8, b'K' * 16)):
            results, pushes = self.call(21, 5, b'')
        self.prepare_call = prepared.call_args
        self.assertEqual(pushes, [])
        return [mm.read_tagged(record) for record in results]

    def test_room_start_flow(self):
        results, pushes = self.call(21, 1, ADVERTISE)
        self.assertEqual(len(results), 1)
        self.assertEqual(len(mm.read_tagged(results[0])[0][1]), 8)       # a session id
        self.call(21, 12, UPDATE)
        reply = self.search()
        # the server was put on the room's map and mode before the answer
        self.assertEqual(self.prepare_call.args[2:], ('mp_village', 'dm'))
        self.assertEqual(len(reply), 1)
        values = reply[0]
        self.assertEqual(values[1][1], b'I' * 8)
        self.assertEqual(values[15][1], b'K' * 16)
        self.assertEqual((values[3][1], values[20][1], values[26][1]), (6, MP_VILLAGE, DM))
        host = values[6][1]

        results, pushes = self.call(6, 14, ds_args(host, 'mmbook 2712 x 0'))
        self.assertEqual(results, ())
        self.assertEqual(mm.read_tagged(pushes[0][1])[3][1][4:], b'mmbook accepted')

        # mmstart for another map than the one prepared loads it
        with mock.patch.object(mm, 'send_rcon', return_value=True) as rcon:
            self.call(6, 14, ds_args(host, MMSTART))
        self.assertEqual([c.args[1:] for c in rcon.call_args_list][-1], ('pw', 'map mp_highrise'))
        self.assertEqual(rcon.call_args_list[0].args[0], ('127.0.0.1', 28963))

    def test_mmstart_on_prepared_map_only_sets_limits(self):
        self.call(21, 1, ADVERTISE)                             # cha on mp_highrise
        self.search()
        with mock.patch.object(mm, 'send_rcon', return_value=True) as rcon:
            self.call(6, 14, ds_args(1, MMSTART))
        self.assertEqual([c.args[2] for c in rcon.call_args_list],
                         ['scr_cha_timelimit 20'])

    def test_prepare_server(self):
        clock = iter(range(100))
        states = iter([{'mapname': 'mp_raid', 'g_gametype': 'war'}, None, None, {'mapname': 'mp_dome'}])
        sent = []
        result = mm.prepare_server(('h', 1), 'pw', 'mp_dome', 'dm', timeout=10, status=lambda s: next(states),
                                   rcon=lambda s, p, c: sent.append(c), clock=lambda: next(clock),
                                   sleep=lambda s: None)
        self.assertEqual((result, sent), ('loaded', ['g_gametype dm', 'map mp_dome']))
        # already on the map: a fresh match, not the old one
        sent = []
        self.assertEqual(mm.prepare_server(('h', 1), 'pw', 'mp_dome', 'dm',
                                           status=lambda s: {'mapname': 'mp_dome', 'g_gametype': 'dm'},
                                           rcon=lambda s, p, c: sent.append(c), sleep=lambda s: None),
                         'restarted')
        self.assertEqual(sent, ['map_restart'])

    def test_prepare_server_map_missing(self):
        clock = iter(range(100))
        result = mm.prepare_server(('h', 1), 'pw', 'mp_hardhat_sh', 'dm', timeout=20,
                                   status=lambda s: {'mapname': 'mp_nuked', 'g_gametype': 'dm'},
                                   rcon=lambda *a: None, clock=lambda: next(clock), sleep=lambda s: None)
        self.assertEqual(result, 'failed')

    def test_failed_map_gives_no_server(self):
        self.call(21, 1, ADVERTISE)
        self.assertEqual(self.search(prepare='failed'), [])

    def test_crc_names(self):
        self.assertEqual(mm.name_for_crc(MP_VILLAGE, mm.KNOWN_MAPS), 'mp_village')
        self.assertEqual(mm.name_for_crc(CHA, mm.KNOWN_MODES), 'cha')
        self.assertIsNone(mm.name_for_crc(1, mm.KNOWN_MAPS))

    def test_server_messages_routed_by_host(self):
        # 6/14 is also the friends service's player-message task; only the handed-out host's go to matchmaking
        from local_auth.friends319 import HANDLED
        self.assertIn((6, 14), HANDLED)
        self.handler.ds_host = 77
        self.assertTrue(lobby.LobbyHandler._to_match_server(self.handler, ds_args(77, 'mmbook 1 x 0')))
        self.assertFalse(lobby.LobbyHandler._to_match_server(self.handler, ds_args(78, 'hello')))
        self.assertFalse(lobby.LobbyHandler._to_match_server(self.handler, b'\x08'))

    def test_search_without_room_is_empty(self):
        with mock.patch.object(lobby, 'match_session') as session:
            results, _ = self.call(21, 5, b'')
        self.assertEqual(results, ())
        session.assert_not_called()

    def test_deleted_room_is_not_searched(self):
        self.call(21, 1, ADVERTISE)
        self.call(21, 3, b'')
        with mock.patch.object(lobby, 'match_session') as session:
            results, _ = self.call(21, 5, b'')
        self.assertEqual(results, ())
        session.assert_not_called()


if __name__ == '__main__':
    unittest.main()
