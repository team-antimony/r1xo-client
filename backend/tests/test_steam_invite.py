import threading
import time
import types
import unittest

from local_auth.steam.invites import (InviteError, parse_connect_line, route_join, validate_join_request)

BUILD = '0.1.0-dev.39'
CHANNEL = 'dev'
OUR_LOBBY = 1111
FRIEND = 2222
STRANGER = 3333


def data(**values):
    return dict(values)


class InviteParseTests(unittest.TestCase):
    def test_valid_lines(self):
        self.assertEqual(parse_connect_line('connect 1.2.3.4:28960'),
                         {'host': '1.2.3.4', 'port': 28960, 'password': ''})
        self.assertEqual(parse_connect_line('connect example.com'),
                         {'host': 'example.com', 'port': 28960, 'password': ''})
        self.assertEqual(parse_connect_line('connect host_1:65535 secret-pw'),
                         {'host': 'host_1', 'port': 65535, 'password': 'secret-pw'})
        self.assertEqual(parse_connect_line('connect 10.0.0.5:1'),
                         {'host': '10.0.0.5', 'port': 1, 'password': ''})

    def test_refused_lines(self):
        for line in ('', 'connect', 'join 1.2.3.4', 'connect 1.2.3.4:0', 'connect 1.2.3.4:65536',
                     'connect 1.2.3.4:28960 extra token', 'connect 1.2.3.4;quit', 'connect 1.2.3.4\nquit',
                     'connect 1.2.3.4 "x"', 'connect 1.2.3.4\\x', 'connect 1.2.3.4:28960 bad;pw',
                     'connect 1.2.3.4:28960 bad pw', 'connect 1.2.3.4:28960 pw$', 'connect ' + 'a' * 254,
                     'connect 1.2.3.4:28960 ' + 'p' * 64):
            with self.assertRaises(InviteError):
                parse_connect_line(line)

    def test_refusal_does_not_echo_the_line(self):
        with self.assertRaises(InviteError) as caught:
            parse_connect_line('connect 1.2.3.4:28960 s3cret;quit')
        self.assertNotIn('s3cret', str(caught.exception))

    def test_255_byte_host_accepted(self):
        parsed = parse_connect_line('connect ' + 'a' * 253 + ':28960')
        self.assertEqual(len(parsed['host']), 253)


class InviteValidationTests(unittest.TestCase):
    def test_own_lobby_is_accepted(self):
        request = validate_join_request(
            lobby_data=data(r1xo=BUILD, r1xo_channel=CHANNEL, connect='connect 1.2.3.4:28960'),
            build=BUILD, channel=CHANNEL, lobby_id=OUR_LOBBY, friend_id=STRANGER, owner_id=FRIEND, our_lobby_id=OUR_LOBBY)
        self.assertEqual((request['host'], request['port']), ('1.2.3.4', 28960))

    def test_lobby_owner_invite_is_accepted(self):
        request = validate_join_request(
            lobby_data=data(r1xo=BUILD, r1xo_channel=CHANNEL, connect='connect 1.2.3.4:28960'),
            build=BUILD, channel=CHANNEL, lobby_id=4444, friend_id=FRIEND, owner_id=FRIEND, our_lobby_id=OUR_LOBBY)
        self.assertEqual(request['lobby_id'], '4444')

    def test_non_owner_is_refused(self):
        with self.assertRaises(InviteError) as caught:
            validate_join_request(lobby_data=data(r1xo=BUILD, r1xo_channel=CHANNEL, connect='connect 1.2.3.4:28960'),
                                  build=BUILD, channel=CHANNEL, lobby_id=4444, friend_id=STRANGER, owner_id=FRIEND,
                                  our_lobby_id=OUR_LOBBY)
        self.assertIn('owner', str(caught.exception))

    def test_wrong_build_is_refused(self):
        with self.assertRaises(InviteError) as caught:
            validate_join_request(lobby_data=data(r1xo='0.1.0-dev.40', r1xo_channel=CHANNEL, connect='connect 1.2.3.4:28960'),
                                  build=BUILD, channel=CHANNEL, lobby_id=OUR_LOBBY, friend_id=FRIEND, owner_id=FRIEND,
                                  our_lobby_id=OUR_LOBBY)
        self.assertIn('build', str(caught.exception))

    def test_wrong_channel_is_refused(self):
        with self.assertRaises(InviteError) as caught:
            validate_join_request(
                lobby_data=data(r1xo=BUILD, r1xo_channel='beta', connect='connect 1.2.3.4:28960'),
                build=BUILD, channel=CHANNEL, lobby_id=OUR_LOBBY, friend_id=FRIEND, owner_id=FRIEND,
                our_lobby_id=OUR_LOBBY)
        self.assertIn('channel', str(caught.exception))

    def test_missing_channel_marker_is_refused(self):
        with self.assertRaises(InviteError):
            validate_join_request(lobby_data=data(r1xo=BUILD, connect='connect 1.2.3.4:28960'),
                                  build=BUILD, channel=CHANNEL, lobby_id=OUR_LOBBY, friend_id=FRIEND,
                                  owner_id=FRIEND, our_lobby_id=OUR_LOBBY)

    def test_missing_build_marker_is_refused(self):
        with self.assertRaises(InviteError):
            validate_join_request(lobby_data=data(r1xo_channel=CHANNEL, connect='connect 1.2.3.4:28960'), build=BUILD,
                                  channel=CHANNEL, lobby_id=OUR_LOBBY, friend_id=FRIEND, owner_id=FRIEND,
                                  our_lobby_id=OUR_LOBBY)

    def test_missing_connect_is_refused(self):
        with self.assertRaises(InviteError):
            validate_join_request(lobby_data=data(r1xo=BUILD), build=BUILD, channel=CHANNEL, lobby_id=OUR_LOBBY,
                                  friend_id=FRIEND, owner_id=FRIEND, our_lobby_id=OUR_LOBBY)


class RouteTests(unittest.TestCase):
    def test_route_join_uses_the_runner_and_reports_states(self):
        events = []
        seen = {}

        def event(name, **fields):
            events.append((name, fields))

        def runner(job, lobby, request):
            seen.update(request)
            job.add('pushed', host=request['host'])

        request = {'host': '1.2.3.4', 'port': 28960, 'password': 's3cret', 'lobby_id': '1', 'friend_id': '2'}
        job = route_join(None, request, event=event, runner=runner)
        deadline = time.monotonic() + 2
        while not job.done and time.monotonic() < deadline:
            time.sleep(0.01)
        self.assertTrue(job.done)
        self.assertEqual(job.state, 'pushed')
        self.assertEqual(seen['host'], '1.2.3.4')
        names = [name for name, _ in events]
        self.assertIn('steam_join_accepted', names)
        self.assertIn('steam_join_done', names)
        self.assertNotIn('s3cret', repr(events))

    def test_runner_exception_becomes_failed(self):
        def runner(job, lobby, request):
            raise RuntimeError('boom')

        job = route_join(None, {'host': 'h', 'port': 1, 'password': ''}, runner=runner)
        deadline = time.monotonic() + 2
        while not job.done and time.monotonic() < deadline:
            time.sleep(0.01)
        self.assertEqual(job.state, 'failed')


if __name__ == '__main__':
    unittest.main()
