"""Server list master for the r1-mod server browser (Quake 3 / CoD4 master protocol subset).

Dedicated servers send `heartbeat <game>` out of band to sv_master1 every minute (`heartbeat
flatline` when they shut down). A heartbeat only says "ask me": UDP source addresses can be forged,
so the master answers with `getinfo <challenge>` and lists the server only when an `infoResponse`
with that challenge comes back from the same address (r1-server echoes it, as Quake 3 servers do).
The reply is kept, so the master knows each server's map, players and protocol. A verified server
stays listed for HEARTBEAT_TTL seconds after its last answer. A flatline is checked the same way:
the server is dropped only if it does not answer, so a forged flatline cannot remove a live server.

`getservers [gamename] <protocol> [full] [empty]` is answered with one or more `getserversResponse`
datagrams that list the matching servers as `\\` + 4-byte IPv4 + 2-byte port (network order) and end
with `\\EOT\\0\\0\\0`. The browser then asks each server for its map and players with `getinfo` itself.

Because the master's replies can be larger than the requests and a request's sender can be forged,
every source IP has its own token bucket for heartbeats and for server lists, there are global caps
on top, and a single IP can have only MAX_SERVERS_PER_IP servers listed or waiting for a challenge.

Standard library only, one file, so it can be copied to a host on its own.
Runs inside `local_auth.server` (--master-port, default 20810) or on its own:
`python -m local_auth.master [--port 20810] [--bind 127.0.0.1]`.
"""
import argparse
import json
import secrets
import socket
import threading
import time

OOB = b'\xff\xff\xff\xff'
HEARTBEAT_TTL = 200.0           # three missed one-minute heartbeats
CHALLENGE_TTL = 10.0            # how long a getinfo challenge may take to come back
SERVERS_PER_PACKET = 200        # 7 bytes each, well under one datagram
FLATLINE = 'flatline'

MAX_REQUEST = 128               # heartbeat / getservers are a few dozen bytes
MAX_INFO_RESPONSE = 1400        # r1-server's info string is at most 1024 bytes plus the header
MAX_INFO_KEYS = 64
MAX_SERVERS_PER_IP = 32         # listed + waiting for a challenge, per IPv4 address
MAX_PENDING = 4096              # challenges waiting for an answer, all addresses

# (tokens per second, burst) per source IP, and for everyone together
HEARTBEAT_RATE = (1 / 3, 20)
GETSERVERS_RATE = (1 / 3, 6)
GLOBAL_HEARTBEAT_RATE = (200, 400)
GLOBAL_GETSERVERS_RATE = (200, 400)
HOUSEKEEPING_INTERVAL = 10.0
DROP_REPORT_INTERVAL = 60.0


class TokenBuckets:
    """Token bucket per key (a source IP); a key that has been full for a while is forgotten."""

    def __init__(self, rate, burst, clock=time.monotonic, max_keys=65536):
        self.rate = float(rate)
        self.burst = float(burst)
        self._clock = clock
        self._max_keys = max_keys
        self._buckets = {}

    def allow(self, key=None):
        now = self._clock()
        tokens, last = self._buckets.get(key, (self.burst, now))
        tokens = min(self.burst, tokens + (now - last) * self.rate)
        if tokens < 1.0:
            self._buckets[key] = (tokens, now)
            return False
        if key not in self._buckets and len(self._buckets) >= self._max_keys:
            self.prune()
            if len(self._buckets) >= self._max_keys:
                return False
        self._buckets[key] = (tokens - 1.0, now)
        return True

    def prune(self):
        """Forget keys whose bucket would be full again."""
        now = self._clock()
        refill = self.burst / self.rate if self.rate else float('inf')
        for key in [k for k, (_, last) in self._buckets.items() if now - last > refill]:
            del self._buckets[key]

    def __len__(self):
        return len(self._buckets)


def parse_info(text):
    """Quake info string `\\key\\value\\...` -> dict (keys lower case), or None if malformed."""
    if text.startswith('\\'):
        text = text[1:]
    parts = text.split('\\')
    if len(parts) % 2 or len(parts) // 2 > MAX_INFO_KEYS:
        return None
    return {parts[i].lower(): parts[i + 1] for i in range(0, len(parts), 2)}


