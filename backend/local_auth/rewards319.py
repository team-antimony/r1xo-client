"""Demonware reward events (service 139, task 4) for the CoD Online 3.19.26.22 client: daily challenge selection
and rerolls, and supply drop opening.

Wire format and behaviour were established from live traffic against a third-party 3.19 platform (Ember Forge)
and from the 3.19 client's own reader and writer; no third-party source code is used.

Request (client sub_B909A0): "" (must be empty), u16 event count (1..10), then per event i32 1 and a JSON string:
  {"Version":0,"Action":"GetChallenges","ClientTx":"<24>","ChallengeTypes":["Daily"]}
  {"Version":0,"Action":"RerollChallenge","ClientTx":"<24>","ChallengeType":"Daily","SequenceID":"pvp_medium",
   "ChallengeID":12,"RerollCount":0}
  {"Version":0,"Action":"ConsumeSupplyDrop","ClientTx":"<24>","SupplyDropID":60216}
Reply: one record per event, in order: i32 1 and the reply JSON (GetChallengesResponse, RerollChallengeResponse,
ConsumeSupplyDrop). If any event fails the whole task answers with an error and no records; the client maps
5 -> task failed, 13950 -> too many rerolls, 13951 -> re-fetch the challenges, 8007 -> not enough funds,
8001 -> supply drop not found.

The six-tier selection (pvp_/pve_ easy, medium, hard; ids are 1-based rows of mp/dailyChallengesTable.csv) is kept
per player and per day and is stable within the day. The client keeps it in globals only; the ten daily challenges
the player sees come from the publisher file daily_challenge_config.info and their progress from the player's
secure data, which the game server writes.

Supply drops: opening one answers 8001 (not found) until r1-mod has reward pools; configs_s keeps
ui_enable_supply_drops=0 meanwhile.
"""
from contextlib import closing, contextmanager
import hashlib
import json
from pathlib import Path
import sqlite3
import struct
import threading
import time

from .frames import build_task_reply, w_str, w_u8, w_u32, w_u64
from .store319 import read_values

REWARDS_SERVICE, REWARD_EVENTS_TASK = 139, 4
PUSH_REWARD_EVENTS = 57  # 0x39 -> retail sub_B7EBB0 -> vfunc_dwLobbyEventHandler_57 -> sub_4B0B80
TIERS = ('pvp_easy', 'pvp_medium', 'pvp_hard', 'pve_easy', 'pve_medium', 'pve_hard')
ERR_TASK_FAILED, ERR_NOT_FOUND, ERR_TOO_MANY_REROLLS, ERR_STALE = 5, 8001, 13950, 13951
MAX_REROLLS = 3
# 1-based ids drawn for each tier. The client only stores them; r1-mod's own small pool until the client's
# mp/dailyChallengesTable.csv is extracted and the tiers can be matched to its rows.
POOL = tuple(range(1, 31))
DAY_TURN_UTC = 21 * 3600       # the client's day turns at 05:00 China time = 21:00 UTC (sub_4F0C40)


def window(now):
    """(start, end) unix seconds of the client's challenge day containing `now`."""
    start = (int(now) - DAY_TURN_UTC) // 86400 * 86400 + DAY_TURN_UTC
    return start, start + 86400


def pick(user_id, day_start, tier, salt=0, exclude=()):
    """A stable id for (user, day, tier, reroll) from POOL, avoiding `exclude`."""
    choices = [i for i in POOL if i not in exclude] or list(POOL)
    digest = hashlib.sha256(('%d|%d|%s|%d' % (user_id, day_start, tier, salt)).encode()).digest()
    return choices[int.from_bytes(digest[:4], 'little') % len(choices)]


def record(reply):
    """One reply record: i32 1, the JSON string."""
    return bytes([7]) + struct.pack('<i', 1) + w_str(json.dumps(reply, separators=(',', ':')))


