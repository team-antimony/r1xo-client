import json
import struct
import tempfile
import unittest
from pathlib import Path

from local_auth.store319 import (ERR_FUNDS, ERR_NOT_FOUND, MAX_REPLY, Store319, grant_items, item_record,
                                 read_values)

TXN = 7
USER = 0x1122334455667788


def store(tmp, items=(100, 60002, 60011), wallet=None, catalog=None):
    csv = Path(tmp) / 'items.csv'
    csv.write_text(''.join('%d,name%d,wea,,\n' % (i, i) for i in items))
    if catalog is not None:
        (Path(tmp) / 'store319_catalog.json').write_text(json.dumps({'skus': catalog}))
    return Store319(Path(tmp) / 'store.sqlite', items_csv=csv, seed_wallet=wallet)


def head(body, task, count):
    return (bytes([10]) + struct.pack('<Q', TXN) + bytes([8]) + struct.pack('<I', 0) + bytes([3, task]) +
            bytes([8]) + struct.pack('<I', count) + (bytes([8]) + struct.pack('<I', count) if count else b''))


class Store319Tests(unittest.TestCase):
    def test_wallet_reply(self):
        with tempfile.TemporaryDirectory() as tmp:
            body, note = store(tmp, wallet={1: 500000, 2: 1234}).handle(
                130, bytes.fromhex('080a00000000'), user_id=USER, transaction_id=TXN)
        expected = head(body, 130, 2) + bytes([3, 1, 8]) + struct.pack('<I', 500000) + bytes([3, 2, 8]) + \
            struct.pack('<I', 1234)
        self.assertEqual(body, expected)

    def test_item_record_matches_the_client_layout(self):
        rec = item_record(60011)
        self.assertEqual(rec, bytes([8]) + struct.pack('<I', 60011) + bytes([8]) + struct.pack('<I', 1) +
                         bytes([8]) + struct.pack('<I', 0) + bytes([19, 8]) + struct.pack('<I', 0) +
                         bytes([8]) + b'\xff' * 4 + bytes([9]) + struct.pack('<q', (1 << 63) - 1) +
                         bytes([6, 0, 0]) + bytes([8]) + b'\xff' * 4 + bytes([3, 0]))
        self.assertEqual(len(rec), 56 - 9 - 2)  # Ember Forge's 56-byte record includes the u64/"" prefix

    def test_inventory_and_summary(self):
        with tempfile.TemporaryDirectory() as tmp:
            s = store(tmp)
            body, note = s.handle(203, bytes.fromhex('1000064e2000'), user_id=USER, transaction_id=TXN)
            self.assertEqual(note['items'], 3)
            self.assertTrue(body.startswith(head(body, 203, 3)))
            prefix = bytes([10]) + struct.pack('<Q', USER) + bytes([16, 0])
            self.assertEqual(body[len(head(body, 203, 3)):], b''.join(prefix + item_record(i) for i in
                                                                      (100, 60002, 60011)))
            body, note = s.handle(230, bytes.fromhex('100000'), user_id=USER, transaction_id=TXN)
            self.assertEqual((note['currencies'], note['items']), (2, 3))
            self.assertTrue(body.endswith(bytes([8]) + struct.pack('<I', 0)))   # empty pair list

    def test_purchase_debits_and_grants(self):
        catalog = {'530': {'currency': 1, 'price': 190, 'items': [{'item_id': 60002, 'qty': 1,
                                                                    'duration_s': 604800}]},
                   '9': {'currency': 2, 'price': 600, 'items': [{'item_id': 50000, 'qty': 2}]}}
        args = lambda sku: (bytes.fromhex('1000') + bytes([8]) + struct.pack('<I', 1) + bytes([8]) +
                            struct.pack('<I', sku) + bytes([8]) + struct.pack('<I', 1) + bytes([8]) +
                            struct.pack('<I', 1) + bytes.fromhex('0100') + bytes([8]) + struct.pack('<I', 1) +
                            bytes([10]) + bytes(8) + bytes.fromhex('1000') + bytes([8]) + bytes(4) + bytes([8]) +
                            bytes(4) + bytes([3, 0, 8]) + struct.pack('<I', 1) + b'\x00')
        with tempfile.TemporaryDirectory() as tmp:
            s = store(tmp, items=(100,), wallet={1: 1000, 2: 500}, catalog=catalog)
            self.assertEqual(read_values(args(530))[2], 530)
            body, note = s.handle(154, args(530), user_id=USER, transaction_id=TXN, now=1000)
            self.assertEqual(body, bytes([10]) + struct.pack('<Q', TXN) + bytes([8]) + bytes(4) + bytes([3, 154]) +
                             bytes([8]) + bytes(4) + bytes([8]) + bytes(4))
            self.assertEqual(dict(s.wallet(USER))[1], 810)
            self.assertIn((60002, 1, 0, 1000 + 604800), s.inventory(USER, now=1000))
            body, note = s.handle(154, args(9), user_id=USER, transaction_id=TXN)   # 600 > 500 coins
            self.assertEqual(note['error'], ERR_FUNDS)
            self.assertEqual(body, bytes([10]) + struct.pack('<Q', TXN) + bytes([8]) + struct.pack('<I', ERR_FUNDS) +
                             bytes([3, 154, 10]) + struct.pack('<Q', TXN))
            body, note = s.handle(154, args(4242), user_id=USER, transaction_id=TXN)
            self.assertEqual(note['error'], ERR_NOT_FOUND)

    def test_other_tasks_fall_back(self):
        with tempfile.TemporaryDirectory() as tmp:
            self.assertIsNone(store(tmp).handle(107, b'', user_id=USER, transaction_id=TXN))

    def test_large_inventory_stays_under_the_client_limit(self):
        with tempfile.TemporaryDirectory() as tmp:
            body, note = store(tmp, items=range(1, 20000)).handle(203, b'\x10\x00\x06\x20\x4e\x00',
                                                                  user_id=USER, transaction_id=TXN)
            self.assertLess(len(body) + 20, MAX_REPLY)
            self.assertGreater(note['dropped'], 0)      # 20k rows exceed the one-reply limit

    def test_real_client_table_seeds_under_the_limit(self):
        from local_auth.store319 import ITEMS_CSV, grant_items
        ids = grant_items(ITEMS_CSV)
        if not ids:
            self.skipTest('client table not present')
        with tempfile.TemporaryDirectory() as tmp:
            s = Store319(Path(tmp) / 's.sqlite')
            body, note = s.handle(203, b'\x10\x00\x06\x20\x4e\x00', user_id=USER, transaction_id=TXN)
            self.assertEqual(len(s.inventory(USER)), len(ids))
            self.assertEqual(note['items'], len(ids))
            self.assertNotIn('dropped', note)
            self.assertLess(len(body) + 20, MAX_REPLY)

    def test_seed_policy_change_reseeds_existing_users(self):
        with tempfile.TemporaryDirectory() as tmp:
            s = Store319(Path(tmp) / 's.sqlite', items_csv=Path(tmp) / 'items.csv')
            (Path(tmp) / 'items.csv').write_text('100,a,wea,,,1,0\n200,b,wat,,,1,0\n')
            s.seed_policy_version = 1
            self.assertEqual([i for i, *_ in s.inventory(USER)], [100])
            (Path(tmp) / 'items.csv').write_text('100,a,wea,,,1,0\n200,b,wea,,,1,0\n')
            s.seed_policy_version = 2
            self.assertEqual([i for i, *_ in s.inventory(USER)], [100, 200])
