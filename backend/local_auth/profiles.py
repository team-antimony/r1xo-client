"""Persistent fabricated identities for a loopback-only preservation server.

These profiles are not Tencent accounts. An account key selects the identity
(user_id, which the game sends as its xuid and every server stores stats and
classes under); the player name is only what it is shown as, and can change
without losing anything. Neither is a password, and must not be exposed as
internet-facing authentication.

Without an account key the name is the key ("name:<name>"), which is how every
profile was keyed before accounts existed. The first time an account key is
seen, it takes over the profile of the name it arrives with, so an existing
player keeps their user_id.
"""
from contextlib import closing, contextmanager
from dataclasses import dataclass, field
from pathlib import Path
import re
import secrets
import sqlite3
import threading
import unicodedata

_ACCOUNT = re.compile(r'[A-Za-z0-9_.-]{1,64}\Z')
_NAME_KEY = 'name:'


@dataclass(frozen=True)
class Profile:
    name: str
    user_id: int
    auth_key: bytes = field(repr=False)


def clean_name(name):
    if not isinstance(name, str):
        raise TypeError('Player name must be a string')
    name = unicodedata.normalize('NFC', name)
    if any(unicodedata.category(char).startswith('C') for char in name):
        raise ValueError('Control and formatting characters are not allowed')
    name = name.strip()
    if not name or len(name.encode('utf-8')) > 31:
        raise ValueError('Player name must contain 1 to 31 UTF-8 bytes')
    return name


def clean_account(account):
    if not isinstance(account, str):
        raise TypeError('Account key must be a string')
    if not _ACCOUNT.match(account):
        raise ValueError('Account key must be 1 to 64 of A-Z a-z 0-9 _ . -')
    return account


class ProfileStore:
    def __init__(self, path, *, persistent=False):
        self.path = Path(path)
        self.path.parent.mkdir(parents=True, exist_ok=True)
        self.lock = threading.Lock()
        self._conn = None
        conn = sqlite3.connect(self.path, check_same_thread=False)
        try:
            conn.execute('PRAGMA journal_mode=WAL')
            conn.execute('PRAGMA synchronous=NORMAL')
            conn.execute('PRAGMA busy_timeout=5000')
            with conn:
                columns = [row[1] for row in conn.execute('PRAGMA table_info(profiles)')]
                if columns and 'account' not in columns:
                    # before accounts: name was the primary key. Each old row becomes the
                    # name-keyed account "name:<name>" with its user_id and auth_key kept.
                    conn.execute('ALTER TABLE profiles RENAME TO profiles_by_name')
                    columns = []
                if not columns:
                    conn.execute('CREATE TABLE profiles (account TEXT PRIMARY KEY, name TEXT NOT NULL, '
                                 'user_id INTEGER UNIQUE NOT NULL, auth_key BLOB NOT NULL)')
                if conn.execute("SELECT 1 FROM sqlite_master WHERE name = 'profiles_by_name'").fetchone():
                    conn.execute("INSERT OR IGNORE INTO profiles SELECT ? || name, name, user_id, auth_key "
                                 "FROM profiles_by_name", (_NAME_KEY,))
                    conn.execute('DROP TABLE profiles_by_name')
                self._import_legacy_siblings(conn)
            if persistent:
                self._conn = conn
                conn = None
        finally:
            if conn is not None:
                conn.close()

    def _import_legacy_siblings(self, conn):
        """Merge missing account rows from legacy ../build/profiles319.sqlite3 databases when opening
        backend/data/profiles.sqlite3, so profiles imported from the old C launcher keep their user_id and classes."""
        resolved = self.path.resolve()
        if resolved.name != 'profiles.sqlite3' or resolved.parent.name != 'data':
            return
        backend_dir = resolved.parent.parent
        candidates = (
            backend_dir.parent / 'build' / 'profiles319.sqlite3',
            backend_dir.parent.parent / 'build' / 'profiles319.sqlite3',
        )
        for cand in candidates:
            if not cand.is_file() or cand.resolve() == resolved:
                continue
            try:
                with closing(sqlite3.connect(f'file:{cand}?mode=ro', uri=True)) as src:
                    cols = [r[1] for r in src.execute('PRAGMA table_info(profiles)')]
                    if 'account' in cols:
                        rows = src.execute('SELECT account, name, user_id, auth_key FROM profiles').fetchall()
                    elif 'name' in cols:
                        rows = [(_NAME_KEY + n, n, uid, key)
                                for n, uid, key in src.execute('SELECT name, user_id, auth_key FROM profiles')]
                    else:
                        rows = []
                for row in rows:
                    conn.execute('INSERT OR IGNORE INTO profiles (account, name, user_id, auth_key) VALUES (?, ?, ?, ?)',
                                 row)
            except sqlite3.Error:
                continue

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

    def get_or_create(self, name, account=None, adopt_name=None):
        """-> the Profile of account (or of the name, without one), shown as name from now on.
        A new account takes over the profile adopt_name had before accounts (None: name; '': none)."""
        name = clean_name(name)
        key = _NAME_KEY + name if account is None else clean_account(account)
        if adopt_name is None:
            adopt_name = name
        elif adopt_name.strip():
            adopt_name = clean_name(adopt_name)
        with self.lock, self._use_conn() as conn:
            conn.execute('BEGIN IMMEDIATE')
            row = conn.execute('SELECT name, user_id, auth_key FROM profiles WHERE account = ?',
                               (key,)).fetchone()
            if row is None and account is not None and adopt_name.strip():
                # a new account key takes over the profile its name had before accounts
                conn.execute('UPDATE profiles SET account = ? WHERE account = ?', (key, _NAME_KEY + adopt_name))
                row = conn.execute('SELECT name, user_id, auth_key FROM profiles WHERE account = ?',
                                   (key,)).fetchone()
            if row is None:
                while True:
                    user_id = secrets.randbelow((1 << 63) - 1) + 1
                    if not conn.execute('SELECT 1 FROM profiles WHERE user_id = ?', (user_id,)).fetchone():
                        break
                row = (name, user_id, secrets.token_bytes(24))
                conn.execute('INSERT INTO profiles VALUES (?, ?, ?, ?)', (key,) + row)
            elif row[0] != name:
                conn.execute('UPDATE profiles SET name = ? WHERE account = ?', (name, key))
                row = (name,) + tuple(row[1:])
            return Profile(*row)
