"""SQLite WAL adapter implementing EconomyRepository for local/single-node r1xo deployments."""
from contextlib import closing, contextmanager
import json
from pathlib import Path
import sqlite3
import threading
from typing import Dict, Iterator, List, Optional, Tuple

from .models import InventoryRow, LedgerEntry
from .port import EconomyRepository

_SCHEMA = """
CREATE TABLE IF NOT EXISTS seed_policy (
    user_id INTEGER PRIMARY KEY,
    version INTEGER NOT NULL,
    mode TEXT NOT NULL DEFAULT 'unlock_all'
);
CREATE TABLE IF NOT EXISTS seeded (
    user_id INTEGER PRIMARY KEY
);
CREATE TABLE IF NOT EXISTS wallet (
    user_id INTEGER NOT NULL,
    currency_id INTEGER NOT NULL,
    balance INTEGER NOT NULL CHECK (balance >= 0),
    PRIMARY KEY (user_id, currency_id)
);
CREATE TABLE IF NOT EXISTS currency_ledger (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    tx_key TEXT NOT NULL UNIQUE,
    user_id INTEGER NOT NULL,
    currency_id INTEGER NOT NULL,
    delta INTEGER NOT NULL,
    balance_after INTEGER NOT NULL CHECK (balance_after >= 0),
    reason TEXT NOT NULL,
    ref_type TEXT NOT NULL DEFAULT '',
    ref_id TEXT NOT NULL DEFAULT '',
    created_at INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_ledger_user ON currency_ledger(user_id, id DESC);
CREATE TABLE IF NOT EXISTS inventory (
    user_id INTEGER NOT NULL,
    item_id INTEGER NOT NULL,
    quantity INTEGER NOT NULL CHECK (quantity >= 0),
    xp INTEGER NOT NULL DEFAULT 0,
    expires_at INTEGER,
    PRIMARY KEY (user_id, item_id)
);
CREATE TABLE IF NOT EXISTS inventory_events (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    user_id INTEGER NOT NULL,
    item_id INTEGER NOT NULL,
    delta INTEGER NOT NULL,
    reason TEXT NOT NULL,
    ref_id TEXT NOT NULL DEFAULT '',
    created_at INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS purchases (
    receipt_id TEXT PRIMARY KEY,
    user_id INTEGER NOT NULL,
    sku INTEGER NOT NULL,
    currency_id INTEGER NOT NULL,
    price INTEGER NOT NULL,
    balance_after INTEGER NOT NULL,
    at INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS purchase_items (
    receipt_id TEXT NOT NULL,
    item_id INTEGER NOT NULL,
    granted INTEGER NOT NULL,
    quantity_after INTEGER NOT NULL,
    expires_at INTEGER
);
CREATE TABLE IF NOT EXISTS idempotency_keys (
    scope TEXT NOT NULL,
    idem_key TEXT NOT NULL,
    user_id INTEGER NOT NULL,
    status_code INTEGER NOT NULL,
    response_json TEXT NOT NULL,
    created_at INTEGER NOT NULL,
    PRIMARY KEY (scope, idem_key, user_id)
);
CREATE TABLE IF NOT EXISTS consumable_holds (
    tx_key TEXT PRIMARY KEY,
    user_id INTEGER NOT NULL,
    item_id INTEGER NOT NULL,
    qty INTEGER NOT NULL,
    match_id TEXT NOT NULL DEFAULT '',
    state TEXT NOT NULL,
    created_at INTEGER NOT NULL,
    updated_at INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS supply_drop_state (
    user_id INTEGER NOT NULL,
    drop_id INTEGER NOT NULL,
    state_json TEXT NOT NULL,
    updated_at INTEGER NOT NULL,
    PRIMARY KEY (user_id, drop_id)
);
CREATE TABLE IF NOT EXISTS daily_selection (
    user_id INTEGER PRIMARY KEY,
    window_start INTEGER NOT NULL,
    end_ts INTEGER NOT NULL,
    reroll_count INTEGER NOT NULL,
    ids TEXT NOT NULL,
    progress_json TEXT NOT NULL DEFAULT '{}',
    claimed_json TEXT NOT NULL DEFAULT '[]'
);
CREATE TABLE IF NOT EXISTS player_progression (
    user_id INTEGER PRIMARY KEY,
    xp INTEGER NOT NULL DEFAULT 0,
    rank INTEGER NOT NULL DEFAULT 0,
    weapon_xp_json TEXT NOT NULL DEFAULT '{}',
    lifetime_json TEXT NOT NULL DEFAULT '{}',
    challenges_json TEXT NOT NULL DEFAULT '{}',
    updated_at INTEGER NOT NULL DEFAULT 0
);
CREATE TABLE IF NOT EXISTS match_report_receipts (
    report_id TEXT PRIMARY KEY,
    source TEXT NOT NULL,
    summary_json TEXT NOT NULL,
    processed_at INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS player_meta (
    user_id INTEGER PRIMARY KEY,
    meta_json TEXT NOT NULL,
    updated_at INTEGER NOT NULL
);
"""


