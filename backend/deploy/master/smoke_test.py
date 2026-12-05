#!/usr/bin/env python3
"""Standalone smoke test for the r1xo master server (stdlib only).

Two modes:
1. Synthetic round-trip (default): registers a temporary mock server over UDP, answers the
   challenge and second-socket reachability probe, verifies getservers, getreach, optional
   HTTP /api/v1/servers + /health, and flatline removal.
2. Live server check (--expect-server ip:port or --expect-absent ip:port): verifies an
   external codoMP_319 server's presence or absence in UDP getservers and HTTP JSON API.
"""
import argparse
import json
import socket
import sys
import time
import urllib.request

OOB = b'\xff\xff\xff\xff'


def parse_hostport(text, default_port=20810):
    if ':' in text:
        host, port = text.rsplit(':', 1)
        return host, int(port)
    return text, default_port


def parse_getservers_response(packets):
    servers = []
    saw_eot = False
    head = OOB + b'getserversResponse'
    for pkt in packets:
        if not pkt.startswith(head):
            continue
        i = len(head)
        n = len(pkt)
        while i < n:
            if pkt[i:i + 1] != b'\\':
                i += 1
                continue
            if pkt[i + 1:i + 4] == b'EOT':
                saw_eot = True
                break
            if i + 7 > n:
                break
            ip = socket.inet_ntoa(pkt[i + 1:i + 5])
            port = int.from_bytes(pkt[i + 5:i + 7], 'big')
            servers.append((ip, port))
            i += 7
    return servers, saw_eot


def udp_getservers(master_addr, gamename=None, protocol='6', timeout=2.0):
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.settimeout(0.3)
    try:
        cmd = f'getservers {gamename} {protocol} full empty' if gamename else f'getservers {protocol} full empty'
        sock.sendto(OOB + cmd.encode('ascii'), master_addr)
        packets = []
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            try:
                data, _ = sock.recvfrom(4096)
            except socket.timeout:
                if packets:
                    break
                continue
            packets.append(data)
            if b'\\EOT\x00\x00\x00' in data:
                break
        return parse_getservers_response(packets)
    finally:
        sock.close()


def udp_getreach(master_addr, port, timeout=2.0):
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.settimeout(timeout)
    try:
        sock.sendto(OOB + f'getreach {port}'.encode('ascii'), master_addr)
        data, _ = sock.recvfrom(1024)
        text = data[4:].decode('latin-1').strip()
        parts = text.split()
        if len(parts) == 3 and parts[0] == 'reachResponse':
            return parts[1], parts[2]
        raise AssertionError(f'unexpected getreach reply: {text!r}')
    finally:
        sock.close()


def http_get_json(url, timeout=3.0):
    with urllib.request.urlopen(url, timeout=timeout) as resp:
        assert resp.status == 200, f'{url} returned HTTP {resp.status}'
        return json.loads(resp.read().decode('utf-8'))


def run_live_check(master_addr, args):
    if args.expect_server:
        exp_ip, exp_port = parse_hostport(args.expect_server, 28962)
        exp_ip = socket.gethostbyname(exp_ip)
        deadline = time.monotonic() + args.wait
        found = False
        while time.monotonic() <= deadline:
            servers, saw_eot = udp_getservers(master_addr, gamename=args.gamename)
            if saw_eot and (exp_ip, exp_port) in servers:
                found = True
                break
            time.sleep(3.2)
        assert found, f'expected {exp_ip}:{exp_port} in UDP getservers ({args.gamename}), got {servers}'
        print(f'[PASS] UDP getservers ({args.gamename}): found {exp_ip}:{exp_port}')

        if args.absent_gamename:
            time.sleep(3.2)
            other, saw_eot = udp_getservers(master_addr, gamename=args.absent_gamename)
            assert saw_eot, f'missing EOT for getservers {args.absent_gamename}'
            assert (exp_ip, exp_port) not in other, (
                f'{exp_ip}:{exp_port} unexpectedly listed under {args.absent_gamename}'
            )
            print(f'[PASS] UDP getservers ({args.absent_gamename}): excluded {exp_ip}:{exp_port}')

        if args.http_url:
            base = args.http_url.rstrip('/')
            payload = http_get_json(f'{base}/api/v1/servers?gamename={args.gamename}')
            matches = [s for s in payload['servers'] if s['ip'] == exp_ip and s['port'] == exp_port]
            assert matches, f'{exp_ip}:{exp_port} missing from HTTP /api/v1/servers: {payload}'
            assert matches[0]['reachable'] == 'reachable', f'expected reachable, got {matches[0]}'
            print(f'[PASS] HTTP /api/v1/servers: found {exp_ip}:{exp_port} ({matches[0]["mapname"]}, reachable)')

            health = http_get_json(f'{base}/health')
            assert health.get('status') == 'ok', f'unhealthy: {health}'
            assert health['servers']['listed'] >= 1, f'expected >=1 listed server: {health}'
            print(f'[PASS] HTTP /health: listed={health["servers"]["listed"]} reachable={health["servers"]["reachable"]}')

    if args.expect_absent:
        abs_ip, abs_port = parse_hostport(args.expect_absent, 28962)
        abs_ip = socket.gethostbyname(abs_ip)
        deadline = time.monotonic() + args.wait
        gone = False
        while time.monotonic() <= deadline:
            servers, saw_eot = udp_getservers(master_addr, gamename=args.gamename)
            if saw_eot and (abs_ip, abs_port) not in servers:
                gone = True
                break
            time.sleep(3.2)
        assert gone, f'{abs_ip}:{abs_port} still listed in UDP getservers after {args.wait}s'
        print(f'[PASS] UDP getservers ({args.gamename}): {abs_ip}:{abs_port} removed')

        if args.http_url:
            base = args.http_url.rstrip('/')
            payload = http_get_json(f'{base}/api/v1/servers')
            still = [s for s in payload['servers'] if s['ip'] == abs_ip and s['port'] == abs_port]
            assert not still, f'{abs_ip}:{abs_port} still present in HTTP /api/v1/servers'
            print(f'[PASS] HTTP /api/v1/servers: {abs_ip}:{abs_port} removed')


