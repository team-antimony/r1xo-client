"""Demonware marketplace service (80) for the CoD Online 3.19.26.22 client: wallet, inventory, purchases.

Logic established from live traffic against a third-party 3.19 platform (Ember Forge, `codol-platform.exe`) and
from the 3.19 client's own readers; no third-party source code is used.

Tasks (Ember Forge answers 70, 107, 119, 173, 174 and 232 with an empty success, which lobby.py's fallback already
does; the client's store works with them empty. 70 and 107 are served from our own test catalog instead when
state/store319_catalog.json exists, see catalog319.py):
  130 wallet balances     request: u32 max (10)            reply: one record per currency: u8 id, u32 balance
  203 inventory           request: "", u16 max (20000)     reply: per item: u64 user id, "", ITEM
  230 player summary      request: ""                      reply: one record: u64 user id, "", wallet, items, pairs
  154 purchase sku        request: fixed layout, sku and quantity at fields 2 and 4
                          reply: success with no records, or error 8001 (unknown sku) / 8007 (funds) / 8003
ITEM (client reader sub_B8D050): u32 item id, u32 quantity, u32 xp, blob data (empty), u32 expiry date-time
(0xFFFFFFFF = never), i64 expiry duration (i64 max for permanent), u16 0, u32 0xFFFFFFFF, u8 0.

State is kept per user in state/store319.sqlite and seeded on first use from the staged 3.19
mp_coMarketplaceItems319.csv: every non-`wat` row with a mounted WeaponDef (3,982 items; the seven
rows without one are listed in UNRESOLVABLE_ITEMS) is owned and permanent, plus SEED_WALLET in
COD points (1) and coins (2). `wat` attachments are not inventory-managed by default and the full 20,208-row
table does not fit the client's one-reply limit. The seed policy has a version, so a change re-seeds existing
users without deleting the database. Purchases price against state/store319_catalog.json (sku -> currency,
price, items) when that file exists; without it every sku is unknown (8001), which is harmless because the
granted items are already owned. `catalog319 --build` writes the storefront catalog.
"""
from collections import namedtuple
from contextlib import closing, contextmanager
import hashlib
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
CATALOG_SKU_TASK, CATALOG_PRODUCT_TASK, CATALOG_DISCOUNT_TASK = 70, 107, 119
COUPON_REFRESH_TASK, COUPON_AUX_TASK, ENTITLEMENT_TASK = 173, 174, 232
SEED_WALLET = {1: 500000, 2: 500000}
INFINITE_BALANCE = 999999999
INFINITE_WALLET = {1: INFINITE_BALANCE, 2: INFINITE_BALANCE, 8: INFINITE_BALANCE, 9: INFINITE_BALANCE}
MAX_ITEM_ID = 0xFFFE
# Inventory is the client's own item table filtered to things the loadout/store path owns.
# `wat` attachments are not inventory-managed the same way and the full set would exceed the
# client's one-reply limit; they stay out of the default seed.
DEFAULT_GRANT_TYPES = frozenset(('wea', 'cat', 'equ', 'per', 'kis', 'itm', 'pcb', 'pct', 'pci', 'cha', 'bdg'))
# Catalogue rows the game has no spawnable definition for. Probed 2026-12-04 against the retail zones:
# `V461_NcsWeaponId` returns 0 for the three `*gunship_mp` weapons (their type-43 parts exist, their
# WeaponDefs do not), and the `*_pro` killstreaks plus `emo_UNUSED*` are unused/test rows. Granting or
# selling them advertises a loadout entry no server can spawn, so they are dropped from the default seed
# and the storefront. The melee rows `hazmatknife_mp`/`tacknife_mp` are deliberately kept: their
# WeaponDefs exist under the `mel*` names, so they are stale names rather than absent items.
UNRESOLVABLE_ITEMS = frozenset((
    'spbcgunship_mp', 'l86gunship_mp', 'minigungunship_mp',
    'mortar_pro_mp', 'dogs_pro_mp', 'emo_UNUSED1', 'emo_UNUSED2',
))
SEED_POLICY_VERSION = 3
SUPPLY_DROP_ITEM_IDS = frozenset((60216, 60217))
WEAPON_MAX_XP = 121230             # top of coWeaponPrimaryRankTable (level 30)
MarketRow = namedtuple('MarketRow', 'id name type group offer')
MAX_REPLY = 0x7FFE3                # the client reads at most 0x80000 bytes; Ember Forge's limit with padding
ERR_NOT_FOUND, ERR_INVALID, ERR_FUNDS = 8001, 8003, 8007

