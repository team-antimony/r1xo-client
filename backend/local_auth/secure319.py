"""Demonware profiles service (8) task 2 for the 3.19.26.22 client: the player's secure playerdata.

The 3.19 client keeps rank, prestige and every unlock gate in its secure playerdata
(mp/playersecuredata.def, 32,768 bytes): a map/mode/item gate tests `unlockFlagsNew[flag] >= tier`
(client sub_4A4CA0; the map check is sub_5A8A20), and `unlockFlagsNew` is a `short[2048]` at byte
8291 of that buffer (probed live on 3.19: `r1xo.log` "3.19 secure fields: rank +4883, ...
unlockFlagsNew +8291"). It fetches the buffer with service 8 task 2 (no arguments), which the
backend answered with an empty success, so the buffer stayed all zero and every typical-PvP map
row -- 120 of the 130 rows of mp/coMapList.csv carry an *empty* UNLOCK_FLAG -- was dropped from
the map selection by the client's own listMap (MatchService.as:556-563 splices locked PvP maps).

This module answers 8/2 with a record built the way the client's own 8/3 upload is built (read off
a live capture: u32 counter, u32 compressed=1, u32 1, u32 checksum, blob; the blob is
zlib(crc32 + 32,768-byte buffer) and the checksum field repeats the crc32). The buffer starts from
the player's stored secure profile (state/profiles/mpdata_s.<uid>, then mpdata_s, else zeros), then
the gate slots of the typical-PvP maps are stamped to FLAG_LEVEL (100, the value the client-side
cx_stats overlay uses), and only upwards: a profile whose own tier is already higher keeps it, as
the overlay's own writes do.

Which slots: a resolvable UNLOCK_FLAG of a row whose MODES include one of TYPICAL_PVP_SCRIPTS, and
for a row with an empty UNLOCK_FLAG the nameless gate slot. No 3.19 table row uses index 0 and
index 1 is the table's empty-name row (",1,1" in mp/unlockFlags.csv), so an unresolved -- empty --
name can only resolve to one of those two. Rows whose modes are not typical PvP (the cf_ch_coop_*
and zm_* rows, zsurv/zhunt/zchamp/coop) are never stamped: PvE gates stay as the profile had them.

Item gates: when the caller passes the granted marketplace names, matching `uf_<name>_rank` /
`uf_<name>` rows are raised to FLAG_LEVEL too, only upwards. Unresolved names are counted, not guessed.

Static 1649370 check: `equipLevel` is only assigned on a ProductObj from SKU `requirementLevel`
(sub_7E13D0); no native rank/prestige comparison was found. The native item gate is
`unlockFlagsNew`, so rank/prestige are intentionally not rewritten here.

Not built: rank/experience. The PvE rows' own cf_ch_* names are not rows of mp/unlockFlags.csv and
their gating is chapter completion, which this map unlock must not touch.
"""
import csv
from pathlib import Path
import struct
import zlib

from .frames import w_blob, w_u32, w_u64

GET_SECURE_TASK = 2
# mp/playersecuredata.def: the record the client's secure buffer holds after its leading crc32, which is
# the length codol_profile_storage.c inflates to minus that 4-byte checksum (CODOL_STATS_SIZE 32768).
RECORD_SIZE = 32764
EXPERIENCE_OFFSET = 4840               # int32 experience, live-probed default (stats.c SD_EXPERIENCE)
RANK_OFFSET = 4883                     # int32 rank, live-probed on 3.19 ("rank +4883")
FLAGS_OFFSET = 8291                    # unlockFlagsNew, short[2048], live-probed on 3.19
FLAGS_COUNT = 2048
FLAG_LEVEL = 100                       # the overlay's g_flag_level; any value above a gate tier works
# The scripts of mp/coGameTypesTable.csv that make up typical PvP (war/dm/dom/sd/conf/cha).
TYPICAL_PVP_SCRIPTS = ('war', 'dm', 'dom', 'sd', 'conf', 'cha')
# Gate slots a map row with an empty UNLOCK_FLAG can resolve to: index 0 (no table row uses it) or
# index 1 (the table's own empty-name row).
NAMELESS_GATE_INDICES = (0, 1)
_TYPICAL = frozenset(TYPICAL_PVP_SCRIPTS)

# Record envelope, open until it is seen to fill a live buffer. 'a' mirrors 8/1/8/3 as captured;
# 'b' keeps the record's checksum field and compresses the bare buffer; 'c' sends it uncompressed.
ENVELOPE = 'a'

UNLOCK_FLAGS_CSV = 'mp_unlockFlags.csv'
MAP_LIST_CSV = 'mp_coMapList.csv'
MAP_ID, MAP_MODES, MAP_UNLOCK_FLAG = 4, 9, 22    # Map.as COLUMN_START 3 + 1 / 6 / 19
CALIBRATION_MAP, CALIBRATION_MODE = 'mp_terminal_cls', 'war'

# path -> ((path, mtime_ns, size), parsed rows): a per-login read of two CSVs costs one stat each.
_csv_cache = {}


