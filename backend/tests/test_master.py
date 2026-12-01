import socket
import time
import unittest
from local_auth.master import (OOB, MasterServer, ServerList, TokenBuckets, build_getservers_responses,
                               parse_getservers, parse_info, parse_request, SERVERS_PER_PACKET)

SERVER = ('203.0.113.5', 28960)
INFO = {'protocol': '6', 'hostname': 'test', 'mapname': 'mp_crash', 'clients': '3', 'sv_maxclients': '18'}


class Clock:
    def __init__(self):
        self.now = 0.0

    def __call__(self):
        return self.now


def tokens():
    count = iter(range(1, 1_000_000))
    return lambda: 'c%d' % next(count)


def verify(servers, address=SERVER, info=INFO, game='COD-4'):
    challenge = servers.heartbeat(address, game)
    return servers.answer(address, dict(info, challenge=challenge))


def info_response(challenge, **fields):
    info = dict(INFO, challenge=challenge, **fields)
    return OOB + b'infoResponse\n' + ''.join('\\%s\\%s' % kv for kv in info.items()).encode('latin-1')


class ServerListTests(unittest.TestCase):
    def test_heartbeat_alone_lists_nothing(self):
        servers = ServerList(token=tokens())
        self.assertEqual(servers.heartbeat(SERVER, 'COD-4'), 'c1')
        self.assertEqual(servers.live(), [])

    def test_matching_answer_lists_and_keeps_info(self):
        servers = ServerList(token=tokens())
        self.assertEqual(verify(servers), 'added')
        self.assertEqual(servers.live(), [SERVER])
        (address, info), = servers.snapshot()
        self.assertEqual(info['mapname'], 'mp_crash')
        self.assertNotIn('challenge', info)
        self.assertEqual(verify(servers), 'refreshed')

    def test_wrong_late_or_unasked_answers_are_ignored(self):
        clock = Clock()
        servers = ServerList(token=tokens(), clock=clock, challenge_ttl=10)
        self.assertEqual(servers.answer(SERVER, dict(INFO, challenge='c1')), 'unexpected')
        servers.heartbeat(SERVER, 'COD-4')
        self.assertEqual(servers.answer(SERVER, dict(INFO, challenge='guess')), 'bad_challenge')
        self.assertEqual(servers.answer(('203.0.113.6', 28960), dict(INFO, challenge='c1')), 'unexpected')
        clock.now = 11
        self.assertEqual(servers.answer(SERVER, dict(INFO, challenge='c1')), 'late')
        self.assertEqual(servers.live(), [])

    def test_answer_needs_a_protocol(self):
        servers = ServerList(token=tokens())
        info = {k: v for k, v in INFO.items() if k != 'protocol'}
        self.assertEqual(verify(servers, info=info), 'no_protocol')
        self.assertEqual(servers.live(), [])

    def test_one_challenge_at_a_time(self):
        servers = ServerList(token=tokens())
        self.assertEqual(servers.heartbeat(SERVER, 'COD-4'), 'c1')
        self.assertIsNone(servers.heartbeat(SERVER, 'COD-4'))

    def test_servers_expire_after_ttl(self):
        clock = Clock()
        servers = ServerList(ttl=200, clock=clock, token=tokens())
        verify(servers)
        clock.now = 150
        verify(servers, address=('203.0.113.5', 28975))
        clock.now = 201
        self.assertEqual(servers.live(), [('203.0.113.5', 28975)])

    def test_flatline_removes_only_a_server_that_stops_answering(self):
        clock = Clock()
        servers = ServerList(clock=clock, challenge_ttl=10, token=tokens())
        verify(servers)
        clock.now = 20
        challenge = servers.heartbeat(SERVER, 'flatline')       # forged: the server is still up
        servers.answer(SERVER, dict(INFO, challenge=challenge))
        clock.now = 40
        self.assertEqual(servers.live(), [SERVER])
        servers.heartbeat(SERVER, 'flatline')                   # real: no answer
        clock.now = 51
        self.assertEqual(servers.expire(), [SERVER])
        self.assertEqual(servers.live(), [])

    def test_flatline_for_an_unknown_server_sends_nothing(self):
        servers = ServerList(token=tokens())
        self.assertIsNone(servers.heartbeat(SERVER, 'flatline'))

    def test_per_ip_and_pending_caps(self):
        servers = ServerList(token=tokens(), max_per_ip=2, max_pending=3)
        self.assertIsNotNone(servers.heartbeat(('203.0.113.5', 1), 'x'))
        self.assertIsNotNone(servers.heartbeat(('203.0.113.5', 2), 'x'))
        self.assertIsNone(servers.heartbeat(('203.0.113.5', 3), 'x'))
        self.assertIsNotNone(servers.heartbeat(('203.0.113.6', 1), 'x'))
        self.assertIsNone(servers.heartbeat(('203.0.113.7', 1), 'x'))

    def test_expired_challenges_free_their_slots(self):
        clock = Clock()
        servers = ServerList(clock=clock, challenge_ttl=10, token=tokens(), max_per_ip=1)
        servers.heartbeat(('203.0.113.5', 1), 'x')
        self.assertIsNone(servers.heartbeat(('203.0.113.5', 2), 'x'))
        clock.now = 11
        servers.expire()
        self.assertIsNotNone(servers.heartbeat(('203.0.113.5', 2), 'x'))

    def test_select_filters_like_quake3(self):
        servers = ServerList(token=tokens())
        verify(servers, address=('203.0.113.1', 1), info=dict(INFO, clients='0'))
        verify(servers, address=('203.0.113.2', 1), info=dict(INFO, clients='18'))
        verify(servers, address=('203.0.113.3', 1))
        verify(servers, address=('203.0.113.4', 1), info=dict(INFO, protocol='7'))
        verify(servers, address=('203.0.113.5', 1), info=dict(INFO, gamename='R1Mod'))
        everything = servers.select(full=True, empty=True)
        self.assertEqual(len(everything), 5)
        self.assertEqual([a[0] for a in servers.select(protocol='6')],
                         ['203.0.113.3', '203.0.113.5'])
        self.assertEqual([a[0] for a in servers.select(protocol='6', full=True, empty=True)],
                         ['203.0.113.1', '203.0.113.2', '203.0.113.3', '203.0.113.5'])
        self.assertEqual([a[0] for a in servers.select(gamename='r1mod')], ['203.0.113.5'])


