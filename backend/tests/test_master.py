import json
import os
import socket
import tempfile
import time
import unittest
import urllib.error
import urllib.request
from local_auth.master import (OOB, AccessPolicy, AddressList, DenyList, MasterServer,
                               ServerList, TokenBuckets, build_getservers_responses,
                               parse_address_rule, parse_getservers, parse_info,
                               parse_request, MAX_INFO_VALUE_LEN, SERVERS_PER_PACKET)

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
        self.assertEqual(sum(1 for r in replies if r), 3)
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


class HardeningTests(unittest.TestCase):
    def test_allow_gamename_and_require_compat(self):
        clock = Clock()
        master = MasterServer(
            port=0, clock=clock,
            allow_gamenames=['CoDOL319', 'CoDOLQA'],
            require_compat=True,
        )
        self.addCleanup(master.stop)

        # Missing gamename -> rejected
        ch = master.handle(OOB + b'heartbeat COD-4', ('203.0.113.10', 28962))[0].split()[-1].decode()
        self.assertEqual(master.handle(info_response(ch, r1_compat='1'), ('203.0.113.10', 28962)), [])
        self.assertEqual(master.dropped.get('info_disallowed_gamename'), 1)

        # Disallowed gamename -> rejected
        ch = master.handle(OOB + b'heartbeat COD-4', ('203.0.113.11', 28962))[0].split()[-1].decode()
        self.assertEqual(master.handle(info_response(ch, gamename='IW4', r1_compat='1'), ('203.0.113.11', 28962)), [])
        self.assertEqual(master.dropped.get('info_disallowed_gamename'), 2)

        # Allowed gamename, missing r1_compat -> rejected
        ch = master.handle(OOB + b'heartbeat COD-4', ('203.0.113.12', 28962))[0].split()[-1].decode()
        self.assertEqual(master.handle(info_response(ch, gamename='CoDOL319'), ('203.0.113.12', 28962)), [])
        self.assertEqual(master.dropped.get('info_no_compat'), 1)

        # Allowed gamename + numeric r1_compat -> accepted (case-insensitive)
        ch = master.handle(OOB + b'heartbeat COD-4', ('203.0.113.13', 28962))[0].split()[-1].decode()
        self.assertEqual(
            master.handle(info_response(ch, gamename='codol319', r1_compat='1'), ('203.0.113.13', 28962)),
            [],
        )
        self.assertEqual(master.servers.live(), [('203.0.113.13', 28962)])

    def test_require_reachable_filters_getservers_but_getreach_still_reports(self):
        clock = Clock()
        master = MasterServer(port=0, clock=clock, require_reachable=True)
        self.addCleanup(master.stop)
        game = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        game.bind(('127.0.0.1', 0))
        game.settimeout(2)
        self.addCleanup(game.close)
        addr = game.getsockname()

        ch = master.handle(OOB + b'heartbeat COD-4', addr)[0].split()[-1].decode()
        master.handle(info_response(ch, gamename='CoDOL319', r1_compat='1'), addr)
        probe_pkt, probe_src = game.recvfrom(2048)
        probe_token = probe_pkt.split()[-1].decode()

        # While probing, not yet returned in getservers
        reply = master.handle(OOB + b'getservers CoDOL319 6 full empty', ('198.51.100.1', 5000))[0]
        self.assertEqual(reply, OOB + b'getserversResponse\n\\EOT\x00\x00\x00')
        # Host still sees 'probing' via getreach
        reach = master.handle(OOB + b'getreach %d' % addr[1], ('127.0.0.1', 50001))[0].decode('latin-1')
        self.assertTrue(reach.endswith(' probing'))

        # After answering probe, getservers returns it
        game.sendto(info_response(probe_token), probe_src)
        for _ in range(50):
            master._poll_probe_socket()
            if master.reach_state(addr) == 'reachable':
                break
            time.sleep(0.01)
        reply = master.handle(OOB + b'getservers CoDOL319 6 full empty', ('198.51.100.2', 5000))[0]
        self.assertIn(b'\\\x7f\x00\x00\x01' + addr[1].to_bytes(2, 'big'), reply)

    def test_denylist_blocks_ips_cidrs_and_reloads(self):
        clock = Clock()
        with tempfile.TemporaryDirectory() as tmp:
            deny_path = os.path.join(tmp, 'deny.txt')
            with open(deny_path, 'w', encoding='utf-8') as f:
                f.write('# comment\n203.0.113.5\n198.51.100.0/24\nnot-an-ip\n')
            master = MasterServer(port=0, clock=clock, deny_file=deny_path)
            self.addCleanup(master.stop)

            self.assertEqual(master.handle(OOB + b'heartbeat COD-4', ('203.0.113.5', 28962)), [])
            self.assertEqual(master.handle(OOB + b'getservers 6 full empty', ('198.51.100.42', 5000)), [])
            self.assertEqual(master.handle(OOB + b'getreach 28962', ('198.51.100.99', 5000)), [])
            self.assertEqual(master.dropped.get('denied'), 3)

            # Allowed IP works
            self.assertTrue(master.handle(OOB + b'heartbeat COD-4', ('192.0.2.10', 28962)))

            # Modify file + advance clock past DENY_RELOAD_INTERVAL -> auto reload
            with open(deny_path, 'w', encoding='utf-8') as f:
                f.write('192.0.2.0/24\n')
            # Ensure mtime changes even on coarse filesystems
            st = os.stat(deny_path)
            os.utime(deny_path, ns=(st.st_atime_ns, st.st_mtime_ns + 1_000_000_000))
            clock.now += 10.0

            self.assertEqual(master.handle(OOB + b'heartbeat COD-4', ('192.0.2.10', 28962)), [])
            self.assertTrue(master.handle(OOB + b'heartbeat COD-4', ('203.0.113.5', 28962)))

    def test_parse_info_sanitizes_control_chars_and_clamps_length(self):
        long_name = 'A' * (MAX_INFO_VALUE_LEN + 50)
        info = parse_info('\\hostname\\bad\x00\x07\x1fname\x7f\\long\\' + long_name + '\\protocol\\6')
        self.assertEqual(info['hostname'], 'badname')
        self.assertEqual(len(info['long']), MAX_INFO_VALUE_LEN)
        self.assertEqual(info['protocol'], '6')

    def test_fixed_probe_port(self):
        # Find a free UDP port first
        probe_check = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        probe_check.bind(('127.0.0.1', 0))
        free_port = probe_check.getsockname()[1]
        probe_check.close()
        master = MasterServer(port=0, probe_port=free_port)
        self.addCleanup(master.stop)
        self.assertEqual(master.probe_address[1], free_port)