class ServerList:
    """Verified servers keyed by (ip, port) plus the challenges sent to unverified ones; thread safe."""

    def __init__(self, ttl=HEARTBEAT_TTL, clock=time.monotonic, challenge_ttl=CHALLENGE_TTL,
                 max_per_ip=MAX_SERVERS_PER_IP, max_pending=MAX_PENDING, token=None):
        self._ttl = ttl
        self._clock = clock
        self._challenge_ttl = challenge_ttl
        self._max_per_ip = max_per_ip
        self._max_pending = max_pending
        self._token = token or (lambda: secrets.token_hex(8))
        self._lock = threading.Lock()
        self._servers = {}      # address -> (last answer, info)
        self._pending = {}      # address -> [challenge, sent, flatline]
        self._ports = {}        # ip -> ports listed or waiting for a challenge

    def _track(self, address):
        self._ports.setdefault(address[0], set()).add(address[1])

    def _untrack(self, address):
        if address in self._servers or address in self._pending:
            return
        ports = self._ports.get(address[0])
        if ports is not None:
            ports.discard(address[1])
            if not ports:
                del self._ports[address[0]]

    def _per_ip(self, ip):
        return len(self._ports.get(ip, ()))

    def heartbeat(self, address, game):
        """-> the challenge to send to `address` with getinfo, or None (one is already out, or a limit)."""
        flatline = game == FLATLINE
        with self._lock:
            pending = self._pending.get(address)
            if pending is not None and self._clock() - pending[1] <= self._challenge_ttl:
                pending[2] = pending[2] or flatline
                return None
            if flatline and address not in self._servers:
                return None
            if address not in self._servers:
                if len(self._pending) >= self._max_pending or self._per_ip(address[0]) >= self._max_per_ip:
                    return None
            challenge = self._token()
            self._pending[address] = [challenge, self._clock(), flatline]
            self._track(address)
            return challenge

    def answer(self, address, info):
        """infoResponse from `address` -> 'added', 'refreshed' or the reason it was ignored."""
        with self._lock:
            pending = self._pending.get(address)
            if pending is None:
                return 'unexpected'
            if self._clock() - pending[1] > self._challenge_ttl:
                return 'late'           # expire() drops it (and the server, for a flatline)
            if info.get('challenge') != pending[0]:
                return 'bad_challenge'
            del self._pending[address]
            if not info.get('protocol', '').isdigit():
                self._untrack(address)
                return 'no_protocol'
            known = address in self._servers
            info = {k: v for k, v in info.items() if k != 'challenge'}
            self._servers[address] = (self._clock(), info)
            return 'refreshed' if known else 'added'

    def expire(self):
        """Drop servers past their TTL and old challenges -> addresses removed (flatlines and timeouts)."""
        now = self._clock()
        removed = []
        with self._lock:
            for address, (_, sent, flatline) in list(self._pending.items()):
                if now - sent > self._challenge_ttl:
                    del self._pending[address]
                    if flatline and self._servers.pop(address, None) is not None:
                        removed.append(address)
                    self._untrack(address)
            for address in [a for a, (seen, _) in self._servers.items() if now - seen > self._ttl]:
                del self._servers[address]
                removed.append(address)
                self._untrack(address)
        return removed

    def live(self):
        self.expire()
        with self._lock:
            return sorted(self._servers)

    def snapshot(self):
        """[(address, info)] of the listed servers, for status pages."""
        self.expire()
        with self._lock:
            return [(a, dict(info)) for a, (_, info) in sorted(self._servers.items())]

    def select(self, protocol=None, gamename=None, full=False, empty=False):
        """Addresses for a getservers request (Quake 3 rules: full and empty servers only when asked)."""
        selected = []
        for address, info in self.snapshot():
            if protocol is not None and info.get('protocol') != protocol:
                continue
            if gamename is not None and info.get('gamename', '').lower() != gamename.lower():
                continue
            clients = _int(info.get('clients'))
            maxclients = _int(info.get('sv_maxclients'))
            if not empty and clients == 0:
                continue
            if not full and maxclients and clients is not None and clients >= maxclients:
                continue
            selected.append(address)
        return selected

    def __len__(self):
        with self._lock:
            return len(self._servers)


def _int(value):
    try:
        return int(value)
    except (TypeError, ValueError):
        return None


def parse_request(data):
    """-> (command, arguments) of an out-of-band datagram, or None."""
    if not data.startswith(OOB):
        return None
    words = data[len(OOB):].split(b'\n', 1)[0].decode('latin-1').split()
    return (words[0].lower(), words[1:]) if words else None


def parse_getservers(args):
    """`getservers` arguments -> (gamename or None, protocol or None, full, empty)."""
    gamename = protocol = None
    rest = list(args)
    if rest and not rest[0].isdigit():
        gamename = rest.pop(0)
    if rest and rest[0].isdigit():
        protocol = rest.pop(0)
    flags = {w.lower() for w in rest}
    return gamename, protocol, 'full' in flags, 'empty' in flags


def build_getservers_responses(servers):
    """List of datagrams for `servers` [(ip, port)]; at least one, the last ends with EOT."""
    packets = []
    for start in range(0, max(len(servers), 1), SERVERS_PER_PACKET):
        body = bytearray(OOB + b'getserversResponse\n')
        for ip, port in servers[start:start + SERVERS_PER_PACKET]:
            body += b'\\' + socket.inet_aton(ip) + port.to_bytes(2, 'big')
        packets.append(body)
    packets[-1] += b'\\EOT\x00\x00\x00'
    return [bytes(p) for p in packets]


