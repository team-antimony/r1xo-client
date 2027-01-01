"""Loopback-only QA HTTPS auth issuer. Lobby protocol is not implemented here."""
import argparse
import base64
import json
import os
import signal
import ssl
import threading
import time
import warnings
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from .profiles import ProfileStore
from .tickets import build_auth_response


class AuthHTTPServer(ThreadingHTTPServer):
    allow_reuse_address = True
    daemon_threads = True


class AuthHandler(BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'

    def log_message(self, *args):
        pass

    def reply(self, status, result):
        body = json.dumps(result).encode('utf-8')
        self.send_response(status)
        self.send_header('Content-Type', 'application/json')
        self.send_header('Content-Length', str(len(body)))
        self.send_header('Connection', 'close')
        self.end_headers()
        self.wfile.write(body)
        self.close_connection = True

    def do_POST(self):
        if self.path != '/auth/':
            self.server.event('http_request', method='POST', path=self.path)
            return self.reply(404, {'error': 'not_found'})
        try:
            length = int(self.headers.get('Content-Length', '0'))
            if not 0 < length <= 16384:
                raise ValueError('Invalid body size')
            self.connection.settimeout(5)
            body = self.rfile.read(length)
            if len(body) != length:
                raise ValueError('Truncated request')
            request = json.loads(body)
            result = build_auth_response(request, self.server.player)
        except (ValueError, TypeError, OSError) as exc:
            self.server.event('auth_rejected', reason=str(exc))
            return self.reply(400, {'error': 'invalid_auth_request'})
        with self.server.session_lock:
            now = time.time()
            self.server.sessions = {token: value for token, value in self.server.sessions.items()
                                    if value['expires'] > now}
            if len(self.server.sessions) >= 256:
                self.server.sessions.pop(next(iter(self.server.sessions)))
            token = base64.b64decode(result['server_ticket'])
            self.server.sessions[token] = {'profile': self.server.player, 'expires': now + 86400,
                                           'iv_seed': int(request['iv_seed']),
                                           'title_id': int(request['title_id'])}
        self.server.event('auth_issued', player=self.server.player.name,
                          task=result['auth_task'], code=result['code'])
        self.reply(200, result)

    def do_GET(self):
        self.server.event('http_request', method='GET', path=self.path)
        if self.path != '/':
            return self.reply(404, {'error': 'not_found'})
        self.reply(200, {
            'service': 'codol-qa-local-auth',
            'lobby_implemented': getattr(self.server, 'lobby', None) is not None,
            'ready': bool(getattr(self.server, 'ready', True)),
            'pid': os.getpid(),
        })


def ensure_certificate(cert_path):
    """Create a local CA (ca.pem) and 127.0.0.1 server certificate (cert_path) if missing."""
    cert_path = Path(cert_path)
    ca_path = cert_path.parent / 'ca.pem'
    if cert_path.is_file() and ca_path.is_file():
        return
    import datetime
    import ipaddress
    from cryptography import x509
    from cryptography.hazmat.primitives import hashes, serialization
    from cryptography.hazmat.primitives.asymmetric import rsa
    from cryptography.x509.oid import NameOID

    now = datetime.datetime.now(datetime.timezone.utc)
    start, end = now - datetime.timedelta(days=2), now + datetime.timedelta(days=3650)
    ca_name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, 'codol-local-ca')])
    ca_key = rsa.generate_private_key(public_exponent=65537, key_size=2048)
    ca_cert = (
        x509.CertificateBuilder()
        .subject_name(ca_name).issuer_name(ca_name).public_key(ca_key.public_key())
        .serial_number(x509.random_serial_number())
        .not_valid_before(start).not_valid_after(end)
        .add_extension(x509.BasicConstraints(ca=True, path_length=None), critical=True)
        .add_extension(x509.KeyUsage(False, False, False, False, False, True, True, False, False), critical=True)
        .sign(ca_key, hashes.SHA256())
    )
    srv_key = rsa.generate_private_key(public_exponent=65537, key_size=2048)
    srv_cert = (
        x509.CertificateBuilder()
        .subject_name(x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, '127.0.0.1')]))
        .issuer_name(ca_name).public_key(srv_key.public_key())
        .serial_number(x509.random_serial_number())
        .not_valid_before(start).not_valid_after(end)
        .add_extension(x509.BasicConstraints(ca=False, path_length=None), critical=True)
        .add_extension(x509.SubjectAlternativeName([x509.IPAddress(ipaddress.IPv4Address('127.0.0.1'))]),
                       critical=False)
        .add_extension(x509.ExtendedKeyUsage([x509.oid.ExtendedKeyUsageOID.SERVER_AUTH]), critical=False)
        .sign(ca_key, hashes.SHA256())
    )
    cert_path.parent.mkdir(parents=True, exist_ok=True)
    ca_path.write_bytes(ca_cert.public_bytes(serialization.Encoding.PEM))
    cert_path.write_bytes(
        srv_cert.public_bytes(serialization.Encoding.PEM)
        + srv_key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.TraditionalOpenSSL,
                                serialization.NoEncryption())
    )


