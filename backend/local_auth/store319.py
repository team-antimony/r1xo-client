"""Demonware marketplace service (80) for the CoD Online 3.19.26.22 client: wallet, inventory, purchases.

Logic ported from Ember Forge's platform server (codol-platform.exe, connection.rs service 80 and
platform-core player_store.rs; AGPL-3.0, credit: Ember Forge). Wire layouts were checked against the 3.19 client's
own readers; the research is in r1-mod's private notes (ef_spec_store.md).

Tasks (Ember Forge answers 70, 107, 119, 173, 174 and 232 with an empty success, which lobby.py's fallback already
does; the client's store works with them empty):
  130 wallet balances     request: u32 max (10)            reply: one record per currency: u8 id, u32 balance
  203 inventory           request: "", u16 max (20000)     reply: per item: u64 user id, "", ITEM
  230 player summary      request: ""                      reply: one record: u64 user id, "", wallet, items, pairs
  154 purchase sku        request: fixed layout, sku and quantity at fields 2 and 4
                          reply: success with no records, or error 8001 (unknown sku) / 8007 (funds) / 8003
ITEM (client reader sub_B8D050): u32 item id, u32 quantity, u32 xp, blob data (empty), u32 expiry date-time
(0xFFFFFFFF = never), i64 expiry duration (i64 max for permanent), u16 0, u32 0xFFFFFFFF, u8 0.

State is kept per user in state/store319.sqlite and seeded on first use: every item the client's own
mp/coMarketplaceItems.csv lists, owned and permanent, and SEED_WALLET in COD points (1) and coins (2), as Ember
Forge does. Purchases price against state/store319_catalog.json (sku -> currency, price, items) when that file
exists; without it every sku is unknown (8001), which is harmless because everything is already owned.
"""
from contextlib import closing
import json
from pathlib import Path
import sqlite3
import struct
import threading
import time
import uuid

from .frames import build_task_reply, w_blob, w_str, w_u8, w_u32, w_u64

MARKETPLACE_SERVICE = 80
WALLET_TASK, PURCHASE_TASK, INVENTORY_TASK, SUMMARY_TASK = 130, 154, 203, 230
SEED_WALLET = {1: 500000, 2: 500000}
MAX_ITEM_ID = 0xFFFE
MAX_REPLY = 0x7FFE3                # the client reads at most 0x80000 bytes; Ember Forge's limit with padding
ERR_NOT_FOUND, ERR_INVALID, ERR_FUNDS = 8001, 8003, 8007

ROOT = Path(__file__).resolve().parent.parent
ITEMS_CSV = ROOT.parent / 'data' / '319' / 'tables' / 'mp_coMarketplaceItems.csv'


def w_u16(value):
    return bytes([6]) + struct.pack('<H', value)


def w_i64(value):
    return bytes([9]) + struct.pack('<q', value)


def item_record(item_id, quantity=1, xp=0, expires_at=None, now=None):
    """ITEM as the client reads it. expires_at None = permanent."""
    if expires_at is None:
        expiry, duration = 0xFFFFFFFF, (1 << 63) - 1
    else:
        now = int(time.time() if now is None else now)
        expiry, duration = int(expires_at), -max(int(expires_at) - now, 0)
    return (w_u32(item_id) + w_u32(quantity) + w_u32(xp) + w_blob(b'') + w_u32(expiry) + w_i64(duration) +
            w_u16(0) + w_u32(0xFFFFFFFF) + w_u8(0))


def read_values(args):
    """Tagged values of a request in order (tags 1, 2, 3, 5, 6, 7, 8, 9, 10, 16, and 19 blobs as bytes); stops at the
    0 terminator."""
    sizes = {1: '<B', 2: '<b', 3: '<B', 5: '<h', 6: '<H', 7: '<i', 8: '<I', 9: '<q', 10: '<Q'}
    values, off = [], 0
    while off < len(args):
        tag = args[off]
        off += 1
        if tag == 0:
            break
        if tag in sizes:
            fmt = sizes[tag]
            values.append(struct.unpack_from(fmt, args, off)[0])
            off += struct.calcsize(fmt)
        elif tag == 16:
            end = args.index(0, off)
            values.append(args[off:end].decode('latin-1'))
            off = end + 1
        elif tag == 19:                     # blob: tag, tagged u32 length, bytes
            if args[off] != 8:
                raise ValueError('blob without a length')
            length = struct.unpack_from('<I', args, off + 1)[0]
            values.append(bytes(args[off + 5:off + 5 + length]))
            off += 5 + length
        else:
            raise ValueError('unsupported tag %d' % tag)
    return values