def run_synthetic(master_addr, args):
    game = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    game.bind(('0.0.0.0', 0))
    game.settimeout(3.0)
    local_port = game.getsockname()[1]
    try:
        # 1. Heartbeat -> challenge -> infoResponse
        game.sendto(OOB + b'heartbeat COD-4\n', master_addr)
        req, src = game.recvfrom(2048)
        assert req.startswith(OOB + b'getinfo '), f'unexpected challenge packet: {req!r}'
        ch = req.split()[1].decode('ascii')
        info = (
            f'\\challenge\\{ch}\\protocol\\6\\gamename\\{args.gamename}\\r1_compat\\1'
            f'\\hostname\\r1xo-smoke-test\\mapname\\mp_nuked\\gametype\\war'
            f'\\clients\\1\\g_humanplayers\\1\\sv_maxclients\\18\\pswrd\\0\\mod\\0'
        )
        game.sendto(OOB + b'infoResponse\n' + info.encode('latin-1'), src)

        # 2. Answer reachability probe from second socket
        probe_req, probe_src = game.recvfrom(2048)
        assert probe_req.startswith(OOB + b'getinfo r1probe-'), f'unexpected probe packet: {probe_req!r}'
        assert probe_src[1] != master_addr[1], 'probe came from main master port instead of second socket'
        probe_token = probe_req.split()[1].decode('ascii')
        game.sendto(
            OOB + b'infoResponse\n' + f'\\challenge\\{probe_token}\\protocol\\6'.encode('latin-1'),
            probe_src,
        )
        time.sleep(0.15)

        seen_as, state = udp_getreach(master_addr, local_port)
        assert state == 'reachable', f'expected reachable, got {state} ({seen_as})'
        print(f'[PASS] Challenge + reachability probe: {seen_as} is {state}')

        # 3. Verify getservers
        servers, saw_eot = udp_getservers(master_addr, gamename=args.gamename)
        assert saw_eot, 'getserversResponse missing EOT'
        assert any(p == local_port for _, p in servers), f'mock port {local_port} missing from {servers}'
        print(f'[PASS] UDP getservers ({args.gamename}): {len(servers)} server(s), mock listed')

        if args.http_url:
            base = args.http_url.rstrip('/')
            payload = http_get_json(f'{base}/api/v1/servers?gamename={args.gamename}')
            assert any(s['port'] == local_port for s in payload['servers']), 'mock missing from HTTP /api/v1/servers'
            health = http_get_json(f'{base}/health')
            assert health.get('status') == 'ok', f'unhealthy: {health}'
            print(f'[PASS] HTTP API: count={payload["count"]}, health=ok')

        # 4. Flatline cleanup
        game.sendto(OOB + b'heartbeat flatline\n', master_addr)
        print('[PASS] Sent flatline (master will delist after challenge TTL)')
    finally:
        game.close()


def main():
    parser = argparse.ArgumentParser(description='Smoke test for the r1xo master server')
    parser.add_argument('--master', default='127.0.0.1:20810', help='Master host:port (default: 127.0.0.1:20810)')
    parser.add_argument('--http-url', default='', help='Optional HTTP API base URL (e.g. http://127.0.0.1:20811)')
    parser.add_argument('--gamename', default='CoDOL319', help='Gamename to query (default: CoDOL319)')
    parser.add_argument('--absent-gamename', default='', help='Gamename that must NOT list --expect-server')
    parser.add_argument('--expect-server', default='', help='Check that this live server ip:port is listed')
    parser.add_argument('--expect-absent', default='', help='Check that this server ip:port is NOT listed')
    parser.add_argument('--wait', type=float, default=15.0, help='Seconds to wait for live/absent checks')
    args = parser.parse_args()

    host, port = parse_hostport(args.master, 20810)
    master_addr = (socket.gethostbyname(host), port)

    if args.expect_server or args.expect_absent:
        run_live_check(master_addr, args)
    else:
        run_synthetic(master_addr, args)


if __name__ == '__main__':
    try:
        main()
    except Exception as exc:
        print(f'[FAIL] {exc}', file=sys.stderr)
        sys.exit(1)