def build_reward_push(user_id, replies):
    """Payload for Demonware push 57 (0x39), parsed by retail sub_B7EBB0 (0x00B7EBB0):
    u8 1, bdUserAccountID(u64 user_id, str ''), str '', i32 1, u32 count,
    followed by `count` records of (i32 1, str json)."""
    out = (w_u8(1)
           + w_u64(user_id) + w_str('')
           + w_str('')
           + bytes([7]) + struct.pack('<i', 1)
           + w_u32(len(replies)))
    for reply in replies:
        out += record(reply)
    return out


class RewardError(Exception):
    def __init__(self, code, reason):
        super().__init__(reason)
        self.code = code


class Rewards319:
    def __init__(self, path, *, persistent=False, economy=None, supply_drops_enabled=False):
        self.path = Path(path)
        self.path.parent.mkdir(parents=True, exist_ok=True)
        self.lock = threading.Lock()
        self._conn = None
        self.economy = economy
        self.supply_drops_enabled = bool(supply_drops_enabled)
        self._daily_pools = self._load_pools()
        conn = sqlite3.connect(self.path, check_same_thread=False)
        try:
            conn.execute('PRAGMA journal_mode=WAL')
            conn.execute('PRAGMA synchronous=NORMAL')
            conn.execute('PRAGMA busy_timeout=5000')
            with conn:
                conn.executescript(
                    'CREATE TABLE IF NOT EXISTS daily_selection (user_id INTEGER PRIMARY KEY, window_start INTEGER,'
                    ' end_ts INTEGER, reroll_count INTEGER, ids TEXT);'
                    'CREATE TABLE IF NOT EXISTS reward_receipts (user_id INTEGER, client_tx TEXT, action TEXT,'
                    ' reply TEXT, created_at INTEGER, PRIMARY KEY (user_id, client_tx));')
            if persistent:
                self._conn = conn
                conn = None
        finally:
            if conn is not None:
                conn.close()

    @staticmethod
    def _load_pools():
        """Load retail 3.19 daily challenge ids by mode; fall back to POOL when CSV is absent."""
        try:
            from economy.tables import load_daily_challenges
            defs = load_daily_challenges()
            if defs:
                pvp = tuple(sorted(d.challenge_id for d in defs if d.is_pvp)) or POOL
                pve = tuple(sorted(d.challenge_id for d in defs if d.is_pve)) or POOL
                return {'pvp': pvp, 'pve': pve}
        except Exception:
            pass
        return {'pvp': POOL, 'pve': POOL}

    def _pool_for(self, tier):
        return self._daily_pools['pve' if tier.startswith('pve_') else 'pvp']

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

    def _selection(self, conn, user_id, now):
        start, end = window(now)
        row = conn.execute('SELECT window_start, end_ts, reroll_count, ids FROM daily_selection WHERE user_id = ?',
                           (user_id,)).fetchone()
        if row and row[0] == start:
            return {'start': start, 'end': row[1], 'rerolls': row[2], 'ids': json.loads(row[3])}
        sel = {'start': start, 'end': end, 'rerolls': 0, 'ids': {}}
        for tier in TIERS:
            pool = self._pool_for(tier)
            choices = [i for i in pool if i not in sel['ids'].values()] or list(pool)
            digest = hashlib.sha256(('%d|%d|%s|0' % (user_id, start, tier)).encode()).digest()
            sel['ids'][tier] = choices[int.from_bytes(digest[:4], 'little') % len(choices)]
        self._save(conn, user_id, sel)
        return sel

    @staticmethod
    def _save(conn, user_id, sel):
        conn.execute('INSERT OR REPLACE INTO daily_selection VALUES (?, ?, ?, ?, ?)',
                     (user_id, sel['start'], sel['end'], sel['rerolls'], json.dumps(sel['ids'])))

    def event(self, conn, user_id, event, now):
        action = event.get('Action')
        if action == 'GetChallenges':
            sel = self._selection(conn, user_id, now)
            daily = {'EndTimestamp': sel['end'], 'RerollCount': sel['rerolls']}
            daily.update((tier, sel['ids'][tier]) for tier in TIERS)
            return {'Action': 'GetChallengesResponse', 'Challenges': {'Daily': daily}}
        if action == 'RerollChallenge':
            sel = self._selection(conn, user_id, now)
            tier = event.get('SequenceID')
            if event.get('ChallengeType') != 'Daily' or tier not in TIERS or \
                    sel['ids'].get(tier) != event.get('ChallengeID'):
                raise RewardError(ERR_STALE, 'selection changed')
            if sel['rerolls'] >= MAX_REROLLS:
                raise RewardError(ERR_TOO_MANY_REROLLS, 'reroll limit')
            sel['rerolls'] += 1
            pool = self._pool_for(tier)
            choices = [i for i in pool if i not in sel['ids'].values()] or list(pool)
            digest = hashlib.sha256(('%d|%d|%s|%d' % (user_id, sel['start'], tier, sel['rerolls'])).encode()).digest()
            sel['ids'][tier] = choices[int.from_bytes(digest[:4], 'little') % len(choices)]
            self._save(conn, user_id, sel)
            return {'Action': 'RerollChallengeResponse', 'ChallengeType': 'Daily', 'SequenceID': tier,
                    'ChallengeID': sel['ids'][tier], 'RerollCount': sel['rerolls'], 'EndTimestamp': sel['end']}
        if action == 'ConsumeSupplyDrop':
            if self.economy is not None and (self.supply_drops_enabled or self.economy.supply_drops_enabled):
                from economy.models import EconomyError
                try:
                    return self.economy.consume_supply_drop(
                        user_id,
                        int(event.get('SupplyDropID', 0)),
                        client_tx=str(event.get('ClientTx', '')),
                        now=now,
                    )
                except EconomyError as exc:
                    raise RewardError(exc.code, exc.reason) from exc
            raise RewardError(ERR_NOT_FOUND, 'supply drops are not available yet')
        raise RewardError(ERR_TASK_FAILED, 'unknown action %r' % action)

    def handle(self, args, *, user_id, transaction_id, now=None):
        """-> (reply body, log note) for a 139/4 request."""
        now = int(time.time() if now is None else now)
        try:
            values = read_values(args)
            if not values or values[0] != '' or not 1 <= values[1] <= 10 or len(values) != 2 + 2 * values[1]:
                raise RewardError(ERR_TASK_FAILED, 'bad envelope')
            events = []
            for i in range(values[1]):
                version, text = values[2 + 2 * i], values[3 + 2 * i]
                if version != 1 or not isinstance(text, str):
                    raise RewardError(ERR_TASK_FAILED, 'bad event')
                events.append(json.loads(text))
        except (ValueError, IndexError, TypeError) as exc:
            return build_task_reply(REWARD_EVENTS_TASK, transaction_id, error=ERR_TASK_FAILED)[1], \
                {'error': ERR_TASK_FAILED, 'reason': str(exc)}
        except RewardError as exc:
            return build_task_reply(REWARD_EVENTS_TASK, transaction_id, error=exc.code)[1], \
                {'error': exc.code, 'reason': str(exc)}
        replies = []
        with self.lock, self._use_conn() as conn:
            try:
                for event in events:
                        tx = str(event.get('ClientTx', ''))
                        stored = conn.execute('SELECT reply FROM reward_receipts WHERE user_id = ? AND client_tx = ?',
                                              (user_id, tx)).fetchone() if tx else None
                        if stored:                     # a retry of the same ClientTx gets the same answer
                            replies.append(json.loads(stored[0]))
                            continue
                        reply = self.event(conn, user_id, event, now)
                        if tx:
                            conn.execute('INSERT INTO reward_receipts VALUES (?, ?, ?, ?, ?)',
                                         (user_id, tx, event.get('Action'), json.dumps(reply), now))
                        replies.append(reply)
            except RewardError as exc:                 # one failed event fails the task; nothing is kept
                return build_task_reply(REWARD_EVENTS_TASK, transaction_id, error=exc.code)[1], \
                    {'error': exc.code, 'reason': str(exc), 'actions': [e.get('Action') for e in events]}
        body = build_task_reply(REWARD_EVENTS_TASK, transaction_id, results=tuple(record(r) for r in replies))[1]
        return body, {'actions': [e.get('Action') for e in events], '_push': build_reward_push(user_id, replies)}