class MasterServer(threading.Thread):

    def __init__(self, bind='127.0.0.1', port=20810, log=None, servers=None, clock=time.monotonic):
        super().__init__(name='master-server', daemon=True)
        self.log = log or (lambda *a, **k: None)
        self.servers = servers if servers is not None else ServerList(clock=clock)
        self._clock = clock
        self._heartbeats = TokenBuckets(*HEARTBEAT_RATE, clock=clock)
        self._lists = TokenBuckets(*GETSERVERS_RATE, clock=clock)
        self._all_heartbeats = TokenBuckets(*GLOBAL_HEARTBEAT_RATE, clock=clock)
        self._all_lists = TokenBuckets(*GLOBAL_GETSERVERS_RATE, clock=clock)
        self.dropped = {}
        self._socket = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self._socket.bind((bind, port))
        self._socket.settimeout(1.0)
        self.bind_address = self._socket.getsockname()
        self._stop = threading.Event()

    def _drop(self, reason):
        self.dropped[reason] = self.dropped.get(reason, 0) + 1
        return []

    def handle(self, data, source):
        """-> datagrams to send back to `source`."""
        if len(data) > MAX_INFO_RESPONSE:
            return self._drop('oversize')
        if data.startswith(OOB + b'infoResponse'):
            return self._info_response(data, source)
        if len(data) > MAX_REQUEST:
            return self._drop('oversize')
        request = parse_request(data)
        if request is None:
            return self._drop('malformed')
        command, args = request
        if command == 'heartbeat':
            if not self._heartbeats.allow(source[0]) or not self._all_heartbeats.allow():
                return self._drop('heartbeat_rate')
            game = args[0] if args else ''
            challenge = self.servers.heartbeat(source, game)
            if challenge is None:
                return []
            self.log('master_challenge', server=f'{source[0]}:{source[1]}', game=game)
            return [OOB + b'getinfo ' + challenge.encode('ascii')]
        if command == 'getservers':
            if not self._lists.allow(source[0]) or not self._all_lists.allow():
                return self._drop('getservers_rate')
            gamename, protocol, full, empty = parse_getservers(args)
            selected = self.servers.select(protocol=protocol, gamename=gamename, full=full, empty=empty)
            self.log('master_getservers', client=f'{source[0]}:{source[1]}', servers=len(selected))
            return build_getservers_responses(selected)
        return self._drop('unknown_command')

    def _info_response(self, data, source):
        body = data[len(OOB) + len(b'infoResponse'):].lstrip(b'\r\n')
        info = parse_info(body.split(b'\n', 1)[0].decode('latin-1'))
        if info is None:
            return self._drop('malformed_info')
        state = self.servers.answer(source, info)
        if state in ('added', 'refreshed'):
            if state == 'added':
                self.log('master_server_added', server=f'{source[0]}:{source[1]}',
                         hostname=info.get('hostname', ''), map=info.get('mapname', ''))
            return []
        return self._drop('info_' + state)

    def housekeeping(self):
        for address in self.servers.expire():
            self.log('master_server_removed', server=f'{address[0]}:{address[1]}')
        for buckets in (self._heartbeats, self._lists):
            buckets.prune()

    def run(self):
        self.log('master_listening', endpoint=f'{self.bind_address[0]}:{self.bind_address[1]}')
        next_housekeeping = next_report = self._clock()
        while not self._stop.is_set():
            now = self._clock()
            if now >= next_housekeeping:
                self.housekeeping()
                next_housekeeping = now + HOUSEKEEPING_INTERVAL
            if now >= next_report:
                if self.dropped:
                    self.log('master_dropped', **self.dropped)
                    self.dropped = {}
                next_report = now + DROP_REPORT_INTERVAL
            try:
                data, source = self._socket.recvfrom(65535)
            except socket.timeout:
                continue
            except ConnectionResetError:
                # Windows reports an ICMP port-unreachable for an earlier packet (a challenge to a server
                # that is gone) on the next recvfrom.
                continue
            except OSError:
                if self._stop.is_set():
                    break
                continue
            for packet in self.handle(data, source):
                try:
                    self._socket.sendto(packet, source)
                except OSError as exc:
                    self.log('master_send_error', client=f'{source[0]}:{source[1]}', reason=str(exc))

    def stop(self):
        self._stop.set()
        try:
            self._socket.close()
        except OSError:
            pass


def make_master_server(bind='127.0.0.1', port=20810, log=None):
    server = MasterServer(bind=bind, port=port, log=log)
    server.start()
    return server


def main():
    parser = argparse.ArgumentParser(description='Server list master for the r1-mod server browser')
    parser.add_argument('--bind', default='127.0.0.1')
    parser.add_argument('--port', type=int, default=20810)
    args = parser.parse_args()

    def event(kind, /, **fields):
        print(json.dumps({'time': time.time(), 'event': kind, **fields}, ensure_ascii=True), flush=True)

    server = make_master_server(bind=args.bind, port=args.port, log=event)
    try:
        while server.is_alive():
            server.join(1)
    except KeyboardInterrupt:
        pass
    finally:
        server.stop()


if __name__ == '__main__':
    main()
