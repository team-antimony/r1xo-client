"""Demonware friends (service 9), presence (68), notifications (6/5), instant messages (6/14) and name lookup
(12/10) for the CoD Online 3.19.26.22 client: friends between players on the same r1-mod backend.

The wire format and behaviour were established from live traffic against a third-party 3.19 platform (Ember
Forge) and from the 3.19 client's own readers; no third-party source code is used. That platform leaves 9/6,
9/12, 9/27 and 9/29 unanswered; r1-mod answers them so the client never waits.

Records the client reads:
  friend      u64 id, string name, bool online, u8 online                    (sub_B97E30)
  proposal    u64 id, string name, blob message <= 1024                     (sub_B83C00)
  presence    u64 id, string "", u8 status (0 offline, 1 menus, 2 match), blob data <= 128   (sub_B90030)
  notice      u32 kind (1 rejected, 2 accepted, 3 removed), u32 0, u64 notice id, u64 other id, string name,
              u64 0, string "", u64 0, string ""                             (sub_B97FF0)
  user        u64 id, string name                                           (12/10, sub_B85210)
Pushes (inner type 2, then u32 push type): 1 new notification (client fetches 6/5), 2 friendship proposal (client
fetches 9/14), 15 friend chat (u64 sender, name, blob), 21 instant message (u64 sender, name, blob: party invites
such as "mminvite ..."), 70 presence changed ("", u32 0, u8 0, presence record).

Handle() returns the reply results, an error code and a list of pushes (recipient id, push type, payload) that the
lobby delivers to whichever of those players are connected.
"""
import base64
from contextlib import closing, contextmanager
from pathlib import Path
import sqlite3
import threading
import time
import unicodedata

from .frames import w_blob, w_str, w_u8, w_u32, w_u64
from .store319 import read_values

FRIENDS_SERVICE, PRESENCE_SERVICE, NOTIFY_SERVICE, UTIL_SERVICE = 9, 68, 6, 12
MAX_FRIENDS = 100
PUSH_NOTICE, PUSH_PROPOSAL, PUSH_FRIEND_CHAT, PUSH_INSTANT_MESSAGE, PUSH_PRESENCE = 1, 2, 15, 21, 70
NOTICE_REJECTED, NOTICE_ACCEPTED, NOTICE_REMOVED = 1, 2, 3
ERR_SERVICE, ERR_NOT_REQUESTED, ERR_NOT_A_FRIEND, ERR_SELF = 108, 900, 901, 903
ERR_EXISTS, ERR_PENDING, ERR_FULL, ERR_REMOTE_FULL = 904, 905, 908, 911

# Requests that this module answers (3.19 client only).
HANDLED = {(9, t) for t in (1, 2, 3, 4, 5, 6, 12, 14, 27, 29, 30, 32, 33)} | \
          {(68, t) for t in (3, 4, 5, 8)} | {(6, 5), (6, 14), (12, 10)}


def clean_name(name):
    """Ember Forge refuses names that are empty, over 45 bytes or contain control characters."""
    text = ''.join(c for c in str(name) if ord(c) >= 0x20 and not 0x7F <= ord(c) <= 0xA0)
    return text.encode('utf-8')[:45].decode('utf-8', 'ignore') or 'player'


def steam_name(name, steam_id):
    """A Steam persona as the 3.19 UI font can draw it.

    The client's friend rows use the game font, which has no CJK/emoji glyphs (they
    render as boxes). Fold to printable ASCII and, when nothing is left, use a
    stable fallback from the SteamID64 so the row is still identifiable.
    """
    folded = unicodedata.normalize('NFKD', str(name or '')).encode('ascii', 'ignore').decode('ascii')
    folded = ''.join(c for c in folded if 0x20 <= ord(c) < 0x7F).strip()
    return folded[:45] or 'Steam %s' % str(steam_id)[-4:]


def wire_name(name):
    """Base64-encoded UTF-8 username; the 3.19 client Base64-decodes friend/chat/notice names."""
    return base64.b64encode(clean_name(name).encode('utf-8')).decode('ascii')


