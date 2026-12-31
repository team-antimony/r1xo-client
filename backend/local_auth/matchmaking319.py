"""Room sessions, server search and server messages for the 3.19.26.22 client.

The flow and message layouts were established from live traffic against a third-party 3.19 platform (Ember
Forge) and from the client's own readers; no third-party source code is used.

The 3.19 client starts a match itself; it never waits for a StartGame room push (seen live against Ember Forge's
platform, 2026-11-17, client plaintext captured at the client's own send/receive):

  21/1   advertise the room as a session (its own session record, below)      -> one result: 8-byte session id
  21/12  update that session (after every room change)                          -> empty success
  21/3   delete it (room left)                                                  -> empty success
  21/5   matchmaking search for a server                                        -> the server's session record
  6/14   "server messages" to that session's host: `mmbook <ver> <id> 0`, then
         `mmstart <server commands>`, then `mmban`                              -> empty success each; the host
         answers mmbook with a push "mmbook accepted"
  then the client joins the address in the record over UDP.

The client gives up about 30 s after 21/5 (telemetry `MatchMaking|...|cancel|33`), so the server must already be
running when the search is answered.

Session record (bdByteBuffer, tags as in frames.py; 7 = signed 32-bit):
  blob bdCommonAddr (67 bytes: 11 x {IPv4, u16 port}, NAT byte), [blob 8-byte session id: results only],
  u32 0, u32 capacity, u32 used, str host name, u64 host id, str host name, i32 game id 0xD692ADAB, i32, i32,
  u32, i32 x3, blob 16-byte security key, i32 x4, i32 map CRC32, i32 x5, i32 mode CRC32, u64 room channel, i32 x5.
The session id + security key are what the server's connect cookie checks (the same pair the QA StartGame push
carries), so they come from match_session().
"""
import base64
import socket
import struct

from .frames import TAG_BLOB, TAG_STRING, TAG_UINT8, TAG_UINT32, TAG_UINT64, w_blob, w_str, w_u32, w_u64
from .rooms import RETAIL_319_ADDR_SLOTS

SESSION_SERVICE = 21
ADVERTISE_TASK = 1
DELETE_TASK = 3
SEARCH_TASK = 5
UPDATE_TASK = 12
DS_SERVICE = 6
DS_MESSAGE_TASK = 14

TAG_INT32 = 7
TAG_NULL = 20
FILTER_ARRAY_MARKER = 107  # TAG_UINT8 value `100 + TAG_INT32`, the shared MatchMakingQuery filter array header
GAME_ID = 0xD692ADAB
DS_PUSH_TYPE = 0x15
HOST_NAME = 'r1-mod server'

_FIXED = {1: 1, 2: 1, 3: 1, 4: 2, 5: 2, 6: 4, TAG_INT32: 4, TAG_UINT32: 4, 9: 8, TAG_UINT64: 8, 13: 4, 14: 8}


def read_tagged(data):
    """bdByteBuffer -> [(tag, value)]: ints for fixed tags, str for strings, bytes for blobs. Stops at a 0 byte or
    an unknown tag."""
    out = []
    i = 0
    while i < len(data):
        tag = data[i]
        i += 1
        if tag in _FIXED:
            size = _FIXED[tag]
            if i + size > len(data):
                raise ValueError('tagged value truncated')
            out.append((tag, int.from_bytes(data[i:i + size], 'little')))
            i += size
        elif tag == TAG_STRING:
            end = data.index(0, i)
            out.append((tag, data[i:end].decode('utf-8', 'replace')))
            i = end + 1
        elif tag == TAG_BLOB:
            if data[i] != TAG_UINT32:
                raise ValueError('blob without a length')
            size = struct.unpack_from('<I', data, i + 1)[0]
            blob = data[i + 5:i + 5 + size]
            if len(blob) != size:
                raise ValueError('blob truncated')
            out.append((tag, bytes(blob)))
            i += 5 + size
        elif tag == TAG_NULL:
            # bdByteBuffer null carries no payload and stands in for the 0x7FFFFFFF sentinel.
            out.append((tag, 0x7FFFFFFF))
        else:
            break
    return out


