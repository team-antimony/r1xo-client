"""Self-authored marketplace catalog for the 3.19.26.22 client (service 80 tasks 70, 107, 119).

The record layouts come from the client's own readers (sub_B8AC90 for a SKU, sub_B8B020 for a product,
sub_B8B450 for task 119; notes in private/notes/marketplace_task70_107_119_layouts.md). Field meanings beyond the item
id are inferred, so everything here is a test catalog: it is only served when state/store319_catalog.json exists, and
the file is written by `python -m local_auth.catalog319 --test` from the client's own item table, not copied from any
other platform. `--build` writes the deterministic storefront catalog from the staged 3.19 table: non-`wat`
offered rows, small categories first, paged by the client. Prices are nominal; ownership is seeded by
store319.py, not tied to a purchase.

SKU record (wire order, tagged values): u32 item id, u32 sku id, u8 kind, blob<=64 name, u8, u32, u32, u32, u8 (5),
blob<=1536 description, u32, u16, u32 version, u8, u32, u32 element count, elements (u8, u32) each, u8 trailer.
Task 107 records are two u32, task 119 records are not produced (the client only asks for them when a dvar is set).
"""
import argparse
import json
from pathlib import Path
import struct

from .frames import w_blob, w_u8, w_u32
from .store319 import UNRESOLVABLE_ITEMS, default_items_csv, marketplace_rows

ROOT = Path(__file__).resolve().parent.parent
CATALOG_PATH = ROOT / 'state' / 'store319_catalog.json'

SKU_TASK, PRODUCT_TASK, DISCOUNT_TASK = 70, 107, 119
MAX_SKUS = 0x6D60                      # the client's array holds 28000 records
# The storefront is not a real economy: ownership is seeded separately, and price is nominal.
SOLD_TYPES = frozenset(('wea', 'cat', 'equ', 'per', 'kis', 'itm', 'cha', 'bdg', 'pcb', 'pct', 'pci'))
SOLD_PRIORITY = {'equ': 0, 'per': 0, 'kis': 0, 'itm': 0, 'cha': 0, 'bdg': 0, 'wea': 1, 'cat': 2,
                 'pcb': 3, 'pct': 3, 'pci': 3}
# 1649370 task 70 (sub_4A80C0 -> sub_B86A40) serializes the page number (a4) and page size (a5),
# then a flag and a filter string. The completion callback sub_4A8200 advances dword_82C4A90 by
# the returned count and asks the next page while count == page size, so the backend pages the
# sold set instead of capping it.
SOLD_CAP = MAX_SKUS                    # the client's own array limit; pages are 1000 records by default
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


def product_records(products, default_version=1):
    """Records for task 107 from catalog['products'] ({product_id: {version, ...}})."""
    out = []
    for pid in sorted(int(k) for k in (products or {})):
        meta = products.get(str(pid)) or products.get(pid) or {}
        out.append(product_record(pid, int(meta.get('version', default_version))))
    return out


def discount_record(sku_id, discount_pct, currency_id=1, price=0):
    """Task 119 discount record (minimal tagged fields: u32 sku, u32 pct, u8 currency, u32 price)."""
    return w_u32(int(sku_id)) + w_u32(int(discount_pct)) + w_u8(int(currency_id)) + w_u32(int(price))


def sku_records(skus, version=1):
    """Records for a catalog's {sku id: offer}; offers are the dicts store319.py prices purchases with."""
    records = []
    for sku_id in sorted(skus)[:MAX_SKUS]:
        offer = skus[sku_id]
        items = offer.get('items') or []
        item_id = int(items[0]['item_id']) if items else 0
        records.append(sku_record(item_id, int(sku_id), offer.get('name', 'sku%d' % sku_id), '', version))
    return records


def page_fields(values, default_page=1, default_size=1000):
    """The request's (page number, page size): task 70 writes page number then page size."""
    page = values[0] if values and isinstance(values[0], int) and 1 <= values[0] <= MAX_SKUS else default_page
    size = values[1] if len(values) > 1 and isinstance(values[1], int) and 1 < values[1] <= 5000 else default_size
    return page, size


def page_size(values, default=1000):
    """The request's page size (kept for callers that only need it)."""
    return page_fields(values, default_size=default)[1]


