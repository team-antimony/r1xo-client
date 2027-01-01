"""Local control channel: the game client asks the backend to start a join or a private match and reads back what
happened, instead of dropping startgame.trigger / private_server.txt and hoping.

Transport: TCP on 127.0.0.1 (--control-port, default 20812; the client reads [r1-mod] backend_port). One JSON object
per line each way. A request opens a connection, sends one line, and reads reply lines until the connection closes:

    -> {"op": "join", "host": "1.2.3.4", "port": 28962, "password": "...", "map": "mp_nuked", "mode": "war",
        "hold": true}
    <- {"id": "j3", "state": "queued"}
    <- {"id": "j3", "state": "matchkey_ok"}            (or refused / unreachable / unsupported_mode / failed)
    ... with "hold": the job waits here until {"op": "start", "id": "j3"} on a second connection ...
    <- {"id": "j3", "state": "pushed"}                 (the StartGame went to the client's lobby connection)

    -> {"op": "host_private", "host": "127.0.0.1", "port": 28970, "rcon_password": "...", "map": "mp_nuked",
        "mode": "war", "join_password": "...", "cheats": true}
       (devmap: cheats true, map changes with `devmap`; host: cheats false, `map`, and the server's join password)
    <- queued, then prepared (the room's search put the server on the map) and pushed (the room's StartGame went out)

    -> {"op": "room_choice", "map": "mp_nuked", "mode": "war"}   <- {"state": "set", ...}
       (the room's map and mode for its start, as the menu's room settings name them; cx_ready <map> <mode>)

    -> {"op": "custom_game", "map": "mp_nuked", "mode": "war"}
       (the console's `map`: the next room is readied by the backend and starts on that map and mode, on a custom
       game server started for it with --game-server auto)
    <- queued, then prepared and pushed, as for host_private

    -> {"op": "start", "id": "j3"}      <- {"id": "j3", "state": "started"}
    -> {"op": "cancel", "id": "j3"}     <- {"id": "j3", "state": "cancelled"}
    -> {"op": "status", "id": "j3"}     <- {"id": "j3", "state": <last>, "states": [...]}

Terminal states: pushed, refused, unreachable, unsupported_mode, failed, cancelled. Every state may carry "reason".
The password never appears in a reply or in the event log.
"""
import json
import os
import socket
import socketserver
import threading
import time

DEFAULT_PORT = 20812
TERMINAL = frozenset(['pushed', 'refused', 'unreachable', 'unsupported_mode', 'failed', 'cancelled'])
HOLD_SECONDS = 90.0          # a held join waits this long for its start
PRIVATE_SECONDS = 150.0      # a host_private waits this long for the room's search and StartGame
MAX_LINE = 4096
MAX_JOBS = 64


class Job:
    def __init__(self, job_id, op):
        self.id = job_id
        self.op = op
        self.states = []            # [(time, state, fields)]
        self.cond = threading.Condition()
        self.go = threading.Event()

    def add(self, state, **fields):
        with self.cond:
            if self.done:
                return False
            self.states.append((time.time(), state, {k: v for k, v in fields.items() if v is not None}))
            self.cond.notify_all()
        return True

    @property
    def state(self):
        return self.states[-1][1] if self.states else None

    @property
    def done(self):
        return bool(self.states) and self.states[-1][1] in TERMINAL

    def line(self, index):
        when, state, fields = self.states[index]
        return dict(fields, id=self.id, state=state)

    def wait(self, seen, timeout):
        """Block until there is a state past `seen` or the job is done -> number of states now."""
        with self.cond:
            self.cond.wait_for(lambda: len(self.states) > seen or self.done, timeout)
            return len(self.states)


class Jobs:
    def __init__(self):
        self.lock = threading.Lock()
        self.jobs = {}
        self.counter = 0

    def new(self, op):
        with self.lock:
            self.counter += 1
            job = Job('%s%d' % (op[0], self.counter), op)
            self.jobs[job.id] = job
            while len(self.jobs) > MAX_JOBS:
                self.jobs.pop(next(iter(self.jobs)))
            return job

    def get(self, job_id):
        with self.lock:
            return self.jobs.get(job_id)


def _valid_host(host):
    return isinstance(host, str) and 0 < len(host) < 128 and all(c.isalnum() or c in '.-_:' for c in host)


