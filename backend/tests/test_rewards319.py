import json
import struct
import tempfile
import unittest
from pathlib import Path

from local_auth.rewards319 import (ERR_NOT_FOUND, ERR_STALE, ERR_TOO_MANY_REROLLS, MAX_REROLLS, TIERS, Rewards319,
                                   window)

TXN, USER, NOW = 9, 42, 1795000000


def request(*events):
    out = bytes([16, 0]) + bytes([6]) + struct.pack('<H', len(events))
    for e in events:
        out += bytes([7]) + struct.pack('<i', 1) + bytes([16]) + json.dumps(e).encode() + b'\x00'
    return out + b'\x00'


def records(body):
    """Parse a 139/4 success reply into its JSON records."""
    assert body[9] == 8 and struct.unpack_from('<I', body, 10)[0] == 0, body[:16].hex()
    count = struct.unpack_from('<I', body, 17)[0]
    off, out = 26 if count else 21, []
    for _ in range(count):
        assert body[off] == 7 and struct.unpack_from('<i', body, off + 1)[0] == 1
        assert body[off + 5] == 16
        end = body.index(0, off + 6)
        out.append(json.loads(body[off + 6:end]))
        off = end + 1
    return out


def error_of(body):
    return struct.unpack_from('<I', body, 10)[0]


class RewardsTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.r = Rewards319(Path(self.tmp.name) / 'r.sqlite')

    def tearDown(self):
        self.tmp.cleanup()

    def get(self, tx='A' * 24):
        body, _ = self.r.handle(request({'Version': 0, 'Action': 'GetChallenges', 'ClientTx': tx,
                                         'ChallengeTypes': ['Daily']}), user_id=USER, transaction_id=TXN, now=NOW)
        return records(body)[0]

    def test_selection_is_stable_within_the_day(self):
        a, b = self.get('A' * 24), self.get('B' * 24)
        self.assertEqual(a['Action'], 'GetChallengesResponse')
        daily = a['Challenges']['Daily']
        self.assertEqual(daily, b['Challenges']['Daily'])
        self.assertEqual(daily['EndTimestamp'], window(NOW)[1])
        self.assertTrue(all(daily[t] > 0 for t in TIERS))
        self.assertEqual(len({daily[t] for t in TIERS}), 6)

    def test_reroll_and_limits(self):
        daily = self.get()['Challenges']['Daily']
        def reroll(tier, cid, tx):
            return self.r.handle(request({'Version': 0, 'Action': 'RerollChallenge', 'ClientTx': tx,
                                          'ChallengeType': 'Daily', 'SequenceID': tier, 'ChallengeID': cid,
                                          'RerollCount': 0}), user_id=USER, transaction_id=TXN, now=NOW)[0]
        current = daily['pvp_medium']
        for n in range(MAX_REROLLS):
            rec = records(reroll('pvp_medium', current, 'R%023d' % n))[0]
            self.assertEqual((rec['Action'], rec['RerollCount']), ('RerollChallengeResponse', n + 1))
            self.assertNotEqual(rec['ChallengeID'], current)
            current = rec['ChallengeID']
        self.assertEqual(error_of(reroll('pvp_medium', current, 'X' * 24)), ERR_TOO_MANY_REROLLS)
        self.assertEqual(error_of(reroll('pvp_hard', 999, 'Y' * 24)), ERR_STALE)
        # a retried ClientTx gets the same answer, not a second reroll
        again = records(reroll('pvp_medium', 0, 'R%023d' % 0))[0]
        self.assertEqual(again['RerollCount'], 1)

    def test_supply_drop_is_not_found_yet(self):
        body, note = self.r.handle(request({'Version': 0, 'Action': 'ConsumeSupplyDrop', 'ClientTx': 'C' * 24,
                                            'SupplyDropID': 60216}), user_id=USER, transaction_id=TXN, now=NOW)
        self.assertEqual(error_of(body), ERR_NOT_FOUND)

    def test_bad_envelope_fails_the_task(self):
        body, note = self.r.handle(bytes([16]) + b'x\x00' + bytes([6, 1, 0, 0]), user_id=USER, transaction_id=TXN)
        self.assertEqual(error_of(body), 5)

    def test_reward_push_57_matches_retail_sub_b7ebb0(self):
        from local_auth.rewards319 import PUSH_REWARD_EVENTS
        from local_auth.store319 import read_values

        self.assertEqual(PUSH_REWARD_EVENTS, 57)
        body, note = self.r.handle(
            request({'Version': 0, 'Action': 'GetChallenges', 'ClientTx': 'P' * 24, 'ChallengeTypes': ['Daily']}),
            user_id=USER, transaction_id=TXN, now=NOW,
        )
        self.assertEqual(error_of(body), 0)
        push = note.get('_push')
        self.assertIsInstance(push, (bytes, bytearray))
        # Retail sub_B7EBB0 wire layout:
        # u8(1), u64(user_id), str(''), str(''), i32(1), u32(count), [i32(1), str(json)] * count
        vals = read_values(push)
        self.assertEqual(vals[0], 1)
        self.assertEqual(vals[1], USER)
        self.assertEqual(vals[2], '')
        self.assertEqual(vals[3], '')
        self.assertEqual(vals[4], 1)
        self.assertEqual(vals[5], 1)
        self.assertEqual(vals[6], 1)
        parsed = json.loads(vals[7])
        self.assertEqual(parsed['Action'], 'GetChallengesResponse')

        # lobby.py must queue Push 57 into ds_pushes when handling 139/4
        lobby_src = (Path(__file__).resolve().parents[1] / 'local_auth' / 'lobby.py').read_text(encoding='utf-8')
        self.assertIn('PUSH_REWARD_EVENTS', lobby_src)
        self.assertIn("note.pop('_push', None)", lobby_src)