def w_i32(value):
    return bytes([TAG_INT32]) + struct.pack('<I', value & 0xFFFFFFFF)


def parse_search(args):
    """21/5 search args -> dict(query_type, fields, playlist) or None.

    The client writes three tagged u32s (query type, 0, result limit) followed inline by a
    MatchMaking query. A playlist query (type 3, FIND_LOBBIES_BY_PLAYLIST) serializes nine i32
    fields before the shared 16-entry filter array (tag 3 value 107). Field 24 of the query
    object (serializer order: 19, 21, 20, 22, 23, 24, 25, 26, 27) is the selected playlist id
    from dword_7B25A38; it is the sixth serialized field. The seventh is the playlist version
    (sub_761740; 2712 for the retail file). Tag 20 is the 0x7FFFFFFF "none" sentinel.
    """
    try:
        values = read_tagged(args)
    except (ValueError, IndexError):
        return None
    if len(values) < 4 or values[0][0] != TAG_UINT32:
        return None
    query_type = values[0][1]
    fields = []
    i = 3
    while i < len(values):
        tag, value = values[i]
        if tag == TAG_UINT8 and value == FILTER_ARRAY_MARKER:
            break
        if tag == TAG_INT32:
            fields.append(value)
        elif tag == TAG_NULL:
            fields.append(0x7FFFFFFF)
        else:
            return None
        i += 1
    if i >= len(values):
        return None
    playlist = None
    if query_type == 3 and len(fields) >= 6:
        pid = fields[5]
        if pid not in (0, 0x7FFFFFFF):
            playlist = pid
    return {'query_type': query_type, 'fields': fields, 'playlist': playlist}


def parse_session(args, task):
    """21/1 or 21/12 args -> dict(capacity, map_crc, mode_crc, channel), or None if the record does not read."""
    try:
        values = read_tagged(args)
    except (ValueError, IndexError):
        return None
    if task == UPDATE_TASK:
        # blob session id, u32 1, then the record
        if len(values) < 2 or values[0][0] != TAG_BLOB:
            return None
        values = values[2:]
    if not values or values[0][0] != TAG_BLOB:
        return None
    ints = [v for t, v in values[1:] if t == TAG_INT32]
    u32s = [v for t, v in values[1:] if t == TAG_UINT32]
    u64s = [v for t, v in values[1:] if t == TAG_UINT64]
    if len(ints) < 18 or len(u32s) < 2:
        return None
    # i32 order after the names: game id, 2, (u32), 3, (key), 4, map, 5, mode, (u64 channel), 5
    # ints[11] is the playlist file version (2712), ints[12] the id of the playlist the room is set to: a PvE room
    # advertises map 0xFFFFFFFF and a mode crc no name matches, but names its playlist (244 = Factory - Normal)
    return {'capacity': u32s[1], 'map_crc': ints[10], 'mode_crc': ints[16], 'playlist': ints[12],
            'channel': u64s[1] if len(u64s) > 1 else 0}


def playlist_choice(path, playlist_id, *, rng=None):
    """The (map, mode) a playlist of the playlists .info file plays; a "Random Map" playlist lists several maps and
    one is drawn. None when the file or the playlist is not there."""
    import random
    import re
    rng = rng or random
    try:
        with open(path, encoding='latin-1') as handle:
            text = handle.read()
    except OSError:
        from .publisher319 import build_playlists_text
        text = build_playlists_text()
    for pid, body in re.findall(r'^playlist (\d+)\r?\n(.*?)(?=^playlist \d+\r?$|\Z)', text, re.M | re.S):
        if int(pid) == playlist_id:
            entries = re.findall(r'^([a-z0-9_]+),([a-z0-9_]+),\d+[ \t]*\r?$', body, re.M)
            return rng.choice(entries) if entries else None
    return None


def server_addr(ip, port):
    """67-byte bdCommonAddr for a search result: the server in slot 0 and slot 10, the other slots zero, NAT byte 1
    (Ember Forge's form; the client's own advertised address uses 00FF00FF0000 for empty slots instead)."""
    entry = socket.inet_aton(ip) + struct.pack('<H', port)
    return entry + bytes(6 * (RETAIL_319_ADDR_SLOTS - 2)) + entry + b'\x01'