def _valid_port(port):
    return isinstance(port, int) and 0 < port < 65536


def _valid_name(name):
    return name is None or (isinstance(name, str) and 0 < len(name) < 64 and
                            all(c.isalnum() or c in '_-' for c in name))


def run_join(job, lobby, request, *, fetch=None, hold_seconds=HOLD_SECONDS):
    """The join op, run on the control connection's thread. lobby = the LobbyServer (its active handler sends the
    StartGame)."""
    from . import matchmaking319 as mm
    from .lobby import match_session_result
    host, port = request.get('host'), request.get('port')
    password = request.get('password') or getattr(lobby, 'join_password', '') or ''
    map_name, mode = request.get('map'), request.get('mode')
    event = getattr(lobby, 'event', lambda *a, **k: None)
    if not (_valid_host(host) and _valid_port(port) and _valid_name(map_name) and _valid_name(mode) and
            isinstance(password, str) and len(password) < 64):
        job.add('failed', reason='bad request (host, port, map or mode)')
        return
    if mode in mm.UNSUPPORTED_MODES:
        job.add('unsupported_mode', reason='no server runs gametype %s' % mode)
        return
    job.add('queued')
    # an explicit join is not the devmap: the private record stays, but stops steering rooms
    deactivate_private(lobby)
    state, session, reason = match_session_result(host, port, password, event, fetch=fetch)
    if session is None:
        job.add(state, reason=reason)
        return
    job.add('matchkey_ok', host='%s:%d' % (host, port))
    if request.get('hold'):
        if not job.go.wait(hold_seconds):
            job.add('failed', reason='the client never sent start (room or preload did not finish)')
            return
        if job.done:                # cancelled meanwhile
            return
    handler = active_handler(lobby)
    if handler is None:
        job.add('failed', reason='the game is not connected to the lobby')
        return
    try:
        handler.push_startgame(host, port, session, event, job=job)
    except OSError as exc:
        job.add('failed', reason='lobby connection lost: %s' % exc)
        return
    job.add('pushed', host='%s:%d' % (host, port))


def run_host_private(job, lobby, request, *, timeout=PRIVATE_SECONDS):
    """The host_private op: rooms now start on this server (auto-Ready, prepare_server with devmap). The lobby
    handler adds prepared / pushed / failed to the job as the room's search and StartGame happen."""
    host, port = request.get('host'), request.get('port')
    password = request.get('rcon_password') or ''
    join_password = request.get('join_password') or ''
    cheats = request.get('cheats', True) is not False
    map_name, mode = request.get('map'), request.get('mode')
    if not (_valid_host(host) and _valid_port(port) and _valid_name(map_name) and _valid_name(mode) and
            isinstance(password, str) and len(password) < 64 and isinstance(join_password, str) and
            len(join_password) < 64):
        job.add('failed', reason='bad request (host, port, map or mode)')
        return
    with lobby.private_lock:
        pending = getattr(lobby, 'custom_record', None)
        if pending and pending.get('active'):
            pending['active'] = False
            if pending.get('job'):
                pending['job'].add('cancelled', reason='a devmap / host replaced it')
        old = lobby.private_record
        if old and old.get('job') and old['job'] is not job:
            old['job'].add('cancelled', reason='a newer devmap replaced it')
        lobby.private_record = {'server': (host, port), 'password': password,
                                'choice': (map_name, mode) if map_name and mode else None,
                                'job': job, 'active': True, 'time': time.time(),
                                'join_password': join_password, 'cheats': cheats}
    job.add('queued', host='%s:%d' % (host, port))
    deadline = time.monotonic() + timeout
    seen = len(job.states)
    while not job.done and time.monotonic() < deadline:
        seen = job.wait(seen, max(0.0, deadline - time.monotonic()))
    if not job.done:
        job.add('failed', reason='no room started on the private server within %d s' % timeout)
    # The record steers only the room this request was for. Left active, every later room (a custom game in the
    # menu) was auto-readied and sent to the old host server on its map while the client loaded the room's own map:
    # "BSP missing" for Terminal against a Nuketown host (2026-11-26). The record stays for its rcon password.
    with lobby.private_lock:
        record = lobby.private_record
        if record and record.get('job') is job:
            record['active'] = False
            lobby.private_inactive_since = time.time()


