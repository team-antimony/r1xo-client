"""Self-authored marketplace catalog for the 3.19.26.22 client (service 80 tasks 70, 107, 119).

The record layouts come from the client's own readers (sub_B8AC90 for a SKU, sub_B8B020 for a product,
sub_B8B450 for task 119; notes in private/notes/marketplace_task70_107_119_layouts.md). Field meanings beyond the item
id are inferred, so everything here is a test catalog: it is only served when state/store319_catalog.json exists, and
the file is written by `python -m local_auth.catalog319 --test` from the client's own item table, not copied from any
other platform.

SKU record (wire order, tagged values): u32 item id, u32 sku id, u8 kind, blob<=64 name, u8, u32, u32, u32, u8 (5),
blob<=1536 description, u32, u16, u32 version, u8, u32, u32 element count, elements (u8, u32) each, u8 trailer.
Task 107 records are two u32, task 119 records are not produced (the client only asks for them when a dvar is set).
"""
import argparse
import json
from pathlib import Path
import struct

from .frames import w_blob, w_u8, w_u32

ROOT = Path(__file__).resolve().parent.parent
CATALOG_PATH = ROOT / 'state' / 'store319_catalog.json'
ITEMS_CSV = ROOT.parent / 'data' / '319' / 'tables' / 'mp_coMarketplaceItems.csv'

SKU_TASK, PRODUCT_TASK, DISCOUNT_TASK = 70, 107, 119
MAX_SKUS = 0x6D60                      # the client's array holds 28000 records
NAME_MAX, DESCRIPTION_MAX = 64, 1536
SKU_KIND = 1                           # the reader's default for this byte


def w_u16(value):
    return bytes([6]) + struct.pack('<H', value)


def sku_record(item_id, sku_id, name='', description='', version=1, kind=SKU_KIND):
    name_bytes = name.encode('utf-8')[:NAME_MAX]
    desc_bytes = description.encode('utf-8')[:DESCRIPTION_MAX]
    return b''.join([
        w_u32(item_id), w_u32(sku_id), w_u8(kind), w_blob(name_bytes),
        w_u8(0), w_u32(0), w_u32(0), w_u32(0), w_u8(5),
        w_blob(desc_bytes), w_u32(0), w_u16(0), w_u32(version),
        w_u8(0), w_u32(0),
        w_u32(0),                       # no sub-elements
        w_u8(0)])                       # trailer byte read by sub_B8AEE0


def product_record(product_id, version=1):
    return w_u32(product_id) + w_u32(version)


def sku_records(skus, version=1):
    """Records for a catalog's {sku id: offer}; offers are the dicts store319.py prices purchases with."""
    records = []
    for sku_id in sorted(skus)[:MAX_SKUS]:
        offer = skus[sku_id]
        items = offer.get('items') or []
        item_id = int(items[0]['item_id']) if items else 0
        records.append(sku_record(item_id, int(sku_id), offer.get('name', 'sku%d' % sku_id), '', version))
    return records


def page_size(values, default=1000):
    """The request's page size: the first value in its first two u32 slots that looks like one."""
    for value in values[:2]:
        if isinstance(value, int) and 1 < value <= 5000:
            return value
    return default


def reply_body(task, transaction_id, records, total=None):
    """u64 txn, u32 0, u8 task, u32 count, then u32 total and the records (the client reads count, then total)."""
    total = len(records) if total is None else total
    body = (bytes([10]) + struct.pack('<Q', transaction_id) + w_u32(0) + w_u8(task) + w_u32(len(records)))
    if records:
        body += w_u32(total) + b''.join(records)
    return body


def test_catalog(item_ids, count=8, price=100):
    """A small catalog over the first `count` item ids of the client's table (sku id = 90000 + item id)."""
    skus = {}
    for item_id in item_ids[:count]:
        skus[str(90000 + item_id)] = {'name': 'test sku for item %d' % item_id, 'currency': 1, 'price': price,
                                      'items': [{'item_id': item_id, 'qty': 1}]}
    return {'skus': skus, 'note': 'test catalog written by local_auth.catalog319; layouts are from the client reader'}


def main(argv=None):
    from .store319 import catalog_items
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--test', action='store_true', help='write a small test catalog')
    parser.add_argument('--count', type=int, default=8)
    parser.add_argument('--out', type=Path, default=CATALOG_PATH)
    parser.add_argument('--remove', action='store_true', help='delete the catalog so the store answers empty again')
    args = parser.parse_args(argv)
    if args.remove:
        args.out.unlink(missing_ok=True)
        print('removed', args.out)
        return 0
    if not args.test:
        parser.error('nothing to do: pass --test or --remove')
    ids = catalog_items(ITEMS_CSV)
    if not ids:
        print('no item ids found in', ITEMS_CSV)
        return 1
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(test_catalog(ids, args.count), indent=1), encoding='utf-8')
    print('wrote', args.out)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