def make_server(player, *, port=443, certfile=None, event=None):
    server = AuthHTTPServer(('127.0.0.1', port), AuthHandler)
    server.player = player
    server.sessions = {}
    server.session_lock = threading.Lock()
    server.event = event or (lambda *args, **kwargs: None)
    server.ready = True
    server.lobby = None
    if certfile:
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        with warnings.catch_warnings():
            warnings.filterwarnings('ignore', category=DeprecationWarning)
            context.minimum_version = ssl.TLSVersion.TLSv1
        context.set_ciphers('ALL:@SECLEVEL=0')
        context.load_cert_chain(certfile)
        server.socket = context.wrap_socket(server.socket, server_side=True)
    return server


def pid_record_path(state, port):
    return Path(state) / f'backend_{port}.pid'


def write_pid_record(state, port, *, pid=None, started=None):
    """state/backend_<auth port>.pid = "<pid> <start time, unix seconds>". The launcher (src/launcher/main.c) reads it
    to tell this backend from anything else holding the port: it stops this backend and starts a fresh one on every
    launch, and refuses to launch when something else holds the port."""
    path = pid_record_path(state, port)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text('%d %d\n' % (os.getpid() if pid is None else pid, int(time.time() if started is None else started)),
                    encoding='ascii')
    return path


def remove_pid_record(state, port):
    path = pid_record_path(state, port)
    try:
        if int(path.read_text(encoding='ascii').split()[0]) == os.getpid():
            path.unlink()
    except (OSError, ValueError, IndexError):
        pass


_NOISY_CONSOLE_EVENTS = frozenset({
    'lobby_data_verified',
    'lobby_service_received',
    'lobby_service_fallback',
    'lobby_reply_built',
    'lobby_reply_sent',
    'stun_reply',
    'discovery_reply',
    'profile_saved',
})


def format_console_event(kind, fields, verbose=False):
    """Format a backend event for human-readable stdout / backend.log / launcher drawer.

    Returns None when the event is per-RPC transport chatter and verbose is False.
    """
    if not verbose and kind in _NOISY_CONSOLE_EVENTS:
        return None
    now = time.time()
    lt = time.localtime(now)
    ms = int((now - int(now)) * 1000)
    low = kind.lower()
    if any(k in low for k in ('error', 'failed', 'crash', 'exception')):
        lvl = 'ERROR'
    elif any(k in low for k in ('unavailable', 'warn', 'refused', 'rejected', 'denied', 'invalid',
                                'timeout', 'closed')):
        lvl = 'WARN '
    elif any(k in low for k in ('listening', 'started', 'pushed', 'ready', 'created')):
        lvl = 'OK   '
    else:
        lvl = 'INFO '
    parts = []
    for k, v in fields.items():
        if v is None or v == '':
            continue
        if any(s in k.lower() for s in ('password', 'secret', 'key_hex', 'token')):
            v = '<redacted>'
        text = str(v)
        if any(ch.isspace() for ch in text):
            text = '"' + text.replace('"', '\\"') + '"'
        parts.append(f'{k}={text}')
    detail = (' ' + ' '.join(parts)) if parts else ''
    return f'[{lt.tm_hour:02d}:{lt.tm_min:02d}:{lt.tm_sec:02d}.{ms:03d}] [{lvl}] [backend] {kind}{detail}'