def friend_record(user_id, name, online):
    flag = 1 if online else 0
    return w_u64(user_id) + w_str(wire_name(name)) + bytes([1, flag]) + w_u8(flag)


def proposal_record(user_id, name, message):
    return w_u64(user_id) + w_str(wire_name(name)) + w_blob(bytes(message or b'')[:1024])


def presence_record(user_id, status, data):
    return w_u64(user_id) + w_str('') + w_u8(min(int(status), 4)) + w_blob(bytes(data or b'')[:128])


def notice_record(kind, notice_id, other_id, other_name):
    return (w_u32(kind) + w_u32(0) + w_u64(notice_id) + w_u64(other_id) + w_str(wire_name(other_name)) +
            w_u64(0) + w_str('') + w_u64(0) + w_str(''))


def presence_push(user_id, status, data):
    return w_str('') + w_u32(0) + w_u8(0) + presence_record(user_id, status, data)


class Friends319:
    def __init__(self, path, *, is_online=None, persistent=False):
        """is_online(user_id) -> bool: whether that player has a lobby connection now."""
        self.path = Path(path)
        self.path.parent.mkdir(parents=True, exist_ok=True)
        self.lock = threading.Lock()
        self.is_online = is_online or (lambda user_id: False)
        self.presence = {}                    # user id -> (status, data), from 68/3
        # Optional Steam bridge (server.py sets these when the adapter is on):
        # steam_friends() -> [{'steam_id', 'name', 'online'}], steam_invite(id, blob) -> bool.
        self.steam_friends = None
        self.steam_invite = None
        self._conn = None
        conn = sqlite3.connect(self.path, check_same_thread=False)
        try:
            conn.execute('PRAGMA journal_mode=WAL')
            conn.execute('PRAGMA synchronous=NORMAL')
            conn.execute('PRAGMA busy_timeout=5000')
            with conn:
                conn.executescript(
                    'CREATE TABLE IF NOT EXISTS users (user_id INTEGER PRIMARY KEY, name TEXT NOT NULL);'
                    'CREATE TABLE IF NOT EXISTS friendships (low_id INTEGER, high_id INTEGER, created INTEGER,'
                    ' PRIMARY KEY (low_id, high_id));'
                    'CREATE TABLE IF NOT EXISTS proposals (requester INTEGER, recipient INTEGER, message BLOB,'
                    ' created INTEGER, PRIMARY KEY (requester, recipient));'
                    'CREATE TABLE IF NOT EXISTS notices (id INTEGER PRIMARY KEY AUTOINCREMENT, recipient INTEGER,'
                    ' sender INTEGER, kind INTEGER, created INTEGER);')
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
    def register(self, user_id, name):
        """Remember a player's name when they log in (the name lookup and friend records use it)."""
        with self.lock, self._use_conn() as conn:
            conn.execute('INSERT OR REPLACE INTO users VALUES (?, ?)', (user_id, clean_name(name)))

    @staticmethod
    def _pair(a, b):
        return (a, b) if a < b else (b, a)

    @staticmethod
    def _name(conn, user_id):
        row = conn.execute('SELECT name FROM users WHERE user_id = ?', (user_id,)).fetchone()
        return row[0] if row else 'player'

    @staticmethod
    def _names(conn, user_ids):
        ids = sorted(set(user_ids))
        if not ids:
            return {}
        placeholders = ','.join('?' * len(ids))
        rows = conn.execute('SELECT user_id, name FROM users WHERE user_id IN (%s)' % placeholders, ids).fetchall()
        return {uid: name for uid, name in rows}

    def friends_of(self, user_id):
        with self.lock, self._use_conn() as conn:
            return self._friends(conn, user_id)

    @staticmethod
    def _friends(conn, user_id):
        rows = conn.execute('SELECT high_id FROM friendships WHERE low_id = ? UNION '
                            'SELECT low_id FROM friendships WHERE high_id = ?', (user_id, user_id)).fetchall()
        return sorted(r[0] for r in rows)

    def _steam_snapshot(self):
        if self.steam_friends is None:
            return []
        try:
            return list(self.steam_friends() or [])
        except Exception:
            return []

    def _steam_friends(self, known_ids):
        known = set(known_ids)
        return [f for f in self._steam_snapshot()
                if isinstance(f, dict) and f.get('steam_id') and int(f['steam_id']) not in known]

    def _is_steam_friend(self, user_id):
        return any(int(f['steam_id']) == user_id for f in self._steam_snapshot()
                   if isinstance(f, dict) and f.get('steam_id'))

    def _notice(self, conn, recipient, sender, kind, now):
        conn.execute('INSERT INTO notices (recipient, sender, kind, created) VALUES (?, ?, ?, ?)',
                     (recipient, sender, kind, now))
        conn.execute('DELETE FROM notices WHERE recipient = ? AND id NOT IN (SELECT id FROM notices WHERE '
                     'recipient = ? ORDER BY id DESC LIMIT 1024)', (recipient, recipient))

    def _status(self, user_id):
        if not self.is_online(user_id):
            return 0, b''
        return self.presence.get(user_id, (1, b''))

    def presence_pushes(self, user_id, friends=None):
        """Push 70 with user_id's current presence to each of their friends."""
        if friends is None:
            friends = self.friends_of(user_id)
        status, data = self._status(user_id)
        payload = presence_push(user_id, status, data)
        return [(f, PUSH_PRESENCE, payload) for f in friends]

    def disconnected(self, user_id):
        """The player's lobby connection closed: presence goes to offline -> pushes for their friends."""
        self.presence.pop(user_id, None)
        friends = self.friends_of(user_id)
        payload = presence_push(user_id, 0, b'')
        return [(f, PUSH_PRESENCE, payload) for f in friends]

    def _accept(self, conn, accepter, proposer, now):
        conn.execute('DELETE FROM proposals WHERE (requester = ? AND recipient = ?) OR (requester = ? AND '
                     'recipient = ?)', (proposer, accepter, accepter, proposer))
        conn.execute('INSERT OR IGNORE INTO friendships VALUES (?, ?, ?)', self._pair(accepter, proposer) + (now,))
        self._notice(conn, proposer, accepter, NOTICE_ACCEPTED, now)
        pushes = [(proposer, PUSH_NOTICE, b'')]
        status, data = self._status(accepter)
        pushes.append((proposer, PUSH_PRESENCE, presence_push(accepter, status, data)))
        status, data = self._status(proposer)
        pushes.append((accepter, PUSH_PRESENCE, presence_push(proposer, status, data)))
        return pushes

    # ---------- wire ----------
    def handle(self, service, task, args, *, user_id, name, now=None):
        """-> (results, error, pushes, note). pushes: [(recipient id, push type, payload)]."""
        now = int(time.time() if now is None else now)
        try:
            values = read_values(args) if (service, task) != (9, 29) else []
        except (ValueError, IndexError):
            values = []
        with self.lock, self._use_conn() as conn:
            return self._handle(conn, service, task, values, user_id, name, now)

    def _handle(self, conn, service, task, values, me, my_name, now):
        # the user ids in a request (9/1-6 carry one, 9/27 one per recipient, 6/14 the recipient first)
        u64s = [v for v in values if isinstance(v, int) and not isinstance(v, bool) and v > 0]
        if service == 9 and task in (5, 30):               # friends list
            limit = values[0] if values else MAX_FRIENDS
            cap = max(0, min(limit, MAX_FRIENDS))
            ids = self._friends(conn, me)[:cap]
            names = self._names(conn, ids)
            records = [friend_record(f, names.get(f, 'player'), self.is_online(f)) for f in ids]
            extra = sorted(self._steam_friends(ids), key=lambda f: 0 if f.get('online') else 1)
            extra = extra[:max(0, cap - len(records))]
            records.extend(friend_record(int(f['steam_id']), steam_name(f.get('name'), f['steam_id']),
                                         bool(f.get('online'))) for f in extra)
            return tuple(records), 0, [], {'friends': len(records), 'steam': len(extra)}
        if service == 9 and task in (14, 33, 12, 32):      # incoming / outgoing proposals
            incoming = task in (14, 33)
            col, other = ('recipient', 'requester') if incoming else ('requester', 'recipient')
            rows = conn.execute('SELECT %s, message FROM proposals WHERE %s = ? ORDER BY created LIMIT 100'
                                % (other, col), (me,)).fetchall()
            names = self._names(conn, [o for o, _ in rows])
            records = tuple(proposal_record(o, names.get(o, 'player'), m) for o, m in rows)
            return records, 0, [], {'proposals': len(records), 'incoming': incoming}
        if service == 9 and task == 1:                     # propose
            if not u64s:
                return (), ERR_SERVICE, [], {'reason': 'no target'}
            target = u64s[0]
            message = next((v for v in values if isinstance(v, bytes)), b'')
            if target == me:
                return (), ERR_SELF, [], {}
            if not conn.execute('SELECT 1 FROM users WHERE user_id = ?', (target,)).fetchone():
                return (), ERR_SERVICE, [], {'reason': 'unknown player'}
            my_friends = self._friends(conn, me)
            if target in my_friends:
                return (), ERR_EXISTS, [], {}
            if len(my_friends) >= MAX_FRIENDS:
                return (), ERR_FULL, [], {}
            if len(self._friends(conn, target)) >= MAX_FRIENDS:
                return (), ERR_REMOTE_FULL, [], {}
            if conn.execute('SELECT 1 FROM proposals WHERE requester = ? AND recipient = ?',
                            (target, me)).fetchone():  # they already asked: a mutual proposal is an accept
                return (), 0, self._accept(conn, me, target, now), {'target': target, 'mutual': True}
            if conn.execute('SELECT 1 FROM proposals WHERE requester = ? AND recipient = ?',
                            (me, target)).fetchone():
                return (), ERR_PENDING, [], {}
            conn.execute('INSERT INTO proposals VALUES (?, ?, ?, ?)', (me, target, message[:1024], now))
            return (), 0, [(target, PUSH_PROPOSAL, b'')], {'target': target}
        if service == 9 and task in (2, 3):                # accept / reject
            proposer = (u64s or [0])[0]
            if not conn.execute('SELECT 1 FROM proposals WHERE requester = ? AND recipient = ?',
                                (proposer, me)).fetchone():
                return (), ERR_NOT_REQUESTED, [], {}
            if task == 2:
                return (), 0, self._accept(conn, me, proposer, now), {'proposer': proposer, 'accepted': True}
            conn.execute('DELETE FROM proposals WHERE requester = ? AND recipient = ?', (proposer, me))
            self._notice(conn, proposer, me, NOTICE_REJECTED, now)
            return (), 0, [(proposer, PUSH_NOTICE, b'')], {'proposer': proposer, 'accepted': False}
        if service == 9 and task == 4:                     # remove
            other = (u64s or [0])[0]
            if other not in self._friends(conn, me):
                return (), ERR_NOT_A_FRIEND, [], {}
            conn.execute('DELETE FROM friendships WHERE low_id = ? AND high_id = ?', self._pair(me, other))
            conn.execute('DELETE FROM proposals WHERE (requester = ? AND recipient = ?) OR (requester = ? AND '
                         'recipient = ?)', (me, other, other, me))
            self._notice(conn, other, me, NOTICE_REMOVED, now)
            return (), 0, [(other, PUSH_NOTICE, b'')], {'removed': other}
        if service == 9 and task == 6:                     # withdraw a proposal
            target = (u64s or [0])[0]
            conn.execute('DELETE FROM proposals WHERE requester = ? AND recipient = ?', (me, target))
            return (), 0, [(target, PUSH_PROPOSAL, b'')], {'target': target}
        if service == 9 and task == 27:                    # friend chat
            blob = next((v for v in values if isinstance(v, bytes)), b'')
            friends = set(self._friends(conn, me))
            payload = w_u64(me) + w_str(wire_name(my_name)) + w_blob(blob[:2048])
            pushes = [(r, PUSH_FRIEND_CHAT, payload) for r in u64s if r in friends]
            return (), 0, pushes, {'recipients': len(pushes)}
        if service == 9 and task == 29:                    # purpose unknown; Ember Forge does not answer it
            return (), 0, [], {}
        if service == 6 and task == 5:                     # notifications
            ints = [v for v in values if isinstance(v, int)]
            offset, limit = (ints + [0, 20])[:2]
            consume = len(ints) > 2 and ints[2]
            rows = conn.execute('SELECT id, sender, kind FROM notices WHERE recipient = ? ORDER BY id LIMIT ? '
                                'OFFSET ?', (me, max(1, min(limit, 100)), offset)).fetchall()
            names = self._names(conn, [s for _, s, _ in rows])
            records = tuple(notice_record(k, i, s, names.get(s, 'player')) for i, s, k in rows)
            if consume and rows:
                conn.executemany('DELETE FROM notices WHERE recipient = ? AND id = ?', [(me, r[0]) for r in rows])
            return records, 0, [], {'notices': len(records)}
        if service == 6 and task == 14:                    # instant message (party invites): relay
            target = (u64s or [0])[0]
            blob = next((v for v in values if isinstance(v, bytes)), b'')
            if target and self._is_steam_friend(target):
                # a Steam friend is not on this Demonware backend: send Steam's own lobby invite
                if self.steam_invite is not None:
                    self.steam_invite(target, blob)
                return (), 0, [], {'steam_invite': target}
            payload = w_u64(me) + w_str(wire_name(my_name)) + w_blob(blob[:4096])
            return (), 0, ([(target, PUSH_INSTANT_MESSAGE, payload)] if target else []), {'target': target}
        if service == 12 and task == 10:                   # user ids by (Base64) name
            records = []
            for value in values[1:]:
                if not isinstance(value, str):
                    continue
                try:
                    wanted = base64.b64decode(value).decode('utf-8')
                except (ValueError, UnicodeDecodeError):
                    continue
                row = conn.execute('SELECT user_id, name FROM users WHERE name = ?', (clean_name(wanted),)).fetchone()
                if row:
                    records.append(w_u64(row[0]) + w_str(wire_name(row[1])))
            return tuple(records), 0, [], {'found': len(records)}
        if service == 68 and task == 3:                    # set own presence
            status = next((v for v in values[2:] if isinstance(v, int) and v <= 4), 1)
            data = next((v for v in values if isinstance(v, bytes)), b'')
            changed = self.presence.get(me) != (status, data)
            self.presence[me] = (status, data)
            pushes = self.presence_pushes_conn(conn, me) if changed else []
            return (), 0, pushes, {'status': status, 'changed': changed}
        if service == 68 and task in (4, 5):               # presence of listed users
            ids = [v for v in values if isinstance(v, int) and v > 0][:50]
            steam_online = {int(f['steam_id']): bool(f.get('online')) for f in self._steam_snapshot()
                            if isinstance(f, dict) and f.get('steam_id')}
            records = []
            for uid in ids:
                if self.is_online(uid):
                    status, data = self._status(uid)
                elif uid in steam_online:
                    status, data = (1, b'') if steam_online[uid] else (0, b'')
                else:
                    status, data = 0, b''
                records.append(presence_record(uid, status, data))
            return tuple(records), 0, [], {'users': len(records)}
        if service == 68 and task == 8:                    # stop presence updates
            return (), 0, [], {}
        return (), 0, [], {'unhandled': True}

    def presence_pushes_conn(self, conn, user_id):
        return self.presence_pushes(user_id, self._friends(conn, user_id))