def reply_body(task, transaction_id, records, total=None):
    """u64 txn, u32 0, u8 task, u32 count, then u32 total and the records (the client reads count, then total)."""
    total = len(records) if total is None else total
    body = (bytes([10]) + struct.pack('<Q', transaction_id) + w_u32(0) + w_u8(task) + w_u32(len(records)))
    if records:
        body += w_u32(total) + b''.join(records)
    return body


def sold_rows(rows, cap=SOLD_CAP):
    """The storefront set: non-`wat`, offered rows, small categories first, then weapons/cosmetics.

    The cap is a storefront page limit, not an ownership limit. The inventory grant owns every
    non-`wat` row; this list only decides what the shop lists.
    """
    candidates = [row for row in rows if row.type in SOLD_TYPES and row.offer
                  and row.name not in UNRESOLVABLE_ITEMS]
    candidates.sort(key=lambda row: (SOLD_PRIORITY.get(row.type, 9), row.id))
    return candidates[:cap]


def build_catalog(rows, cap=SOLD_CAP, price=1, currency=1):
    """A deterministic test catalog over the sold set; prices are nominal."""
    selected = sold_rows(rows, cap)
    skus = {}
    for row in selected:
        skus[str(90000 + row.id)] = {
            'name': row.name or ('item %d' % row.id),
            'currency': int(currency),
            'price': int(price),
            'items': [{'item_id': row.id, 'qty': 1}],
        }
    return {
        'skus': skus,
        'note': 'generated by local_auth.catalog319 from the staged 3.19 marketplace table; '
                'economy is nominal, ownership is seeded separately',
        'rule': {
            'types': sorted(SOLD_TYPES),
            'offer_only': True,
            'cap': int(cap),
            'order': 'equipment/perks/killstreaks/items/characters/badges, then weapons, then cosmetics, then cards',
            'candidates': len([row for row in rows if row.type in SOLD_TYPES and row.offer]),
            'sold': len(selected),
        },
    }


def test_catalog(item_ids, count=8, price=100):
    """A small catalog over the first `count` item ids of the client's table (sku id = 90000 + item id)."""
    skus = {}
    for item_id in item_ids[:count]:
        skus[str(90000 + item_id)] = {'name': 'test sku for item %d' % item_id, 'currency': 1, 'price': price,
                                      'items': [{'item_id': item_id, 'qty': 1}]}
    return {'skus': skus, 'note': 'test catalog written by local_auth.catalog319; layouts are from the client reader'}


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--build', action='store_true', help='write the storefront catalog from the 3.19 table')
    parser.add_argument('--rich', action='store_true', help='write rich clean-room catalog (packs, bundles, rentals, tags)')
    parser.add_argument('--test', action='store_true', help='write a small test catalog')
    parser.add_argument('--count', type=int, default=8)
    parser.add_argument('--cap', type=int, default=SOLD_CAP)
    parser.add_argument('--price', type=int, default=1)
    parser.add_argument('--out', type=Path, default=CATALOG_PATH)
    parser.add_argument('--remove', action='store_true', help='delete the catalog so the store answers empty again')
    args = parser.parse_args(argv)
    if args.remove:
        args.out.unlink(missing_ok=True)
        print('removed', args.out)
        return 0
    if not args.build and not args.test and not args.rich:
        parser.error('nothing to do: pass --build, --rich, --test or --remove')
    path = default_items_csv()
    rows = marketplace_rows(path)
    if not rows:
        print('no marketplace rows found in', path)
        return 1
    args.out.parent.mkdir(parents=True, exist_ok=True)
    if args.rich:
        from economy.tables import build_rich_catalog
        data = build_rich_catalog(rows, cap=args.cap, sold_types=SOLD_TYPES, unresolvable=UNRESOLVABLE_ITEMS)
        print('marketplace', path, 'rows', len(rows), 'rich skus', len(data['skus']),
              'products', len(data['products']), 'tags', len(data['tags']))
    elif args.build:
        data = build_catalog(rows, cap=args.cap, price=args.price)
        print('marketplace', path, 'rows', len(rows), 'sold', len(data['skus']),
              'candidates', data['rule']['candidates'])
    else:
        ids = [row.id for row in rows]
        data = test_catalog(ids, args.count)
    args.out.write_text(json.dumps(data, indent=1), encoding='utf-8')
    print('wrote', args.out)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