class RotatingJsonlLog:
    """Thread-safe rotating JSONL logger with persistent open handle."""

    def __init__(self, path, *, max_bytes=10 * 1024 * 1024, echo=True):
        self.path = Path(path)
        self.max_bytes = int(max_bytes)
        self.echo = echo
        self.lock = threading.Lock()
        self.path.parent.mkdir(parents=True, exist_ok=True)
        self._stream = self.path.open('a', encoding='utf-8')
        try:
            self._size = self._stream.tell()
        except OSError:
            self._size = 0

    def write_line(self, line):
        data = line + '\n'
        data_bytes = len(data.encode('utf-8'))
        with self.lock:
            if self._stream is None:
                self._stream = self.path.open('a', encoding='utf-8')
                self._size = self._stream.tell()
            if self.max_bytes > 0 and self._size + data_bytes > self.max_bytes and self._size > 0:
                self._stream.close()
                self._stream = None
                backup = Path(str(self.path) + '.1')
                os.replace(self.path, backup)
                self._stream = self.path.open('a', encoding='utf-8')
                self._size = 0
            self._stream.write(data)
            self._stream.flush()
            self._size += data_bytes
            if self.echo:
                print(line, flush=True)

    def close(self):
        with self.lock:
            if self._stream is not None:
                self._stream.close()
                self._stream = None


