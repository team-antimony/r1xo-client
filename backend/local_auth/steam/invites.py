"""Invite-to-join validation and routing.

A Steam lobby's ``connect`` value is untrusted text. It is accepted only in one
strict shape and only from this player's own lobby or from that lobby's owner,
and only when the lobby carries this build's ``r1xo`` marker. An accepted line
becomes an ordinary backend join through ``control.run_join`` (match key, then
the client's existing StartGame push); nothing here executes a console command.
"""
import re
import threading

from .lobby import (BUILD_KEY, CHANNEL_KEY, CONNECT_KEY, HOST_STEAMID_KEY, MODE_KEY,
                    PING_LOC_KEY, PORT_KEY)

DEFAULT_PORT = 28960
MAX_HOST = 253
MAX_PASSWORD = 63

# connect <host>[:<port>] [password] -- single spaces, no extra tokens.
_CONNECT = re.compile(
    r'connect ([A-Za-z0-9._-]{1,%d})(?::([0-9]{1,5}))?(?: ([A-Za-z0-9._~!@#%%*+=?/-]{1,%d}))?\Z'
    % (MAX_HOST, MAX_PASSWORD)
)
_FORBIDDEN = set('\r\n\t\x00;"\'\\`$()<>|&^')


class InviteError(ValueError):
    """A join line or lobby was refused; the message is safe to log."""


def parse_connect_line(text):
    """Strictly parse ``connect host[:port] [password]`` -> dict.

    Raises InviteError with a reason that never repeats the rejected value.
    """
    if not isinstance(text, str) or not text:
        raise InviteError('empty connect line')
    if len(text) > 400:
        raise InviteError('connect line is too long')
    if any(ch in _FORBIDDEN for ch in text):
        raise InviteError('connect line contains a forbidden character')
    match = _CONNECT.match(text)
    if not match:
        raise InviteError('connect line is not "connect host[:port] [password]"')
    host, port_text, password = match.groups()
    port = int(port_text) if port_text else DEFAULT_PORT
    if not 0 < port < 65536:
        raise InviteError('port is out of range')
    return {'host': host, 'port': port, 'password': password or ''}


def validate_join_request(*, lobby_data, build, channel, lobby_id, friend_id, owner_id, our_lobby_id=0):
    """Validate untrusted lobby data for a GameLobbyJoinRequested -> join request."""
    marker = lobby_data.get(BUILD_KEY) or ''
    if marker != build:
        raise InviteError('lobby build does not match this client')
    if (lobby_data.get(CHANNEL_KEY) or '') != channel:
        raise InviteError('lobby channel does not match this client')
    if not our_lobby_id or int(lobby_id) != int(our_lobby_id):
        if int(friend_id) != int(owner_id):
            raise InviteError('invite is not from the lobby owner')
    mode = str(lobby_data.get(MODE_KEY) or '').strip().lower()
    if mode == 'p2p':
        raw_host = str(lobby_data.get(HOST_STEAMID_KEY) or '').strip()
        if not raw_host.isdigit() or int(raw_host) <= 0:
            raise InviteError('p2p lobby missing host steam id')
        host_sid = int(raw_host)
        if owner_id and host_sid != int(owner_id):
            raise InviteError('p2p host steam id does not match lobby owner')
        raw_port = str(lobby_data.get(PORT_KEY) or '').strip()
        remote_port = int(raw_port) if raw_port.isdigit() else DEFAULT_PORT
        if not (0 < remote_port < 65536):
            remote_port = DEFAULT_PORT
        raw_ping_loc = str(lobby_data.get(PING_LOC_KEY) or '').strip()
        ping_loc = '' if any(ch in _FORBIDDEN for ch in raw_ping_loc) else raw_ping_loc[:512]
        return {
            'mode': 'p2p',
            'host_steam_id': host_sid,
            'remote_port': remote_port,
            'host': '127.0.0.1',
            'port': remote_port,
            'password': '',
            'ping_loc': ping_loc,
            'lobby_id': str(int(lobby_id)),
            'friend_id': str(int(friend_id)),
        }
    request = parse_connect_line(lobby_data.get(CONNECT_KEY) or '')
    request['lobby_id'] = str(int(lobby_id))
    request['friend_id'] = str(int(friend_id))
    return request


def read_join_request(api, lobby_id, *, build, channel, friend_id, our_lobby_id=0):
    """Read a lobby's data and validate it (used on the worker)."""
    data = {
        BUILD_KEY: api.get_lobby_data(lobby_id, BUILD_KEY),
        CHANNEL_KEY: api.get_lobby_data(lobby_id, CHANNEL_KEY),
        CONNECT_KEY: api.get_lobby_data(lobby_id, CONNECT_KEY),
        MODE_KEY: api.get_lobby_data(lobby_id, MODE_KEY),
        HOST_STEAMID_KEY: api.get_lobby_data(lobby_id, HOST_STEAMID_KEY),
        PORT_KEY: api.get_lobby_data(lobby_id, PORT_KEY),
        PING_LOC_KEY: api.get_lobby_data(lobby_id, PING_LOC_KEY),
    }
    owner = api.lobby_owner(lobby_id)
    return validate_join_request(lobby_data=data, build=build, channel=channel, lobby_id=lobby_id,
                                 friend_id=friend_id, owner_id=owner, our_lobby_id=our_lobby_id)


def _default_runner(job, lobby, request):
    from .. import control
    control.run_join(job, lobby, request)


def route_join(lobby, request, *, event=None, runner=None):
    """Run a validated join on its own thread through the control/join path.

    ``runner(job, lobby, request)`` is the seam tests use; production calls
    ``control.run_join``. Returns the job immediately.
    """
    from .. import control
    event = event or (lambda *args, **kwargs: None)
    jobs = getattr(getattr(lobby, 'control', None), 'jobs', None)
    job = jobs.new('steam_join') if jobs is not None else control.Job('steam1', 'steam_join')
    runner = runner or _default_runner

    def run():
        try:
            runner(job, lobby, request)
        except Exception as exc:                     # never leave the job open / crash the worker
            job.add('failed', reason='steam join: %r' % exc)
        finally:
            last = job.states[-1] if job.states else None
            event('steam_join_done', id=job.id, state=last[1] if last else None,
                  target='%s:%d' % (request['host'], request['port']),
                  reason=(last[2].get('reason') if last else None))

    threading.Thread(target=run, name='steam-join', daemon=True).start()
    event('steam_join_accepted', id=job.id, target='%s:%d' % (request['host'], request['port']),
          lobby=request.get('lobby_id'))
    return job
