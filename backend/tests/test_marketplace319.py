import csv
import json
import struct
import tempfile
import unittest
import zlib
from pathlib import Path

from local_auth import catalog319, classseed319, secure319
from local_auth.dwprofiles import DwProfileStore
from local_auth.frames import w_u64
from local_auth.store319 import (ITEMS_CSV, MAX_REPLY, Store319, UNRESOLVABLE_ITEMS, grant_items,
                                 grant_item_rows, marketplace_rows, wat_items_for_weapons)

USER = 0x1122334455667788


class TableTests(unittest.TestCase):
    def test_staged_3_19_table_counts_and_grant(self):
        rows = marketplace_rows(ITEMS_CSV)
        if not rows:
            self.skipTest('3.19 marketplace table not staged')
        self.assertEqual(len(rows), 20208)
        self.assertEqual((min(row.id for row in rows), max(row.id for row in rows)), (100, 60901))
        types = {}
        for row in rows:
            types[row.type] = types.get(row.type, 0) + 1
        self.assertEqual(types, {'wat': 16219, 'cat': 1534, 'wea': 1412, 'pcb': 397, 'pct': 215,
                                 'pci': 139, 'equ': 120, 'itm': 55, 'kis': 44, 'cha': 27,
                                 'per': 25, 'bdg': 21})
        self.assertEqual(len(grant_items(ITEMS_CSV)), 3982)
        self.assertEqual(len(grant_item_rows(ITEMS_CSV)), 3982)
        self.assertFalse(any(row.type == 'wat' for row in grant_item_rows(ITEMS_CSV)))
        self.assertEqual(sum(1 for row in rows if not row.offer), 592)

    def test_rows_without_a_spawnable_definition_are_not_granted(self):
        rows = marketplace_rows(ITEMS_CSV)
        if not rows:
            self.skipTest('3.19 marketplace table not staged')
        self.assertTrue(UNRESOLVABLE_ITEMS <= {row.name for row in rows})
        self.assertFalse(UNRESOLVABLE_ITEMS & {row.name for row in grant_item_rows(ITEMS_CSV)})

    def test_offer_column_is_not_a_validity_filter(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'items.csv'
            path.write_text('100,default,cat,hea,,,0,0\n101,sold,cat,hea,,,1,0\n', encoding='utf-8')
            rows = marketplace_rows(path)
            self.assertEqual([(row.id, row.offer) for row in rows], [(100, False), (101, True)])
            self.assertEqual(grant_items(path), [100, 101])


class GrantTests(unittest.TestCase):
    def test_wat_is_not_seeded_and_policy_change_reseeds(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'items.csv'
            path.write_text('100,a,wea,,,1,0\n200,b,wat,,,1,0\n', encoding='utf-8')
            store = Store319(Path(tmp) / 's.sqlite', items_csv=path)
            self.assertEqual([row[0] for row in store.inventory(USER)], [100])
            self.assertEqual(store.grant_item_names(), ['a'])
            # a new policy version re-reads the same table and adds the newly-granted type
            path.write_text('100,a,wea,,,1,0\n200,b,wea,,,1,0\n', encoding='utf-8')
            store.seed_policy_version += 1
            self.assertEqual([row[0] for row in store.inventory(USER)], [100, 200])

    def test_reseed_prunes_rows_the_policy_rejects(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'items.csv'
            path.write_text('100,a,wea,,,1,0\n101,b,wea,,,1,0\n', encoding='utf-8')
            store = Store319(Path(tmp) / 's.sqlite', items_csv=path)
            self.assertEqual([row[0] for row in store.inventory(USER)], [100, 101])
            # the same id becomes a catalogue row with no spawnable definition
            path.write_text('100,a,wea,,,1,0\n101,spbcgunship_mp,wea,,,0,0\n', encoding='utf-8')
            store.seed_policy_version += 1
            self.assertEqual([row[0] for row in store.inventory(USER)], [100])

    def test_curated_3_19_inventory_fits_one_reply(self):
        if not marketplace_rows(ITEMS_CSV):
            self.skipTest('3.19 marketplace table not staged')
        with tempfile.TemporaryDirectory() as tmp:
            store = Store319(Path(tmp) / 's.sqlite')
            for task, args in ((203, b'\x10\x00\x06\x20\x4e\x00'), (230, b'\x10\x00\x00')):
                body, note = store.handle(task, args, user_id=USER, transaction_id=1)
                self.assertEqual(note['items'], 3982)
                self.assertNotIn('dropped', note)
                self.assertLess(len(body) + 20, MAX_REPLY)


class CatalogTests(unittest.TestCase):
    def test_sold_rule_is_deterministic_and_respects_the_cap(self):
        from collections import namedtuple
        Row = namedtuple('Row', 'id name type group offer')
        rows = [Row(300, 'weapon', 'wea', 'w0', True),
                Row(100, 'perk', 'per', 'perk', True),
                Row(200, 'watch', 'wat', 'muz', True),
                Row(400, 'default', 'cat', 'hea', False)]
        selected = catalog319.sold_rows(rows, cap=2)
        self.assertEqual([row.id for row in selected], [100, 300])   # small categories first
        data = catalog319.build_catalog(rows, cap=2, price=1)
        self.assertEqual(sorted(data['skus']), ['90100', '90300'])
        self.assertEqual((data['rule']['candidates'], data['rule']['sold']), (2, 2))
        self.assertEqual(data['skus']['90100']['items'][0]['item_id'], 100)

    def test_storefront_pages_and_reports_total(self):
        rows = marketplace_rows(ITEMS_CSV)
        if not rows:
            self.skipTest('3.19 marketplace table not staged')
        data = catalog319.build_catalog(rows)
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            path = tmp / 'catalog.json'
            path.write_text(json.dumps(data), encoding='utf-8')
            store = Store319(tmp / 's.sqlite', items_csv=ITEMS_CSV, catalog_path=path)
            request = lambda page, size: bytes([8]) + struct.pack('<I', page) + bytes([8]) + \
                struct.pack('<I', size) + b'\x00'
            body, note = store.handle(70, request(1, 100), user_id=USER, transaction_id=1)
            self.assertEqual((note['catalog'], note['catalog_total'], note['page']), (100, 3884, 1))
            self.assertLess(len(body) + 20, MAX_REPLY)
            body, note = store.handle(70, request(2, 100), user_id=USER, transaction_id=1)
            self.assertEqual((note['catalog'], note['page']), (100, 2))
            body, note = store.handle(70, request(39, 100), user_id=USER, transaction_id=1)
            self.assertEqual((note['catalog'], note['page']), (84, 39))

    def test_real_table_builds_the_full_sold_catalog(self):
        rows = marketplace_rows(ITEMS_CSV)
        if not rows:
            self.skipTest('3.19 marketplace table not staged')
        data = catalog319.build_catalog(rows)
        self.assertEqual(len(data['skus']), 3884)
        self.assertEqual(data['rule']['sold'], 3884)
        self.assertEqual(data['rule']['candidates'], 3884)


class WatTests(unittest.TestCase):
    def test_targeted_weapon_adds_only_its_wat_rows(self):
        rows = marketplace_rows(ITEMS_CSV)
        if not rows:
            self.skipTest('3.19 marketplace table not staged')
        weapon = next(row for row in rows if row.id == 10001 and row.name == 'm4_mp')
        selected = wat_items_for_weapons(ITEMS_CSV, [weapon.id])
        self.assertGreater(len(selected), 0)
        self.assertTrue(all(row.type == 'wat' for row in selected))
        self.assertTrue(all(row.name.endswith('m4') for row in selected))
        with tempfile.TemporaryDirectory() as tmp:
            store = Store319(Path(tmp) / 's.sqlite', items_csv=ITEMS_CSV, wat_weapons=[weapon.id])
            inventory = store.inventory(USER)
            extra = set(row.id for row in selected)
            self.assertTrue(extra.issubset({item_id for item_id, *_ in inventory}))
            self.assertGreater(len(inventory), 3982)
            body, note = store.handle(203, b'\x10\x00\x06\x20\x4e\x00', user_id=USER, transaction_id=1)
            self.assertLessEqual(len(body) + 20, MAX_REPLY)
            self.assertNotIn('dropped', note)

    def test_default_never_includes_wat(self):
        rows = marketplace_rows(ITEMS_CSV)
        if not rows:
            self.skipTest('3.19 marketplace table not staged')
        with tempfile.TemporaryDirectory() as tmp:
            store = Store319(Path(tmp) / 's.sqlite', items_csv=ITEMS_CSV)
            wat_ids = {row.id for row in rows if row.type == 'wat'}
            self.assertFalse(any(item_id in wat_ids for item_id, *_ in store.inventory(USER)))


class SecureItemGateTests(unittest.TestCase):
    def test_item_flags_are_raised_and_maps_are_kept(self):
        with tempfile.TemporaryDirectory() as directory:
            directory = Path(directory)
            flags = 'uf_m4_mp_rank,701,1\nuf_airdrop_rank,702,1\nuf_map_a,3,\n'
            (directory / secure319.UNLOCK_FLAGS_CSV).write_text(flags, encoding='utf-8')
            maps = [[''] * 23, [''] * 23]
            maps[0][0], maps[0][4], maps[0][9], maps[0][22] = '1', 'mp_terminal_cls', 'war;dm', ''
            maps[1][0], maps[1][4], maps[1][9], maps[1][22] = '1', 'mp_map_a', 'war;dm', 'uf_map_a'
            with open(directory / secure319.MAP_LIST_CSV, 'w', newline='', encoding='utf-8') as handle:
                csv.writer(handle).writerows(maps)
            ddl, note = secure319.build_secure_ddl(
                USER, profiles_dir=directory / 'profiles', tables_dir=directory,
                item_names=['m4_mp', 'airdrop', 'unknown_item'])
            flag = lambda index: struct.unpack_from('<h', ddl, secure319.FLAGS_OFFSET + 2 * index)[0]
            self.assertEqual(flag(701), secure319.FLAG_LEVEL)
            self.assertEqual(flag(702), secure319.FLAG_LEVEL)
            self.assertEqual(flag(3), secure319.FLAG_LEVEL)          # map gate still stamped
            self.assertEqual((note['item_flags'], note['item_unresolved']), (2, 1))

    def test_non_zero_fixture_keeps_rank_and_existing_tiers(self):
        with tempfile.TemporaryDirectory() as directory:
            directory = Path(directory)
            (directory / secure319.UNLOCK_FLAGS_CSV).write_text(
                'uf_m4_mp_rank,701,1\nuf_map_a,3,\n', encoding='utf-8')
            row = [''] * 23
            row[0], row[4], row[9], row[22] = '1', 'mp_terminal_cls', 'war;dm', 'uf_map_a'
            with open(directory / secure319.MAP_LIST_CSV, 'w', newline='', encoding='utf-8') as handle:
                csv.writer(handle).writerow(row)
            raw = bytearray(secure319.RECORD_SIZE)
            struct.pack_into('<i', raw, 4840, 1234)          # experience
            struct.pack_into('<i', raw, 4883, 31)            # rank
            struct.pack_into('<i', raw, 4887, 2)             # prestige
            profiles = directory / 'profiles'
            profiles.mkdir()
            (profiles / ('mpdata_s.%d' % USER)).write_bytes(secure319.encode_stored(raw))
            ddl, note = secure319.build_secure_ddl(
                USER, profiles_dir=profiles, tables_dir=directory, item_names=['m4_mp'])
            self.assertEqual(note['item_flags'], 1)
            self.assertEqual(struct.unpack_from('<i', ddl, 4840)[0], 1234)
            self.assertEqual(struct.unpack_from('<i', ddl, 4883)[0], 31)
            self.assertEqual(struct.unpack_from('<i', ddl, 4887)[0], 2)
            self.assertEqual(struct.unpack_from('<h', ddl, secure319.FLAGS_OFFSET + 2 * 701)[0], secure319.FLAG_LEVEL)
            self.assertEqual(struct.unpack_from('<h', ddl, secure319.FLAGS_OFFSET + 2 * 3)[0], secure319.FLAG_LEVEL)

    def test_item_flags_never_lower_an_existing_tier(self):
        with tempfile.TemporaryDirectory() as directory:
            directory = Path(directory)
            (directory / secure319.UNLOCK_FLAGS_CSV).write_text('uf_m4_mp_rank,701,1\n', encoding='utf-8')
            row = [''] * 23
            row[0], row[4], row[9], row[22] = '1', 'mp_terminal_cls', 'war', ''
            with open(directory / secure319.MAP_LIST_CSV, 'w', newline='', encoding='utf-8') as handle:
                csv.writer(handle).writerow(row)
            raw = bytearray(secure319.RECORD_SIZE)
            struct.pack_into('<h', raw, secure319.FLAGS_OFFSET + 2 * 701, 250)
            profiles = directory / 'profiles'
            profiles.mkdir()
            (profiles / ('mpdata_s.%d' % USER)).write_bytes(secure319.encode_stored(raw))
            ddl, note = secure319.build_secure_ddl(
                USER, profiles_dir=profiles, tables_dir=directory, item_names=['m4_mp'])
            self.assertEqual(struct.unpack_from('<h', ddl, secure319.FLAGS_OFFSET + 2 * 701)[0], 250)
            self.assertEqual(note['item_flags'], 0)


class ClassSeedTests(unittest.TestCase):
    def test_offsets_match_the_live_3_19_class_record(self):
        self.assertEqual(classseed319.class_offset(0, 'primary'), 4466)
        self.assertEqual(classseed319.class_offset(0, 'secondary'), 4494)
        self.assertEqual(classseed319.class_offset(0, 'lethal'), 4414)
        self.assertEqual(classseed319.class_offset(1, 'primary'), 4466 + 114)

    def test_patch_and_record_round_trip(self):
        raw = bytearray(classseed319.BUFFER_SIZE)
        classseed319.patch(raw, 0, 'primary', 10001)
        classseed319.patch(raw, 0, 'secondary', 10028)
        classseed319.patch(raw, 0, 'lethal', 60001)
        classseed319.patch(raw, 1, 'tactical', 60006)
        record = classseed319.encode_record(raw)
        self.assertEqual(classseed319.decode_record(record), raw)
        with_trailing = classseed319.encode_record(raw, trailing=b'network-fields')
        self.assertEqual(classseed319.record_trailing(with_trailing), b'network-fields')
        self.assertEqual(classseed319.decode_record(with_trailing), raw)
        self.assertEqual(struct.unpack_from('<H', raw, 4466)[0], 10001)
        self.assertEqual(len(record), 26 + struct.unpack_from('<I', record, 22)[0])
        with self.assertRaises(ValueError):
            classseed319.patch(bytearray(10), 0, 'primary', 1)


class ProfileSeedTests(unittest.TestCase):
    def test_missing_user_gets_the_seed_and_stored_user_wins(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            raw = bytearray(classseed319.BUFFER_SIZE)
            classseed319.patch(raw, 0, 'primary', 10001)
            seed = classseed319.encode_record(raw)
            seed_path = tmp / 'seed.bin'
            seed_path.write_bytes(seed)
            store = DwProfileStore(tmp / 'dwprofiles', seed_path=seed_path)
            results, note = store.results(w_u64(USER))
            self.assertEqual(note['seeded'], ['%016x' % USER])
            self.assertEqual(results, (w_u64(USER) + seed,))
            store.save(USER, classseed319.encode_record(raw))
            results, note = store.results(w_u64(USER))
            self.assertEqual(note['found'], ['%016x' % USER])
            self.assertEqual(note['seeded'], [])