class TokenBucketTests(unittest.TestCase):
    def test_burst_then_refill(self):
        clock = Clock()
        buckets = TokenBuckets(rate=1, burst=2, clock=clock)
        self.assertTrue(buckets.allow('a'))
        self.assertTrue(buckets.allow('a'))
        self.assertFalse(buckets.allow('a'))
        self.assertTrue(buckets.allow('b'))
        clock.now = 1
        self.assertTrue(buckets.allow('a'))
        self.assertFalse(buckets.allow('a'))

    def test_full_buckets_are_forgotten(self):
        clock = Clock()
        buckets = TokenBuckets(rate=1, burst=2, clock=clock, max_keys=2)
        buckets.allow('a')
        buckets.allow('b')
        self.assertFalse(buckets.allow('c'))
        clock.now = 3
        self.assertTrue(buckets.allow('c'))
        self.assertEqual(len(buckets), 1)


class ProtocolTests(unittest.TestCase):
    def test_parse_request(self):
        self.assertEqual(parse_request(b'\xff\xff\xff\xffheartbeat COD-4\n'), ('heartbeat', ['COD-4']))
        self.assertEqual(parse_request(b'\xff\xff\xff\xffgetservers 6 full empty'),
                         ('getservers', ['6', 'full', 'empty']))
        self.assertIsNone(parse_request(b'heartbeat COD-4'))
        self.assertIsNone(parse_request(b'\xff\xff\xff\xff\n'))

    def test_parse_getservers(self):
        self.assertEqual(parse_getservers(['6', 'full', 'empty']), (None, '6', True, True))
        self.assertEqual(parse_getservers(['R1Mod', '6']), ('R1Mod', '6', False, False))
        self.assertEqual(parse_getservers([]), (None, None, False, False))

    def test_parse_info(self):
        self.assertEqual(parse_info('\\Challenge\\x\\protocol\\6'), {'challenge': 'x', 'protocol': '6'})
        self.assertIsNone(parse_info('\\odd\\count\\keys'))

    def test_empty_list_is_one_packet_with_eot(self):
        self.assertEqual(build_getservers_responses([]),
                         [b'\xff\xff\xff\xffgetserversResponse\n\\EOT\x00\x00\x00'])

    def test_entries_are_ip_and_big_endian_port(self):
        packet, = build_getservers_responses([('127.0.0.1', 28960)])
        self.assertEqual(packet, b'\xff\xff\xff\xffgetserversResponse\n\\\x7f\x00\x00\x01\x71\x20\\EOT\x00\x00\x00')

    def test_long_lists_are_split_and_only_the_last_has_eot(self):
        servers = [('10.0.%d.%d' % (i // 256, i % 256), 28960) for i in range(SERVERS_PER_PACKET + 1)]
        packets = build_getservers_responses(servers)
        self.assertEqual(len(packets), 2)
        self.assertFalse(packets[0].endswith(b'EOT\x00\x00\x00'))
        self.assertTrue(packets[1].endswith(b'\\EOT\x00\x00\x00'))


class HandleTests(unittest.TestCase):
    """MasterServer.handle without running its thread."""

    def setUp(self):
        self.clock = Clock()
        self.master = MasterServer(port=0, clock=self.clock, servers=ServerList(token=tokens()))

    def tearDown(self):
        self.master.stop()

    def test_heartbeat_is_answered_with_a_challenge(self):
        self.assertEqual(self.master.handle(OOB + b'heartbeat COD-4\n', SERVER), [OOB + b'getinfo c1'])
        self.assertEqual(self.master.handle(info_response('c1'), SERVER), [])
        self.assertEqual(self.master.servers.live(), [SERVER])

    def test_heartbeats_are_rate_limited_per_ip(self):
        replies = [self.master.handle(OOB + b'heartbeat x\n', ('203.0.113.5', port)) for port in range(40)]
        self.assertEqual(sum(1 for r in replies if r), 20)
        self.assertEqual(self.master.dropped['heartbeat_rate'], 20)

    def test_getservers_is_rate_limited_per_ip(self):
        replies = [self.master.handle(OOB + b'getservers 6 full empty', ('198.51.100.1', 5000)) for _ in range(10)]
        self.assertEqual(sum(1 for r in replies if r), 6)
        self.assertTrue(self.master.handle(OOB + b'getservers 6 full empty', ('198.51.100.2', 5000)))

    def test_oversize_and_junk_are_dropped(self):
        self.assertEqual(self.master.handle(OOB + b'getservers ' + b'6 ' * 100, SERVER), [])
        self.assertEqual(self.master.handle(OOB + b'infoResponse\n' + b'x' * 1500, SERVER), [])
        self.assertEqual(self.master.handle(b'hello', SERVER), [])
        self.assertEqual(self.master.dropped, {'oversize': 2, 'malformed': 1})


class MasterServerTests(unittest.TestCase):
    def test_heartbeat_challenge_then_getservers_over_udp(self):
        master = MasterServer(port=0)
        master.start()
        game = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        browser = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            game.bind(('127.0.0.1', 0))
            game.settimeout(2)
            browser.settimeout(2)
            game.sendto(OOB + b'heartbeat COD-4\n', master.bind_address)
            request = game.recv(2048)
            self.assertTrue(request.startswith(OOB + b'getinfo '))
            game.sendto(info_response(request.split()[1].decode()), master.bind_address)
            for _ in range(100):
                if master.servers.live():
                    break
                time.sleep(0.02)
            browser.sendto(OOB + b'getservers 6 full empty', master.bind_address)
            reply = browser.recv(2048)
            port = game.getsockname()[1]
            self.assertIn(b'\\\x7f\x00\x00\x01' + port.to_bytes(2, 'big'), reply)
            self.assertTrue(reply.endswith(b'\\EOT\x00\x00\x00'))
        finally:
            game.close()
            browser.close()
            master.stop()


if __name__ == '__main__':
    unittest.main()


class ReachabilityProbeTests(unittest.TestCase):
    """A listed server gets getinfo r1probe-<token> from the master's second socket; getreach reports the result."""

    def setUp(self):
        self.clock = Clock()
        self.master = MasterServer(port=0, clock=self.clock, servers=ServerList(token=tokens(), clock=self.clock))
        self.addCleanup(self.master.stop)
        self.game = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.game.bind(('127.0.0.1', 0))
        self.game.settimeout(2)
        self.addCleanup(self.game.close)
        self.address = self.game.getsockname()

    def list_server(self):
        challenge = self.master.handle(OOB + b'heartbeat COD-4', self.address)[0].split()[-1].decode()
        self.assertEqual(self.master.handle(info_response(challenge), self.address), [])
        # the probe arrived on the game server's socket from another port than the master's
        data, source = self.game.recvfrom(2048)
        self.assertTrue(data.startswith(OOB + b'getinfo r1probe-'))
        self.assertNotEqual(source[1], self.master.bind_address[1])
        return data.split()[-1].decode(), source

    def getreach(self, port=None):
        reply = self.master.handle(OOB + b'getreach %d' % (port or self.address[1]), ('127.0.0.1', 50000))
        return reply[0].decode('latin-1').split()

    def test_answered_probe_is_reachable(self):
        token, source = self.list_server()
        self.assertEqual(self.getreach()[-1], 'probing')
        self.game.sendto(info_response(token), source)
        for _ in range(50):
            self.master._poll_probe_socket()
            if self.master.reach_state(self.address) == 'reachable':
                break
            time.sleep(0.02)
        words = self.getreach()
        self.assertEqual(words[0], OOB.decode('latin-1') + 'reachResponse')
        self.assertEqual(words[1:], ['127.0.0.1:%d' % self.address[1], 'reachable'])

    def test_silent_server_is_unreachable_after_the_ttl(self):
        self.list_server()
        self.clock.now += 6
        self.assertEqual(self.getreach()[-1], 'unreachable')

    def test_wrong_token_does_not_count(self):
        token, source = self.list_server()
        self.game.sendto(info_response('r1probe-0000'), source)
        time.sleep(0.05)
        self.master._poll_probe_socket()
        self.clock.now += 6
        self.assertEqual(self.getreach()[-1], 'unreachable')

    def test_unlisted_server_is_unknown_and_bad_requests_drop(self):
        self.assertEqual(self.getreach(28999)[-1], 'unknown')
        self.assertEqual(self.master.handle(OOB + b'getreach x', ('127.0.0.1', 1)), [])
        self.assertEqual(self.master.handle(OOB + b'getreach 70000', ('127.0.0.1', 1)), [])

    def test_removed_server_forgets_its_probe(self):
        self.list_server()
        self.clock.now += 1000
        self.master.housekeeping()
        self.assertEqual(self.master.reach_state(self.address), 'unknown')