class MasterHTTPTests(unittest.TestCase):
    def test_http_servers_and_health_endpoints(self):
        master = MasterServer(
            port=0,
            allow_gamenames=['CoDOL319'],
            require_compat=True,
            require_reachable=True,
            http_bind='127.0.0.1',
            http_port=0,
        )
        master.start()
        self.addCleanup(master.stop)

        game = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        game.bind(('127.0.0.1', 0))
        game.settimeout(2)
        self.addCleanup(game.close)
        port = game.getsockname()[1]

        # Complete challenge + reachability probe over real UDP
        game.sendto(OOB + b'heartbeat COD-4\n', master.bind_address)
        req, src = game.recvfrom(2048)
        ch = req.split()[1].decode()
        game.sendto(
            info_response(ch, gamename='CoDOL319', r1_compat='1', r1_wfirst='1224', r1_ncs='deadbeef',
                          g_humanplayers='2', pswrd='1', mod='0'),
            src,
        )
        probe_req, probe_src = game.recvfrom(2048)
        self.assertTrue(probe_req.startswith(OOB + b'getinfo r1probe-'))
        game.sendto(info_response(probe_req.split()[1].decode()), probe_src)

        base = f'http://127.0.0.1:{master.http_address[1]}'
        # Wait briefly for probe_answer to be processed
        data = None
        for _ in range(50):
            with urllib.request.urlopen(base + '/api/v1/servers', timeout=2) as resp:
                data = json.loads(resp.read().decode('utf-8'))
            if data['count'] == 1:
                break
            time.sleep(0.02)
        self.assertEqual(data['count'], 1)
        sv = data['servers'][0]
        self.assertEqual(sv['port'], port)
        self.assertEqual(sv['gamename'], 'CoDOL319')
        self.assertEqual(sv['r1_compat'], 1)
        self.assertEqual(sv['r1_wfirst'], 1224)
        self.assertEqual(sv['r1_ncs'], 'deadbeef')
        self.assertEqual(sv['humans'], 2)
        self.assertTrue(sv['pswrd'])
        self.assertEqual(sv['reachable'], 'reachable')

        # ?gamename= filter
        with urllib.request.urlopen(base + '/api/v1/servers?gamename=CoDOLQA', timeout=2) as resp:
            filtered = json.loads(resp.read().decode('utf-8'))
        self.assertEqual(filtered['count'], 0)

        # /health
        with urllib.request.urlopen(base + '/health', timeout=2) as resp:
            health = json.loads(resp.read().decode('utf-8'))
        self.assertEqual(health['status'], 'ok')
        self.assertEqual(health['servers']['listed'], 1)
        self.assertEqual(health['servers']['reachable'], 1)

        # 404 on unknown route
        with self.assertRaises(urllib.error.HTTPError) as ctx:
            urllib.request.urlopen(base + '/nope', timeout=2)
        self.assertEqual(ctx.exception.code, 404)
        ctx.exception.close()

    def test_select_treats_bot_only_server_as_empty_when_empty_false(self):
        servers = ServerList(token=tokens())
        bot_only = ('198.51.100.10', 28960)
        with_human = ('198.51.100.11', 28960)
        c1 = servers.heartbeat(bot_only, 'COD-4')
        servers.answer(bot_only, {'protocol': '6', 'gamename': 'CoDOL319', 'challenge': c1,
                                  'clients': '10', 'g_humanplayers': '0', 'sv_maxclients': '18'})
        c2 = servers.heartbeat(with_human, 'COD-4')
        servers.answer(with_human, {'protocol': '6', 'gamename': 'CoDOL319', 'challenge': c2,
                                    'clients': '10', 'g_humanplayers': '1', 'sv_maxclients': '18'})
        self.assertEqual(servers.select(protocol='6', empty=False), [with_human])
        self.assertEqual(sorted(servers.select(protocol='6', empty=True)), sorted([bot_only, with_human]))