def _rows(path):
    """The CSV's rows, cached on the file's identity. Raises OSError when there is no file."""
    path = Path(path)
    stat = path.stat()
    key = (str(path), stat.st_mtime_ns, stat.st_size)
    cached = _csv_cache.get(key[0])
    if cached is not None and cached[0] == key:
        return cached[1]
    with open(path, newline='', encoding='utf-8', errors='replace') as handle:
        rows = list(csv.reader(handle))
    _csv_cache[key[0]] = (key, rows)
    return rows


def load_unlock_flags(path):
    """mp/unlockFlags.csv -> {flag name: index}, rows with an empty name or index left out."""
    flags = {}
    for row in _rows(path):
        if len(row) > 1 and row[0] and row[1]:
            try:
                index = int(row[1])
            except ValueError:
                continue
            if 0 < index < FLAGS_COUNT:
                flags[row[0].lower()] = index
    return flags


def load_map_rows(path):
    """mp/coMapList.csv -> [(id, [gametype script], unlock flag)] and a calibration check.

    The column numbers come from the client's own table reader (Map.as: ID = 4, MODES = 9,
    UNLOCK_FLAG = 22). A mis-numbered column would silently stamp unrelated slots, so the known
    `mp_terminal_cls` row (gametypes war/gun/conf/cha...) must list `war`."""
    rows, calibrated = [], False
    for row in _rows(path):
        if len(row) <= MAP_UNLOCK_FLAG:
            continue
        map_id, modes = row[MAP_ID].strip(), [m.strip() for m in row[MAP_MODES].split(';') if m.strip()]
        rows.append((map_id, modes, row[MAP_UNLOCK_FLAG].strip()))
        if map_id == CALIBRATION_MAP:
            calibrated = CALIBRATION_MODE in modes
    if not calibrated:
        raise ValueError('%s does not look like mp/coMapList.csv: the %s row does not list %r in its '
                         'MODES column (%d), so the column numbers are wrong'
                         % (path, CALIBRATION_MAP, CALIBRATION_MODE, MAP_MODES))
    return rows


def gate_slots(map_rows, unlock_flags):
    """-> {index: name} of the gate slots the typical-PvP map rows need."""
    slots, nameless = {}, False
    for _map_id, modes, unlock_flag in map_rows:
        if not _TYPICAL.intersection(modes):
            continue
        if unlock_flag:
            index = unlock_flags.get(unlock_flag.lower())
            if index:
                slots[index] = unlock_flag
        else:
            nameless = True
    if nameless:
        for index in NAMELESS_GATE_INDICES:
            slots.setdefault(index, 'index %d' % index)
    return slots


def item_gate_slots(item_names, unlock_flags):
    """-> ({index: name}, unresolved count) for `uf_<item>_rank` / `uf_<item>` rows.

    The marketplace table's internal name is the only key the two tables share. Names with no
    unlock row are counted, not guessed.
    """
    slots, unresolved = {}, 0
    for name in item_names or ():
        key = str(name).strip().lower()
        if not key:
            continue
        index = None
        for candidate in ('uf_%s_rank' % key, 'uf_%s' % key):
            index = unlock_flags.get(candidate)
            if index:
                break
        if index:
            slots.setdefault(index, key)
        else:
            unresolved += 1
    return slots, unresolved


def all_gate_slots(unlock_flags):
    """-> {index: name} of every gate flag in mp_unlockFlags.csv matching stats.c gate_flag()."""
    slots = {}
    for name, index in unlock_flags.items():
        if (name.endswith('_rank') or name.startswith('cf_ch_') or
                name.startswith('uf_mp_') or '_completed_' in name):
            slots[index] = name
    return slots


def build_secure_ddl(user_id, *, profiles_dir, tables_dir, item_names=(), unlock_all_flags=False):
    """-> (the 32,764-byte secure playerdata record, log note) for `user_id`.

    Missing or unreadable tables give the unstamped profile rather than no profile: the client
    then behaves exactly as before for the gates, and the note says why. `item_names` are the
    granted marketplace item names whose `uf_*` gates should be raised. When `unlock_all_flags`
    is True, every gate flag (`*_rank`, `cf_ch_*`, `uf_mp_*`, `*_completed_*`) is raised to
    FLAG_LEVEL so all unlockable items, camos, modes, and challenges are open immediately."""
    ddl, base = _base_profile(user_id, Path(profiles_dir))
    note = {'base': base, 'stamped': [], 'tables': 'missing', 'bytes': len(ddl),
            'item_flags': 0, 'item_unresolved': 0}
    try:
        tables = Path(tables_dir)
        unlock_flags = load_unlock_flags(tables / UNLOCK_FLAGS_CSV)
        slots = gate_slots(load_map_rows(tables / MAP_LIST_CSV), unlock_flags)
        item_slots, unresolved = item_gate_slots(item_names, unlock_flags)
        if unlock_all_flags:
            for index, name in all_gate_slots(unlock_flags).items():
                item_slots.setdefault(index, name)
    except OSError:
        return ddl, note
    note['tables'] = 'ok'
    note['item_unresolved'] = unresolved
    for index, name in sorted(slots.items()):
        offset = FLAGS_OFFSET + 2 * index
        if struct.unpack_from('<h', ddl, offset)[0] >= FLAG_LEVEL:
            continue                       # a profile's own higher tier keeps it (the overlay raises only)
        struct.pack_into('<h', ddl, offset, FLAG_LEVEL)
        note['stamped'].append(name)
    for index, name in sorted(item_slots.items()):
        offset = FLAGS_OFFSET + 2 * index
        if struct.unpack_from('<h', ddl, offset)[0] >= FLAG_LEVEL:
            continue
        struct.pack_into('<h', ddl, offset, FLAG_LEVEL)
        note['item_flags'] += 1
    return ddl, note