def run_custom_game(job, lobby, request, *, timeout=PRIVATE_SECONDS):
    """The custom_game op (the console's `map <map> [mode]`, an IW4x-style private match): the next room this game
    makes is readied by the backend and starts on map / mode, on the custom game server started for it
    (--game-server auto, custom_server.py) or on an owned --game-server. The lobby handler adds prepared / pushed /
    failed as the room's search and StartGame happen."""
    from . import matchmaking319 as mm
    map_name, mode = request.get('map'), request.get('mode')
    if not (map_name and mode and _valid_name(map_name) and _valid_name(mode)):
        job.add('failed', reason='bad request (map or mode)')
        return
    if mode in mm.UNSUPPORTED_MODES:
        job.add('unsupported_mode', reason='no server runs gametype %s' % mode)
        return
    if not (getattr(lobby, 'game_server', None) or getattr(lobby, 'custom_games', None)):
        job.add('failed', reason='no game server: game_server_319 is none (set it to auto)')
        return
    # a custom game is not the devmap / host server: that record stops steering rooms
    deactivate_private(lobby)
    with lobby.private_lock:
        old = getattr(lobby, 'custom_record', None)
        if old and old.get('job') and old['job'] is not job:
            old['job'].add('cancelled', reason='a newer map command replaced it')
        lobby.custom_record = {'choice': (map_name, mode), 'job': job, 'active': True, 'time': time.time()}
    job.add('queued', map=map_name, mode=mode)
    deadline = time.monotonic() + timeout
    seen = len(job.states)
    while not job.done and time.monotonic() < deadline:
        seen = job.wait(seen, max(0.0, deadline - time.monotonic()))
    if not job.done:
        job.add('failed', reason='no room started within %d s' % timeout)
    with lobby.private_lock:
        record = getattr(lobby, 'custom_record', None)
        if record and record.get('job') is job:
            record['active'] = False


def custom_record(lobby):
    """The active custom_game record ({'choice', 'job'}) or None."""
    lock = getattr(lobby, 'private_lock', None)
    if lock is None:
        return None
    with lock:
        record = getattr(lobby, 'custom_record', None)
    return record if record and record.get('active') else None


def consume_custom_record(lobby):
    """Return and deactivate the active custom_game record so a timed-out 21/5 cannot hijack the next menu room."""
    lock = getattr(lobby, 'private_lock', None)
    if lock is None:
        return None
    with lock:
        record = getattr(lobby, 'custom_record', None)
        if not (record and record.get('active')):
            return None
        record['active'] = False
        return dict(record)


def deactivate_private(lobby):
    lock = getattr(lobby, 'private_lock', None)
    if lock is None:
        return
    with lock:
        lobby.private_inactive_since = time.time()
        record = lobby.private_record
        if record:
            record['active'] = False
        pending = getattr(lobby, 'custom_record', None)
        if pending and pending.get('active'):
            pending['active'] = False
            if pending.get('job'):
                pending['job'].add('cancelled', reason='another join replaced it')


def active_handler(lobby):
    with lobby.sessions_lock:
        return getattr(lobby, 'active', None)