class AccessPublishControlTests(unittest.TestCase):
    def test_parse_address_rule_variants(self):
        net, port = parse_address_rule('203.0.113.5')
        self.assertEqual((str(net), port), ('203.0.113.5/32', None))
        net, port = parse_address_rule('203.0.113.0/24')
        self.assertEqual((str(net), port), ('203.0.113.0/24', None))
        net, port = parse_address_rule('203.0.113.5:28962')
        self.assertEqual((str(net), port), ('203.0.113.5/32', 28962))
        net, port = parse_address_rule('203.0.113.0/24:28962')
        self.assertEqual((str(net), port), ('203.0.113.0/24', 28962))
        for bad in ('', 'not-an-ip', '203.0.113.5:0', '203.0.113.5:70000', '203.0.113.5:abc'):
            with self.assertRaises(ValueError):
                parse_address_rule(bad)

    def test_access_policy_whitelist_and_blacklist_precedence(self):
        wl = AccessPolicy(
            'publish',
            mode='whitelist',
            include_entries=['198.51.100.0/24', '203.0.113.5:28962'],
            exclude_entries=['198.51.100.99', '198.51.100.10:28965'],
        )
        self.assertTrue(wl.is_allowed(('198.51.100.10', 28962)))
        self.assertFalse(wl.is_allowed(('198.51.100.10', 28965)))
        self.assertFalse(wl.is_allowed(('198.51.100.99', 28962)))
        self.assertTrue(wl.is_allowed(('203.0.113.5', 28962)))
        self.assertFalse(wl.is_allowed(('203.0.113.5', 28963)))
        self.assertFalse(wl.is_allowed(('192.0.2.1', 28962)))

        # Empty whitelist fails closed
        empty_wl = AccessPolicy('publish', mode='whitelist')
        self.assertFalse(empty_wl.is_allowed(('203.0.113.5', 28962)))

        # Blacklist mode: default allow, exclude denies, include exempts
        bl = AccessPolicy(
            'access',
            mode='blacklist',
            include_entries=['198.51.100.5'],
            exclude_entries=['198.51.100.0/24'],
        )
        self.assertTrue(bl.is_allowed(('192.0.2.1', 5000)))
        self.assertFalse(bl.is_allowed(('198.51.100.42', 5000)))
        self.assertTrue(bl.is_allowed(('198.51.100.5', 5000)))

        with self.assertRaises(ValueError):
            AccessPolicy('access', mode='invalid')

    def test_publish_whitelist_blocks_unapproved_servers_while_access_stays_open(self):
        clock = Clock()
        master = MasterServer(
            port=0,
            clock=clock,
            servers=ServerList(token=tokens(), clock=clock),
            publish_mode='whitelist',
            publish_include=['203.0.113.5:28962', '198.51.100.0/24'],
            publish_exclude=['198.51.100.99'],
        )
        self.addCleanup(master.stop)

        # Unapproved IP and wrong port on approved IP are dropped
        self.assertEqual(master.handle(OOB + b'heartbeat COD-4', ('192.0.2.9', 28962)), [])
        self.assertEqual(master.handle(OOB + b'heartbeat COD-4', ('203.0.113.5', 28963)), [])
        self.assertEqual(master.handle(OOB + b'heartbeat COD-4', ('198.51.100.99', 28962)), [])
        self.assertEqual(master.dropped.get('publish_denied'), 3)

        # Approved ip:port can register
        ch = master.handle(OOB + b'heartbeat COD-4', ('203.0.113.5', 28962))[0].split()[-1].decode()
        self.assertEqual(master.handle(info_response(ch), ('203.0.113.5', 28962)), [])
        self.assertEqual(master.servers.live(), [('203.0.113.5', 28962)])

        # Any browser can still query getservers because access_mode defaults to blacklist
        reply = master.handle(OOB + b'getservers 6 full empty', ('192.0.2.50', 5000))[0]
        self.assertIn(b'\\\xcb\x00\x71\x05' + (28962).to_bytes(2, 'big'), reply)

    def test_access_whitelist_gates_getservers_but_allows_publisher_getreach(self):
        clock = Clock()
        master = MasterServer(
            port=0,
            clock=clock,
            servers=ServerList(token=tokens(), clock=clock),
            access_mode='whitelist',
            access_include=['192.0.2.10'],
            publish_mode='whitelist',
            publish_include=['203.0.113.5:28962'],
        )
        self.addCleanup(master.stop)

        # Publisher registers even though it's not in access_include
        ch = master.handle(OOB + b'heartbeat COD-4', ('203.0.113.5', 28962))[0].split()[-1].decode()
        master.handle(info_response(ch), ('203.0.113.5', 28962))

        # Unlisted browser IP is blocked from getservers
        self.assertEqual(master.handle(OOB + b'getservers 6 full empty', ('192.0.2.99', 5000)), [])
        self.assertEqual(master.dropped.get('access_denied'), 1)

        # Whitelisted browser IP gets the server list
        reply = master.handle(OOB + b'getservers 6 full empty', ('192.0.2.10', 5000))[0]
        self.assertIn(b'\\\xcb\x00\x71\x05' + (28962).to_bytes(2, 'big'), reply)

        # Approved publisher can check getreach for its own allowed port, but not another port
        reach = master.handle(OOB + b'getreach 28962', ('203.0.113.5', 55555))[0].decode('latin-1')
        self.assertTrue(reach.endswith(' probing'))
        self.assertEqual(master.handle(OOB + b'getreach 28963', ('203.0.113.5', 55555)), [])
        self.assertEqual(master.dropped.get('access_denied'), 2)

    def test_publish_list_reload_evicts_and_hides_server_immediately(self):
        clock = Clock()
        with tempfile.TemporaryDirectory() as tmp:
            inc_path = os.path.join(tmp, 'publish-include.txt')
            with open(inc_path, 'w', encoding='utf-8') as f:
                f.write('203.0.113.5:28962\n203.0.113.6:28962\n')
            master = MasterServer(
                port=0,
                clock=clock,
                servers=ServerList(token=tokens(), clock=clock),
                publish_mode='whitelist',
                publish_include_file=inc_path,
            )
            self.addCleanup(master.stop)

            for ip in ('203.0.113.5', '203.0.113.6'):
                ch = master.handle(OOB + b'heartbeat COD-4', (ip, 28962))[0].split()[-1].decode()
                master.handle(info_response(ch), (ip, 28962))
            self.assertEqual(len(master.servers.live()), 2)

            # Remove 203.0.113.6 from the file and advance clock past reload interval
            with open(inc_path, 'w', encoding='utf-8') as f:
                f.write('203.0.113.5:28962\n')
            st = os.stat(inc_path)
            os.utime(inc_path, ns=(st.st_atime_ns, st.st_mtime_ns + 1_000_000_000))
            clock.now += 10.0

            # Immediately hidden from getservers, HTTP payload, and /health
            reply = master.handle(OOB + b'getservers 6 full empty', ('192.0.2.1', 5000))[0]
            self.assertIn(b'\\\xcb\x00\x71\x05' + (28962).to_bytes(2, 'big'), reply)
            self.assertNotIn(b'\\\xcb\x00\x71\x06' + (28962).to_bytes(2, 'big'), reply)
            self.assertEqual([s['ip'] for s in master.http_servers_payload()], ['203.0.113.5'])
            health = master.health_payload()
            self.assertEqual(health['servers']['listed'], 1)
            self.assertEqual(health['policy']['publish'], {'mode': 'whitelist', 'include_count': 1, 'exclude_count': 0})

            # Explicit reload_lists / housekeeping evicts it from internal state
            stats = master.reload_lists()
            self.assertEqual(stats['evicted'], 1)
            self.assertEqual(master.servers.live(), [('203.0.113.5', 28962)])

    def test_global_denylist_overrides_include_lists(self):
        clock = Clock()
        with tempfile.TemporaryDirectory() as tmp:
            deny_path = os.path.join(tmp, 'deny.txt')
            with open(deny_path, 'w', encoding='utf-8') as f:
                f.write('203.0.113.5:28962\n')
            master = MasterServer(
                port=0,
                clock=clock,
                deny_file=deny_path,
                publish_mode='whitelist',
                publish_include=['203.0.113.5'],
            )
            self.addCleanup(master.stop)

            self.assertEqual(master.handle(OOB + b'heartbeat COD-4', ('203.0.113.5', 28962)), [])
            self.assertEqual(master.dropped.get('denied'), 1)
            # Different port on same IP is not denied and is in publish_include
            self.assertTrue(master.handle(OOB + b'heartbeat COD-4', ('203.0.113.5', 28963)))


if __name__ == '__main__':
    unittest.main()
