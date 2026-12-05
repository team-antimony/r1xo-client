"""Server list master for the r1xo / r1-mod server browser (Quake 3 / CoD4 master protocol subset).

Dedicated servers send `heartbeat <game>` out of band to sv_master1 every minute (`heartbeat
flatline` when they shut down). A heartbeat only says "ask me": UDP source addresses can be forged,
so the master answers with `getinfo <challenge>` and lists the server only when an `infoResponse`
with that challenge comes back from the same address (r1-server echoes it, as Quake 3 servers do).
The reply is kept, so the master knows each server's map, players and protocol. A verified server
stays listed for HEARTBEAT_TTL seconds after its last answer. A flatline is checked the same way:
the server is dropped only if it does not answer, so a forged flatline cannot remove a live server.

Reachability probe: when a server is listed (and again every REPROBE_INTERVAL seconds while it stays listed) the
master sends it `getinfo r1probe-<token>` from a second socket on another port. A server behind a NAT or firewall that
only lets in answers to the master's own address does not answer that; one that players can reach does. A host asks
`getreach <port>` and gets `reachResponse <ip>:<port> reachable|unreachable|probing|unknown` for (its own source IP,
port): r1-mod's `host` command reports it. With `--require-reachable`, unreachable servers are hidden from
`getservers` and `/api/v1/servers` while `getreach` still reports their status to the host.

`getservers [gamename] <protocol> [full] [empty]` is answered with one or more `getserversResponse`
datagrams that list the matching servers as `\\` + 4-byte IPv4 + 2-byte port (network order) and end
with `\\EOT\\0\\0\\0`. The browser then asks each server for its map and players with `getinfo` itself.

Because the master's replies can be larger than the requests and a request's sender can be forged,
every source IP has its own token bucket for heartbeats and for server lists, there are global caps
on top, a single IP can have only MAX_SERVERS_PER_IP servers listed or waiting for a challenge, and
an optional IP/CIDR denylist (`--deny-file`, reloaded on SIGHUP or file change) blocks abusive hosts.

An optional read-only HTTP JSON API (`--http-port`) serves `GET /api/v1/servers` and `GET /health`.

Standard library only, one file, so it can be copied to a host on its own.
Runs on its own, or inside `local_auth.server` when it is given an explicit `--master-port` (off by default):
`python -m local_auth.master [--port 20810] [--bind 127.0.0.1]`.
"""
import argparse
import http.server
import ipaddress
import json
import os
import secrets
import select
import signal
import socket
import threading
import time
import urllib.parse

OOB = b'\xff\xff\xff\xff'
HEARTBEAT_TTL = 200.0           # three missed one-minute heartbeats
CHALLENGE_TTL = 10.0            # how long a getinfo challenge may take to come back
SERVERS_PER_PACKET = 200        # 7 bytes each, well under one datagram
FLATLINE = 'flatline'

MAX_REQUEST = 128               # heartbeat / getservers are a few dozen bytes
MAX_INFO_RESPONSE = 1400        # r1-server's info string is at most 1024 bytes plus the header
MAX_INFO_KEYS = 64
MAX_INFO_KEY_LEN = 64
MAX_INFO_VALUE_LEN = 256
MAX_SERVERS_PER_IP = 32         # listed + waiting for a challenge, per IPv4 address
MAX_PENDING = 4096              # challenges waiting for an answer, all addresses

# (tokens per second, burst) per source IP, and for everyone together
HEARTBEAT_RATE = (1 / 3, 20)
GETSERVERS_RATE = (1 / 3, 3)    # tightened burst to reduce UDP reflection amplification
GLOBAL_HEARTBEAT_RATE = (200, 400)
GLOBAL_GETSERVERS_RATE = (200, 400)
PROBE_TTL = 5.0                 # a probe not answered by then: unreachable
REPROBE_INTERVAL = 300.0        # probe a listed server again after this long
MAX_PROBES = 4096
HOUSEKEEPING_INTERVAL = 10.0
DROP_REPORT_INTERVAL = 60.0
DENY_RELOAD_INTERVAL = 5.0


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