def build_session_result(ip, port, session_id, security_key, host_id, *, capacity=12, map_crc=0, mode_crc=0):
    """The one 21/5 result that points the client at ip:port."""
    if len(session_id) != 8 or len(security_key) != 16:
        raise ValueError('a session needs an 8-byte id and a 16-byte key')
    return (w_blob(server_addr(ip, port)) + w_blob(session_id)
            + w_u32(0) + w_u32(capacity) + w_u32(1)
            + w_str(HOST_NAME) + w_u64(host_id) + w_str(HOST_NAME)
            + w_i32(GAME_ID) + w_i32(0) * 2 + w_u32(0) + w_i32(0) * 3
            + w_blob(security_key)
            + w_i32(0) * 4 + w_i32(map_crc) + w_i32(0) * 5 + w_i32(mode_crc)
            + w_u64(0) + w_i32(0) * 5)


def parse_ds_message(args):
    """6/14 args -> (host id, text): u64 target, blob [u32 length][text]."""
    values = read_tagged(args)
    if len(values) < 2 or values[0][0] != TAG_UINT64 or values[1][0] != TAG_BLOB:
        raise ValueError('not a server message')
    blob = values[1][1]
    if len(blob) < 4:
        raise ValueError('server message truncated')
    size = struct.unpack_from('<I', blob)[0]
    return values[0][1], blob[4:4 + size].split(b'\0')[0].decode('utf-8', 'replace')


def build_ds_push(host_id, text):
    """-> (inner type, application) of the host's answer to a server message (e.g. "mmbook accepted")."""
    data = text.encode('utf-8')
    return 0x02, (w_u32(DS_PUSH_TYPE) + w_u64(host_id) + w_str(HOST_NAME)
                  + w_blob(struct.pack('<I', len(data)) + data))


ROOM_PUSH_319 = 8
READY_TYPE_ID = 16
# What Ember Forge's platform pushes to the room right after a member's Ready (logged as room consent); the client
# sends its server search (21/5) only after it (seen live 2026-11-17, twice, identical bytes).
READY_CONSENT = bytes([0x07, 0x44, 0x08])


def build_room_push_319(message, *, sender_id, sender_name, channel):
    """-> (inner type, application) of a 3.19 room message push: u32 8, u64 sender, str base64(name), u64 channel,
    blob [u32 length][message], u32 1 (Ember Forge's form; QA used push type 7 with the plain name)."""
    name = base64.b64encode(sender_name.encode('utf-8')).decode('ascii')
    return 0x02, (w_u32(ROOM_PUSH_319) + w_u64(sender_id) + w_str(name) + w_u64(channel)
                  + w_blob(struct.pack('<I', len(message)) + message) + w_u32(1))


CONFIG_TYPE_ID = 15
STARTGAME_TYPE_ID = 3


def flatten_room_parts(parts):
    """Room messages with nested manifolds (typeId 1) opened, at any depth: the 3.19 StartGame broadcast is
    manifold -> manifold -> typeId 3."""
    from .rooms import BitReader, MANIFOLD_TYPE_ID
    out = []
    for type_id, message in parts:
        if type_id != MANIFOLD_TYPE_ID:
            out.append((type_id, message))
            continue
        try:
            reader = BitReader(message)
            reader.bits(9)
            subs = []
            for _ in range(min(reader.bits(32), 64)):
                if reader.bits(1):
                    reader.bits(64)
                subs.append(bytes(reader.bits(8) for _ in range(min(reader.bits(32), 4096))))
        except ValueError:
            continue
        out.extend(flatten_room_parts([((BitReader(s).bits(9) >> 1) if s else 0, s) for s in subs]))
    return out


