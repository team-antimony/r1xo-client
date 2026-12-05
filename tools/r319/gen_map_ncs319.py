"""Write r1-mod_ncs319_<map>.tsv for 3.19 multiplayer maps before anyone has joined them.

codoMP_319 numbers composed guns from one past the client's last net-const weapon, and that depends on the map: a
map's ncs_wep_level list (mp_overgrown: turret_minigun_mp; mp_mogadishu_sh: train_mp, turret_minigun_mp) comes after
common_gametype_mp's 88 guns. r1-mod writes the per-map table only after a client's first join to that map, so the
first match on such a map numbered composed guns from 1224 and the client from 1225: error 181 (live 2026-11-27,
"181 *a 782 ... 1228 1225" on mp_overgrown).

The client builds each category as the zones' netconststrings lists back to back, skipping a string the category
already holds; the map's ncs_<cat>_level lists come last. This takes a table r1-mod dumped for any mp map, drops its
level rows (source ncs_<cat>_level), and appends the target map's level lists, read with Atlas
(`atlas --unzone <game> <map>.ff <dir>`: the NetConstStrings assets, type 44, are the zone's first ones).

usage: gen_map_ncs319.py [--atlas atlas.exe] [--game DIR] [--out DIR] [--force] [--check] [map ...]
  no maps = every mp_*.ff in <game>\\client_shipRetail\\chinese (not _load / _const) and every <game>\\usermaps\\<map>;
  --check compares the generated tables with the ones the client already wrote (exit 1 on a difference).
A map Atlas cannot open (a usermap built by Atlas) gets the level-free table: ported maps bring no 3.19 level lists.
SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib

ATLAS_DEFAULT = r'D:\atlas\target\alt\release\atlas.exe'
GAME_DEFAULT = r'D:\CODOL_v3.19.26.22'
NCS_TYPE = 44


def read_table(path):
    rows = []
    with open(path, encoding='utf-8', errors='surrogateescape') as f:
        for line in f:
            parts = line.rstrip('\r\n').split('\t')
            if len(parts) < 3:
                continue
            try:
                idx = int(parts[0])
            except ValueError:
                continue
            rows.append((idx, parts[1], parts[2], parts[3] if len(parts) > 3 else ''))
    return rows


def is_level(src):
    return src.startswith('ncs_') and src.endswith('_level')


def parse_ncs_asset(data):
    """An Atlas type-44 dump: u32 name ptr (-1), u32 category, u32 ?, u32 count, u32 list ptr (-1), name\\0,
    count u32 string ptrs (-1 = inline), then the inline strings -> (asset name, [strings])."""
    if len(data) < 20:
        return None, []
    count = struct.unpack_from('<I', data, 12)[0]
    end = data.index(b'\0', 20)
    name = data[20:end].decode('latin1')
    pos = end + 1
    ptrs = struct.unpack_from('<%dI' % count, data, pos) if count else ()
    pos += 4 * count
    out = []
    for p in ptrs:
        if p != 0xFFFFFFFF:
            out.append(None)                # not inline: a string we cannot read
            continue
        end = data.index(b'\0', pos)
        out.append(data[pos:end].decode('latin1'))
        pos = end + 1
    return name, out


def level_lists(atlas, game, zone):
    """-> {category: [strings]} of the zone's ncs_<cat>_level lists, or None when Atlas cannot open the zone."""
    tmp = tempfile.mkdtemp(prefix='ncs319_')
    try:
        subprocess.run([atlas, '--unzone', game, zone, tmp], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                       timeout=120, creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
        index = os.path.join(tmp, 'zone.tsv')
        if not os.path.exists(index):
            return None
        lists = {}
        with open(index, encoding='utf-8', errors='replace') as f:
            next(f, None)
            for line in f:
                parts = line.rstrip('\r\n').split('\t')
                if len(parts) < 5 or parts[1] != str(NCS_TYPE):
                    continue
                with open(os.path.join(tmp, parts[4]), 'rb') as a:
                    name, strings = parse_ncs_asset(a.read())
                if name and name.startswith('ncs_') and name.endswith('_level'):
                    if None in strings:
                        raise ValueError('%s: %s has a string that is not inline' % (zone, name))
                    lists[name[4:-6]] = strings
        return lists if lists else None
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def build(base_rows, lists):
    """base_rows with their level rows dropped, then each category's level strings it does not hold yet."""
    rows = [r for r in base_rows if not is_level(r[3])]
    names, top, numbered = {}, {}, {}
    for idx, cat, name, _ in rows:
        names.setdefault(cat, set()).add(name.lower())
        if idx >= 0:
            top[cat] = max(top.get(cat, idx), idx)
            numbered[cat] = True
    # the client lists categories in its own order; level rows go right after their category's last row
    out = list(rows)
    for cat, strings in lists.items():
        if cat not in names:
            continue                        # a category the client's table does not carry (fxt)
        added = []
        for s in strings:
            if s.lower() in names[cat]:
                continue
            names[cat].add(s.lower())
            if numbered.get(cat):
                top[cat] += 1
                added.append((top[cat], cat, s, 'ncs_%s_level' % cat))
            else:
                added.append((-1, cat, s, 'ncs_%s_level' % cat))
        if added:
            last = max(i for i, r in enumerate(out) if r[1] == cat)
            out[last + 1:last + 1] = added
    return out


def write_table(path, rows):
    tmp = path + '.tmp'
    with open(tmp, 'w', encoding='utf-8', errors='surrogateescape', newline='') as f:
        for idx, cat, name, src in rows:
            f.write('%d\t%s\t%s\t%s\n' % (idx, cat, name, src))
    os.replace(tmp, path)


def first_composed(rows):
    top = max((idx for idx, cat, _, _ in rows if cat == 'wep' and idx >= 0), default=5960 + 1223)
    return top - 5960 + 1


def pick_base(out_dir):
    """A client-written mp table to start from (any mp map's; the level rows are dropped)."""
    for name in sorted(os.listdir(out_dir)):
        if name.startswith('r1-mod_ncs319_mp_') and name.endswith('.tsv'):
            rows = read_table(os.path.join(out_dir, name))
            if sum(1 for r in rows if r[1] == 'wep') > 1200:
                return os.path.join(out_dir, name)
    shared = os.path.join(out_dir, 'r1-mod_ncs319.tsv')
    return shared if os.path.exists(shared) else None


NOT_MAPS = {'mp_playlists'}


def zone_game(game, map_name, extra_dirs):
    """The folder Atlas opens map_name.ff from: the game itself, or for a zone that only ships inside IIPS .ifs
    archives (extracted to one of extra_dirs, e.g. private\\zones319_ifs), a stand-in game folder in %TEMP% whose
    client_shipRetail\\chinese is a junction to that directory and which holds the game exe (Atlas reads the archive
    key from it). None when no source has the zone."""
    if os.path.isfile(os.path.join(game, 'client_shipRetail', 'chinese', map_name + '.ff')):
        return game
    for d in extra_dirs:
        if not os.path.isfile(os.path.join(d, map_name + '.ff')):
            continue
        stand_in = os.path.join(tempfile.gettempdir(), 'r1-ncs319-' + '%08x' % zlib.crc32(os.path.abspath(d).lower().encode()))
        chinese = os.path.join(stand_in, 'client_shipRetail', 'chinese')
        exe = os.path.join(stand_in, 'codoMP_client_shipRetail.exe')
        if not os.path.exists(chinese):
            os.makedirs(os.path.dirname(chinese), exist_ok=True)
            subprocess.run(['cmd.exe', '/c', 'mklink', '/J', chinese, os.path.abspath(d)], stdout=subprocess.DEVNULL,
                           stderr=subprocess.DEVNULL, creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
        if not os.path.exists(exe):
            src = os.path.join(game, 'codoMP_client_shipRetail.exe')
            try:
                os.link(src, exe)
            except OSError:
                shutil.copy2(src, exe)
        return stand_in if os.path.isdir(chinese) else None
    return None


def all_maps(game, extra_dirs=()):
    maps = []
    zones = os.path.join(game, 'client_shipRetail', 'chinese')
    for folder in [zones] + list(extra_dirs):
        for name in sorted(os.listdir(folder)) if os.path.isdir(folder) else []:
            if name.startswith('mp_') and name.endswith('.ff') and not name.endswith(('_load.ff', '_const.ff')) \
                    and name[:-3] not in NOT_MAPS and name[:-3] not in maps:
                maps.append(name[:-3])
    users = os.path.join(game, 'usermaps')
    for name in sorted(os.listdir(users)) if os.path.isdir(users) else []:
        if os.path.isfile(os.path.join(users, name, name + '.ff')) and name not in maps:
            maps.append(name)
    return maps


def generate(map_name, *, atlas=ATLAS_DEFAULT, game=GAME_DEFAULT, out_dir=None, force=False, base=None, log=print,
             extra_dirs=()):
    """Write <out_dir>/r1-mod_ncs319_<map>.tsv unless it exists (force: always) -> (path, first composed slot,
    'written' / 'kept' / 'no-base'). Used by the backend before it starts a custom game's server."""
    out_dir = out_dir or game
    path = os.path.join(out_dir, 'r1-mod_ncs319_%s.tsv' % map_name)
    if os.path.exists(path) and not force:
        return path, first_composed(read_table(path)), 'kept'
    base = base or pick_base(out_dir)
    if not base:
        return path, None, 'no-base'
    source = zone_game(game, map_name, extra_dirs)
    lists = level_lists(atlas, source, map_name + '.ff') if source and atlas and os.path.exists(atlas) else None
    if lists is None:
        log('%s: Atlas did not open the zone; the level-free table is used' % map_name)
        lists = {}
    rows = build(read_table(base), lists)
    write_table(path, rows)
    return path, first_composed(rows), 'written'


def main(argv):
    p = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    p.add_argument('--atlas', default=os.environ.get('R1_ATLAS', ATLAS_DEFAULT))
    p.add_argument('--game', default=GAME_DEFAULT)
    p.add_argument('--out', default=None, help='where the tables go (default: the game folder, beside '
                                                'codol_319TypesPath)')
    p.add_argument('--force', action='store_true', help='rewrite tables that exist')
    p.add_argument('--check', action='store_true', help='compare with the tables the client wrote; write nothing')
    p.add_argument('--zones', action='append', default=[],
                   help='another folder of 3.19 map zones (the ones only shipped in .ifs archives); repeatable')
    p.add_argument('maps', nargs='*')
    a = p.parse_args(argv[1:])
    out_dir = a.out or a.game
    base = pick_base(out_dir)
    if not base:
        print('no client-written mp table (r1-mod_ncs319_mp_*.tsv) in %s: join any mp map once first' % out_dir)
        return 2
    maps = a.maps or all_maps(a.game, a.zones)
    bad = 0
    for m in maps:
        if a.check:
            have = os.path.join(out_dir, 'r1-mod_ncs319_%s.tsv' % m)
            if not os.path.exists(have):
                continue
            source = zone_game(a.game, m, a.zones)
            lists = level_lists(a.atlas, source, m + '.ff') if source else None
            if lists is None:
                print('%-28s skipped (Atlas cannot open it)' % m)
                continue
            want = [r[:3] for r in read_table(have)]
            got = [r[:3] for r in build(read_table(base), lists)]
            same = want == got
            bad += not same
            print('%-28s %s (first composed %d, client %d)' % (m, 'same' if same else 'DIFFERENT',
                                                            first_composed(build(read_table(base), lists)),
                                                            first_composed(read_table(have))))
            continue
        path, first, state = generate(m, atlas=a.atlas, game=a.game, out_dir=out_dir, force=a.force, base=base,
                                      extra_dirs=a.zones)
        print('%-28s %-8s first composed %s' % (m, state, first))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