class DenyList:
    """Reloadable IP/CIDR denylist backed by a plain text file (one entry per line, # comments)."""

    def __init__(self, path=None, log=None, clock=time.monotonic):
        self.path = path
        self._log = log or (lambda *a, **k: None)
        self._clock = clock
        self._lock = threading.Lock()
        self._networks = []
        self._mtime_ns = None
        self._last_check = -DENY_RELOAD_INTERVAL
        if self.path:
            self.reload()

    def reload(self):
        if not self.path:
            return 0
        try:
            st = os.stat(self.path)
            with open(self.path, 'r', encoding='utf-8') as f:
                lines = f.readlines()
        except FileNotFoundError:
            with self._lock:
                self._networks = []
                self._mtime_ns = None
                self._last_check = self._clock()
            self._log('master_deny_missing', path=self.path)
            return 0
        except OSError as exc:
            self._log('master_deny_error', path=self.path, reason=str(exc))
            return len(self._networks)

        networks = []
        for lineno, raw in enumerate(lines, 1):
            entry = raw.split('#', 1)[0].strip()
            if not entry:
                continue
            try:
                networks.append(ipaddress.ip_network(entry, strict=False))
            except ValueError:
                self._log('master_deny_invalid', path=self.path, line=lineno, entry=entry[:64])

        with self._lock:
            self._networks = networks
            self._mtime_ns = st.st_mtime_ns
            self._last_check = self._clock()
        self._log('master_deny_loaded', path=self.path, entries=len(networks))
        return len(networks)

    def maybe_reload(self):
        if not self.path:
            return
        now = self._clock()
        with self._lock:
            if now - self._last_check < DENY_RELOAD_INTERVAL:
                return
            self._last_check = now
            prev_mtime = self._mtime_ns
        try:
            mtime_ns = os.stat(self.path).st_mtime_ns
        except FileNotFoundError:
            if prev_mtime is not None:
                self.reload()
            return
        except OSError:
            return
        if mtime_ns != prev_mtime:
            self.reload()

    def is_denied(self, ip_str):
        if not self.path:
            return False
        self.maybe_reload()
        with self._lock:
            networks = self._networks
        if not networks:
            return False
        try:
            addr = ipaddress.ip_address(ip_str)
        except ValueError:
            return False
        return any(addr in net for net in networks)


def _sanitize_info_str(text, max_len):
    cleaned = ''.join(ch for ch in text if 32 <= ord(ch) != 127)
    return cleaned[:max_len]


def parse_info(text):
    """Quake info string `\\key\\value\\...` -> dict (sanitized, keys lower case), or None if malformed."""
    if text.startswith('\\'):
        text = text[1:]
    parts = text.split('\\')
    if len(parts) % 2 or len(parts) // 2 > MAX_INFO_KEYS:
        return None
    out = {}
    for i in range(0, len(parts), 2):
        key = _sanitize_info_str(parts[i], MAX_INFO_KEY_LEN).lower()
        if not key:
            continue
        out[key] = _sanitize_info_str(parts[i + 1], MAX_INFO_VALUE_LEN)
    return out


class ServerList:
    """Verified servers keyed by (ip, port) plus the challenges sent to unverified ones; thread safe."""

    def __init__(self, ttl=HEARTBEAT_TTL, clock=time.monotonic, challenge_ttl=CHALLENGE_TTL,
                 max_per_ip=MAX_SERVERS_PER_IP, max_pending=MAX_PENDING, token=None,
                 allow_gamenames=None, require_compat=False):
        self._ttl = ttl
        self._clock = clock
        self._challenge_ttl = challenge_ttl
        self._max_per_ip = max_per_ip
        self._max_pending = max_pending
        self._token = token or (lambda: secrets.token_hex(8))
        self._allow_gamenames = {g.strip().lower() for g in (allow_gamenames or ()) if g.strip()}
        self._require_compat = bool(require_compat)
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

    def pending_count(self):
        with self._lock:
            return len(self._pending)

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
            if self._allow_gamenames and info.get('gamename', '').lower() not in self._allow_gamenames:
                self._servers.pop(address, None)
                self._untrack(address)
                return 'disallowed_gamename'
            if self._require_compat and not info.get('r1_compat', '').isdigit():
                self._servers.pop(address, None)
                self._untrack(address)
                return 'no_compat'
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

    def snapshot_detailed(self):
        """[(address, info, age_seconds)] of the listed servers."""
        self.expire()
        now = self._clock()
        with self._lock:
            return [(a, dict(info), max(0.0, now - seen)) for a, (seen, info) in sorted(self._servers.items())]

    def select(self, protocol=None, gamename=None, full=False, empty=False, predicate=None):
        """Addresses for a getservers request (Quake 3 rules: full and empty servers only when asked)."""
        selected = []
        for address, info in self.snapshot():
            if predicate is not None and not predicate(address):
                continue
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