def room_choice(message):
    """A room settings message (typeId 15) -> (map, mode) named in it, or None. The names are bit-packed ASCII at
    some bit offset (e.g. 'da e0 be d0 ...' = 'mp_h...' shifted by one), so every shift is searched."""
    import re
    value = int.from_bytes(message, 'little')
    map_name = mode = None
    for shift in range(8):
        data = (value >> shift).to_bytes(len(message), 'little')
        found = re.search(rb'(?<![a-z0-9_])(?:coop_survival|coop_training|coop_train|mp|zm|za)_[a-z0-9_]{2,}', data)
        if found and not map_name:
            map_name = found.group().decode()
        found = re.search(rb'(?<![a-z_])(' + b'|'.join(m.encode() for m in (KNOWN_MODES + UNSUPPORTED_MODES)) + rb')\x00', data)
        if found and not mode:
            mode = found.group(1).decode()
    return (map_name, mode) if map_name and mode else None


def is_ready_on(type_id, message):
    """A room Ready message (typeId 16) with its flag set: bit 0 type-check, 8 bits type, then the ready bit."""
    if type_id != READY_TYPE_ID or len(message) < 2:
        return False
    return bool((int.from_bytes(message[:2], 'little') >> 9) & 1)


def _parse_post_options(options):
    """64-byte retail 3.19 sv_post_options blob -> dict of decoded fields.

    Offsets verified from cod319_1649370_unpacked.exe (0x5cf771..0x5cfda0, struct base edi+0x30):
      0x00 f32 modeTimeLimit          0x20 u16 playerMaxHealth
      0x04 u16 modeScoreLimit         0x22 u16 playerHealthRegenTime (ms)
      0x06 u8  modeRoundLimit         0x24 f32 playerHealthRegenRate
      0x07 u8  modeWinLimit           0x28 u8  teamFFType
      0x08 u8  modeRoundSwitch        0x29 u8  gameSpectateType
      0x09 u8  modeNumLives           0x2a u8  gameAllowKillCam
      0x0c f32 modePlayerRespawnDelay 0x2b u8  gameEnableHardcore
      0x10 f32 modeWaveRespawnDelay   0x2c u8  gameForceUAV
      0x14 f32 modeBombTimer          0x2d u8  gameOnlyHeadshots
      0x18 f32 modePlantTime          0x30 u16 botsAddAll (AI Toggle)
      0x1c f32 modeDefuseTime
    """
    if len(options) < 50:
        return {}
    return {
        'roundlimit': options[0x06],
        'winlimit': options[0x07],
        'roundswitch': options[0x08],
        'numlives': options[0x09],
        'playerrespawndelay': struct.unpack_from('<f', options, 0x0c)[0],
        'waverespawndelay': struct.unpack_from('<f', options, 0x10)[0],
        'bombtimer': struct.unpack_from('<f', options, 0x14)[0],
        'planttime': struct.unpack_from('<f', options, 0x18)[0],
        'defusetime': struct.unpack_from('<f', options, 0x1c)[0],
        'maxhealth': struct.unpack_from('<H', options, 0x20)[0],
        'healthregentime_ms': struct.unpack_from('<H', options, 0x22)[0],
        'healthregenrate': struct.unpack_from('<f', options, 0x24)[0],
        'fftype': options[0x28],
        'spectatetype': options[0x29],
        'allowkillcam': bool(options[0x2a]),
        'hardcore': bool(options[0x2b]),
        'forceuav': bool(options[0x2c]),
        'onlyheadshots': bool(options[0x2d]),
        'bots_add_all': bool(struct.unpack_from('<H', options, 0x30)[0]),
    }


def parse_mmstart(text):
    """`mmstart a; b c; ...` -> dict(gametype, map, timelimit (minutes), scorelimit, options, numbered {id: value}, raw)."""
    if not text.startswith('mmstart'):
        raise ValueError('not an mmstart')
    result = {'gametype': None, 'map': None, 'timelimit': None, 'scorelimit': None, 'options': {},
              'numbered': {}, 'raw': text}
    for part in text[len('mmstart'):].split(';'):
        words = part.split()
        if len(words) < 2:
            continue
        name, value = words[0], words[1]
        if name == 'g_gametype':
            result['gametype'] = value
        elif name == 'map':
            result['map'] = value
        elif name == 'sv_post_options':
            try:
                options = base64.b64decode(value, validate=True)
            except ValueError:
                continue
            if len(options) >= 6:
                result['timelimit'] = struct.unpack_from('<f', options, 0)[0]
                result['scorelimit'] = struct.unpack_from('<H', options, 4)[0]
                result['options'] = _parse_post_options(options)
        elif name.isdigit():
            result['numbered'][int(name)] = value
    return result