def _migrate_existing(conn: sqlite3.Connection) -> None:
    """Safely upgrade pre-existing store319.sqlite / rewards319.sqlite tables without losing data."""
    def columns(table: str) -> set:
        return {row[1] for row in conn.execute(f'PRAGMA table_info({table})').fetchall()}

    sp_cols = columns('seed_policy')
    if sp_cols and 'mode' not in sp_cols:
        conn.execute("ALTER TABLE seed_policy ADD COLUMN mode TEXT NOT NULL DEFAULT 'unlock_all'")
    ds_cols = columns('daily_selection')
    if ds_cols and 'progress_json' not in ds_cols:
        conn.execute("ALTER TABLE daily_selection ADD COLUMN progress_json TEXT NOT NULL DEFAULT '{}'")
    if ds_cols and 'claimed_json' not in ds_cols:
        conn.execute("ALTER TABLE daily_selection ADD COLUMN claimed_json TEXT NOT NULL DEFAULT '[]'")


class SqliteEconomyRepository(EconomyRepository):
    """Thread-safe SQLite WAL repository. Accepts existing store319.sqlite paths seamlessly."""

    def __init__(self, path, *, persistent: bool = True):
        self.path = Path(path)
        self.path.parent.mkdir(parents=True, exist_ok=True)
        self._lock = threading.RLock()
        self._conn: Optional[sqlite3.Connection] = None
        conn = sqlite3.connect(self.path, check_same_thread=False, isolation_level=None)
        try:
            conn.execute('PRAGMA journal_mode=WAL')
            conn.execute('PRAGMA synchronous=NORMAL')
            conn.execute('PRAGMA busy_timeout=5000')
            conn.executescript(_SCHEMA)
            conn.execute('BEGIN IMMEDIATE')
            try:
                _migrate_existing(conn)
                if conn.in_transaction:
                    conn.execute('COMMIT')
            except Exception:
                if conn.in_transaction:
                    conn.execute('ROLLBACK')
                raise
            if persistent:
                self._conn = conn
                conn = None
        finally:
            if conn is not None:
                conn.close()

    def close(self) -> None:
        with self._lock:
            if self._conn is not None:
                self._conn.close()
                self._conn = None

    def __del__(self):
        try:
            self.close()
        except Exception:
            pass

    @contextmanager
    def transaction(self) -> Iterator[sqlite3.Connection]:
        with self._lock:
            if self._conn is not None:
                conn = self._conn
                in_tx = conn.in_transaction
                if not in_tx:
                    conn.execute('BEGIN IMMEDIATE')
                try:
                    yield conn
                    if not in_tx:
                        conn.execute('COMMIT')
                except Exception:
                    if not in_tx and conn.in_transaction:
                        conn.execute('ROLLBACK')
                    raise
            else:
                with closing(sqlite3.connect(self.path, isolation_level=None)) as conn:
                    conn.execute('PRAGMA synchronous=NORMAL')
                    conn.execute('PRAGMA busy_timeout=5000')
                    conn.execute('BEGIN IMMEDIATE')
                    try:
                        yield conn
                        conn.execute('COMMIT')
                    except Exception:
                        if conn.in_transaction:
                            conn.execute('ROLLBACK')
                        raise

    # --- seeding / policy ---
    def get_seed_policy(self, tx, user_id: int) -> Optional[Tuple[int, str]]:
        row = tx.execute('SELECT version, mode FROM seed_policy WHERE user_id = ?',
                         (int(user_id),)).fetchone()
        return (int(row[0]), str(row[1])) if row else None

    def set_seed_policy(self, tx, user_id: int, version: int, mode: str) -> None:
        tx.execute('INSERT OR REPLACE INTO seed_policy (user_id, version, mode) VALUES (?, ?, ?)',
                   (int(user_id), int(version), str(mode)))
        tx.execute('INSERT OR IGNORE INTO seeded (user_id) VALUES (?)', (int(user_id),))

    def prune_items(self, tx, item_ids: List[int]) -> None:
        if item_ids:
            tx.executemany('DELETE FROM inventory WHERE item_id = ?', [(int(i),) for i in item_ids])

    # --- idempotency ---
    def get_idempotency(self, tx, scope: str, key: str, user_id: int) -> Optional[Tuple[int, str]]:
        row = tx.execute(
            'SELECT status_code, response_json FROM idempotency_keys '
            'WHERE scope = ? AND idem_key = ? AND user_id = ?',
            (str(scope), str(key), int(user_id)),
        ).fetchone()
        return (int(row[0]), str(row[1])) if row else None

    def save_idempotency(self, tx, scope: str, key: str, user_id: int,
                         status_code: int, response_json: str, now: int) -> None:
        tx.execute(
            'INSERT OR REPLACE INTO idempotency_keys '
            '(scope, idem_key, user_id, status_code, response_json, created_at) VALUES (?, ?, ?, ?, ?, ?)',
            (str(scope), str(key), int(user_id), int(status_code), str(response_json), int(now)),
        )

    # --- wallet & ledger ---
    def get_balance(self, tx, user_id: int, currency_id: int) -> int:
        row = tx.execute('SELECT balance FROM wallet WHERE user_id = ? AND currency_id = ?',
                         (int(user_id), int(currency_id))).fetchone()
        return int(row[0]) if row else 0

    def list_balances(self, tx, user_id: int) -> List[Tuple[int, int]]:
        rows = tx.execute('SELECT currency_id, balance FROM wallet WHERE user_id = ? ORDER BY currency_id',
                          (int(user_id),)).fetchall()
        return [(int(c), int(b)) for c, b in rows]

    def seed_balance_if_absent(self, tx, user_id: int, currency_id: int, balance: int) -> None:
        tx.execute('INSERT OR IGNORE INTO wallet (user_id, currency_id, balance) VALUES (?, ?, ?)',
                   (int(user_id), int(currency_id), max(0, int(balance))))

    def set_balance(self, tx, user_id: int, currency_id: int, balance: int) -> None:
        if balance < 0:
            raise ValueError('negative wallet balance rejected')
        tx.execute('INSERT OR REPLACE INTO wallet (user_id, currency_id, balance) VALUES (?, ?, ?)',
                   (int(user_id), int(currency_id), int(balance)))

    def append_ledger(self, tx, *, tx_key: str, user_id: int, currency_id: int, delta: int,
                      balance_after: int, reason: str, ref_type: str, ref_id: str,
                      now: int) -> LedgerEntry:
        cur = tx.execute(
            'INSERT INTO currency_ledger '
            '(tx_key, user_id, currency_id, delta, balance_after, reason, ref_type, ref_id, created_at) '
            'VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)',
            (str(tx_key), int(user_id), int(currency_id), int(delta), int(balance_after),
             str(reason), str(ref_type), str(ref_id), int(now)),
        )
        return LedgerEntry(
            id=int(cur.lastrowid or 0),
            tx_key=str(tx_key),
            user_id=int(user_id),
            currency_id=int(currency_id),
            delta=int(delta),
            balance_after=int(balance_after),
            reason=str(reason),
            ref_type=str(ref_type),
            ref_id=str(ref_id),
            created_at=int(now),
        )

    def list_ledger(self, tx, user_id: int, *, currency_id: Optional[int] = None,
                    limit: int = 50) -> List[LedgerEntry]:
        cap = max(1, min(500, int(limit)))
        if currency_id is not None:
            rows = tx.execute(
                'SELECT id, tx_key, user_id, currency_id, delta, balance_after, reason, ref_type, ref_id, created_at '
                'FROM currency_ledger WHERE user_id = ? AND currency_id = ? ORDER BY id DESC LIMIT ?',
                (int(user_id), int(currency_id), cap),
            ).fetchall()
        else:
            rows = tx.execute(
                'SELECT id, tx_key, user_id, currency_id, delta, balance_after, reason, ref_type, ref_id, created_at '
                'FROM currency_ledger WHERE user_id = ? ORDER BY id DESC LIMIT ?',
                (int(user_id), cap),
            ).fetchall()
        return [LedgerEntry(*r) for r in rows]

    # --- inventory ---
    def get_item(self, tx, user_id: int, item_id: int) -> Optional[InventoryRow]:
        row = tx.execute(
            'SELECT item_id, quantity, xp, expires_at FROM inventory WHERE user_id = ? AND item_id = ?',
            (int(user_id), int(item_id)),
        ).fetchone()
        return InventoryRow(int(row[0]), int(row[1]), int(row[2]), row[3]) if row else None

    def list_inventory(self, tx, user_id: int) -> List[InventoryRow]:
        rows = tx.execute(
            'SELECT item_id, quantity, xp, expires_at FROM inventory '
            'WHERE user_id = ? AND quantity > 0 ORDER BY item_id',
            (int(user_id),),
        ).fetchall()
        return [InventoryRow(int(i), int(q), int(x), e) for i, q, x, e in rows]

    def upsert_item(self, tx, user_id: int, item_id: int, quantity: int,
                    xp: int, expires_at: Optional[int], now: int) -> None:
        del now
        if quantity < 0:
            raise ValueError('negative inventory quantity rejected')
        tx.execute(
            'INSERT OR REPLACE INTO inventory (user_id, item_id, quantity, xp, expires_at) '
            'VALUES (?, ?, ?, ?, ?)',
            (int(user_id), int(item_id), int(quantity), int(xp),
             None if expires_at is None else int(expires_at)),
        )

    def seed_item_if_absent(self, tx, user_id: int, item_id: int, quantity: int,
                            xp: int, expires_at: Optional[int], now: int) -> None:
        del now
        tx.execute(
            'INSERT OR IGNORE INTO inventory (user_id, item_id, quantity, xp, expires_at) '
            'VALUES (?, ?, ?, ?, ?)',
            (int(user_id), int(item_id), int(quantity), int(xp),
             None if expires_at is None else int(expires_at)),
        )

    def record_inventory_event(self, tx, user_id: int, item_id: int, delta: int,
                               reason: str, ref_id: str, now: int) -> None:
        tx.execute(
            'INSERT INTO inventory_events (user_id, item_id, delta, reason, ref_id, created_at) '
            'VALUES (?, ?, ?, ?, ?, ?)',
            (int(user_id), int(item_id), int(delta), str(reason), str(ref_id), int(now)),
        )

    # --- purchases ---
    def record_purchase(self, tx, *, receipt_id: str, user_id: int, sku_id: int,
                        currency_id: int, price: int, balance_after: int, now: int) -> None:
        tx.execute(
            'INSERT INTO purchases (receipt_id, user_id, sku, currency_id, price, balance_after, at) '
            'VALUES (?, ?, ?, ?, ?, ?, ?)',
            (str(receipt_id), int(user_id), int(sku_id), int(currency_id),
             int(price), int(balance_after), int(now)),
        )

    def record_purchase_item(self, tx, *, receipt_id: str, item_id: int, granted: int,
                             quantity_after: int, expires_at: Optional[int]) -> None:
        tx.execute(
            'INSERT INTO purchase_items (receipt_id, item_id, granted, quantity_after, expires_at) '
            'VALUES (?, ?, ?, ?, ?)',
            (str(receipt_id), int(item_id), int(granted), int(quantity_after),
             None if expires_at is None else int(expires_at)),
        )

    # --- consumable holds ---
    def get_consumable_hold(self, tx, tx_key: str) -> Optional[dict]:
        row = tx.execute(
            'SELECT tx_key, user_id, item_id, qty, match_id, state, created_at, updated_at '
            'FROM consumable_holds WHERE tx_key = ?',
            (str(tx_key),),
        ).fetchone()
        if not row:
            return None
        return {
            'tx_key': row[0], 'user_id': int(row[1]), 'item_id': int(row[2]),
            'qty': int(row[3]), 'match_id': row[4], 'state': row[5],
            'created_at': int(row[6]), 'updated_at': int(row[7]),
        }

    def create_consumable_hold(self, tx, *, tx_key: str, user_id: int, item_id: int,
                               qty: int, match_id: str, state: str, now: int) -> None:
        tx.execute(
            'INSERT INTO consumable_holds (tx_key, user_id, item_id, qty, match_id, state, created_at, updated_at) '
            'VALUES (?, ?, ?, ?, ?, ?, ?, ?)',
            (str(tx_key), int(user_id), int(item_id), int(qty), str(match_id), str(state), int(now), int(now)),
        )

    def update_consumable_hold_state(self, tx, tx_key: str, state: str, now: int) -> None:
        tx.execute(
            'UPDATE consumable_holds SET state = ?, updated_at = ? WHERE tx_key = ?',
            (str(state), int(now), str(tx_key)),
        )

    # --- supply drop state ---
    def get_supply_state(self, tx, user_id: int, drop_id: int) -> dict:
        row = tx.execute(
            'SELECT state_json FROM supply_drop_state WHERE user_id = ? AND drop_id = ?',
            (int(user_id), int(drop_id)),
        ).fetchone()
        if not row:
            return {'opens_total': 0, 'pity_counter': 0, 'featured_progress': 0, 'dust_earned': 0}
        try:
            data = json.loads(row[0])
            return data if isinstance(data, dict) else {'opens_total': 0, 'pity_counter': 0, 'featured_progress': 0, 'dust_earned': 0}
        except ValueError:
            return {'opens_total': 0, 'pity_counter': 0, 'featured_progress': 0, 'dust_earned': 0}

    def save_supply_state(self, tx, user_id: int, drop_id: int, state: dict, now: int) -> None:
        tx.execute(
            'INSERT OR REPLACE INTO supply_drop_state (user_id, drop_id, state_json, updated_at) '
            'VALUES (?, ?, ?, ?)',
            (int(user_id), int(drop_id), json.dumps(state, sort_keys=True), int(now)),
        )

    # --- daily challenges ---
    def get_daily_selection(self, tx, user_id: int) -> Optional[dict]:
        row = tx.execute(
            'SELECT window_start, end_ts, reroll_count, ids, progress_json, claimed_json '
            'FROM daily_selection WHERE user_id = ?',
            (int(user_id),),
        ).fetchone()
        if not row:
            return None
        return {
            'start': int(row[0]),
            'end': int(row[1]),
            'rerolls': int(row[2]),
            'ids': json.loads(row[3]),
            'progress': json.loads(row[4] or '{}'),
            'claimed': json.loads(row[5] or '[]'),
        }

    def save_daily_selection(self, tx, user_id: int, sel: dict) -> None:
        tx.execute(
            'INSERT OR REPLACE INTO daily_selection '
            '(user_id, window_start, end_ts, reroll_count, ids, progress_json, claimed_json) '
            'VALUES (?, ?, ?, ?, ?, ?, ?)',
            (
                int(user_id),
                int(sel['start']),
                int(sel['end']),
                int(sel['rerolls']),
                json.dumps(sel['ids']),
                json.dumps(sel.get('progress', {})),
                json.dumps(sel.get('claimed', [])),
            ),
        )

    # --- progression & match reports ---
    def get_progression(self, tx, user_id: int) -> dict:
        row = tx.execute(
            'SELECT xp, rank, weapon_xp_json, lifetime_json, challenges_json '
            'FROM player_progression WHERE user_id = ?',
            (int(user_id),),
        ).fetchone()
        if not row:
            return {'xp': 0, 'rank': 0, 'weapons': {}, 'lifetime': {}, 'challenges': {}}
        return {
            'xp': int(row[0]),
            'rank': int(row[1]),
            'weapons': json.loads(row[2] or '{}'),
            'lifetime': json.loads(row[3] or '{}'),
            'challenges': json.loads(row[4] or '{}'),
        }

    def save_progression(self, tx, user_id: int, prog: dict, now: int) -> None:
        tx.execute(
            'INSERT OR REPLACE INTO player_progression '
            '(user_id, xp, rank, weapon_xp_json, lifetime_json, challenges_json, updated_at) '
            'VALUES (?, ?, ?, ?, ?, ?, ?)',
            (
                int(user_id),
                int(prog.get('xp', 0)),
                int(prog.get('rank', 0)),
                json.dumps(prog.get('weapons', {}), sort_keys=True),
                json.dumps(prog.get('lifetime', {}), sort_keys=True),
                json.dumps(prog.get('challenges', {}), sort_keys=True),
                int(now),
            ),
        )

    def get_match_report_receipt(self, tx, report_id: str) -> Optional[dict]:
        row = tx.execute(
            'SELECT report_id, source, summary_json, processed_at '
            'FROM match_report_receipts WHERE report_id = ?',
            (str(report_id),),
        ).fetchone()
        if not row:
            return None
        return {
            'report_id': row[0],
            'source': row[1],
            'summary': json.loads(row[2] or '{}'),
            'processed_at': int(row[3]),
        }

    def save_match_report_receipt(self, tx, report_id: str, source: str,
                                  summary_json: str, now: int) -> None:
        tx.execute(
            'INSERT INTO match_report_receipts (report_id, source, summary_json, processed_at) '
            'VALUES (?, ?, ?, ?)',
            (str(report_id), str(source), str(summary_json), int(now)),
        )

    # --- player meta ---
    def get_player_meta(self, tx, user_id: int) -> Dict[str, object]:
        row = tx.execute('SELECT meta_json FROM player_meta WHERE user_id = ?',
                         (int(user_id),)).fetchone()
        if not row:
            return {}
        try:
            data = json.loads(row[0])
            return data if isinstance(data, dict) else {}
        except ValueError:
            return {}

    def save_player_meta(self, tx, user_id: int, meta: Dict[str, object], now: int) -> None:
        tx.execute(
            'INSERT OR REPLACE INTO player_meta (user_id, meta_json, updated_at) VALUES (?, ?, ?)',
            (int(user_id), json.dumps(meta, sort_keys=True), int(now)),
        )