class ControlHandler(socketserver.StreamRequestHandler):
    def handle(self):
        self.connection.settimeout(5)
        try:
            raw = self.rfile.readline(MAX_LINE + 1)
            if not raw or len(raw) > MAX_LINE:
                return self.send({'state': 'failed', 'reason': 'empty or oversized request'})
            request = json.loads(raw)
            if not isinstance(request, dict):
                raise ValueError('not an object')
        except (ValueError, OSError):
            return self.send({'state': 'failed', 'reason': 'not a JSON object line'})
        op = request.get('op')
        control = self.server
        lobby = control.lobby
        if op == 'health':
            info = {}
            provider = getattr(control, 'health_info', None)
            if callable(provider):
                try:
                    extra = provider()
                    if isinstance(extra, dict):
                        info.update(extra)
                except Exception:
                    pass
            info.setdefault('ready', True)
            info['state'] = 'ok'
            info['pid'] = os.getpid()
            info['lobby_connected'] = active_handler(lobby) is not None if lobby is not None else False
            return self.send(info)
        if op == 'shutdown':
            on_shutdown = getattr(control, 'on_shutdown', None)
            if not callable(on_shutdown):
                return self.send({'state': 'failed', 'reason': 'shutdown not supported'})
            self.send({'state': 'shutting_down', 'pid': os.getpid()})
            threading.Thread(target=on_shutdown, name='control-shutdown', daemon=True).start()
            return
        if op in ('start', 'cancel', 'status'):
            job = control.jobs.get(request.get('id'))
            if job is None:
                return self.send({'id': request.get('id'), 'state': 'failed', 'reason': 'no such job'})
            if op == 'start':
                job.go.set()
                return self.send({'id': job.id, 'state': 'started'})
            if op == 'cancel':
                job.add('cancelled', reason='cancelled by the client')
                job.go.set()
                return self.send({'id': job.id, 'state': 'cancelled'})
            reply = job.line(-1) if job.states else {'id': job.id, 'state': None}
            reply['states'] = [s for _, s, _ in job.states]
            return self.send(reply)
        if op == 'room_choice' and lobby is not None:
            # the room's map and mode, as the menu's room settings message names them (cx_ready <map> <mode>: a room
            # made without the menu names none, and a custom game's own server needs them)
            map_name, mode = request.get('map'), request.get('mode')
            if not (map_name and mode and _valid_name(map_name) and _valid_name(mode)):
                return self.send({'state': 'failed', 'reason': 'bad map or mode'})
            handler = active_handler(lobby)
            if handler is None:
                return self.send({'state': 'failed', 'reason': 'the game is not connected to the lobby'})
            handler.room_choice = (map_name, mode)
            control.event('room_choice', source='control', map=map_name, mode=mode)
            return self.send({'state': 'set', 'map': map_name, 'mode': mode})
        if op == 'room_options' and lobby is not None:
            try:
                cheats = 1 if int(request.get('cheats', 0)) != 0 else 0
                bots = max(0, min(17, int(request.get('bots', 0))))
                botfill = max(0, min(18, int(request.get('botfill', 0))))
                legacy = 1 if int(request.get('legacy', 0)) != 0 else 0
            except (TypeError, ValueError):
                return self.send({'state': 'failed', 'reason': 'bad numeric room option'})
            diff = str(request.get('bot_difficulty', 'regular')).lower()
            if diff not in ('recruit', 'regular', 'hardened', 'veteran'):
                diff = 'regular'
            opts = {'cheats': cheats, 'bots': bots, 'botfill': botfill, 'bot_difficulty': diff}
            # older clients send no legacy field: leave the server's own setting alone
            if 'legacy' in request:
                opts['legacy'] = legacy
            lobby.custom_room_options = opts
            from .lobby import save_room_options
            save_room_options(getattr(lobby, 'room_options_path', None), opts)
            control.event('room_options', source='control', **opts)
            target, applied = _apply_room_options(lobby, opts)
            if target:
                control.event('room_options_applied', source='control',
                              target='%s:%d' % target, applied=applied, **opts)
                return self.send(dict(opts, state='set', target='%s:%d' % target, applied=applied))
            return self.send(dict(opts, state='set'))
        if op == 'get_room_options' and lobby is not None:
            saved = getattr(lobby, 'custom_room_options', None) or {}
            opts = {
                'cheats': 1 if saved.get('cheats') else 0,
                'bots': max(0, min(17, int(saved.get('bots', 0)))),
                'botfill': max(0, min(18, int(saved.get('botfill', 0)))),
                'bot_difficulty': saved.get('bot_difficulty') if saved.get('bot_difficulty') in (
                    'recruit', 'regular', 'hardened', 'veteran') else 'regular',
                'legacy': 1 if saved.get('legacy') else 0,
            }
            return self.send(dict(opts, state='ok'))
        if op == 'inventory_get' and lobby is not None:
            from .lobby import economy_319
            handler = active_handler(lobby)
            player = getattr(handler, 'player', None) or getattr(getattr(lobby, 'auth', None), 'player', None)
            if player is None:
                return self.send({'state': 'failed', 'reason': 'no active player'})
            eco = economy_319()
            inv = {r.item_id: r.quantity for r in eco.get_inventory(player.user_id)}
            if 'item_id' in request:
                try:
                    iid = int(request['item_id'])
                except (TypeError, ValueError):
                    return self.send({'state': 'failed', 'reason': 'bad item_id'})
                return self.send({'state': 'ok', 'item_id': iid, 'quantity': int(inv.get(iid, 0))})
            return self.send({'state': 'ok', 'items': {str(k): int(v) for k, v in inv.items()}})
        if op == 'inventory_set' and lobby is not None:
            from .lobby import economy_319
            handler = active_handler(lobby)
            player = getattr(handler, 'player', None) or getattr(getattr(lobby, 'auth', None), 'player', None)
            if player is None:
                return self.send({'state': 'failed', 'reason': 'no active player'})
            try:
                iid = int(request['item_id'])
                qty = int(request['quantity'])
            except (KeyError, TypeError, ValueError):
                return self.send({'state': 'failed', 'reason': 'bad item_id or quantity'})
            res = economy_319().set_item_quantity(player.user_id, iid, qty, reason='stats_editor')
            control.event('control_inventory_set', player=player.name, **res)
            return self.send(dict(res, state='ok'))
        if op == 'inventory_adjust' and lobby is not None:
            from .lobby import economy_319
            handler = active_handler(lobby)
            player = getattr(handler, 'player', None) or getattr(getattr(lobby, 'auth', None), 'player', None)
            if player is None:
                return self.send({'state': 'failed', 'reason': 'no active player'})
            try:
                iid = int(request['item_id'])
                delta = int(request['delta'])
            except (KeyError, TypeError, ValueError):
                return self.send({'state': 'failed', 'reason': 'bad item_id or delta'})
            res = economy_319().adjust_item_quantity(player.user_id, iid, delta, reason='stats_editor_delta')
            control.event('control_inventory_adjust', player=player.name, **res)
            return self.send(dict(res, state='ok'))
        if op == 'rcon' and lobby is not None:
            cmd = request.get('cmd')
            if not (isinstance(cmd, str) and 0 < len(cmd) <= 1024 and '\n' not in cmd and '\r' not in cmd):
                return self.send({'state': 'failed', 'reason': 'bad rcon command'})
            try:
                wait_ms = max(100, min(45000, int(request.get('wait_ms', 3000))))
            except (TypeError, ValueError):
                wait_ms = 3000
            target, password = _owned_rcon_target(lobby)
            if not target or not password:
                return self.send({'state': 'no_owned_server'})
            got, reply_text = _exec_rcon_udp(target, password, cmd, wait_ms)
            control.event('control_rcon', target='%s:%d' % target, cmd=cmd.split(' ', 1)[0], got=got)
            return self.send({'state': 'ok', 'target': '%s:%d' % target, 'got': got, 'reply': reply_text})
        if op not in ('join', 'host_private', 'custom_game') or lobby is None:
            return self.send({'state': 'failed', 'reason': 'unknown op' if lobby else 'no lobby in this backend'})
        job = control.jobs.new(op)
        control.event('control_request', op=op, id=job.id, host=request.get('host'), port=request.get('port'),
                      map=request.get('map'), mode=request.get('mode'), hold=bool(request.get('hold')),
                      password=bool(request.get('password') or request.get('rcon_password')))
        runner = {'join': run_join, 'host_private': run_host_private, 'custom_game': run_custom_game}[op]
        worker = threading.Thread(target=self._run, args=(runner, job, lobby, request), daemon=True)
        worker.start()
        # stream the job's states until it ends or the client goes away
        self.connection.settimeout(None)
        seen = 0
        while True:
            count = job.wait(seen, 1.0)
            for index in range(seen, count):
                if not self.send(job.line(index)):
                    return
            seen = count
            if job.done and seen == len(job.states):
                break

    def _run(self, runner, job, lobby, request):
        try:
            runner(job, lobby, request, **self.server.runner_options.get(runner.__name__, {}))
        except Exception as exc:        # never leave the client waiting
            job.add('failed', reason='backend error: %r' % exc)
        finally:
            self.server.event('control_job_done', id=job.id, op=job.op, states=[s for _, s, _ in job.states])

    def send(self, obj):
        try:
            self.wfile.write((json.dumps(obj, ensure_ascii=True) + '\n').encode('ascii'))
            self.wfile.flush()
            return True
        except OSError:
            return False