def _safe(word):
    return word if word and all(c.isalnum() or c == '_' for c in word) else None


BOMB_MODES = ('sd', 'dd', 'sab', 'sr')


def mmstart_commands(start, *, load_map=True):
    """parse_mmstart() result -> server console commands that set the mode, its limits/toggles and the map (map last).
    load_map False: the server already runs this map and mode (loaded at the search), so only the limits/toggles change."""
    mode, map_name = _safe(start['gametype']), _safe(start['map'])
    if not mode or not map_name:
        return []
    commands = ['g_gametype %s' % mode] if load_map else []
    if start['timelimit'] is not None and 0 <= start['timelimit'] <= 1440:
        commands.append('scr_%s_timelimit %g' % (mode, start['timelimit']))
    # The room's score limit is in kills (3.19); codoMP_319's gametype scripts count points (its DM config uses
    # 1500), so "30" ended every match after about one kill (2026-11-17). Left to the server's own config until the
    # scale per mode is known.
    opts = start.get('options') or {}
    if opts:
        commands.append('set g_hardcore %d' % (1 if opts.get('hardcore') else 0))
        commands.append('set scr_game_allowkillcam %d' % (1 if opts.get('allowkillcam', True) else 0))
        commands.append('set scr_game_forceuav %d' % (1 if opts.get('forceuav') else 0))
        commands.append('set scr_game_onlyheadshots %d' % (1 if opts.get('onlyheadshots') else 0))
        fftype = int(opts.get('fftype', 0))
        if 0 <= fftype <= 4:
            commands.append('set scr_team_fftype %d' % fftype)
        spectate = int(opts.get('spectatetype', 1))
        if 0 <= spectate <= 2:
            commands.append('set scr_game_spectatetype %d' % spectate)
        maxhealth = int(opts.get('maxhealth', 0))
        if 1 <= maxhealth <= 999:
            commands.append('set scr_player_maxhealth %d' % maxhealth)
        regen_ms = int(opts.get('healthregentime_ms', 0))
        if 0 <= regen_ms <= 60000:
            commands.append('set scr_player_healthregentime %g' % (regen_ms / 1000.0))
        regen_rate = opts.get('healthregenrate')
        if regen_rate is not None and 0 <= regen_rate <= 500:
            commands.append('set scr_player_healthregenrate %g' % regen_rate)
        for field, lo, hi in (('roundlimit', 0, 50), ('winlimit', 0, 50), ('roundswitch', 0, 2),
                              ('numlives', 0, 50)):
            val = int(opts.get(field, 0))
            if lo <= val <= hi:
                commands.append('set scr_%s_%s %d' % (mode, field, val))
        for field in ('playerrespawndelay', 'waverespawndelay'):
            val = opts.get(field)
            if val is not None and 0 <= val <= 60:
                commands.append('set scr_%s_%s %g' % (mode, field, val))
        if mode in BOMB_MODES:
            for field, lo, hi in (('bombtimer', 1, 300), ('planttime', 1, 60), ('defusetime', 1, 60)):
                val = opts.get(field)
                if val is not None and lo <= val <= hi:
                    commands.append('set scr_%s_%s %g' % (mode, field, val))
    # Team Deathmatch counts one point per kill there, so its limit fits as it is.
    if mode == 'war' and start['scorelimit'] is not None:
        commands.append('set scr_war_scorelimit %d' % start['scorelimit'])
    if load_map:
        commands.append('map %s' % map_name)
    elif opts:
        # Init-time tweakables (g_hardcore, scr_player_maxhealth, scr_game_allowkillcam, etc.)
        # are read in GSC init(); fast_restart re-runs init() without reloading the BSP.
        commands.append('fast_restart')
    return commands