def catalog_items(path=ITEMS_CSV):
    """Item ids of the client's marketplace table (the inventory seed); [] when the table is not there."""
    ids = []
    try:
        with open(path, encoding='utf-8', errors='replace') as f:
            for line in f:
                head = line.split(',', 1)[0].strip()
                if head.isdigit() and 0 < int(head) <= MAX_ITEM_ID:
                    ids.append(int(head))
    except OSError:
        return []
    return sorted(set(ids))


class Store319:
    def __init__(self, path, *, items_csv=ITEMS_CSV, catalog_path=None, seed_wallet=None):
        self.path = Path(path)
        self.path.parent.mkdir(parents=True, exist_ok=True)
        self.items_csv = Path(items_csv)
        self.catalog_path = Path(catalog_path) if catalog_path else self.path.parent / 'store319_catalog.json'
        self.seed_wallet = dict(SEED_WALLET if seed_wallet is None else seed_wallet)
        self.lock = threading.Lock()
        self._seed_items = None
        with closing(sqlite3.connect(self.path)) as conn, conn:
            conn.executescript(
                'CREATE TABLE IF NOT EXISTS seeded (user_id INTEGER PRIMARY KEY);'
                'CREATE TABLE IF NOT EXISTS wallet (user_id INTEGER, currency_id INTEGER, balance INTEGER NOT NULL,'
                ' PRIMARY KEY (user_id, currency_id));'
                'CREATE TABLE IF NOT EXISTS inventory (user_id INTEGER, item_id INTEGER, quantity INTEGER NOT NULL,'
                ' xp INTEGER NOT NULL DEFAULT 0, expires_at INTEGER, PRIMARY KEY (user_id, item_id));'
                'CREATE TABLE IF NOT EXISTS purchases (receipt_id TEXT PRIMARY KEY, user_id INTEGER, sku INTEGER,'
                ' currency_id INTEGER, price INTEGER, balance_after INTEGER, at INTEGER);'
                'CREATE TABLE IF NOT EXISTS purchase_items (receipt_id TEXT, item_id INTEGER, granted INTEGER,'
                ' quantity_after INTEGER, expires_at INTEGER);')

    # ---------- state ----------
    def _connect(self):
        return closing(sqlite3.connect(self.path))

    def _seed(self, conn, user_id):
        if conn.execute('SELECT 1 FROM seeded WHERE user_id = ?', (user_id,)).fetchone():
            return
        if self._seed_items is None:
            self._seed_items = catalog_items(self.items_csv)
        conn.executemany('INSERT OR IGNORE INTO wallet VALUES (?, ?, ?)',
                         [(user_id, c, b) for c, b in sorted(self.seed_wallet.items())])
        conn.executemany('INSERT OR IGNORE INTO inventory VALUES (?, ?, 1, 0, NULL)',
                         [(user_id, i) for i in self._seed_items])
        conn.execute('INSERT INTO seeded VALUES (?)', (user_id,))

    def wallet(self, user_id):
        with self.lock, self._connect() as conn, conn:
            self._seed(conn, user_id)
            return conn.execute('SELECT currency_id, balance FROM wallet WHERE user_id = ? ORDER BY currency_id',
                                (user_id,)).fetchall()

    def inventory(self, user_id, now=None):
        now = int(time.time() if now is None else now)
        with self.lock, self._connect() as conn, conn:
            self._seed(conn, user_id)
            rows = conn.execute('SELECT item_id, quantity, xp, expires_at FROM inventory WHERE user_id = ? '
                                'AND quantity > 0 ORDER BY item_id', (user_id,)).fetchall()
        return [r for r in rows if r[0] <= MAX_ITEM_ID and (r[3] is None or r[3] > now)]

    def catalog(self):
        try:
            data = json.loads(self.catalog_path.read_text(encoding='utf-8'))
        except (OSError, ValueError):
            return {}
        return {int(k): v for k, v in data.get('skus', {}).items()}

    def purchase(self, user_id, sku, quantity, now=None):
        """-> (error, note). Debits the wallet and grants the sku's items in one transaction."""
        now = int(time.time() if now is None else now)
        offer = self.catalog().get(sku)
        if offer is None:
            return ERR_NOT_FOUND, {'reason': 'unknown sku'}
        if not 1 <= quantity <= 1000:
            return ERR_INVALID, {'reason': 'quantity'}
        currency, price = int(offer.get('currency', 1)), int(offer.get('price', 0)) * quantity
        with self.lock, self._connect() as conn, conn:
            self._seed(conn, user_id)
            row = conn.execute('SELECT balance FROM wallet WHERE user_id = ? AND currency_id = ?',
                               (user_id, currency)).fetchone()
            balance = row[0] if row else 0
            if balance < price:
                return ERR_FUNDS, {'reason': 'insufficient funds', 'balance': balance, 'price': price}
            receipt = str(uuid.uuid4())
            conn.execute('INSERT OR REPLACE INTO wallet VALUES (?, ?, ?)', (user_id, currency, balance - price))
            granted = []
            for item in offer.get('items', []):
                item_id, qty = int(item['item_id']), int(item.get('qty', 1)) * quantity
                duration = item.get('duration_s')
                have = conn.execute('SELECT quantity, expires_at FROM inventory WHERE user_id = ? AND item_id = ?',
                                    (user_id, item_id)).fetchone()
                if have and have[1] is None and have[0] > 0 and duration:
                    expires, after = None, have[0]          # already owned for good: a rental changes nothing
                elif duration:                              # a rental runs on from the current expiry
                    start = max(now, have[1]) if have and have[1] else now
                    expires, after = start + int(duration) * quantity, 1
                else:
                    expires, after = None, (have[0] if have else 0) + qty
                conn.execute('INSERT OR REPLACE INTO inventory VALUES (?, ?, ?, 0, ?)',
                             (user_id, item_id, after, expires))
                conn.execute('INSERT INTO purchase_items VALUES (?, ?, ?, ?, ?)',
                             (receipt, item_id, qty, after, expires))
                granted.append(item_id)
            conn.execute('INSERT INTO purchases VALUES (?, ?, ?, ?, ?, ?, ?)',
                         (receipt, user_id, sku, currency, price, balance - price, now))
        return 0, {'receipt': receipt, 'currency': currency, 'price': price, 'balance_after': balance - price,
                   'items': granted}

    # ---------- wire ----------
    def handle(self, task, args, *, user_id, transaction_id, now=None):
        """-> (reply body, log note), or None when lobby.py's fallback should answer."""
        if task == WALLET_TASK:
            rows = self.wallet(user_id)
            limit = (read_values(args) or [10])[0]
            records = tuple(w_u8(c) + w_u32(b) for c, b in rows[:limit])
            return build_task_reply(task, transaction_id, results=records)[1], {'currencies': len(records)}
        if task == INVENTORY_TASK:
            prefix = w_u64(user_id) + w_str('')
            records = [prefix + item_record(i, q, x, e, now) for i, q, x, e in self.inventory(user_id, now)]
            records = self._fit(task, transaction_id, records)
            return build_task_reply(task, transaction_id, results=tuple(records))[1], {'items': len(records)}
        if task == SUMMARY_TASK:
            wallet = self.wallet(user_id)[:10]
            items = [item_record(i, q, x, e, now) for i, q, x, e in self.inventory(user_id, now)]
            while True:
                record = (w_u64(user_id) + w_str('') + w_u32(len(wallet)) +
                          b''.join(w_u8(c) + w_u32(b) for c, b in wallet) +
                          w_u32(len(items)) + b''.join(items) + w_u32(0))
                if len(record) + 64 < MAX_REPLY or not items:
                    break
                items = items[:len(items) * 9 // 10]
            return (build_task_reply(task, transaction_id, results=(record,))[1],
                    {'currencies': len(wallet), 'items': len(items)})
        if task == PURCHASE_TASK:
            try:
                values = read_values(args)
                sku, quantity = int(values[2]), int(values[4])
            except (ValueError, IndexError, TypeError):
                return self.error_reply(task, transaction_id, ERR_INVALID), {'reason': 'malformed request'}
            error, note = self.purchase(user_id, sku, quantity, now)
            note.update(sku=sku, quantity=quantity)
            if error:
                return self.error_reply(task, transaction_id, error), dict(note, error=error)
            # success with no records: count 0 and total 0 (Ember Forge sub_140BCA910)
            return w_u64(transaction_id) + w_u32(0) + w_u8(task) + w_u32(0) + w_u32(0), note
        return None

    @staticmethod
    def error_reply(task, transaction_id, error):
        # Ember Forge sub_140BCA910: u64 txn, u32 error, u8 task, u64 txn again
        return w_u64(transaction_id) + w_u32(error) + w_u8(task) + w_u64(transaction_id)

    @staticmethod
    def _fit(task, transaction_id, records):
        """Drop records from the end until the reply stays under the client's limit."""
        size = 30 + sum(len(r) for r in records)
        while records and size + 20 >= MAX_REPLY:
            size -= len(records.pop())
        return records