def _base_profile(user_id, profiles_dir):
    """-> (record, which file it came from) from the game server's own stored secure profile."""
    names = ('mpdata_s.%d' % (user_id & 0xFFFFFFFFFFFFFFFF), 'mpdata_s')
    for name in names:
        try:
            data = (profiles_dir / name).read_bytes()
        except OSError:
            continue
        ddl = decode_stored(data)
        if ddl is not None:
            return ddl, name
    return bytearray(RECORD_SIZE), 'zeros'


def secure_record(ddl):
    """The [crc32][record] pair the client keeps as its secure profile."""
    return struct.pack('<I', zlib.crc32(ddl) & 0xFFFFFFFF) + bytes(ddl)


def encode_stored(ddl):
    """The mpdata_s file body (and the record's payload): zlib of the [crc32][record] pair."""
    return zlib.compress(secure_record(ddl))


def decode_stored(data):
    """mpdata_s file body -> the record, or None when it is not one (codol_profile_storage.c)."""
    try:
        decoded = zlib.decompress(data)
    except zlib.error:
        return None
    if len(decoded) != RECORD_SIZE + 4:
        return None
    if struct.unpack_from('<I', decoded)[0] != zlib.crc32(decoded[4:]) & 0xFFFFFFFF:
        return None
    return bytearray(decoded[4:])


def encode_record(stored, *, variant=ENVELOPE):
    """One bdProfileInfo profile record (the part after the entity id) carrying `stored`."""
    checksum = struct.unpack_from('<I', stored)[0]
    if variant == 'a':
        compressed, payload = 1, zlib.compress(stored)
    elif variant == 'b':
        compressed, payload = 1, zlib.compress(stored[4:])
    elif variant == 'c':
        compressed, payload = 0, bytes(stored)
    else:
        raise ValueError('unknown record envelope %r' % (variant,))
    return w_u32(1) + w_u32(compressed) + w_u32(1) + w_u32(checksum) + w_blob(payload)


def apply_progression_to_mpdata(user_id, prog, *, profiles_dir):
    """Persist EconomyService XP/rank deltas into an existing mpdata_s.<uid> atomically.

    Only updates an existing valid mpdata_s file (never synthesizes zeros, which crashed
    the live 3.19 client) and only moves experience/rank upwards. Challenges and lifetime
    stats remain authoritative in player_progression until their exact 3.19 DDL byte
    offsets are independently verified.
    """
    import os
    profiles_dir = Path(profiles_dir)
    target = profiles_dir / ('mpdata_s.%d' % (int(user_id) & 0xFFFFFFFFFFFFFFFF))
    if not target.is_file():
        return False
    ddl = decode_stored(target.read_bytes())
    if ddl is None:
        return False
    changed = False
    new_xp = int(prog.get('xp', 0))
    new_rank = int(prog.get('rank', 0))
    cur_xp = struct.unpack_from('<i', ddl, EXPERIENCE_OFFSET)[0]
    cur_rank = struct.unpack_from('<i', ddl, RANK_OFFSET)[0]
    if new_xp > cur_xp:
        struct.pack_into('<i', ddl, EXPERIENCE_OFFSET, new_xp)
        changed = True
    if new_rank > cur_rank:
        struct.pack_into('<i', ddl, RANK_OFFSET, new_rank)
        changed = True
    if not changed:
        return False
    tmp = target.with_suffix(target.suffix + '.tmp')
    tmp.write_bytes(encode_stored(ddl))
    os.replace(tmp, target)
    return True


def handle(args, user_id, *, profiles_dir, tables_dir, variant=ENVELOPE, item_names=(),
           unlock_all_flags=False):
    """-> (results, log note) for a getSecureInfo (8/2) request: the session player's own record.

    The request carries no arguments (observed 97x live); any it does carry are ignored, because
    the answer is always the caller's own profile, as the entity id tag in the record says."""
    ddl, note = build_secure_ddl(user_id, profiles_dir=profiles_dir, tables_dir=tables_dir,
                                 item_names=item_names, unlock_all_flags=unlock_all_flags)
    if note['base'] == 'zeros':
        # No stored secure playerdata: keep the pre-record behaviour (empty success). A synthesized
        # zeros record made the live 3.19 client fail profile download and crash (2026-12-03).
        note['bytes'] = 0
        return (), note
    record = encode_record(secure_record(ddl), variant=variant)
    note['bytes'] = len(record)
    return (w_u64(user_id) + record,), note