# Room records carry map and mode as CRC32 of the lower-case names (mp_dome 3693661172, dm 1934336441).
# Every multiplayer map zone of the 3.19.26.22 client (2026-11-17: 38 in client_shipRetail\chinese, 46 more only in
# its IIPS .ifs archives, such as mp_hardhat_sh). codoMP_319 loads each from the client's own zone
# (codol_319ZonePath / codol_319MapZonePath); a map it cannot load still gets no server (prepare_server 'failed').
KNOWN_MAPS = ('mp_abandon_sh_mk', 'mp_afghan', 'mp_ambush_sh', 'mp_arkaden_sh', 'mp_awp_arena', 'mp_backlot_sh',
              'mp_battlecity', 'mp_battlecity_mountains', 'mp_battlecity_mountains_td', 'mp_bog_sh', 'mp_boomtown',
              'mp_bootleg_sh', 'mp_bridge', 'mp_carbon_sh', 'mp_cargoship', 'mp_cha_quad', 'mp_clash_killhouse_sh',
              'mp_con_spring', 'mp_conflict', 'mp_crash_tropical', 'mp_cross_fire', 'mp_deathmarch_chap1',
              'mp_deathmarch_chap1_b', 'mp_deathmarch_chap1_c', 'mp_deathmarch_chap1_d', 'mp_deathmarch_chap3_a',
              'mp_deathmarch_chap3_b', 'mp_deathmarch_chap4_a', 'mp_deathmarch_chap4_b', 'mp_derail_sh',
              'mp_district', 'mp_dome', 'mp_dr_box', 'mp_dr_cistern', 'mp_dr_shipment', 'mp_dwarf_sh',
              'mp_estate_tropical', 'mp_fallen_sh', 'mp_fav_tropical', 'mp_firingrange', 'mp_foundation_sh',
              'mp_hardhat_sh', 'mp_highrise', 'mp_hunted_spring', 'mp_interchange_sh', 'mp_invasion_sh',
              'mp_italy_sh', 'mp_killhouse_sh', 'mp_liberation_sh', 'mp_lockdown_sh', 'mp_lookout_sh',
              'mp_melee_resort', 'mp_mideast', 'mp_mission_sh', 'mp_mogadishu_sh', 'mp_mountain', 'mp_nightshift_sh',
              'mp_nukearena_sh', 'mp_nuked', 'mp_offshore', 'mp_overgrown', 'mp_overwatch_sh', 'mp_overwatch_sh_lg',
              'mp_qadeem_sh', 'mp_radiation_sh', 'mp_raid', 'mp_resistance_sh', 'mp_rust_long', 'mp_sd_jardin',
              'mp_sd_proto1', 'mp_seatown', 'mp_shipment_long', 'mp_showdown', 'mp_storm_spring', 'mp_streamline',
              'mp_strike_sh', 'mp_subbase_sh', 'mp_suburbs', 'mp_terminal_cls', 'mp_tunisia', 'mp_underground_sh',
              'mp_village', 'mp_wasteland_sh',
              # Zombies (gametype zm): zones only inside the client's .ifs archives; codoMP_319 needs them in
              # codol_319MapZonePath and a table set per map in codol_319CategoryTables
              'zm_prototype_sh', 'zm_asylum_sh', 'zm_sumpf_sh', 'zm_factory_sh',
              # Zombie Arena (gametype zarena): server mounts common_gametype_zombie_arena + zarena_addon_<map>
              'za_island', 'za_coliseum',
              'coop_survival_mp_crash_tropical', 'coop_survival_mp_cross_fire', 'coop_survival_mp_fav_tropical',
              'coop_survival_mp_firingrange', 'coop_survival_mp_hardhat_sh', 'coop_survival_mp_highrise',
              'coop_survival_mp_mountain', 'coop_survival_mp_overgrown', 'coop_survival_mp_qadeem_sh',
              'coop_survival_mp_raid', 'coop_survival_mp_seatown', 'coop_survival_mp_storm_spring',
              'coop_survival_mp_subbase_sh', 'coop_survival_mp_terminal_cls', 'coop_survival_mp_village',
              # Coop training sessions (gametype coop): session zone wraps underlying mp_* level
              'coop_train_mp_firingrange', 'coop_training_mp_cargoship')
