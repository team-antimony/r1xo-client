"""Write the QA playerdata class layout the native server reads (codol_qaClassLayoutPath).

Source: data/qa_playerdata_schema.json (dumped from the live client by dump_playerdata_def.py). The schema's
offsets table maps each logical leaf to a byte offset in the 32,764-byte playerdata buffer (the uploaded
profile minus its 4-byte prefix). Class records are not a fixed stride (perks[5] and wildcards live in a
separate region), so every leaf is listed explicitly.

Output lines: field<TAB>class<TAB>index<TAB>byte_offset<TAB>size, class -1 for root fields. A bool leaf
(lethalDoubleAmmo, tacticalDoubleAmmo) is one bit: byte offset, size 1, and a sixth column with the bit (0-7).
The Pick 10 leaves (wildcards, the two double-ammo bits) are optional for the server: an older file without them
still loads (the wildcards are then not applied), and a server built before them skips them (unknown field, valid
size).
Usage: py -3 tools/data/dump_qa_class_layout.py [out.tsv]
"""
import json
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parents[2]
OUT = Path(sys.argv[1]) if len(sys.argv) > 1 else HERE / 'data' / 'qa_weapon_classes.tsv'
# 3.19's class melee weapon (the menu's swordWeapSlot, 3.19 0x50F840 reads weaponClasses[i].swordWpn) is not in
# QA's schema: a 60-entry int table at byte 15159, 4 bytes per class, item id + 1 (found in a 2026-11-18 upload:
# classes 0 / 1 / 2 / 55 hold flamingblade_mp 12197, ringswordgold_mp 16942, nailbat_mp 19315 twice, the rest 1)
SWORD_BASE = 15159
SIZES = {0: 4, 1: 1, 9: 2}  # int, byte, short; kind 2 (bool) is one bit, written as byte + bit
FIELDS = ('deathstreak', 'killstreaks', 'lethal', 'meleeWpn', 'perks', 'primaryAttach', 'primaryBase',
          'secondaryAttach', 'secondaryBase', 'special', 'tactical',
          'wildcards', 'lethalDoubleAmmo', 'tacticalDoubleAmmo')

schema = json.loads((HERE / 'data' / 'qa_playerdata_schema.json').read_text())
offsets = schema['offsets']
arrays = schema['indexed_arrays']
root = {p['name']: p for p in schema['structs'][0]['properties']}
klass = {p['name']: p for p in schema['structs'][2]['properties']}
classes = root['weaponClasses']
count, elem_kind, elem_struct, _ = arrays[classes['type'][1]]
assert elem_kind == 5 and schema['structs'][elem_struct] is schema['structs'][2]
stride = schema['structs'][2]['header'][3]  # logical leaves per class record

lines = ['# QA 3.3.3.3 playerdata (v%d, checksum 0x%08x) class layout: field, class, index, byte offset, size'
         % (schema['header'][0], schema['header'][1])]
cur = root['currentCharacterIndex']
lines.append('currentCharacterIndex\t-1\t0\t%d\t%d' % (offsets[cur['offset']], SIZES[cur['type'][0]]))
for c in range(count):
    base = classes['offset'] + stride * c
    for name in FIELDS:
        p = klass[name]
        kind, sub = p['type']
        if kind == 6:
            n, ekind = arrays[sub][0], arrays[sub][1]
            for i in range(n):
                lines.append('%s\t%d\t%d\t%d\t%d' % (name, c, i, offsets[base + p['offset'] + i], SIZES[ekind]))
        elif kind == 2:  # bool: the schema's offset is a bit offset
            o = offsets[base + p['offset']]
            lines.append('%s\t%d\t0\t%d\t1\t%d' % (name, c, o // 8, o % 8))
        else:
            lines.append('%s\t%d\t0\t%d\t%d' % (name, c, offsets[base + p['offset']], SIZES[kind]))
for c in range(count):
    lines.append('swordWpn\t%d\t0\t%d\t4' % (c, SWORD_BASE + 4 * c))
OUT.write_text('\n'.join(lines) + '\n')
print('%s: %d classes, %d lines' % (OUT, count, len(lines)))
