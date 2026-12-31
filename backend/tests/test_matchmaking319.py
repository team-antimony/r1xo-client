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


def playlist_search_args(playlist, *, fields=None, nonzero_filters=(0, 1)):
    """The client's 75-byte 21/5 FIND_LOBBIES_BY_PLAYLIST args (query type 3)."""
    fields = fields or [0x12345678, 2, 2, 1, 0x7FFFFFFF, playlist, 2712, 0x7FFFFFFF, 0x7FFFFFFF]
    out = (bytes([TAG_UINT32]) + struct.pack('<I', 3)
           + bytes([TAG_UINT32]) + struct.pack('<I', 0)
           + bytes([TAG_UINT32]) + struct.pack('<I', 50))
    for value in fields:
        out += bytes([mm.TAG_NULL]) if value == 0x7FFFFFFF else mm.w_i32(value)
    out += bytes([3, mm.FILTER_ARRAY_MARKER])
    out += bytes([TAG_UINT32]) + struct.pack('<I', 4)
    out += bytes([TAG_UINT32]) + struct.pack('<I', len(nonzero_filters) + 1)
    out += mm.w_i32(0)
    for value in nonzero_filters:
        out += mm.w_i32(value)
    return out


class SessionRecordTests(unittest.TestCase):
    def test_advertised_room(self):
        self.assertEqual(mm.parse_session(ADVERTISE, mm.ADVERTISE_TASK),
                         {'capacity': 12, 'map_crc': MP_HIGHRISE, 'mode_crc': CHA, 'playlist': 0xFFFFFFFF,
                          'channel': 0xd0242a38009ba471})

    def test_updated_room(self):
        self.assertEqual(mm.parse_session(UPDATE, mm.UPDATE_TASK),
                         {'capacity': 6, 'map_crc': MP_VILLAGE, 'mode_crc': DM, 'playlist': 0xFFFFFFFF,
                          'channel': 0xd0242a38009ba470})

    def test_garbage_is_none(self):
        self.assertIsNone(mm.parse_session(b'\x08\x01', mm.ADVERTISE_TASK))

    def test_quickmatch_playlist_search(self):
        args = playlist_search_args(312)
        self.assertEqual(len(args), 75)
        parsed = mm.parse_search(args)
        self.assertEqual(parsed['query_type'], 3)
        self.assertEqual(parsed['fields'][5], 312)
        self.assertEqual(parsed['fields'][6], 2712)
        self.assertEqual(parsed['playlist'], 312)
        self.assertIsNone(mm.parse_search(b''))
        self.assertIsNone(mm.parse_search(b'\x08\x01'))
        self.assertIsNone(mm.parse_search(b'\x08\x03\x00\x00\x00'))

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
        self.assertEqual(start['options']['maxhealth'], 100)
        self.assertEqual(start['options']['allowkillcam'], True)
        self.assertEqual(start['options']['hardcore'], False)
        self.assertEqual(start['options']['bots_add_all'], False)
        cmds = mm.mmstart_commands(start)
        self.assertEqual(cmds[0], 'g_gametype cha')
        self.assertEqual(cmds[1], 'scr_cha_timelimit 20')
        self.assertIn('set g_hardcore 0', cmds)
        self.assertIn('set scr_game_allowkillcam 1', cmds)
        self.assertIn('set scr_player_maxhealth 100', cmds)
        self.assertEqual(cmds[-1], 'map mp_highrise')

    def test_mmstart_post_options_toggles_and_bomb_rules(self):
        import base64
        blob = bytearray(64)
        struct.pack_into('<fHBBBB', blob, 0x00, 15.0, 75, 4, 2, 1, 1)
        struct.pack_into('<fffff', blob, 0x0c, 3.0, 5.0, 45.0, 7.0, 6.0)
        struct.pack_into('<HHf', blob, 0x20, 30, 10000, 50.0)
        blob[0x28] = 2  # ricochet friendly fire
        blob[0x29] = 0  # spectate disabled
        blob[0x2a] = 0  # killcam off
        blob[0x2b] = 1  # hardcore on
        blob[0x2c] = 1  # force UAV on
        blob[0x2d] = 1  # headshots only on
        struct.pack_into('<H', blob, 0x30, 1)  # botsAddAll (AI Toggle) on
        b64 = base64.b64encode(bytes(blob)).decode('ascii')
        start = mm.parse_mmstart(f'mmstart 3265 10; g_gametype sd; sv_post_options {b64}; map mp_crash_tropical;')
        self.assertTrue(start['options']['bots_add_all'])
        cmds = mm.mmstart_commands(start, load_map=False)
        for expected in (
            'scr_sd_timelimit 15', 'set g_hardcore 1', 'set scr_game_allowkillcam 0',
            'set scr_game_forceuav 1', 'set scr_game_onlyheadshots 1', 'set scr_team_fftype 2',
            'set scr_game_spectatetype 0', 'set scr_player_maxhealth 30',
            'set scr_player_healthregentime 10', 'set scr_player_healthregenrate 50',
            'set scr_sd_roundlimit 4', 'set scr_sd_winlimit 2', 'set scr_sd_roundswitch 1',
            'set scr_sd_numlives 1', 'set scr_sd_playerrespawndelay 3', 'set scr_sd_waverespawndelay 5',
            'set scr_sd_bombtimer 45', 'set scr_sd_planttime 7', 'set scr_sd_defusetime 6',
        ):
            self.assertIn(expected, cmds)
        self.assertEqual(cmds[-1], 'fast_restart')

    def test_mmstart_war_score_limit(self):
        start = {'gametype': 'war', 'map': 'mp_dome', 'timelimit': 10.0, 'scorelimit': 30}
        self.assertEqual(mm.mmstart_commands(start),
                         ['g_gametype war', 'scr_war_timelimit 10', 'set scr_war_scorelimit 30', 'map mp_dome'])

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
        patch = mock.patch.object(lobby, 'PRIVATE_SERVER', lobby.PRIVATE_SERVER.with_name('no-such-private.txt'))
        patch.start()
        self.addCleanup(patch.stop)
        server = types.SimpleNamespace(game_server=('127.0.0.1', 28963), join_password='', rcon_password='pw',
                                       prepare_game_server=True)
        self.sent = []
        self.handler = types.SimpleNamespace(server=server, _send=lambda t, body: self.sent.append((t, body)))
        self.handler._answer_server_search = \
            lambda *a: lobby.LobbyHandler._answer_server_search(self.handler, *a)
        self.handler._private_override = lambda: lobby.LobbyHandler._private_override(self.handler)
        self.handler._private_job = lambda *a: lobby.LobbyHandler._private_job(self.handler, *a)
        self.handler._owned = lambda *a: lobby.LobbyHandler._owned(self.handler, *a)
        self.handler._private_settings = lambda *a: lobby.LobbyHandler._private_settings(self.handler, *a)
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
        cmds = [c.args[2] for c in rcon.call_args_list]
        self.assertEqual(cmds[0], 'scr_cha_timelimit 20')
        self.assertFalse(any(c.startswith('map ') for c in cmds), cmds)
        self.assertEqual(cmds[-1], 'fast_restart')

    def test_mmstart_ai_toggle_routes_to_botfill_only_when_no_r1_bots_set(self):
        import base64
        blob = bytearray(base64.b64decode('AACgQZYAAQEAAAAAAAAAAAAAAAAAADRCAACgQAAAoEBkAIgTAADIQgABAQAAAAECAAAAAQAAAAAAAAAAAAAAAA=='))
        struct.pack_into('<H', blob, 0x30, 1)  # AI Toggle = On
        mmstart_ai = MMSTART.replace(
            'AACgQZYAAQEAAAAAAAAAAAAAAAAAADRCAACgQAAAoEBkAIgTAADIQgABAQAAAAECAAAAAQAAAAAAAAAAAAAAAA==',
            base64.b64encode(bytes(blob)).decode('ascii'))
        self.call(21, 1, ADVERTISE)
        self.search()
        # No R1 bot options set -> AI Toggle routes to scr_codol_botfill <room capacity 12>
        self.handler.server.custom_room_options = {'bots': 0, 'botfill': 0}
        with mock.patch.object(mm, 'send_rcon', return_value=True) as rcon:
            self.call(6, 14, ds_args(1, mmstart_ai))
        cmds = [c.args[2] for c in rcon.call_args_list]
        self.assertIn('set scr_codol_botfill 12', cmds)
        self.assertEqual(cmds[-1], 'fast_restart')
        # Explicit Bot Count set -> AI Toggle does not overwrite botfill
        self.handler.server.custom_room_options = {'bots': 6, 'botfill': 0}
        with mock.patch.object(mm, 'send_rcon', return_value=True) as rcon:
            self.call(6, 14, ds_args(1, mmstart_ai))
        cmds = [c.args[2] for c in rcon.call_args_list]
        self.assertIn('set scr_codol_bots 6', cmds)
        self.assertIn('set scr_codol_botfill 0', cmds)

    def test_mmstart_applies_the_room_legacy_weapon_switch(self):
        self.handler.server.custom_room_options = {'legacy': 1, 'cheats': 1, 'bots': 2}
        self.call(21, 1, ADVERTISE)
        self.search()
        with mock.patch.object(mm, 'send_rcon', return_value=True) as rcon:
            self.call(6, 14, ds_args(1, MMSTART))
        commands = [c.args[2] for c in rcon.call_args_list]
        self.assertIn('set sv_cheats 1', commands)
        self.assertIn('set scr_codol_bots 2', commands)
        self.assertIn('set bg_legacyTimings 1', commands)
        self.assertIn('set bg_legacyAnims 1', commands)
        self.assertIn('set bg_legacyDoubleTap 1', commands)
        self.assertIn('set bg_weaponSwapStyle 1', commands)

    def test_mmstart_follows_a_map_change_after_the_search(self):
        # Ready on mp_highrise/cha put the server there; the room then switched to mp_raid/dm
        # while the client loaded mp_raid (live 2026-12-04): the start must move the server too
        self.call(21, 1, ADVERTISE)                             # cha on mp_highrise
        self.search()
        self.handler.room_choice = ('mp_raid', 'dm')
        with mock.patch.object(mm, 'prepare_server', return_value='restarted') as prepared, \
                mock.patch.object(mm, 'send_rcon', return_value=True) as rcon:
            self.call(6, 14, ds_args(1, MMSTART))
        self.assertEqual(prepared.call_args.args[2:], ('mp_raid', 'dm'))
        self.assertEqual(self.handler.prepared, ('mp_raid', 'dm'))
        commands = [c.args[2] for c in rcon.call_args_list]
        self.assertFalse(any(c.startswith('map ') for c in commands), commands)
        self.assertEqual(commands[0], 'scr_dm_timelimit 20')

    def test_mmstart_follows_a_map_change_on_the_rooms_own_server(self):
        class OwnServer:
            addr = ('127.0.0.1', 28971)
            password = 'cpw'

            def __init__(self):
                self.ensured = None

            def owns(self, addr):
                return tuple(addr) == self.addr

            def ensure(self, map_name, mode, cheats=False):
                self.ensured = (map_name, mode, cheats)
                return self.addr, self.password, 'started'

        custom = OwnServer()
        self.handler.server.game_server = None
        self.handler.server.custom_games = custom
        self.call(21, 1, ADVERTISE)
        self.search()                                           # the room's server on mp_highrise/cha
        self.handler.room_choice = ('mp_raid', 'dm')
        with mock.patch.object(mm, 'send_rcon', return_value=True) as rcon:
            self.call(6, 14, ds_args(1, MMSTART))
        self.assertEqual(custom.ensured, ('mp_raid', 'dm', False))
        self.assertEqual(self.handler.prepared, ('mp_raid', 'dm'))
        commands = [c.args[2] for c in rcon.call_args_list]
        self.assertFalse(any(c.startswith('map ') for c in commands), commands)
        self.assertEqual({c.args[0] for c in rcon.call_args_list}, {custom.addr})

    def test_devmap_room_keeps_the_devmap_map(self):
        # the client's devmap: its room names the room's default map and no mode; the server keeps mp_nuked / war
        import tempfile, pathlib
        with tempfile.TemporaryDirectory() as tmp:
            path = pathlib.Path(tmp) / 'private_server.txt'
            path.write_text('127.0.0.1 28970 secret mp_nuked war\n', encoding='utf-8')
            with mock.patch.object(lobby, 'PRIVATE_SERVER', path), \
                    mock.patch.object(mm, 'query_status', return_value={'mapname': 'mp_nuked'}):
                self.call(21, 1, ADVERTISE)                     # cha on mp_highrise
                self.search()
                self.assertEqual(self.prepare_call.args[:4], (('127.0.0.1', 28970), 'secret', 'mp_nuked', 'war'))
                self.assertEqual(self.prepare_call.kwargs['map_command'], 'devmap')
                with mock.patch.object(mm, 'send_rcon', return_value=True) as rcon:
                    self.call(6, 14, ds_args(1, MMSTART))       # names mp_highrise / cha
                self.assertEqual(rcon.call_args_list[0].args[1:], ('secret', 'scr_war_timelimit 20'))
                self.assertFalse(any(c.args[2].startswith('map ') for c in rcon.call_args_list))

    def test_private_override_file_forms(self):
        import tempfile, pathlib
        alive = lambda server, timeout: True
        with tempfile.TemporaryDirectory() as tmp:
            path = pathlib.Path(tmp) / 'p.txt'
            path.write_text('127.0.0.1 28970 pw\n', encoding='utf-8')
            self.assertEqual(mm.private_override(path, alive), (('127.0.0.1', 28970), 'pw', None))
            path.write_text('127.0.0.1 28970 - mp_nuked war\n', encoding='utf-8')
            self.assertEqual(mm.private_override(path, alive), (('127.0.0.1', 28970), '', ('mp_nuked', 'war')))
            path.write_text('127.0.0.1 28970 pw mp;quit war\n', encoding='utf-8')
            self.assertEqual(mm.private_override(path, alive)[2], None)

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

    def test_prepare_server_refuses_zone_category_change(self):
        for old_map, old_mode, map_name, mode in (
            ('za_island', 'zarena', 'zm_asylum_sh', 'zm'),
            ('mp_nuked', 'war', 'mp_battlecity', 'dmz'),
            ('mp_battlecity', 'dmz', 'mp_nuked', 'war'),
        ):
            with self.subTest(old_mode=old_mode, mode=mode):
                sent = []
                result = mm.prepare_server(('h', 1), 'pw', map_name, mode, timeout=5,
                                           status=lambda s: {'mapname': old_map, 'g_gametype': old_mode},
                                           rcon=lambda *a: sent.append(a), clock=iter(range(100)).__next__,
                                           sleep=lambda t: None)
                self.assertEqual(result, 'failed')
                self.assertEqual(sent, [])

    def test_prepare_server_rejects_wrong_gametype_after_load(self):
        states = iter([{'mapname': 'mp_dome', 'g_gametype': 'dm'}, {'mapname': 'mp_nuked', 'g_gametype': 'war'}])
        result = mm.prepare_server(('h', 1), 'pw', 'mp_nuked', 'dm', timeout=10, status=lambda s: next(states),
                                   rcon=lambda *a: True, clock=iter(range(0, 100)).__next__,
                                   sleep=lambda t: None)
        self.assertEqual(result, 'failed')

    def test_prepare_server_map_missing(self):
        clock = iter(range(100))
        result = mm.prepare_server(('h', 1), 'pw', 'mp_hardhat_sh', 'dm', timeout=20,
                                   status=lambda s: {'mapname': 'mp_nuked', 'g_gametype': 'dm'},
                                   rcon=lambda *a: None, clock=lambda: next(clock), sleep=lambda s: None)
        self.assertEqual(result, 'failed')

    def test_zombies_room_goes_to_zm_server(self):
        self.handler.server.zm_game_server = ('127.0.0.1', 28966)
        self.call(21, 1, ADVERTISE)
        self.handler.room_choice = ('zm_prototype_sh', 'zm')
        with mock.patch.object(mm, 'query_status',
                               return_value={'mapname': 'zm_prototype_sh', 'g_gametype': 'zm'}):
            reply = self.search()
        self.assertEqual(self.prepare_call.args[:4], (('127.0.0.1', 28966), 'pw', 'zm_prototype_sh', 'zm'))
        self.assertEqual(self.handler.match_server, ('127.0.0.1', 28966))
        self.assertEqual(len(reply), 1)
        # an mp room still goes to --game-server
        self.handler.room_choice = ('mp_dome', 'dm')
        self.search()
        self.assertEqual(self.prepare_call.args[0], ('127.0.0.1', 28963))

    def test_random_map_zombies_follows_the_zm_server_map(self):
        import tempfile, pathlib
        # live 2026-12-03: a Random Map Zombie Siege room (map_crc 0xFFFFFFFF) must not send a map change to the
        # fixed ZM server; it plays the map the server already runs.
        self.handler.server.zm_game_server = ('127.0.0.1', 28966)
        self.call(21, 1, ADVERTISE)
        self.handler.room_session = dict(self.handler.room_session, map_crc=0xFFFFFFFF, mode_crc=3615625517,
                                         playlist=236)
        with tempfile.TemporaryDirectory() as d:
            (pathlib.Path(d) / 'mp_playlists_shipRetail_release.info').write_text(self.PLAYLISTS)
            with mock.patch.object(lobby, 'PUBLISHER_ROOT_319', pathlib.Path(d)), \
                    mock.patch.object(mm, 'query_status',
                                      return_value={'mapname': 'zm_sumpf_sh', 'g_gametype': 'zm'}):
                reply = self.search()
        self.assertEqual(len(reply), 1)
        self.assertEqual(self.prepare_call.args[:4], (('127.0.0.1', 28966), 'pw', 'zm_sumpf_sh', 'zm'))
        self.assertIn('zm_server_map_used', [name for name, _ in self.events])

    def test_zombie_room_naming_another_map_gets_no_server(self):
        # a specific zm map against a server running another one: no rcon map change (it wedges codoMP_319)
        self.handler.server.zm_game_server = ('127.0.0.1', 28966)
        self.call(21, 1, ADVERTISE)
        self.handler.room_choice = ('zm_factory_sh', 'zm')
        with mock.patch.object(mm, 'query_status',
                               return_value={'mapname': 'zm_asylum_sh', 'g_gametype': 'zm'}):
            self.assertEqual(self.search(), [])
        self.assertIsNone(self.prepare_call)
        self.assertIn('zm_server_map_mismatch', [name for name, _ in self.events])

    def on_demand(self):
        """--game-server auto: no fixed server, a stub custom game manager."""
        calls = []

        class Custom:
            addr = ('127.0.0.1', 28971)
            password = 'r1cfresh'

            def owns(self, addr):
                return tuple(addr) == self.addr

            def ensure(self, map_name, mode, cheats=False):
                calls.append((map_name, mode))
                return self.addr, self.password, 'started'

        self.handler.server.game_server = None
        self.handler.server.custom_games = Custom()
        return calls

    def test_custom_game_starts_only_on_search_not_room_setup(self):
        calls = self.on_demand()
        self.call(21, 1, ADVERTISE)
        self.call(21, 12, UPDATE)
        self.assertEqual(calls, [])                             # entering/updating a room never spawns the server
        reply = self.search()
        self.assertEqual(calls, [('mp_village', 'dm')])
        self.assertIsNone(self.prepare_call)                    # started on the map: no rcon map change
        self.assertEqual(self.handler.match_server, ('127.0.0.1', 28971))
        self.assertEqual(len(reply), 1)
        prepared = [kw for name, kw in self.events if name == 'server_prepared']
        self.assertEqual((prepared[-1]['state'], prepared[-1]['on_demand']), ('started', True))
        # mmstart on that server uses its own rcon password
        with mock.patch.object(mm, 'send_rcon', return_value=True) as rcon:
            self.call(6, 14, ds_args(reply[0][6][1], MMSTART))
        self.assertTrue(rcon.call_args_list)
        self.assertEqual({c.args[:2] for c in rcon.call_args_list}, {(('127.0.0.1', 28971), 'r1cfresh')})
        # its mmstart names mp_highrise / cha; the server stays on the map it was started on (no map command)
        cmds = [c.args[2] for c in rcon.call_args_list]
        self.assertEqual(cmds[0], 'scr_dm_timelimit 20')
        self.assertFalse(any(c.startswith('map ') for c in cmds), cmds)

    def test_room_config_message_does_not_spawn_custom_server_before_ready(self):
        import hashlib
        import hmac
        import socket
        import tempfile
        import threading
        import time
        from pathlib import Path
        from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
        from local_auth.profiles import ProfileStore
        from local_auth.server import make_server
        from tests.test_lobby import P, client_body

        spawn_calls = []

        class StubCustom:
            addr = ('127.0.0.1', 28971)
            password = 'r1c'

            def owns(self, addr):
                return tuple(addr) == self.addr

            def ensure(self, map_name, mode, cheats=False):
                spawn_calls.append((map_name, mode))
                return self.addr, self.password, 'started'

        def read_exact(conn, length):
            buf = b''
            while len(buf) < length:
                chunk = conn.recv(length - len(buf))
                self.assertTrue(chunk, 'Premature TCP close')
                buf += chunk
            return buf

        with tempfile.TemporaryDirectory() as directory:
            player = ProfileStore(Path(directory) / 'profiles.db').get_or_create('ReadyOnly')
            auth = make_server(player, port=0)
            token = b'R' * 128
            auth.sessions[token] = {'profile': player, 'expires': time.time() + 300,
                                    'iv_seed': 7, 'title_id': 1002}
            events = []
            server = lobby.make_lobby_server(auth, port=0, game_server=None,
                                             event=lambda kind, **kw: events.append((kind, kw)))
            server.custom_games = StubCustom()
            thread = threading.Thread(target=server.serve_forever, daemon=True)
            thread.start()
            try:
                with socket.create_connection(server.server_address, timeout=3) as conn:
                    # 3.19 client header (last version = 220)
                    init_319 = P[:12] + struct.pack('<I', 220) + P[16:]
                    conn.sendall(init_319)
                    header = read_exact(conn, 26)
                    prefix = bytes.fromhex('95000000ab82') + client_body(seed=7, ticket=token)
                    th = hashlib.sha1(init_319[8:] + header + prefix).digest()
                    prk = hmac.digest(th, player.auth_key, 'sha1')
                    challenge = hmac.digest(prk, b'CLIENTCHAL\x01', 'sha1')[:16]
                    conn.sendall(prefix + challenge[:8])
                    read_exact(conn, 14)

                    previous = b''
                    material = b''
                    for counter in range(1, 5):
                        previous = hmac.digest(prk, previous + b'BDDATA' + bytes([counter]), 'sha1')
                        material += previous
                    c2s_mac, c2s_aes = material[:20], material[40:56]

                    def send_rpc(counter, service, task, args):
                        app = bytes([service, 3, task]) + args
                        plain = struct.pack('<I', len(app)) + b'\x86' + app
                        plain += bytes((-len(plain)) % 16)
                        iv = bytes(16)
                        enc = Cipher(algorithms.AES(c2s_aes), modes.CBC(iv)).encryptor()
                        ct = enc.update(plain) + enc.finalize()
                        hdr = struct.pack('<I', 30 + len(ct)) + b'\xab\x85' + struct.pack('<I', counter) + iv + ct
                        conn.sendall(hdr + hmac.digest(c2s_mac, hdr, 'sha1')[:8])

                    # 21/1 advertise room, then 11/4 room settings (mp_dome / dm) — still NOT Ready
                    send_rpc(1, 21, 1, ADVERTISE)
                    send_rpc(2, 11, 4, RoomMessageTests.SETTINGS[:15 + 0x71 + 4])
                    deadline = time.monotonic() + 3.0
                    while time.monotonic() < deadline:
                        if any(k == 'room_choice' for k, _ in events):
                            break
                        time.sleep(0.02)
                    self.assertIn(('room_choice', {'player': 'ReadyOnly', 'map': 'mp_dome', 'mode': 'dm'}), events)
                    self.assertEqual(spawn_calls, [])           # server must NOT execute before Ready

                    # Now player hits Ready (11/4 typeId 16 ready=1) -> READY_CONSENT -> 21/5 search spawns server
                    ready_args = bytes.fromhex('0a71a49b00382a24d01308100000000c000000020200000008000000800800080100000000')
                    with mock.patch.object(lobby, 'match_session', return_value=(b'I' * 8, b'K' * 16)):
                        send_rpc(3, 11, 4, ready_args)
                        send_rpc(4, 21, 5, b'')
                        deadline = time.monotonic() + 3.0
                        while time.monotonic() < deadline:
                            if any(k == 'server_search_answered' for k, _ in events):
                                break
                            time.sleep(0.02)
                    self.assertEqual(spawn_calls, [('mp_dome', 'dm')])
            finally:
                server.shutdown()
                server.server_close()
                thread.join(3)
                auth.server_close()

    def test_custom_game_without_a_map_gets_no_server(self):
        calls = self.on_demand()
        self.handler.room_session = {'map_crc': 0xFFFFFFFF, 'mode_crc': 1, 'capacity': 12, 'playlist': 0}
        with mock.patch.object(mm, 'query_status', return_value={'mapname': 'mp_raid', 'g_gametype': 'war'}):
            self.assertEqual(self.search(), [])
        self.assertEqual(calls, [])

    def test_custom_game_failure_is_no_server(self):
        self.on_demand()

        def fail(map_name, mode, cheats=False):
            raise RuntimeError('did not start')
        self.handler.server.custom_games.ensure = fail
        self.call(21, 1, ADVERTISE)
        self.assertEqual(self.search(), [])
        self.assertIn('server_search_failed', [name for name, _ in self.events])

    def test_custom_zombies_starts_on_demand_or_uses_zm_server(self):
        calls = self.on_demand()
        self.call(21, 1, ADVERTISE)
        self.handler.room_choice = ('zm_prototype_sh', 'zm')
        self.assertEqual(len(self.search()), 1)
        self.assertEqual(calls, [('zm_prototype_sh', 'zm')])
        calls.clear()
        self.handler.server.zm_game_server = ('127.0.0.1', 28966)
        with mock.patch.object(mm, 'query_status',
                               return_value={'mapname': 'zm_prototype_sh', 'g_gametype': 'zm'}):
            self.assertEqual(len(self.search()), 1)
        self.assertEqual(self.prepare_call.args[:2], (('127.0.0.1', 28966), 'pw'))
        self.assertEqual(calls, [])

    def test_zarena_starts_on_demand_on_chosen_map(self):
        calls = self.on_demand()
        self.call(21, 1, ADVERTISE)
        self.handler.room_choice = mm.room_choice(b'\x00za_island\x00zarena\x00')
        self.assertEqual(len(self.search()), 1)
        self.assertEqual(calls, [('za_island', 'zarena')])

    def test_dmz_starts_on_demand_on_chosen_map(self):
        calls = self.on_demand()
        self.call(21, 1, ADVERTISE)
        self.handler.room_choice = mm.room_choice(b'\x00mp_battlecity\x00dmz\x00')
        self.assertEqual(len(self.search()), 1)
        self.assertEqual(calls, [('mp_battlecity', 'dmz')])
        self.assertEqual(mm.zone_class('dmz'), 'dmz')
        self.assertIn('dmz', mm.KNOWN_MODES)
        self.assertNotIn('dmz', mm.UNSUPPORTED_MODES)

    def test_survival_room_keeps_the_session_zone_from_settings_or_crc(self):
        calls = self.on_demand()
        map_name, mode = 'coop_survival_mp_firingrange', 'coop'
        self.handler.room_session = {'map_crc': mm.name_crc(map_name), 'mode_crc': mm.name_crc(mode),
                                     'capacity': 4, 'playlist': 0}
        self.assertEqual(len(self.search()), 1)
        self.assertEqual(calls, [(map_name, mode)])

        calls.clear()
        self.handler.room_choice = mm.room_choice(b'\x00coop_survival_mp_raid\x00coop\x00')
        self.assertEqual(len(self.search()), 1)
        self.assertEqual(calls, [('coop_survival_mp_raid', 'coop')])

    def test_map_command_room_is_readied_and_starts_on_its_map(self):
        import threading
        from local_auth import control
        calls = self.on_demand()
        server = self.handler.server
        server.private_lock = threading.Lock()
        server.private_record, server.private_inactive_since = None, 0.0
        job = control.Job('c1', 'custom_game')
        server.custom_record = {'choice': ('mp_overgrown', 'dm'), 'job': job, 'active': True}
        self.handler.user_id, self.handler.channel_id = 7, 9
        results, pushes = self.call(21, 1, ADVERTISE)                  # the room names mp_highrise / cha
        self.assertEqual(len(pushes), 1)                                # Ready consent from the backend
        self.assertEqual(len(self.search()), 1)
        self.assertEqual(calls, [('mp_overgrown', 'dm')])
        self.assertEqual([s for _, s, _ in job.states], ['prepared'])

    def test_devmap_wins_over_on_demand(self):
        import tempfile, pathlib
        calls = self.on_demand()
        with tempfile.TemporaryDirectory() as tmp:
            path = pathlib.Path(tmp) / 'private_server.txt'
            path.write_text('127.0.0.1 28970 secret mp_nuked war\n', encoding='utf-8')
            with mock.patch.object(lobby, 'PRIVATE_SERVER', path), \
                    mock.patch.object(mm, 'query_status', return_value={'mapname': 'mp_nuked'}):
                self.call(21, 1, ADVERTISE)
                self.search()
        self.assertEqual(self.prepare_call.args[:2], (('127.0.0.1', 28970), 'secret'))
        self.assertEqual(calls, [])

    PLAYLISTS = ('version 2712\ngametype zm\nname MPUI_ZOMBIE\nscript zm\nplaylist 244\ncategory 22\n'
                 'name english "Factory - Normal"\nrule 3265 4\nzm_factory_sh,zm,1\n'
                 'playlist 236\ncategory 22\nname english "Random Map - Normal"\nzm_asylum_sh,zm,1\n'
                 'zm_prototype_sh,zm,1\nplaylist 31\ncategory 102\nmp_crash_tropical,ffa,1\n')

    def test_playlist_choice(self):
        import tempfile, os
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, 'pl.info')
            with open(path, 'w') as f:
                f.write(self.PLAYLISTS)
            self.assertEqual(mm.playlist_choice(path, 244), ('zm_factory_sh', 'zm'))
            self.assertEqual(mm.playlist_choice(path, 31), ('mp_crash_tropical', 'ffa'))
            self.assertIn(mm.playlist_choice(path, 236), [('zm_asylum_sh', 'zm'), ('zm_prototype_sh', 'zm')])
            self.assertIsNone(mm.playlist_choice(path, 999))
            # no publisher file on disk: matchmaking319 falls back to the clean-room playlists
            from local_auth.publisher319 import build_playlists_text
            builtin = os.path.join(d, 'builtin.info')
            with open(builtin, 'w') as f:
                f.write(build_playlists_text())
            missing = os.path.join(d, 'missing.info')
            for playlist in (244, 31, 236, 999):
                self.assertEqual(mm.playlist_choice(missing, playlist), mm.playlist_choice(builtin, playlist))
            self.assertIsNone(mm.playlist_choice(missing, 999))
        self.assertIsInstance(mm.parse_session(ADVERTISE, 1)['playlist'], int)

    def test_zombie_siege_room_resolved_by_playlist(self):
        # live 2026-11-18: Zombie Siege / Factory - Normal advertises map 0xFFFFFFFF, a mode crc no name matches and
        # playlist 244; the backend used to fall back to what the multiplayer server ran (Zombie Hunter -> 181)
        import tempfile, pathlib
        self.handler.server.zm_game_server = ('127.0.0.1', 28966)
        self.call(21, 1, ADVERTISE)
        self.handler.room_session = dict(self.handler.room_session, map_crc=0xFFFFFFFF, mode_crc=3615625517,
                                         playlist=244)
        with tempfile.TemporaryDirectory() as d:
            (pathlib.Path(d) / 'mp_playlists_shipRetail_release.info').write_text(self.PLAYLISTS)
            with mock.patch.object(lobby, 'PUBLISHER_ROOT_319', pathlib.Path(d)), \
                    mock.patch.object(mm, 'query_status', return_value={'mapname': 'zm_factory_sh',
                                                                         'g_gametype': 'zm'}):
                reply = self.search()
        self.assertEqual(self.prepare_call.args[:4], (('127.0.0.1', 28966), 'pw', 'zm_factory_sh', 'zm'))
        self.assertEqual(len(reply), 1)
        self.assertEqual(self.handler.prepared, ('zm_factory_sh', 'zm'))
        self.assertIn('room_playlist_resolved', [name for name, _ in self.events])

    def test_unsupported_mode_from_server_state_gets_no_server(self):
        # "any" room, no playlist we know: the fallback would take an unsupported mode the server happens to run
        import tempfile, pathlib
        self.call(21, 1, ADVERTISE)
        self.handler.room_session = dict(self.handler.room_session, map_crc=0xFFFFFFFF, mode_crc=3615625517,
                                         playlist=0)
        with tempfile.TemporaryDirectory() as d:
            with mock.patch.object(lobby, 'PUBLISHER_ROOT_319', pathlib.Path(d)), \
                    mock.patch.object(mm, 'query_status', return_value={'mapname': 'mp_deathmarch_chap1',
                                                                         'g_gametype': 'zsurv'}):
                self.assertEqual(self.search(), [])
        self.assertIsNone(self.prepare_call)

    def test_unsupported_mode_gets_no_server(self):
        # an unsupported mode (zsurv) gets no server and an mmstart naming it changes nothing
        self.call(21, 1, ADVERTISE)
        self.handler.room_choice = ('mp_deathmarch_chap1', 'zsurv')
        self.assertEqual(self.search(), [])
        self.assertIsNone(self.prepare_call)
        self.assertIn('room_mode_unsupported', [name for name, _ in self.events])
        # and an mmstart naming it changes nothing on the server
        with mock.patch.object(mm, 'send_rcon', return_value=True) as rcon:
            self.call(6, 14, ds_args(1, 'mmstart sv_resetServer; g_gametype zsurv; map mp_deathmarch_chap1;'))
        rcon.assert_not_called()
        self.assertIn('match_start_refused', [name for name, _ in self.events])

    def test_zhunt_mode_is_supported(self):
        self.assertIn('zhunt', mm.KNOWN_MODES)
        self.assertNotIn('zhunt', mm.UNSUPPORTED_MODES)
        self.assertIn('tdmz', mm.KNOWN_MODES)
        self.assertNotIn('tdmz', mm.UNSUPPORTED_MODES)
        self.assertEqual(mm.zone_class('zhunt'), 'zhunt')
        self.assertEqual(mm.zone_class('tdmz'), 'dmz')
        # Crossing between mp and zhunt must refuse live rcon reuse so a fresh process mounts zhunt zones.
        res = mm.prepare_server(
            ('127.0.0.1', 28969), 'pw', 'mp_deathmarch_chap1', 'zhunt',
            status=lambda addr, timeout=0.5: {'mapname': 'mp_nuked', 'g_gametype': 'war'},
            rcon=lambda *a: (_ for _ in ()).throw(AssertionError('rcon must not be called')),
        )
        self.assertEqual(res, 'failed')

    def test_shared_server_room_for_another_map_gets_no_server(self):
        # --shared-game-server: no rcon, and a room for another map than the server runs gets no server (the client
        # would load the room's map against the server's: WIN_MAPBSP_ERROR)
        self.handler.server.prepare_game_server = False
        self.call(21, 1, ADVERTISE)
        self.call(21, 12, UPDATE)                                # the room asks for mp_village / dm
        with mock.patch.object(mm, 'query_status', return_value={'mapname': 'mp_nuked', 'g_gametype': 'war'}), \
                mock.patch.object(mm, 'send_rcon', return_value=True) as rcon:
            reply = self.search()
        self.assertEqual(reply, [])
        self.assertIsNone(self.prepare_call)
        rcon.assert_not_called()
        self.assertIn('room_map_differs_shared_server', [name for name, _ in self.events])

    def test_shared_server_room_on_its_map_joins_without_rcon(self):
        self.handler.server.prepare_game_server = False
        self.call(21, 1, ADVERTISE)
        self.call(21, 12, UPDATE)                                # mp_village / dm
        with mock.patch.object(mm, 'query_status', return_value={'mapname': 'mp_village', 'g_gametype': 'dm'}), \
                mock.patch.object(mm, 'send_rcon', return_value=True) as rcon:
            reply = self.search()
            self.assertEqual(len(reply), 1)
            self.assertIsNone(self.prepare_call)
            self.call(6, 14, ds_args(reply[0][6][1], MMSTART))
        rcon.assert_not_called()
        self.assertIn('match_start_not_owned', [name for name, _ in self.events])

    def test_game_server_is_owned_by_default(self):
        del self.handler.server.prepare_game_server
        self.assertTrue(lobby.LobbyHandler._owned(self.handler, ('127.0.0.1', 28963)))

    def test_zombies_server_is_always_owned(self):
        self.handler.server.prepare_game_server = False
        self.handler.server.zm_game_server = ('127.0.0.1', 28966)
        handler = self.handler
        self.assertTrue(lobby.LobbyHandler._owned(handler, ('127.0.0.1', 28966)))
        self.assertFalse(lobby.LobbyHandler._owned(handler, ('127.0.0.1', 28963)))
        self.assertTrue(lobby.LobbyHandler._owned(handler, ('127.0.0.1', 28970),
                                                  (('127.0.0.1', 28970), 'pw', None)))
        handler.server.prepare_game_server = True
        self.assertTrue(lobby.LobbyHandler._owned(handler, ('127.0.0.1', 28963)))

    def test_failed_map_gives_no_server(self):
        self.call(21, 1, ADVERTISE)
        self.assertEqual(self.search(prepare='failed'), [])

    def test_crc_names(self):
        self.assertEqual(mm.name_for_crc(MP_VILLAGE, mm.KNOWN_MAPS), 'mp_village')
        self.assertEqual(mm.name_for_crc(CHA, mm.KNOWN_MODES), 'cha')
        self.assertIsNone(mm.name_for_crc(1, mm.KNOWN_MAPS))

    def test_zombies_names(self):
        import tempfile, os, zlib
        # a Zombie Siege room names zm_prototype_sh / zm by CRC; both must resolve
        self.assertEqual(mm.name_for_crc(zlib.crc32(b'zm_prototype_sh'), mm.KNOWN_MAPS), 'zm_prototype_sh')
        self.assertEqual(mm.name_for_crc(zlib.crc32(b'zm'), mm.KNOWN_MODES), 'zm')
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, 'pl.info')
            with open(path, 'w') as f:
                f.write('gametype zm\nname MPUI_ZOMBIE\nscript zm\nplaylist 1\nzm_asylum_sh,zm,1\nmp_dome,dm,1\n')
            maps, modes = mm.names_from_playlists(path)
        self.assertEqual(maps, {'zm_asylum_sh', 'mp_dome'})
        self.assertIn('zm', modes)
        # a settings message naming a zm map (bit-packed names: unshifted here)
        self.assertEqual(mm.room_choice(b'\x00\x00zm_sumpf_sh\x00zm\x00\x00'), ('zm_sumpf_sh', 'zm'))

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

    def test_quickmatch_playlist_starts_asylum_server(self):
        import pathlib
        import tempfile
        calls = self.on_demand()
        args = playlist_search_args(312)
        with tempfile.TemporaryDirectory() as d:
            (pathlib.Path(d) / 'mp_playlists_shipRetail_release.info').write_text(
                'version 2712\ngametype zm\nplaylist 312\ncategory 107\n'
                'name english "Asylum - Normal"\nmaxparty 4\nzm_asylum_sh,zm,1\n')
            with mock.patch.object(lobby, 'PUBLISHER_ROOT_319', pathlib.Path(d)), \
                    mock.patch.object(lobby, 'match_session', return_value=(b'I' * 8, b'K' * 16)):
                results, pushes = self.call(21, 5, args)
        self.assertEqual(pushes, [])
        self.assertEqual(calls, [('zm_asylum_sh', 'zm')])
        self.assertEqual(len(results), 1)
        values = mm.read_tagged(results[0])
        self.assertEqual((values[20][1], values[26][1]), (mm.name_crc('zm_asylum_sh'), mm.name_crc('zm')))
        self.assertIn('room_search_playlist', [name for name, _ in self.events])
        self.assertIn('room_playlist_resolved', [name for name, _ in self.events])
        self.assertEqual(self.handler.prepared, ('zm_asylum_sh', 'zm'))

    def test_deleted_room_is_not_searched(self):
        self.call(21, 1, ADVERTISE)
        self.call(21, 3, b'')
        with mock.patch.object(lobby, 'match_session') as session:
            results, _ = self.call(21, 5, b'')
        self.assertEqual(results, ())
        session.assert_not_called()

    def test_firing_range_training_routing_and_level_map(self):
        self.assertIn('coop_train_mp_firingrange', mm.KNOWN_MAPS)
        self.assertIn('coop_training_mp_cargoship', mm.KNOWN_MAPS)
        self.assertEqual(mm.level_map('coop_train_mp_firingrange'), 'mp_firingrange')
        self.assertEqual(mm.level_map('coop_training_mp_cargoship'), 'mp_cargoship')
        self.assertEqual(mm.level_map('coop_survival_mp_raid'), 'mp_raid')
        self.assertEqual(mm.room_choice(b'\x00coop_train_mp_firingrange\x00coop\x00'),
                         ('coop_train_mp_firingrange', 'coop'))
        self.assertEqual(mm.room_choice(b'\x00coop_training_mp_cargoship\x00coop\x00'),
                         ('coop_training_mp_cargoship', 'coop'))
        sent = []
        statuses = iter([
            {'mapname': 'mp_nuked', 'g_gametype': 'war'},
            {'mapname': 'mp_firingrange', 'g_gametype': 'coop'},
        ])
        res = mm.prepare_server(
            ('127.0.0.1', 28962), 'pw', 'coop_train_mp_firingrange', 'coop',
            status=lambda _s: next(statuses),
            rcon=lambda _s, _p, cmd: sent.append(cmd),
            sleep=lambda _d: None,
        )
        self.assertEqual(res, 'loaded')
        self.assertIn('set fs_game coop', sent)
        self.assertIn('set codol_sessionMap coop_train_mp_firingrange', sent)
        self.assertIn('map mp_firingrange', sent)


if __name__ == '__main__':
    unittest.main()