ROOT = Path(__file__).resolve().parent.parent


def default_items_csv():
    for candidate in (
        ROOT.parent / 'data' / '319' / 'tables' / 'mp_coMarketplaceItems319.csv',
        ROOT.parent / 'private' / 'data' / 'mp_coMarketplaceItems319.csv',
        ROOT.parent / 'server' / 'data' / 'tables' / 'mp_coMarketplaceItems319.csv',
        ROOT.parent / 'data' / '319' / 'tables' / 'mp_coMarketplaceItems.csv',
    ):
        if candidate.is_file():
            return candidate
    return ROOT.parent / 'data' / '319' / 'tables' / 'mp_coMarketplaceItems.csv'


ITEMS_CSV = default_items_csv()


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


def marketplace_rows(path=ITEMS_CSV):
    """The client's marketplace table as (id, name, type, group, offer) rows; [] when it is not there.

    Column 7 is the client's offer flag: 0 marks default/non-purchasable rows (character defaults,
    non-sold perks). It is not a validity or grant filter.
    """
    rows = []
    try:
        with open(path, encoding='utf-8', errors='replace') as f:
            for line in f:
                cells = line.rstrip('\r\n').split(',')
                if not cells or not cells[0].strip().isdigit():
                    continue
                item_id = int(cells[0])
                if not 0 < item_id <= MAX_ITEM_ID:
                    continue
                cells += [''] * 12
                offer = True
                if cells[6].strip():
                    offer = cells[6].strip() != '0'
                rows.append(MarketRow(item_id, cells[1].strip(), cells[2].strip().lower(),
                                      cells[3].strip(), offer))
    except OSError:
        return []
    return rows


def catalog_items(path=ITEMS_CSV):
    """Item ids of the client's marketplace table (all rows); [] when the table is not there."""
    return sorted({row.id for row in marketplace_rows(path)})


def _grantable(row, grant_types):
    """A non-`wat` row the game can actually spawn."""
    return row.type in grant_types and row.name not in UNRESOLVABLE_ITEMS


def grant_items(path=ITEMS_CSV, grant_types=DEFAULT_GRANT_TYPES):
    """Item ids the backend owns by default (non-`wat` rows with a spawnable definition)."""
    return sorted(row.id for row in marketplace_rows(path) if _grantable(row, grant_types))


def grant_item_rows(path=ITEMS_CSV, grant_types=DEFAULT_GRANT_TYPES):
    """The rows behind grant_items(), for secure item-gate stamping and catalog generation."""
    return [row for row in marketplace_rows(path) if _grantable(row, grant_types)]


def blocked_item_ids(path=ITEMS_CSV):
    """Catalogue ids in UNRESOLVABLE_ITEMS, so a re-seed can prune them from an older inventory."""
    return sorted(row.id for row in marketplace_rows(path) if row.name in UNRESOLVABLE_ITEMS)


def wat_items_for_weapons(path=ITEMS_CSV, weapon_ids=()):
    """Targeted `wat` rows for the named base weapons.

    The 3.19 table has no parent id on a `wat` row; the attachment/camo name ends in the
    weapon's internal base (`red_rmrm4`, `muz_slnc45smgvector`). This is a conservative
    name-suffix policy, not a full attachment table. It is used only when the caller asks
    for specific weapons, never as the default mass grant.
    """
    rows = marketplace_rows(path)
    by_id = {row.id: row for row in rows if row.type == 'wea'}
    selected = {}
    for weapon_id in weapon_ids or ():
        weapon = by_id.get(int(weapon_id))
        if weapon is None or not weapon.name:
            continue
        base = weapon.name[:-3] if weapon.name.endswith('_mp') else weapon.name
        if not base:
            continue
        for row in rows:
            if row.type == 'wat' and (row.name.endswith(base) or row.name.endswith('_' + base)):
                selected[row.id] = row
    return [selected[item_id] for item_id in sorted(selected)]