class ControlServer(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True


def _owned_rcon_target(lobby):
    """Return ((host, port), rcon_password) for an owned private / custom-game server, or (None, '').

    When the player's active lobby session is connected to a non-owned external server, returns (None, '') even if an
    idle warm custom-game worker is running locally, so cx_rcon continues targeting the external server.
    """
    from .lobby import custom_games, rcon_password_for
    lock = getattr(lobby, 'private_lock', None)
    record = getattr(lobby, 'private_record', None)
    if lock is not None:
        with lock:
            record = dict(record) if record else None
    custom = custom_games(lobby)
    handler = active_handler(lobby)
    match_server = getattr(handler, 'match_server', None) if handler is not None else None
    if match_server is not None:
        m_addr = tuple(match_server)
        if custom is not None and custom.owns(m_addr) and getattr(custom, 'password', ''):
            return m_addr, custom.password
        if record and tuple(record['server']) == m_addr and record.get('password'):
            return m_addr, record['password']
        return None, ''
    if record and record.get('active') and record.get('password'):
        return tuple(record['server']), record['password']
    if custom is not None and callable(getattr(custom, 'alive', None)) and custom.alive():
        addr = getattr(custom, 'addr', None)
        if addr:
            target = tuple(addr)
            return target, rcon_password_for(lobby, target)
    return None, ''


def _exec_rcon_udp(target, password, command, wait_ms=3000):
    """Send one UDP rcon command and collect 'print\\n' reply datagrams -> (got_reply, text)."""
    chunks = []
    got = False
    payload = b'\xff\xff\xff\xff' + ('rcon %s %s\n' % (password, command)).encode('utf-8')
    try:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
            sock.settimeout(0.25)
            sock.sendto(payload, tuple(target))
            deadline = time.monotonic() + (wait_ms / 1000.0)
            while time.monotonic() < deadline:
                try:
                    data, _ = sock.recvfrom(4096)
                except socket.timeout:
                    if got:
                        break
                    continue
                if len(data) > 4 and data[:4] == b'\xff\xff\xff\xff':
                    body = data[4:]
                    if body.startswith(b'print\n'):
                        body = body[6:]
                    chunks.append(body.decode('utf-8', 'replace'))
                    got = True
                    deadline = time.monotonic() + 0.3
    except OSError:
        return False, ''
    return got, ''.join(chunks)


def _apply_room_options(lobby, opts):
    """Send the Advanced Options to an owned server that is already running.

    The room's own server may exist before its StartGame (a devmap / host
    private server, or an on-demand custom server). Settings changed after the
    server started must not wait for the next match. Returns (address, sent
    command count), or (None, 0) when no owned server is up.
    """
    from . import matchmaking319 as mm
    from .lobby import custom_games, room_option_commands, rcon_password_for
    lock = getattr(lobby, 'private_lock', None)
    record = getattr(lobby, 'private_record', None)
    if lock is not None:
        with lock:
            record = dict(record) if record else None
    target = password = None
    if record and record.get('active'):
        target, password = tuple(record['server']), record.get('password') or ''
    else:
        custom = custom_games(lobby)
        addr = getattr(custom, 'addr', None) if custom is not None else None
        if addr:
            target = tuple(addr)
            password = rcon_password_for(lobby, target)
    if not target:
        return None, 0
    commands = room_option_commands(opts)
    sent = sum(1 for line in commands if mm.send_rcon(target, password, line))
    return target, sent


def make_control_server(lobby, *, port=DEFAULT_PORT, event=None, runner_options=None,
                        on_shutdown=None, health_info=None):
    """Bound to 127.0.0.1 only: anything that can reach it can start joins for this player."""
    server = ControlServer(('127.0.0.1', port), ControlHandler)
    server.lobby = lobby
    server.jobs = Jobs()
    server.event = event or (lambda *args, **kwargs: None)
    server.runner_options = runner_options or {}
    server.on_shutdown = on_shutdown
    server.health_info = health_info
    if lobby is not None:
        lobby.control = server
    return server


def request(port, obj, *, timeout=5.0):
    """Test / tool helper: send one request -> list of reply objects (until the backend closes)."""
    replies = []
    with socket.create_connection(('127.0.0.1', port), timeout=timeout) as sock:
        sock.sendall((json.dumps(obj) + '\n').encode('utf-8'))
        stream = sock.makefile('rb')
        for raw in stream:
            replies.append(json.loads(raw))
    return replies