def main():
    root = Path(__file__).resolve().parent.parent
    steam_mode = (os.environ.get('R1MOD_STEAM') or 'auto').strip().lower()
    steam_p2p_mode = (os.environ.get('R1MOD_STEAM_P2P') or 'auto').strip().lower()
    default_steam_app_id = os.environ.get('R1MOD_STEAM_APPID') or '42750'
    if steam_mode in ('off', 'false', 'no'):
        steam_mode = '0'
    elif steam_mode in ('on', 'true', 'yes'):
        steam_mode = '1'
    elif steam_mode not in ('auto', '0', '1'):
        steam_mode = 'auto'
    if steam_p2p_mode in ('off', 'false', 'no'):
        steam_p2p_mode = '0'
    elif steam_p2p_mode in ('on', 'true', 'yes'):
        steam_p2p_mode = '1'
    elif steam_p2p_mode not in ('auto', '0', '1'):
        steam_p2p_mode = 'auto'
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--player', required=True, help='The name the player is shown as')
    parser.add_argument('--account', default=os.environ.get('R1MOD_ACCOUNT') or None,
                        help='Stable account key the player\'s user id (xuid), stats and classes belong to, so '
                             '--player can change without losing them (default: $R1MOD_ACCOUNT, set by the '
                             'launcher; unset = the name is the key, as before accounts)')
    parser.add_argument('--port', type=int, default=443)
    parser.add_argument('--lobby-port', type=int, help='Enable the QA lobby handshake on this loopback port')
    parser.add_argument('--discovery-port', type=int,
                        help='Loopback UDP port of the lobby address-discovery responder (default: the lobby port). '
                             'The 3.19 client probes UDP 3074 whatever its dwauth.ini lobby port is')
    parser.add_argument('--stun-port', type=int, default=8000,
                        help='Loopback UDP port for the STUN responder used by the QA '
                             'client address discovery (use 0 to disable)')
    parser.add_argument('--game-server', default='127.0.0.1:28960',
                        help='ip:port a room joins when its host starts the match (Ready, or the enter-room '
                             'countdown); "auto" = 3.19 custom games start a server of their own for each match '
                             '(custom_server.py, like an IW4x private match) and stop it when idle; "none" leaves '
                             'starts to startgame.trigger')
    parser.add_argument('--custom-game-launcher', default=None,
                        help='--game-server auto: the server launcher (the r1xo.ini net_private_server= contract, or a '
                             'start-server.ps1); default: start-server.ps1 above --custom-game-dir, else '
                             'tools/dev/private_match.cmd')
    parser.add_argument('--custom-game-port', type=int, default=28971,
                        help='--game-server auto: UDP port of the custom game server')
    parser.add_argument('--custom-game-bind', default='127.0.0.1',
                        help='--game-server auto: address it listens on (a VPN address or 0.0.0.0 lets friends join)')
    parser.add_argument('--custom-game-idle', type=float, default=300.0,
                        help='--game-server auto: seconds with no players before the server stops')
    parser.add_argument('--custom-game-warm', choices=('on', 'off'), default='on',
                        help='--game-server auto: start the server on a default map once the game connects, so a room '
                        'start is a map change (~3.5 s) instead of a cold start (~17 s); off = start on demand only')
    parser.add_argument('--custom-game-dir', default=None,
                        help='--game-server auto: the 3.19 game folder; a map with no r1-mod_ncs319_<map>.tsv there '
                             'gets one before its first match (tools/r319/gen_map_ncs319.py)')
    parser.add_argument('--atlas', default=os.environ.get('R1_ATLAS') or None,
                        help='atlas.exe, which reads a map\'s level net-const lists for that table (default: $R1_ATLAS)')
    parser.add_argument('--shared-game-server', action='store_true',
                        help='3.19 client: --game-server is shared with other players, so a room start never changes '
                             'its map, mode or limits; a room that picked another map gets no server (the client '
                             'would load the room\'s map against a server on another one: WIN_MAPBSP_ERROR). Default: '
                             'the server is this player\'s own and a room start loads the room\'s map on it')
    parser.add_argument('--zm-game-server', default=None,
                        help='3.19 client: ip:port of a codoMP_319 set up for Zombies; a room on gametype zm or a '
                             'zm_* map is sent there instead of --game-server (unset, "none" or "auto" = all rooms '
                             'to --game-server)')
    parser.add_argument('--room-autostart', type=float, default=None,
                        help='3.19 client: send a new room to --game-server this many seconds after the room is '
                             'made (its own Ready countdown never reaches the backend); unset = off')
    parser.add_argument('--join-password', default='',
                        help='Password sent to a game server (getmatchkey) when a join names none')
    parser.add_argument('--control-port', type=int, default=20812,
                        help='Loopback TCP port of the control channel the game client sends its joins and devmap '
                             'starts to (control.py; the client reads [r1-mod] backend_port); 0 disables it')
    parser.add_argument('--steam', default=steam_mode, choices=('auto', '0', '1'),
                        help='Optional Steam adapter (docs/STEAM.md): auto = on when steam_api64.dll is found and '
                             'Steam is usable; 0 = off; 1 = try and log why it could not start (default: $R1MOD_STEAM)')
    parser.add_argument('--steam-p2p', default=steam_p2p_mode, choices=('auto', '0', '1'),
                        help='Optional Steam P2P custom-room relay (ISteamNetworkingMessages): auto = on when Steam '
                             'is active and DLL exports exist; 0 = off; 1 = try (default: $R1MOD_STEAM_P2P)')
    parser.add_argument('--steam-sdk-dir', default=os.environ.get('R1MOD_STEAM_SDK_DIR') or None,
                        help='Folder holding steam_api64.dll (or the DLL itself); default: $STEAM_SDK_DIR')
    parser.add_argument('--steam-app-id', default=default_steam_app_id,
                        help='Steam app id (default 42750, MW3 dedicated server base; 480 = Spacewar, '
                             'development only)')
    parser.add_argument('--master-port', type=int, default=0,
                        help='UDP port for a local server-list master (0 = off, the default; the client and '
                             'servers use the external master in r1xo.ini / -Master)')
    parser.add_argument('--master-bind', default='127.0.0.1',
                        help='Address the master listens on; 0.0.0.0 lets servers and players on other '
                             'machines use it (a host running a public server list)')
    parser.add_argument('--content-port', type=int, default=8000,
                        help='Loopback TCP port of the page server the 3.19 client\'s web notices open (the coloured '
                             'debug MOTD); 0 disables it')
    parser.add_argument('--database', type=Path, default=root / 'data' / 'profiles.sqlite3')
    parser.add_argument('--certificate', type=Path, default=root / 'pki' / 'server.pem')
    parser.add_argument('--adopt-name', default=os.environ.get('R1MOD_ADOPT_NAME'),
                        help='A new --account takes over the profile this name had before accounts (default: '
                             '$R1MOD_ADOPT_NAME, the name the launcher profile had when its key was made; empty = '
                             'none; unset = --player)')
    parser.add_argument('--verbose-log', action='store_true',
                        help='Keep full RPC hex payloads (args_hex/reply_hex) in local-auth.jsonl')
    parser.add_argument('--economy-mode', choices=('unlock_all', 'progression'),
                        default=os.environ.get('R1_ECONOMY_MODE', 'unlock_all'),
                        help='Economy policy: unlock_all (sandbox) or progression (strict wallet/tokens)')
    parser.add_argument('--supply-drops', dest='supply_drops', action='store_true',
                        default=os.environ.get('R1_SUPPLY_DROPS', '1') != '0',
                        help='Enable supply drop opening (139/4 ConsumeSupplyDrop) and market_ui.info pools (default on)')
    parser.add_argument('--no-supply-drops', dest='supply_drops', action='store_false',
                        help='Disable supply drop opening (139/4 ConsumeSupplyDrop)')
    parser.add_argument('--economy-api-port', type=int,
                        default=int(os.environ.get('R1_ECONOMY_API_PORT', '18443') or 0),
                        help='HTTP/JSON economy API port for game servers (default 18443; 0 = disabled)')
    parser.add_argument('--economy-api-bind', default=os.environ.get('R1_ECONOMY_API_BIND', '127.0.0.1'),
                        help='Bind address for the optional economy HTTP API')
    parser.add_argument('--economy-api-secret', default=os.environ.get('R1_ECONOMY_SECRET', ''),
                        help='Shared HMAC/Bearer secret for the economy HTTP API')
    args = parser.parse_args()
    zm_game_server = None
    if args.zm_game_server and args.zm_game_server.strip().lower() not in ('auto', 'none'):
        zm_host, sep, zm_port = args.zm_game_server.strip().rpartition(':')
        if not sep or not zm_host or not zm_port.isdigit() or not 0 < int(zm_port) < 65536:
            parser.error('--zm-game-server needs ip:port (or "auto"/"none" for no dedicated Zombies server)')
        zm_game_server = (zm_host, int(zm_port))
    try:
        player = ProfileStore(args.database).get_or_create(args.player, args.account, adopt_name=args.adopt_name)
    except (ValueError, TypeError) as exc:
        parser.error(str(exc))
    logfile = root / 'logs' / 'local-auth.jsonl'
    log_writer = RotatingJsonlLog(logfile, echo=False)
    verbose_console = bool(args.verbose_log) or os.environ.get('R1MOD_LOG_VERBOSE') == '1'
    def event(kind, /, **fields):
        if not args.verbose_log:
            fields.pop('args_hex', None)
            fields.pop('reply_hex', None)
        row = json.dumps({'time': time.time(), 'event': kind, **fields}, ensure_ascii=True)
        log_writer.write_line(row)
        pretty = format_console_event(kind, fields, verbose=verbose_console)
        if pretty is not None:
            print(pretty, flush=True)
    ensure_certificate(args.certificate)
    server = make_server(player, port=args.port, certfile=str(args.certificate), event=event)
    server.ready = False
    shutdown_started = threading.Event()

    def request_shutdown(reason='signal'):
        if shutdown_started.is_set():
            return
        shutdown_started.set()
        event('backend_stopping', reason=reason, pid=os.getpid())
        threading.Thread(target=server.shutdown, name='backend-shutdown', daemon=True).start()

    def _handle_stop(signum, _frame):
        try:
            sig_name = signal.Signals(signum).name
        except ValueError:
            sig_name = str(signum)
        request_shutdown(sig_name)

    for _sig_name in ('SIGTERM', 'SIGINT'):
        _sig = getattr(signal, _sig_name, None)
        if _sig is not None:
            try:
                signal.signal(_sig, _handle_stop)
            except (OSError, ValueError):
                pass

    lobby = lobby_thread = stun = discovery = master = content = control = steam = economy_http = None
    try:
        from . import lobby as lobby_mod
        lobby_mod.ECONOMY_MODE = args.economy_mode
        lobby_mod.SUPPLY_DROPS_ENABLED = bool(args.supply_drops)
        if args.economy_api_port:
            from economy.http_api import make_economy_http_server
            try:
                economy_http = make_economy_http_server(
                    lobby_mod.economy_319(),
                    bind=args.economy_api_bind,
                    port=args.economy_api_port,
                    secret=args.economy_api_secret,
                    event=event,
                )
                threading.Thread(target=economy_http.serve_forever, daemon=True).start()
                lobby_mod.ECONOMY_API_URL = f'http://{args.economy_api_bind}:{args.economy_api_port}'
                lobby_mod.ECONOMY_API_SECRET = args.economy_api_secret or ''
                event('economy_api_listening',
                      endpoint=lobby_mod.ECONOMY_API_URL,
                      mode=args.economy_mode,
                      supply_drops=bool(args.supply_drops))
            except OSError as exc:
                event('economy_api_unavailable', port=args.economy_api_port, reason=str(exc))
        from . import motd
        notice_url = motd.server_notice_url()
        motd.configure_remote_cache(
            cache_path=args.database.with_name('motd_cache.json'),
            default_url=notice_url,
            master_url=motd.DEFAULT_MASTER_SERVERS_URL if notice_url else None,
        )
        motd.warm_remote_notices()
        if args.content_port:
            from .content import make_content_server
            try:
                content = make_content_server(args.content_port, event=event)
                motd.CONTENT_URL = 'http://127.0.0.1:%d' % args.content_port
                event('content_listening', endpoint=motd.CONTENT_URL)
            except OSError as exc:
                event('content_unavailable', port=args.content_port, reason=str(exc))
        if args.stun_port:
            from .stun import make_stun_server
            stun = make_stun_server(port=args.stun_port, log=event)
        if args.master_port:
            from .master import make_master_server
            try:
                master = make_master_server(bind=args.master_bind, port=args.master_port, log=event)
            except OSError as exc:
                # a standalone `python -m local_auth.master` may already hold the port
                event('master_unavailable', port=args.master_port, reason=str(exc))
        if args.lobby_port is not None:
            from .lobby import make_lobby_server
            from .stun import make_stun_server
            # The DW live manager probes the lobby address over UDP (types 30/20/14).
            discovery = make_stun_server(port=args.discovery_port or args.lobby_port, log=event, name='discovery')
            game_server = None
            if args.game_server.lower() not in ('none', 'auto'):
                host, _, game_port = args.game_server.rpartition(':')
                game_server = (host, int(game_port))
            options_path = args.database.with_name(args.database.stem + '.room_options.json')
            lobby = make_lobby_server(server, port=args.lobby_port, event=event, game_server=game_server,
                                      join_password=args.join_password, options_path=options_path)
            if args.game_server.lower() == 'auto':
                from .custom_server import CustomGameServers, find_launcher
                launcher = find_launcher(args.custom_game_launcher, args.custom_game_dir)
                zones = [str(p) for p in (root.parent / 'private' / 'zones319_ifs',) if p.is_dir()]
                def _p2p_on_start(port, map_name, mode, _state, _lobby=lobby):
                    svc = getattr(_lobby, 'steam', None)
                    if svc is not None and getattr(svc, 'p2p_mode', 'off') != 'off':
                        svc.start_p2p_host(port, map_name=map_name, gametype=mode)

                def _p2p_on_stop(_reason, _lobby=lobby):
                    svc = getattr(_lobby, 'steam', None)
                    if svc is not None:
                        svc.stop_p2p_host()

                lobby.custom_games = CustomGameServers(
                    launcher, port=args.custom_game_port, bind=args.custom_game_bind, idle=args.custom_game_idle,
                    game_dir=args.custom_game_dir, zone_dirs=zones, atlas=args.atlas, event=event,
                    connected=lambda: lobby.active is not None,
                    on_start=_p2p_on_start, on_stop=_p2p_on_stop, state_dir=root / 'state')
                if args.custom_game_warm == 'on':
                    def warm_when_game_connects(custom=lobby.custom_games):
                        was_connected = False
                        while True:
                            time.sleep(1.0)
                            is_connected = lobby.active is not None
                            if is_connected and not was_connected:
                                custom.warm()
                            was_connected = is_connected

                    threading.Thread(target=warm_when_game_connects, daemon=True).start()
                event('custom_games_on_demand', launcher=launcher, port=args.custom_game_port,
                      bind=args.custom_game_bind, idle=args.custom_game_idle, game_dir=args.custom_game_dir,
                      atlas=args.atlas)
            lobby.room_autostart = args.room_autostart
            lobby.prepare_game_server = not args.shared_game_server
            if zm_game_server is not None:
                lobby.zm_game_server = zm_game_server
            lobby_thread = threading.Thread(target=lobby.serve_forever, daemon=True)
            lobby_thread.start()
            event('lobby_listening', endpoint=f'127.0.0.1:{args.lobby_port}')
            if args.control_port:
                from .control import make_control_server
                try:
                    control = make_control_server(
                        lobby,
                        port=args.control_port,
                        event=event,
                        on_shutdown=lambda: request_shutdown('control'),
                        health_info=lambda: {
                            'ready': bool(getattr(server, 'ready', False)),
                            'auth_port': args.port,
                            'lobby_port': args.lobby_port,
                            'discovery_port': args.discovery_port or args.lobby_port,
                            'stun_port': args.stun_port,
                            'content_port': args.content_port if content is not None else 0,
                            'control_port': args.control_port,
                        },
                    )
                    threading.Thread(target=control.serve_forever, daemon=True).start()
                    event('control_listening', endpoint=f'127.0.0.1:{args.control_port}')
                except OSError as exc:
                    # the client falls back to startgame.trigger
                    event('control_unavailable', port=args.control_port, reason=str(exc))
        if lobby is not None:
            from .steam import start_steam
            server_text = args.game_server.strip().lower()
            connect_line = ('connect ' + args.game_server.strip()
                            if server_text not in ('', 'auto', 'none') else '')
            steam = start_steam(mode=args.steam, p2p_mode=args.steam_p2p, app_id=args.steam_app_id,
                                sdk_dir=args.steam_sdk_dir, extra_dirs=(root.parent,),
                                build=os.environ.get('R1MOD_VERSION') or 'unknown',
                                channel=os.environ.get('R1MOD_CHANNEL') or 'unknown',
                                connect_line=connect_line, account_id=player.user_id, game_lobby=lobby,
                                workdir=Path.cwd(), event=event)
            lobby.steam = steam
            lobby.steam_default_connect = connect_line
            # friends319 asks the worker for its cached Steam list and sends Steam invites there;
            # no SDK call runs on the lobby thread.
            from .lobby import friends_319
            store = friends_319()
            store.steam_friends = steam.friend_list
            store.steam_invite = steam.invite_friend
        elif args.steam != '0':
            event('steam', message='steam: unavailable: this backend has no lobby')
        server.lobby = lobby
        server.ready = True
        record = write_pid_record(root / 'state', args.port)
        event('listening', endpoint=f'127.0.0.1:{args.port}', player=player.name, pid_record=str(record))
        server.serve_forever(poll_interval=0.25)
    except KeyboardInterrupt:
        pass
    finally:
        remove_pid_record(root / 'state', args.port)
        server.server_close()
        if control is not None:
            control.shutdown()
            control.server_close()
        if economy_http is not None:
            economy_http.shutdown()
            economy_http.server_close()
        if content is not None:
            content.shutdown()
            content.server_close()
        if stun is not None:
            stun.stop()
        if master is not None:
            master.stop()
        if discovery is not None:
            discovery.stop()
        if steam is not None:
            steam.stop()
        if lobby is not None:
            if getattr(lobby, 'custom_games', None) is not None:
                lobby.custom_games.close()
            if lobby_thread is not None and lobby_thread.is_alive():
                # shutdown() waits for the serve_forever() thread; it would deadlock if that thread never started
                lobby.shutdown()
                lobby_thread.join(3)
            lobby.server_close()
        log_writer.close()


if __name__ == '__main__':
    main()