# Gametypes that need the coop asset category even when the level itself is mp_*.
COOP_CATEGORY_MODES = ('coop', 'survival')
KNOWN_MODES = ('dm', 'war', 'dom', 'sd', 'sr', 'conf', 'cha', 'koth', 'sab', 'ctf', 'dd', 'gun', 'oic', 'infect',
               'zm', 'zarena', 'dmz', 'tdmz', 'zhunt') + COOP_CATEGORY_MODES
# 3.19 modes (mp/coGameTypesTable.csv) no codoMP_319 can run: no server scripts, and the client loads their own
# gametype zones. A room on one gets no server; an mmstart naming one is not applied.
UNSUPPORTED_MODES = ('zsurv', 'zchamp', 'td', 'spy', 'hostage', 'clash', 'asym',
                     'borg', 'sdp', 'vip', 'robbery', 'chicken', 'ph', 'nftbl', 'tjugg', 'mugger', 'tag', 'sas',
                     'collect', 'role', 'des', 'train', 'test')
COOP_SURVIVAL_PREFIX = 'coop_survival_'
COOP_SESSION_PREFIXES = ('coop_survival_', 'coop_training_', 'coop_train_')


def level_map(map_name):
    """The mp_* level a coop session zone runs on (coop_survival_mp_x, coop_train_mp_x, coop_training_mp_x -> mp_x)."""
    for prefix in COOP_SESSION_PREFIXES:
        if map_name.startswith(prefix) and len(map_name) > len(prefix):
            return map_name[len(prefix):]
    return map_name


_PLAYLIST_CACHE = {}
_CRC_CACHE = {}
_PLAYLIST_MAP_RE = r'\b(?:coop_survival|coop_training|coop_train|mp|zm|za)_[a-z0-9_]+'


def names_from_playlists(path):
    """-> (map names, gametype script names) mentioned in a playlists .info file (empty if unreadable)."""
    import os
    import re
    key_path = str(path)
    try:
        st = os.stat(key_path)
    except OSError:
        from .publisher319 import build_playlists_text
        text = build_playlists_text()
        return (frozenset(re.findall(_PLAYLIST_MAP_RE, text)),
                frozenset(re.findall(r'^script +([a-z0-9_]+)', text, re.M)))
    sig = (st.st_mtime_ns, st.st_size)
    cached = _PLAYLIST_CACHE.get(key_path)
    if cached and cached[0] == sig:
        return cached[1]
    try:
        with open(key_path, encoding='utf-8', errors='replace') as handle:
            text = handle.read()
    except OSError:
        return set(), set()
    result = (frozenset(re.findall(_PLAYLIST_MAP_RE, text)),
              frozenset(re.findall(r'^script +([a-z0-9_]+)', text, re.M)))
    _PLAYLIST_CACHE[key_path] = (sig, result)
    return result


def name_for_crc(crc, candidates):
    import zlib
    key = tuple(candidates)
    table = _CRC_CACHE.get(key)
    if table is None:
        table = {zlib.crc32(name.encode()): name for name in key}
        _CRC_CACHE[key] = table
    return table.get(crc)


def name_crc(name):
    """The CRC a session record carries for a map or mode name (name_for_crc's inverse)."""
    import zlib
    return zlib.crc32(name.encode())


def query_status(server, timeout=0.5):
    """getstatus -> {dvar: value} of the game server, or None when it does not answer (down or loading)."""
    try:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
            sock.settimeout(timeout)
            sock.sendto(b'\xff\xff\xff\xffgetstatus\n', server)
            data, _ = sock.recvfrom(65536)
    except OSError:
        return None
    lines = data.split(b'\n')
    if len(lines) < 2 or not lines[0].endswith(b'statusResponse'):
        return None
    fields = lines[1].decode('utf-8', 'replace').split('\\')[1:]
    return dict(zip(fields[0::2], fields[1::2]))


PRIVATE_MAX_AGE = 2 * 3600      # seconds a private_server.txt stays valid (devmap rewrites it at every join)


