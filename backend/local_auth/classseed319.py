"""Write selected marketplace item ids into a 3.19 `mp/playerdata.def` public profile.

The class layout was checked against a live 3.19.26.22 public profile (the backend's stored
`state/dwprofiles` record): class 0 at byte 4392, stride 114, carries `m4_mp` (10001) at +74,
`tmp_mp` (10028) at +102, `semtex_mp` (60001) at +22 and `emp_grenade_mp` (60006) at +110, the
same offsets `tools/data/build_playerdata.py` uses for QA. The 3.19 names area (8689) is empty
in that profile, so only the numeric class fields are written here. The server reads the same
record through `mp/playerdata.def`: eight `weaponClasses`, each a marketplace item id (-1 empty),
with `primaryBase`/`secondaryBase`, `primaryAttach`/`secondaryAttach`, perks and killstreaks
(`codol_script_profile_loadout.c`).

This is a smoke-test/seed tool. It does not invent a profile: start from an existing raw 32,764
byte buffer or a stored 8/3 record, patch the fields you name, and write a record the backend's
`DwProfileStore` can serve. Keep the result local and untracked.

Usage:
  python -m local_auth.classseed319 --from-record profile.bin --out seed.bin \
      --set 0.primary=10001 --set 0.secondary=10028 --set 0.lethal=60001
  python -m local_auth.classseed319 --from-raw playerdata.bin --out seed.bin --show

Field names per class: primary, secondary, lethal, tactical, melee, character;
perk1..perk5, killstreak1..killstreak4, primaryAttach1..6, secondaryAttach1..6.
"""
import argparse
from pathlib import Path
import struct
import zlib

from .frames import w_blob, w_u32

BUFFER_SIZE = 32764
CLASS_BASE = 4392
CLASS_STRIDE = 114
CLASS_COUNT = 8
OFFSETS = {
    'character': 0,
    'killstreak1': 6, 'killstreak2': 10, 'killstreak3': 14, 'killstreak4': 18,
    'lethal': 22, 'melee': 26,
    'perk1': 30, 'perk2': 34, 'perk3': 38, 'perk4': 42, 'perk5': 46,
    'primary': 74, 'secondary': 102, 'tactical': 110,
}
for _index in range(6):
    OFFSETS['primaryAttach%d' % (_index + 1)] = 50 + 4 * _index
    OFFSETS['secondaryAttach%d' % (_index + 1)] = 78 + 4 * _index


def class_offset(class_index, field):
    if not 0 <= int(class_index) < CLASS_COUNT:
        raise ValueError('class index must be 0..%d' % (CLASS_COUNT - 1))
    try:
        relative = OFFSETS[field]
    except KeyError:
        raise ValueError('unknown field %r' % (field,))
    return CLASS_BASE + CLASS_STRIDE * int(class_index) + relative


def patch(raw, class_index, field, item_id):
    """Write a u16 item id into one class field (the 3.19 fields are 16-bit)."""
    item_id = int(item_id)
    if not 0 <= item_id <= 0xFFFE:
        raise ValueError('item id out of range: %d' % item_id)
    if len(raw) != BUFFER_SIZE:
        raise ValueError('playerdata must be %d bytes, got %d' % (BUFFER_SIZE, len(raw)))
    offset = class_offset(class_index, field)
    struct.pack_into('<H', raw, offset, item_id)
    return raw


def decode_record(record):
    """A stored 8/3 record (tags, zlib blob) -> the 32,764 byte buffer.

    Use record_trailing() when you need the definition fields that follow the blob.
    """
    if len(record) < 26 or record[0] != 8 or record[5] != 8 or record[10] != 8 or record[15] != 8:
        raise ValueError('not a dwProfile record')
    if record[20] != 19 or record[21] != 8:
        raise ValueError('record has no tagged blob')
    length = struct.unpack_from('<I', record, 22)[0]
    blob = record[26:26 + length]
    if len(blob) != length:
        raise ValueError('truncated record')
    inflated = zlib.decompress(blob)
    if len(inflated) != BUFFER_SIZE + 4:
        raise ValueError('profile is not %d bytes' % (BUFFER_SIZE + 4))
    body = inflated[4:]
    if struct.unpack_from('<I', inflated)[0] != zlib.crc32(body) & 0xFFFFFFFF:
        raise ValueError('profile checksum mismatch')
    return bytearray(body)


def record_counter(record):
    """The save counter stored at the start of a dwProfile record."""
    if len(record) < 5 or record[0] != 8:
        raise ValueError('not a dwProfile record')
    return struct.unpack_from('<I', record, 1)[0]


def record_trailing(record):
    """The definition fields after the zlib blob of a stored record."""
    if len(record) < 26 or record[20] != 19 or record[21] != 8:
        raise ValueError('not a dwProfile record')
    length = struct.unpack_from('<I', record, 22)[0]
    return record[26 + length:]


def encode_record(raw, counter=1, trailing=b''):
    """A 32,764 byte buffer -> the stored 8/3 record the backend serves.

    `trailing` carries the definition's network fields from the template record; a record made
    from a raw buffer without them is a synthetic fixture, not a live client upload.
    """
    if len(raw) != BUFFER_SIZE:
        raise ValueError('playerdata must be %d bytes, got %d' % (BUFFER_SIZE, len(raw)))
    checksum = zlib.crc32(raw) & 0xFFFFFFFF
    stored = struct.pack('<I', checksum) + bytes(raw)
    return (w_u32(counter) + w_u32(1) + w_u32(1) + w_u32(checksum) + w_blob(zlib.compress(stored))
            + bytes(trailing))


def show(raw):
    for class_index in range(CLASS_COUNT):
        values = {}
        for field in ('primary', 'secondary', 'lethal', 'tactical'):
            off = class_offset(class_index, field)
            value = struct.unpack_from('<H', raw, off)[0]
            if value:
                values[field] = value
        if values:
            print('class %d: %s' % (class_index, values))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument('--from-raw', type=Path, help='a 32,764 byte playerdata buffer')
    source.add_argument('--from-record', type=Path, help='a stored 8/3 dwProfile record')
    parser.add_argument('--out', type=Path, help='write a stored record (default: print only)')
    parser.add_argument('--set', action='append', default=[], metavar='CLASS.FIELD=ID',
                        help='write an item id, repeatable')
    parser.add_argument('--show', action='store_true', help='print the non-empty class fields')
    args = parser.parse_args(argv)

    trailing = b''
    counter = 1
    if args.from_raw:
        raw = bytearray(args.from_raw.read_bytes())
    else:
        record = args.from_record.read_bytes()
        raw = decode_record(record)
        trailing = record_trailing(record)
        counter = record_counter(record)
    if len(raw) != BUFFER_SIZE:
        parser.error('playerdata must be %d bytes' % BUFFER_SIZE)
    for assignment in args.set:
        try:
            left, value = assignment.split('=', 1)
            class_text, field = left.split('.', 1)
            patch(raw, int(class_text), field, int(value))
        except ValueError as exc:
            parser.error(str(exc))
    if args.show or not args.out:
        show(raw)
    if args.out:
        args.out.write_bytes(encode_record(raw, counter=counter, trailing=trailing))
        print('wrote', args.out, 'from', args.from_raw or args.from_record)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
