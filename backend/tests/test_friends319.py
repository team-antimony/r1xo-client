import base64
import struct
import tempfile
import unittest
from pathlib import Path

from local_auth.frames import w_blob, w_str, w_u8, w_u32, w_u64
from local_auth.friends319 import (ERR_EXISTS, ERR_NOT_A_FRIEND, ERR_NOT_REQUESTED, ERR_PENDING, ERR_SELF,
                                   NOTICE_ACCEPTED, NOTICE_REMOVED, PUSH_FRIEND_CHAT, PUSH_INSTANT_MESSAGE,
                                   PUSH_NOTICE, PUSH_PRESENCE, PUSH_PROPOSAL, Friends319, friend_record,
                                   notice_record, presence_record, wire_name)

ALICE, BOB, CARL = 0x1111222233334444, 0x5555666677778888, 77


class FriendsTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.online = {ALICE, BOB}
        self.f = Friends319(Path(self.tmp.name) / 'f.sqlite', is_online=lambda u: u in self.online)
        for uid, name in ((ALICE, 'alice'), (BOB, 'bob'), (CARL, 'carl')):
            self.f.register(uid, name)

    def tearDown(self):
        self.tmp.cleanup()

    def call(self, me, service, task, args):
        name = {ALICE: 'alice', BOB: 'bob', CARL: 'carl'}[me]
        return self.f.handle(service, task, args + b'\x00', user_id=me, name=name, now=1000)

    def test_propose_accept_list_remove(self):
        results, err, pushes, _ = self.call(ALICE, 9, 1, w_u64(BOB))
        self.assertEqual((err, pushes), (0, [(BOB, PUSH_PROPOSAL, b'')]))
        self.assertEqual(self.call(ALICE, 9, 1, w_u64(BOB))[1], ERR_PENDING)
        self.assertEqual(self.call(ALICE, 9, 1, w_u64(ALICE))[1], ERR_SELF)
        incoming = self.call(BOB, 9, 14, w_u32(100))[0]
        self.assertEqual(incoming, (w_u64(ALICE) + w_str(wire_name('alice')) + w_blob(b''),))
        outgoing = self.call(ALICE, 9, 12, w_u32(100))[0]
        self.assertEqual(outgoing, (w_u64(BOB) + w_str(wire_name('bob')) + w_blob(b''),))
        results, err, pushes, _ = self.call(BOB, 9, 2, w_u64(ALICE))
        self.assertEqual(err, 0)
        kinds = [(r, t) for r, t, _ in pushes]
        self.assertIn((ALICE, PUSH_NOTICE), kinds)
        self.assertIn((ALICE, PUSH_PRESENCE), kinds)
        self.assertIn((BOB, PUSH_PRESENCE), kinds)
        self.assertEqual(self.call(ALICE, 9, 5, w_u32(100))[0], (friend_record(BOB, 'bob', True),))
        self.assertEqual(self.call(BOB, 9, 5, w_u32(100))[0], (friend_record(ALICE, 'alice', True),))
        self.assertEqual(self.call(ALICE, 9, 1, w_u64(BOB))[1], ERR_EXISTS)
        # the proposer's notice: accepted, consumed on read
        notices = self.call(ALICE, 6, 5, w_u32(0) + w_u32(20) + bytes([1, 1]))[0]
        self.assertEqual(len(notices), 1)
        self.assertTrue(notices[0].startswith(w_u32(NOTICE_ACCEPTED)))
        self.assertEqual(self.call(ALICE, 6, 5, w_u32(0) + w_u32(20) + bytes([1, 1]))[0], ())
        # remove
        results, err, pushes, _ = self.call(ALICE, 9, 4, w_u64(BOB))
        self.assertEqual((err, pushes), (0, [(BOB, PUSH_NOTICE, b'')]))
        self.assertEqual(self.call(BOB, 9, 5, w_u32(100))[0], ())
        bob_notice = self.call(BOB, 6, 5, w_u32(0) + w_u32(20) + bytes([1, 1]))[0][0]
        self.assertEqual(bob_notice, notice_record(NOTICE_REMOVED, struct.unpack_from('<Q', bob_notice, 11)[0],
                                                   ALICE, 'alice'))
        self.assertEqual(self.call(ALICE, 9, 4, w_u64(BOB))[1], ERR_NOT_A_FRIEND)

    def test_mutual_proposal_is_an_accept_and_reject_needs_a_proposal(self):
        self.call(ALICE, 9, 1, w_u64(CARL))
        self.assertEqual(self.call(CARL, 9, 1, w_u64(ALICE))[1], 0)
        self.assertEqual(self.f.friends_of(ALICE), [CARL])
        self.assertEqual(self.call(BOB, 9, 3, w_u64(ALICE))[1], ERR_NOT_REQUESTED)

    def test_name_lookup_is_base64(self):
        args = w_u32(2) + w_str(base64.b64encode(b'bob').decode()) + w_str(base64.b64encode(b'nobody').decode())
        self.assertEqual(self.call(ALICE, 12, 10, args)[0], (w_u64(BOB) + w_str(wire_name('bob')),))

    def test_presence_set_get_and_disconnect(self):
        self.call(ALICE, 9, 1, w_u64(BOB))
        self.call(BOB, 9, 2, w_u64(ALICE))
        data = bytes(8) + b'aClient\x00'
        set_args = w_str('') + w_u64(ALICE) + w_str('') + w_u8(2) + w_blob(data)
        results, err, pushes, note = self.call(ALICE, 68, 3, set_args)
        self.assertEqual((err, note['status'], note['changed']), (0, 2, True))
        self.assertEqual(pushes, [(BOB, PUSH_PRESENCE, w_str('') + w_u32(0) + w_u8(0) +
                                   presence_record(ALICE, 2, data))])
        self.assertEqual(self.call(ALICE, 68, 3, set_args)[2], [])      # unchanged: no push
        got = self.call(BOB, 68, 4, w_str('') + w_u64(ALICE) + w_str('') + w_u64(CARL) + w_str(''))[0]
        self.assertEqual(got, (presence_record(ALICE, 2, data), presence_record(CARL, 0, b'')))
        self.online.discard(ALICE)
        pushes = self.f.disconnected(ALICE)
        self.assertEqual(pushes, [(BOB, PUSH_PRESENCE, w_str('') + w_u32(0) + w_u8(0) +
                                   presence_record(ALICE, 0, b''))])

    def test_chat_goes_to_friends_only_and_invites_relay(self):
        self.call(ALICE, 9, 1, w_u64(BOB))
        self.call(BOB, 9, 2, w_u64(ALICE))
        pushes = self.call(ALICE, 9, 27, w_blob(b'hi') + w_u64(BOB) + w_u64(CARL))[2]
        self.assertEqual(pushes, [(BOB, PUSH_FRIEND_CHAT, w_u64(ALICE) + w_str(wire_name('alice')) + w_blob(b'hi'))])
        pushes = self.call(ALICE, 6, 14, w_u64(CARL) + w_blob(b'mminvite 1 2 3 x 0 0 0'))[2]
        self.assertEqual(pushes, [(CARL, PUSH_INSTANT_MESSAGE, w_u64(ALICE) + w_str(wire_name('alice')) +
                                   w_blob(b'mminvite 1 2 3 x 0 0 0'))])

    def test_steam_friends_merge_and_invite(self):
        steam_id = 76561198000000001
        self.f.steam_friends = lambda: [
            {'steam_id': steam_id, 'name': 'SteamBuddy', 'online': True},
            {'steam_id': 76561198000000002, 'name': '\u52d5\u4f5c', 'online': False},
            {'steam_id': 76561198000000003, 'name': 'Jos\u00e9 \u2603', 'online': False},
        ]
        sent = []
        self.f.steam_invite = lambda uid, blob: sent.append((uid, blob))
        records, err, pushes, note = self.call(ALICE, 9, 5, w_u32(100))
        self.assertEqual(err, 0)
        merged = b''.join(records)
        self.assertIn(w_u64(steam_id), merged)
        self.assertIn(w_str(wire_name('SteamBuddy')), merged)
        self.assertIn(w_str(wire_name('Steam 0002')), merged)
        self.assertIn(w_str(wire_name('Jose')), merged)
        self.assertNotIn('\u52d5'.encode('utf-8'), merged)
        self.assertEqual((note['friends'], note['steam']), (3, 3))
        records, err, pushes, note = self.call(ALICE, 6, 14, w_u64(steam_id) + w_blob(b'mminvite 1 2 3'))
        self.assertEqual((err, pushes), (0, []))
        self.assertEqual(sent, [(steam_id, b'mminvite 1 2 3')])

    def test_steam_friends_online_first_cap_and_presence_query(self):
        self.f.steam_friends = lambda: [
            {'steam_id': 76561198000000010, 'name': 'OfflineOne', 'online': False},
            {'steam_id': 76561198000000011, 'name': 'OnlineOne', 'online': True},
            {'steam_id': 76561198000000012, 'name': 'OfflineTwo', 'online': False},
        ]
        # Limit=2 must cap the merged list and prioritize online Steam friends first.
        records, err, _, note = self.call(ALICE, 9, 5, w_u32(2))
        self.assertEqual((err, len(records), note['steam']), (0, 2, 2))
        self.assertIn(w_str(wire_name('OnlineOne')), records[0])
        # Service 68/4 reports online Steam friends as status=1 and offline as status=0.
        got = self.call(ALICE, 68, 4,
                        w_str('') + w_u64(76561198000000011) + w_str('') + w_u64(76561198000000010))[0]
        self.assertEqual(got, (presence_record(76561198000000011, 1, b''),
                               presence_record(76561198000000010, 0, b'')))

    def test_real_samples_parse(self):
        # 68/3 and 9/5 as the live 3.19 client sent them (ef_spec_inputs.txt)
        sample = bytes.fromhex('10000a22e1beb336ed1b3810000301130810000000000000000000000061436c69656e740000')
        results, err, pushes, note = self.f.handle(68, 3, sample, user_id=ALICE, name='alice')
        self.assertEqual((err, note['status']), (0, 1))
        self.assertEqual(self.f.handle(9, 5, bytes.fromhex('086400000000'), user_id=ALICE, name='alice')[1], 0)


class DeliverTests(unittest.TestCase):
    def test_pushes_reach_connected_players_only(self):
        from local_auth.lobby import LobbyServer, LobbyHandler
        server = LobbyServer(('127.0.0.1', 0), LobbyHandler)
        try:
            got = []

            class Fake:
                def push(self, push_type, payload):
                    got.append((push_type, payload))
            server.sessions[BOB] = Fake()
            server.deliver([(BOB, PUSH_PROPOSAL, b''), (CARL, PUSH_NOTICE, b'')])
            self.assertEqual(got, [(PUSH_PROPOSAL, b'')])
        finally:
            server.server_close()