class Store319:
    def __init__(self, path, *, items_csv=ITEMS_CSV, catalog_path=None, seed_wallet=None,
                 grant_types=None, wat_weapons=(), seed_policy_version=SEED_POLICY_VERSION,
                 persistent=False, infinite_currency=False):
        self.path = Path(path)
        self.path.parent.mkdir(parents=True, exist_ok=True)
        self.items_csv = Path(items_csv)
        self.catalog_path = Path(catalog_path) if catalog_path else self.path.parent / 'store319_catalog.json'
        self.infinite_currency = bool(infinite_currency)
        self.seed_wallet = dict((INFINITE_WALLET if self.infinite_currency else SEED_WALLET)
                                if seed_wallet is None else seed_wallet)
        self.grant_types = frozenset(DEFAULT_GRANT_TYPES if grant_types is None else grant_types)
        self.wat_weapons = tuple(int(item) for item in wat_weapons or ())
        self.seed_policy_version = int(seed_policy_version)
        self.lock = threading.Lock()
        self._seed_items = None
        self._seed_policy_cached = None
        self._grant_rows = None
        self._catalog_key = None
        self._catalog_cache = {}
        self._conn = None
        conn = sqlite3.connect(self.path, check_same_thread=False)
        try:
            conn.execute('PRAGMA journal_mode=WAL')
            conn.execute('PRAGMA synchronous=NORMAL')
            conn.execute('PRAGMA busy_timeout=5000')
            with conn:
                conn.executescript(
                    'CREATE TABLE IF NOT EXISTS seeded (user_id INTEGER PRIMARY KEY);'
                    'CREATE TABLE IF NOT EXISTS seed_policy (user_id INTEGER PRIMARY KEY, version INTEGER NOT NULL);'
                    'CREATE TABLE IF NOT EXISTS wallet (user_id INTEGER, currency_id INTEGER, balance INTEGER NOT NULL,'
                    ' PRIMARY KEY (user_id, currency_id));'
                    'CREATE TABLE IF NOT EXISTS inventory (user_id INTEGER, item_id INTEGER, quantity INTEGER NOT NULL,'
                    ' xp INTEGER NOT NULL DEFAULT 0, expires_at INTEGER, PRIMARY KEY (user_id, item_id));'
                    'CREATE TABLE IF NOT EXISTS purchases (receipt_id TEXT PRIMARY KEY, user_id INTEGER, sku INTEGER,'
                    ' currency_id INTEGER, price INTEGER, balance_after INTEGER, at INTEGER);'
                    'CREATE TABLE IF NOT EXISTS purchase_items (receipt_id TEXT, item_id INTEGER, granted INTEGER,'
                    ' quantity_after INTEGER, expires_at INTEGER);')
            if persistent:
                self._conn = conn
                conn = None
        finally:
            if conn is not None:
                conn.close()

    @contextmanager
    def _use_conn(self):
        if self._conn is not None:
            with self._conn:
                yield self._conn
        else:
            with closing(sqlite3.connect(self.path)) as conn, conn:
                conn.execute('PRAGMA synchronous=NORMAL')
                conn.execute('PRAGMA busy_timeout=5000')
                yield conn

    def close(self):
        with self.lock:
            if self._conn is not None:
                self._conn.close()
                self._conn = None

    def __del__(self):
        try:
            self.close()
        except Exception:
            pass

    # ---------- state ----------
    def _effective_policy_version(self):
        """The stored seed version: wat targeting is part of the policy."""
        if not self.wat_weapons:
            return self.seed_policy_version
        material = ('%d|%s' % (self.seed_policy_version, ','.join(map(str, self.wat_weapons)))).encode()
        return int(hashlib.sha1(material).hexdigest()[:15], 16)

    def _seed(self, conn, user_id):
        """Seed the wallet and the curated inventory once per seed-policy version.

        A policy change re-seeds existing users instead of requiring the database to be deleted.
        Rows already present (including purchases) are left alone.
        """
        version = self._effective_policy_version()
        row = conn.execute('SELECT version FROM seed_policy WHERE user_id = ?', (user_id,)).fetchone()
        if row is not None and row[0] == version:
            return
        if self._seed_items is None or self._seed_policy_cached != version:
            rows = grant_item_rows(self.items_csv, self.grant_types)
            items = {row.id for row in rows}
            items.update(row.id for row in wat_items_for_weapons(self.items_csv, self.wat_weapons))
            self._seed_items = sorted(items)
            self._seed_weapon_ids = sorted(row.id for row in rows if row.type == 'wea')
            self._seed_policy_cached = version
        # An older policy granted catalogue rows that have no spawnable definition; a re-seed
        # removes them instead of leaving a loadout entry the server cannot resolve.
        blocked = blocked_item_ids(self.items_csv)
        if blocked:
            conn.executemany('DELETE FROM inventory WHERE item_id = ?', [(item_id,) for item_id in blocked])
        conn.executemany('INSERT OR IGNORE INTO wallet VALUES (?, ?, ?)',
                         [(user_id, c, b) for c, b in sorted(self.seed_wallet.items())])
        if self.infinite_currency:
            weapon_set = set(self._seed_weapon_ids)
            conn.executemany(
                'INSERT OR IGNORE INTO inventory VALUES (?, ?, ?, ?, NULL)',
                [(user_id, i, 99 if i in SUPPLY_DROP_ITEM_IDS else 1, WEAPON_MAX_XP if i in weapon_set else 0)
                 for i in self._seed_items],
            )
            conn.executemany(
                'UPDATE inventory SET quantity = MAX(quantity, 99), expires_at = NULL '
                'WHERE user_id = ? AND item_id = ?',
                [(user_id, cid) for cid in sorted(SUPPLY_DROP_ITEM_IDS)],
            )
            if self._seed_weapon_ids:
                conn.executemany(
                    'UPDATE inventory SET xp = MAX(xp, ?) WHERE user_id = ? AND item_id = ?',
                    [(WEAPON_MAX_XP, user_id, wid) for wid in self._seed_weapon_ids],
                )
        else:
            conn.executemany('INSERT OR IGNORE INTO inventory VALUES (?, ?, 1, 0, NULL)',
                             [(user_id, i) for i in self._seed_items])
        conn.execute('INSERT INTO seed_policy (user_id, version) VALUES (?, ?) '
                     'ON CONFLICT(user_id) DO UPDATE SET version = excluded.version',
                     (user_id, version))
        conn.execute('INSERT OR IGNORE INTO seeded VALUES (?)', (user_id,))

    def grant_item_rows(self):
        """The marketplace rows the inventory seed owns, cached for secure item-gate stamping."""
        if self._grant_rows is None:
            rows = grant_item_rows(self.items_csv, self.grant_types)
            if self.wat_weapons:
                known = {row.id for row in rows}
                rows += [row for row in wat_items_for_weapons(self.items_csv, self.wat_weapons)
                         if row.id not in known]
            self._grant_rows = rows
        return self._grant_rows

    def grant_item_names(self):
        """Internal names of the seeded items, used to derive `uf_<name>_rank` gates."""
        return [row.name for row in self.grant_item_rows() if row.name]

    def wallet(self, user_id):
        with self.lock, self._use_conn() as conn:
            self._seed(conn, user_id)
            rows = conn.execute('SELECT currency_id, balance FROM wallet WHERE user_id = ? ORDER BY currency_id',
                                (user_id,)).fetchall()
            if self.infinite_currency:
                return [(c, max(b, INFINITE_BALANCE)) for c, b in rows]
            return rows

    def inventory(self, user_id, now=None):
        now = int(time.time() if now is None else now)
        with self.lock, self._use_conn() as conn:
            self._seed(conn, user_id)
            rows = conn.execute('SELECT item_id, quantity, xp, expires_at FROM inventory WHERE user_id = ? '
                                'AND quantity > 0 ORDER BY item_id', (user_id,)).fetchall()
        return [r for r in rows if r[0] <= MAX_ITEM_ID and (r[3] is None or r[3] > now)]

    def catalog_document(self):
        try:
            st = self.catalog_path.stat()
        except OSError:
            return {}
        key = (st.st_mtime_ns, st.st_size)
        if key == self._catalog_key and hasattr(self, '_catalog_doc'):
            return self._catalog_doc
        try:
            data = json.loads(self.catalog_path.read_text(encoding='utf-8'))
        except (OSError, ValueError):
            return {}
        parsed = {int(k): v for k, v in data.get('skus', {}).items()}
        self._catalog_key = key
        self._catalog_cache = parsed
        self._catalog_doc = data
        return data

    def catalog(self):
        doc = self.catalog_document()
        return self._catalog_cache if doc else {}

    def purchase(self, user_id, sku, quantity, now=None, *, client_tx=None):
        """-> (error, note). Debits the wallet and grants the sku's items in one transaction.

        Supports multi-item bundles, timed rental duration stacking (permanent ownership is never
        downgraded), stackable consumable packs, max_owned caps, discount_pct, and optional
        client_tx idempotency.
        """
        now = int(time.time() if now is None else now)
        offer = self.catalog().get(sku)
        if offer is None:
            return ERR_NOT_FOUND, {'reason': 'unknown sku'}
        if not 1 <= quantity <= 1000:
            return ERR_INVALID, {'reason': 'quantity'}
        currency = int(offer.get('currency', 1))
        unit_price = int(offer.get('price', 0))
        discount_pct = max(0, min(95, int(offer.get('discount_pct', 0))))
        if discount_pct > 0:
            unit_price = max(0, unit_price * (100 - discount_pct) // 100)
        price = unit_price * quantity
        with self.lock, self._use_conn() as conn:
            self._seed(conn, user_id)
            if client_tx:
                prior = conn.execute(
                    'SELECT receipt_id, currency_id, price, balance_after FROM purchases WHERE receipt_id = ? AND user_id = ?',
                    (str(client_tx), user_id),
                ).fetchone()
                if prior:
                    p_items = [r[0] for r in conn.execute(
                        'SELECT item_id FROM purchase_items WHERE receipt_id = ?', (prior[0],)).fetchall()]
                    return 0, {'receipt': prior[0], 'currency': prior[1], 'price': prior[2],
                               'balance_after': prior[3], 'items': p_items, 'idempotent': True}
            row = conn.execute('SELECT balance FROM wallet WHERE user_id = ? AND currency_id = ?',
                               (user_id, currency)).fetchone()
            balance = row[0] if row else 0
            receipt = str(client_tx) if client_tx else str(uuid.uuid4())
            if self.infinite_currency:
                charged = 0
                balance_after = max(balance, INFINITE_BALANCE)
            else:
                if balance < price:
                    return ERR_FUNDS, {'reason': 'insufficient funds', 'balance': balance, 'price': price}
                charged = price
                balance_after = balance - price
            conn.execute('INSERT OR REPLACE INTO wallet VALUES (?, ?, ?)', (user_id, currency, balance_after))
            granted = []
            for item in offer.get('items', []):
                item_id, qty = int(item['item_id']), int(item.get('qty', 1)) * quantity
                duration = item.get('duration_s')
                max_owned = item.get('max_owned')
                have = conn.execute('SELECT quantity, expires_at FROM inventory WHERE user_id = ? AND item_id = ?',
                                    (user_id, item_id)).fetchone()
                if have and have[1] is None and have[0] > 0 and duration:
                    expires, after = None, have[0]          # already owned for good: a rental changes nothing
                elif duration:                              # a rental runs on from the current expiry
                    start = max(now, have[1]) if have and have[1] else now
                    expires, after = start + int(duration) * quantity, 1
                else:
                    is_perm_upgrade = bool(have and have[1] is not None and have[1] > now)
                    current = 0 if is_perm_upgrade else (have[0] if (have and (have[1] is None or have[1] > now)) else 0)
                    if max_owned is not None and int(max_owned) > 0 and current + qty > int(max_owned):
                        conn.rollback()
                        return 8010, {'reason': 'max_owned exceeded', 'item_id': item_id,
                                      'current': current, 'max_owned': int(max_owned)}
                    expires, after = None, current + qty
                conn.execute('INSERT OR REPLACE INTO inventory VALUES (?, ?, ?, 0, ?)',
                             (user_id, item_id, after, expires))
                conn.execute('INSERT INTO purchase_items VALUES (?, ?, ?, ?, ?)',
                             (receipt, item_id, qty, after, expires))
                granted.append(item_id)
            conn.execute('INSERT INTO purchases VALUES (?, ?, ?, ?, ?, ?, ?)',
                         (receipt, user_id, sku, currency, charged, balance_after, now))
            if charged > 0:
                has_ledger = conn.execute(
                    "SELECT 1 FROM sqlite_master WHERE type='table' AND name='currency_ledger'"
                ).fetchone()
                if has_ledger:
                    conn.execute(
                        'INSERT OR IGNORE INTO currency_ledger '
                        '(tx_key, user_id, currency_id, delta, balance_after, reason, ref_type, ref_id, created_at) '
                        'VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)',
                        ('purchase:' + receipt, user_id, currency, -charged, balance_after,
                         'store_purchase', 'sku', str(sku), now),
                    )
        return 0, {'receipt': receipt, 'currency': currency, 'price': charged, 'balance_after': balance_after,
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
            records, dropped = self._fit(task, transaction_id, records)
            note = {'items': len(records)}
            if dropped:
                note['dropped'] = dropped
            return build_task_reply(task, transaction_id, results=tuple(records))[1], note
        if task == SUMMARY_TASK:
            wallet = self.wallet(user_id)[:10]
            wallet_bytes = b''.join(w_u8(c) + w_u32(b) for c, b in wallet)
            prefix = w_u64(user_id) + w_str('') + w_u32(len(wallet)) + wallet_bytes
            budget = MAX_REPLY - 64 - len(prefix) - 8  # 8 bytes = item count u32 + trailing u32(0)
            inventory = self.inventory(user_id, now)
            kept = []
            used = 0
            for i, q, x, e in inventory:
                rec = item_record(i, q, x, e, now)
                if used + len(rec) >= budget:
                    break
                kept.append(rec)
                used += len(rec)
            record = prefix + w_u32(len(kept)) + b''.join(kept) + w_u32(0)
            note = {'currencies': len(wallet), 'items': len(kept)}
            if len(kept) < len(inventory):
                note['dropped'] = len(inventory) - len(kept)
            return (build_task_reply(task, transaction_id, results=(record,))[1], note)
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
        if task in (CATALOG_SKU_TASK, CATALOG_PRODUCT_TASK, CATALOG_DISCOUNT_TASK):
            return self._catalog_reply(task, args, transaction_id)
        return None

    def _catalog_reply(self, task, args, transaction_id):
        """SKU (70), product (107), and discount (119) pages from state/store319_catalog.json; None without it.

        The 3.19 task 70 builder serializes page number and page size; its completion callback
        asks the next page while the returned count equals the page size. The shop is paged, not
        capped; the reply carries the total for the client's own bookkeeping."""
        from . import catalog319
        doc = self.catalog_document()
        skus = self._catalog_cache if doc else {}
        if not skus:
            return None
        try:
            values = read_values(args)
        except (ValueError, IndexError):
            values = []
        page, size = catalog319.page_fields(values)
        if task == CATALOG_SKU_TASK:
            all_records = catalog319.sku_records(skus)
        elif task == CATALOG_PRODUCT_TASK:
            all_records = catalog319.product_records(doc.get('products'))
        elif task == CATALOG_DISCOUNT_TASK:
            discounts = doc.get('discounts') or {}
            all_records = [
                catalog319.discount_record(int(sid), int(d.get('discount_pct', 0)),
                                           int(d.get('currency', 1)), int(d.get('price', 0)))
                for sid, d in sorted(discounts.items(), key=lambda kv: int(kv[0]))
            ]
        else:
            all_records = []
        start = max((page - 1) * size, 0)
        records = all_records[start:start + size]
        note = {'catalog': len(records), 'catalog_total': len(all_records), 'page': page,
                'page_size': size}
        return catalog319.reply_body(task, transaction_id, records,
                                     total=len(all_records) if records else None), note

    @staticmethod
    def error_reply(task, transaction_id, error):
        # Ember Forge sub_140BCA910: u64 txn, u32 error, u8 task, u64 txn again
        return w_u64(transaction_id) + w_u32(error) + w_u8(task) + w_u64(transaction_id)

    @staticmethod
    def _fit(task, transaction_id, records):
        """Drop records from the end until the reply stays under the client's limit.

        Returns (records, dropped). Callers put `dropped` in the log note so a policy that no
        longer fits is visible instead of silently losing items.
        """
        size = 30 + sum(len(r) for r in records)
        dropped = 0
        while records and size + 20 >= MAX_REPLY:
            size -= len(records.pop())
            dropped += 1
        return records, dropped