def private_override(path, status=None):
    """The client's `devmap` private server: the file holds "ip port rcon_password [map mode]" ("-" = no password).
    -> ((ip, port), password, (map, mode) or None), or None when there is no file or that server does not answer (a
    stale file from an earlier game). The map and mode are the devmap's: the room it starts names none of its own
    (mode crc 0 and the room's default map), so they win over the room's."""
    try:
        import os
        import time
        if time.time() - os.path.getmtime(path) > PRIVATE_MAX_AGE:
            return None                     # written by an earlier session: not this player's devmap
        with open(path, encoding='utf-8') as f:
            parts = f.read().split()
        server = (parts[0], int(parts[1]))
        password = parts[2] if len(parts) > 2 and parts[2] != '-' else ''
    except (OSError, ValueError, IndexError):
        return None
    choice = (parts[3], parts[4]) if len(parts) > 4 and _safe(parts[3]) and _safe(parts[4]) else None
    return (server, password, choice) if (status or query_status)(server, 1.0) else None


def zone_class(mode):
    """The asset category a gametype needs mounted: a server's category is fixed when its map loads."""
    if mode in COOP_CATEGORY_MODES:
        return 'coop'
    if mode == 'tdmz':
        return 'dmz'
    if mode in ('zm', 'zarena', 'dmz', 'zhunt'):
        return mode
    return 'mp'


def prepare_server(server, password, map_name, mode, *, timeout=25.0, poll=0.5, failed_after=4.0,
                   status=query_status, rcon=None, clock=None, sleep=None, map_command='map'):
    """Load map_name / mode on the server unless it already runs them, and wait until it answers on that map
    (Ember Forge answers the search only once its server has the map; the client gives up ~30 s after searching).
    -> 'restarted' (was on it: fresh match), 'loaded', 'failed' (the server kept answering on its old map: it cannot load this
    one), or 'timeout'."""
    import time
    rcon = rcon or send_rcon
    clock = clock or time.monotonic
    sleep = sleep or time.sleep
    current = status(server)
    level = level_map(map_name)
    have = current.get('g_gametype') if current else None
    category = zone_class(mode)
    previous = zone_class(have)
    fixed_categories = ('zm', 'zarena', 'dmz', 'zhunt')
    if have and previous != category and (previous in fixed_categories or category in fixed_categories):
        # These categories require a fresh process when crossing into or out of their zone set
        # (live 2026-12-18: an rcon map change loaded zm_asylum_sh as zarena).
        return 'failed'
    if category in ('coop', 'dmz'):
        # These modes can use mp_* levels. fs_game names the category for one spawn;
        # reassert it on both map changes and map_restart.
        rcon(server, password, 'set fs_game %s' % category)
        if category == 'coop' and map_name != level:
            # the mission zone travels separately from the level; the survival script keys off this name
            rcon(server, password, 'set codol_sessionMap %s' % map_name)
    if current and current.get('mapname') == level and current.get('g_gametype') == mode:
        # already there, but its match may have run for an hour: start a fresh one (Ember Forge always starts a
        # fresh server; a time limit applied to an old match ends it at once)
        rcon(server, password, 'map_restart')
        sleep(2.0)
        deadline = clock() + timeout
        while clock() < deadline:
            if status(server):
                return 'restarted'
            sleep(poll)
        return 'timeout'
    old_map = current.get('mapname') if current else None
    rcon(server, password, 'g_gametype %s' % mode)
    rcon(server, password, '%s %s' % (map_command, level))
    started = clock()
    deadline = started + timeout
    sleep(poll)
    while clock() < deadline:
        current = status(server)
        if current and current.get('mapname') == level:
            if current.get('g_gametype') and current['g_gametype'] != mode:
                return 'failed'  # the map came up under another gametype: never hand that to a room
            return 'loaded'
        # a map the server has makes it stop answering while it loads; one it lacks leaves it answering on the
        # old map (the map command fails at once)
        if current and old_map and current.get('mapname') == old_map and clock() - started >= failed_after:
            return 'failed'
        sleep(poll)
    return 'timeout'


def send_rcon(server, password, command):
    """One rcon line to the game server -> True if the packet went out."""
    if not password:
        return False
    try:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
            sock.sendto(b'\xff\xff\xff\xff' + ('rcon %s %s\n' % (password, command)).encode('utf-8'), server)
        return True
    except OSError:
        return False
