import json
import struct
import tempfile
import unittest
from pathlib import Path

from local_auth import catalog319
from local_auth.store319 import Store319

TXN = 9
USER = 1


def make_store(tmp, skus=None):
    csv = Path(tmp) / 'items.csv'
    csv.write_text('100,a,cat,,\n200,b,cat,,\n')
    if skus is not None:
        (Path(tmp) / 'store319_catalog.json').write_text(json.dumps({'skus': skus}))
    return Store319(Path(tmp) / 'store.sqlite', items_csv=csv)


class Catalog319Tests(unittest.TestCase):
    def test_sku_record_follows_the_reader_order(self):
        rec = catalog319.sku_record(100, 90100, name='ab', version=7)
        tags = []
        off = 0
        while off < len(rec):                      # walk the tagged values and check the shape
            tag = rec[off]
            off += 1
            if tag == 3:
                tags.append(('u8', rec[off])); off += 1
            elif tag == 6:
                tags.append(('u16', struct.unpack_from('<H', rec, off)[0])); off += 2
            elif tag == 8:
                tags.append(('u32', struct.unpack_from('<I', rec, off)[0])); off += 4
            elif tag == 19:
                self.assertEqual(rec[off], 8)
                n = struct.unpack_from('<I', rec, off + 1)[0]
                tags.append(('blob', rec[off + 5:off + 5 + n])); off += 5 + n
            else:
                self.fail('tag %d' % tag)
        kinds = [k for k, _ in tags]
        self.assertEqual(kinds, ['u32', 'u32', 'u8', 'blob', 'u8', 'u32', 'u32', 'u32', 'u8', 'blob', 'u32', 'u16',
                                 'u32', 'u8', 'u32', 'u32', 'u8'])
        self.assertEqual(tags[0], ('u32', 100))
        self.assertEqual(tags[1], ('u32', 90100))
        self.assertEqual(tags[3], ('blob', b'ab'))
        self.assertEqual(tags[12], ('u32', 7))     # version slot, +1660 in the client

    def test_blobs_are_capped_like_the_client_buffers(self):
        rec = catalog319.sku_record(1, 2, name='x' * 200, description='y' * 5000)
        self.assertLess(len(rec), 1700)

    def test_empty_without_a_catalog_file(self):
        with tempfile.TemporaryDirectory() as tmp:
            self.assertIsNone(make_store(tmp).handle(70, b'\x08\x64\x00\x00\x00', user_id=USER, transaction_id=TXN))

    def test_sku_reply_counts_and_total(self):
        with tempfile.TemporaryDirectory() as tmp:
            s = make_store(tmp, {'90100': {'items': [{'item_id': 100}]}, '90200': {'items': [{'item_id': 200}]}})
            body, note = s.handle(70, bytes([8]) + struct.pack('<I', 1) + bytes([8]) + struct.pack('<I', 100) + b'\x00',
                                  user_id=USER, transaction_id=TXN)
        self.assertEqual(note['catalog'], 2)
        head = bytes([10]) + struct.pack('<Q', TXN) + bytes([8, 0, 0, 0, 0, 3, 70, 8]) + struct.pack('<I', 2)
        self.assertTrue(body.startswith(head))
        self.assertEqual(body[len(head):len(head) + 5], bytes([8]) + struct.pack('<I', 2))

    def test_reply_stays_below_the_page_size(self):
        with tempfile.TemporaryDirectory() as tmp:
            skus = {str(i): {'items': [{'item_id': 100}]} for i in range(1, 11)}
            s = make_store(tmp, skus)
            _, note = s.handle(70, bytes([8]) + struct.pack('<I', 1) + bytes([8]) + struct.pack('<I', 5) + b'\x00',
                              user_id=USER, transaction_id=TXN)
        self.assertEqual(note['catalog'], 5)

    def test_products_stay_empty(self):
        with tempfile.TemporaryDirectory() as tmp:
            s = make_store(tmp, {'1': {'items': [{'item_id': 100}]}})
            body, note = s.handle(107, b'\x00', user_id=USER, transaction_id=TXN)
        self.assertEqual(note['catalog'], 0)
        self.assertEqual(body[-5:], bytes([8, 0, 0, 0, 0]))

    def test_test_catalog_matches_the_purchase_shape(self):
        data = catalog319.test_catalog([100, 200, 300], count=2, price=50)
        self.assertEqual(sorted(data['skus']), ['90100', '90200'])
        self.assertEqual(data['skus']['90100']['items'][0]['item_id'], 100)


if __name__ == '__main__':
    unittest.main()