def _make_http_handler(master):
    class MasterHTTPHandler(http.server.BaseHTTPRequestHandler):
        def _send_json(self, status, payload):
            body = json.dumps(payload, ensure_ascii=True).encode('utf-8')
            self.send_response(status)
            self.send_header('Content-Type', 'application/json; charset=utf-8')
            self.send_header('Content-Length', str(len(body)))
            self.send_header('Cache-Control', 'no-store')
            self.send_header('Access-Control-Allow-Origin', '*')
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self):
            parsed = urllib.parse.urlsplit(self.path)
            if parsed.path == '/api/v1/servers':
                params = urllib.parse.parse_qs(parsed.query)
                gamename = params.get('gamename', [None])[0]
                servers = master.http_servers_payload(gamename=gamename)
                self._send_json(200, {'servers': servers, 'count': len(servers)})
                return
            if parsed.path == '/health':
                self._send_json(200, master.health_payload())
                return
            self._send_json(404, {'error': 'not_found'})

        def log_message(self, format, *args):
            pass

    return MasterHTTPHandler


class _QuietHTTPServer(http.server.ThreadingHTTPServer):
    allow_reuse_address = True
    daemon_threads = True


class MasterServer(threading.Thread):

    def __init__(self, bind='127.0.0.1', port=20810, log=None, servers=None, clock=time.monotonic,
                 allow_gamenames=None, require_compat=False, require_reachable=False,
                 probe_port=0, deny_file=None, http_bind='127.0.0.1', http_port=None):
        super().__init__(name='master-server', daemon=True)
        self.log = log or (lambda *a, **k: None)
        self._clock = clock
        self._started_at = clock()
        self.require_reachable = bool(require_reachable)
        self.servers = (
            servers if servers is not None
            else ServerList(clock=clock, allow_gamenames=allow_gamenames, require_compat=require_compat)
        )
        self.denylist = DenyList(path=deny_file, log=self.log, clock=clock)
        self._heartbeats = TokenBuckets(*HEARTBEAT_RATE, clock=clock)
        self._lists = TokenBuckets(*GETSERVERS_RATE, clock=clock)
        self._all_heartbeats = TokenBuckets(*GLOBAL_HEARTBEAT_RATE, clock=clock)
        self._all_lists = TokenBuckets(*GLOBAL_GETSERVERS_RATE, clock=clock)
        self.dropped = {}
        self.total_dropped = {}
        self._drop_lock = threading.Lock()
        self._socket = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self._socket.bind((bind, port))
        self._socket.settimeout(1.0)
        self.bind_address = self._socket.getsockname()
        # the reachability probe goes out from here: another source port than the one servers heartbeat to
        self._probe_socket = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self._probe_socket.bind((bind, probe_port))
        self._probe_socket.settimeout(0)
        self.probe_address = self._probe_socket.getsockname()
        self._probes = {}           # address -> [state, token, sent]
        self._probe_lock = threading.Lock()
        self._stop = threading.Event()
        self._http_server = None
        self._http_thread = None
        self._http_started = False
        self.http_address = None
        if http_port is not None:
            self._http_server = _QuietHTTPServer((http_bind, http_port), _make_http_handler(self))
            self.http_address = self._http_server.server_address
            self._http_thread = threading.Thread(
                target=self._http_server.serve_forever,
                kwargs={'poll_interval': 0.25},
                name='master-http',
                daemon=True,
            )

    def reload_denylist(self):
        return self.denylist.reload()

    def _drop(self, reason):
        with self._drop_lock:
            self.dropped[reason] = self.dropped.get(reason, 0) + 1
            self.total_dropped[reason] = self.total_dropped.get(reason, 0) + 1
        return []

    def _is_listed_reachable(self, address):
        return self.reach_state(address) == 'reachable'

    def handle(self, data, source):
        """-> datagrams to send back to `source`."""
        if self.denylist.is_denied(source[0]):
            return self._drop('denied')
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
        if command == 'getreach':
            # the host's own reachability: (its source IP, the port it names)
            if not self._lists.allow(source[0]) or not self._all_lists.allow():
                return self._drop('getservers_rate')
            if not args or not args[0].isdigit() or not 0 < int(args[0]) < 65536:
                return self._drop('malformed')
            address = (source[0], int(args[0]))
            state = self.reach_state(address)
            self.log('master_getreach', server=f'{address[0]}:{address[1]}', state=state)
            return [OOB + ('reachResponse %s:%d %s' % (address[0], address[1], state)).encode('ascii')]
        if command == 'getservers':
            if not self._lists.allow(source[0]) or not self._all_lists.allow():
                return self._drop('getservers_rate')
            gamename, protocol, full, empty = parse_getservers(args)
            predicate = self._is_listed_reachable if self.require_reachable else None
            selected = self.servers.select(
                protocol=protocol, gamename=gamename, full=full, empty=empty, predicate=predicate
            )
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
            self._maybe_probe(source, force=state == 'added')
            return []
        return self._drop('info_' + state)

    # ---- reachability probe ----
    def _maybe_probe(self, address, force=False):
        now = self._clock()
        with self._probe_lock:
            entry = self._probes.get(address)
            if not force and entry is not None and now - entry[2] < REPROBE_INTERVAL:
                return
            if entry is None and len(self._probes) >= MAX_PROBES:
                return
            token = secrets.token_hex(8)
            self._probes[address] = ['probing', token, now]
        try:
            self._probe_socket.sendto(OOB + b'getinfo r1probe-' + token.encode('ascii'), address)
        except OSError as exc:
            self.log('master_probe_error', server=f'{address[0]}:{address[1]}', reason=str(exc))

    def probe_answer(self, data, source):
        """An infoResponse on the probe socket: the server is reachable when it echoes the probe's token."""
        if self.denylist.is_denied(source[0]):
            return
        if len(data) > MAX_INFO_RESPONSE or not data.startswith(OOB + b'infoResponse'):
            return
        body = data[len(OOB) + len(b'infoResponse'):].lstrip(b'\r\n')
        info = parse_info(body.split(b'\n', 1)[0].decode('latin-1'))
        if not info:
            return
        with self._probe_lock:
            entry = self._probes.get(source)
            if entry is None or info.get('challenge') != 'r1probe-' + entry[1]:
                return
            changed = entry[0] != 'reachable'
            entry[0] = 'reachable'
        if changed:
            self.log('master_server_reachable', server=f'{source[0]}:{source[1]}')

    def reach_state(self, address):
        """reachable / unreachable / probing / unknown (never listed, or forgotten)"""
        with self._probe_lock:
            entry = self._probes.get(address)
            if entry is None:
                return 'unknown'
            if entry[0] == 'probing' and self._clock() - entry[2] > PROBE_TTL:
                entry[0] = 'unreachable'
                self.log('master_server_unreachable', server=f'{address[0]}:{address[1]}')
            return entry[0]

    def _poll_probe_socket(self):
        while True:
            try:
                data, source = self._probe_socket.recvfrom(65535)
            except (BlockingIOError, ConnectionResetError):
                return
            except OSError:
                return
            self.probe_answer(data, source)

    def http_servers_payload(self, gamename=None):
        """JSON-serializable list of live servers for GET /api/v1/servers."""
        rows = []
        want_game = gamename.lower() if gamename else None
        for (ip, port), info, age in self.servers.snapshot_detailed():
            reach = self.reach_state((ip, port))
            if self.require_reachable and reach != 'reachable':
                continue
            sv_game = info.get('gamename', '')
            if want_game is not None and sv_game.lower() != want_game:
                continue
            clients = _int(info.get('clients'))
            humans = _int(info.get('g_humanplayers'))
            maxclients = _int(info.get('sv_maxclients'))
            compat = _int(info.get('r1_compat'))
            wfirst = _int(info.get('r1_wfirst'))
            rows.append({
                'ip': ip,
                'port': port,
                'address': f'{ip}:{port}',
                'reachable': reach,
                'last_seen_age': round(age, 2),
                'hostname': info.get('hostname', ''),
                'mapname': info.get('mapname', ''),
                'gametype': info.get('gametype', ''),
                'clients': clients if clients is not None else 0,
                'humans': humans if humans is not None else (clients if clients is not None else 0),
                'maxclients': maxclients if maxclients is not None else 0,
                'pswrd': info.get('pswrd') == '1',
                'gamename': sv_game,
                'r1_compat': compat,
                'r1_wfirst': wfirst,
                'r1_ncs': info.get('r1_ncs', ''),
                'mod': info.get('mod') == '1',
                'game': info.get('game', ''),
            })
        return rows

    def health_payload(self):
        """JSON-serializable diagnostics for GET /health."""
        listed = self.servers.live()
        counts = {'reachable': 0, 'unreachable': 0, 'probing': 0, 'unknown': 0}
        for addr in listed:
            st = self.reach_state(addr)
            counts[st] = counts.get(st, 0) + 1
        with self._drop_lock:
            dropped = dict(self.total_dropped)
        return {
            'status': 'ok',
            'uptime_seconds': round(max(0.0, self._clock() - self._started_at), 2),
            'servers': {
                'listed': len(listed),
                'reachable': counts['reachable'],
                'unreachable': counts['unreachable'],
                'probing': counts['probing'],
                'pending_challenges': self.servers.pending_count(),
            },
            'dropped': dropped,
        }

    def housekeeping(self):
        for address in self.servers.expire():
            self.log('master_server_removed', server=f'{address[0]}:{address[1]}')
            with self._probe_lock:
                self._probes.pop(address, None)
        for buckets in (self._heartbeats, self._lists):
            buckets.prune()

    def run(self):
        if self._http_thread is not None:
            self._http_started = True
            self._http_thread.start()
            self.log('master_http_listening', endpoint=f'{self.http_address[0]}:{self.http_address[1]}')
        self.log('master_listening', endpoint=f'{self.bind_address[0]}:{self.bind_address[1]}',
                 probe_port=self.probe_address[1])
        next_housekeeping = next_report = self._clock()
        while not self._stop.is_set():
            now = self._clock()
            if now >= next_housekeeping:
                self.housekeeping()
                next_housekeeping = now + HOUSEKEEPING_INTERVAL
            if now >= next_report:
                with self._drop_lock:
                    dropped = dict(self.dropped)
                    self.dropped = {}
                if dropped:
                    self.log('master_dropped', **dropped)
                next_report = now + DROP_REPORT_INTERVAL
            try:
                ready, _, _ = select.select([self._socket, self._probe_socket], [], [], 1.0)
            except (OSError, ValueError):
                if self._stop.is_set():
                    break
                continue
            if self._probe_socket in ready:
                self._poll_probe_socket()
            if self._socket not in ready:
                continue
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
        if self._http_server is not None:
            try:
                if self._http_started:
                    self._http_server.shutdown()
                    self._http_started = False
                self._http_server.server_close()
            except OSError:
                pass
        for sock in (self._socket, self._probe_socket):
            try:
                sock.close()
            except OSError:
                pass


def make_master_server(bind='127.0.0.1', port=20810, log=None, **kwargs):
    server = MasterServer(bind=bind, port=port, log=log, **kwargs)
    server.start()
    return server


def main():
    parser = argparse.ArgumentParser(description='Server list master for the r1xo / r1-mod server browser')
    parser.add_argument('--bind', default='127.0.0.1', help='UDP bind address (default: 127.0.0.1)')
    parser.add_argument('--port', type=int, default=20810, help='UDP port (default: 20810)')
    parser.add_argument('--probe-port', type=int, default=0,
                        help='Optional fixed UDP port for reachability probes (default: 0 = ephemeral)')
    parser.add_argument('--allow-gamename', default='',
                        help='Comma-separated allowed gamename values (e.g. CoDOL319,CoDOLQA); empty = allow any')
    parser.add_argument('--require-compat', action='store_true',
                        help='Require a numeric r1_compat field in server infoResponse')
    parser.add_argument('--require-reachable', action='store_true',
                        help='Only list servers that passed the second-socket reachability probe')
    parser.add_argument('--deny-file', default=None,
                        help='Path to IP/CIDR denylist file (reloaded on SIGHUP or file modification)')
    parser.add_argument('--http-bind', default='127.0.0.1',
                        help='HTTP JSON API bind address (default: 127.0.0.1)')
    parser.add_argument('--http-port', type=int, default=0,
                        help='HTTP JSON API port (default: 0 = disabled)')
    args = parser.parse_args()

    allow_gamenames = [g.strip() for g in args.allow_gamename.split(',') if g.strip()]
    http_port = args.http_port if args.http_port > 0 else None

    def event(kind, /, **fields):
        print(json.dumps({'time': time.time(), 'event': kind, **fields}, ensure_ascii=True), flush=True)

    server = make_master_server(
        bind=args.bind,
        port=args.port,
        log=event,
        allow_gamenames=allow_gamenames,
        require_compat=args.require_compat,
        require_reachable=args.require_reachable,
        probe_port=args.probe_port,
        deny_file=args.deny_file,
        http_bind=args.http_bind,
        http_port=http_port,
    )

    stop_event = threading.Event()

    def _handle_stop(signum, frame):
        stop_event.set()
        server._stop.set()

    signal.signal(signal.SIGTERM, _handle_stop)
    signal.signal(signal.SIGINT, _handle_stop)
    if hasattr(signal, 'SIGHUP'):
        def _handle_hup(signum, frame):
            server.reload_denylist()
        signal.signal(signal.SIGHUP, _handle_hup)

    try:
        while server.is_alive() and not stop_event.is_set():
            server.join(0.5)
    except KeyboardInterrupt:
        pass
    finally:
        server.stop()
        event('master_stopped')


if __name__ == '__main__':
    main()
