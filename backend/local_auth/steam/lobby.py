"""The one friends-only Steam lobby r1xo publishes at startup.

Lobby data carries the build marker (``r1xo``) and, when a concrete game server
address is configured, the join line (``connect``). The lobby is created on the
worker thread through the manual-dispatch pump; ``LobbyCreated_t`` arrives as a
callback, so ``on_created`` is called from the same thread.
"""
import ctypes

from .loader import (LOBBY_CREATED_CALLBACK, LOBBY_TYPE_FRIENDS_ONLY, RESULT_OK, LobbyCreated,
                     SteamUnavailable)

BUILD_KEY = 'r1xo'
CHANNEL_KEY = 'r1xo_channel'
CONNECT_KEY = 'connect'
MODE_KEY = 'r1xo_mode'
HOST_STEAMID_KEY = 'r1xo_host_steamid'
PORT_KEY = 'r1xo_port'
MAP_KEY = 'r1xo_map'
GAMETYPE_KEY = 'r1xo_gametype'
PING_LOC_KEY = 'r1xo_ping_loc'
MAX_MEMBERS = 18


def decode(struct_type, payload):
    """Interpret one callback payload as ``struct_type``; None when it is short."""
    if not payload or len(payload) < ctypes.sizeof(struct_type):
        return None
    return struct_type.from_buffer_copy(payload)


class LobbySession:
    def __init__(self, api, *, build, channel='unknown', connect=None, max_members=MAX_MEMBERS):
        self.api = api
        self.build = str(build)
        self.channel = str(channel)
        self.connect = str(connect or '')
        self.max_members = int(max_members)
        self.lobby_id = 0
        self.call = 0
        self.error = None

    def create(self):
        self.call = self.api.create_lobby(LOBBY_TYPE_FRIENDS_ONLY, self.max_members)
        return self.call

    def on_created(self, payload):
        """Handle LobbyCreated_t; -> True when the lobby is usable."""
        created = decode(LobbyCreated, payload)
        if created is None:
            self.error = 'short LobbyCreated_t'
            return False
        if created.m_eResult != RESULT_OK or not created.m_ulSteamIDLobby:
            self.error = 'CreateLobby failed (result %d)' % created.m_eResult
            return False
        self.lobby_id = int(created.m_ulSteamIDLobby)
        self.publish()
        return True

    def publish(self):
        """Publish the build and the current join line; -> bool."""
        if not self.lobby_id:
            return False
        ok = self.api.set_lobby_data(self.lobby_id, BUILD_KEY, self.build)
        ok = self.api.set_lobby_data(self.lobby_id, CHANNEL_KEY, self.channel) and ok
        if self.connect:
            ok = self.api.set_lobby_data(self.lobby_id, CONNECT_KEY, self.connect) and ok
        else:
            # an empty value deletes the key, so a stale address cannot be read
            ok = self.api.set_lobby_data(self.lobby_id, CONNECT_KEY, '') and ok
        return ok

    def set_connect(self, connect):
        connect = str(connect or '')
        if connect == self.connect:
            return False
        self.connect = connect
        if self.lobby_id:
            self.publish()
        return True

    def invite(self, friend_id):
        if not self.lobby_id:
            raise SteamUnavailable('no lobby yet')
        return self.api.invite_user(self.lobby_id, int(friend_id))

    def leave(self):
        if self.lobby_id:
            self.api.leave_lobby(self.lobby_id)
            self.lobby_id = 0

    def owner(self, lobby_id=None):
        return self.api.lobby_owner(self.lobby_id if lobby_id is None else int(lobby_id))

    def members(self, lobby_id=None):
        return self.api.lobby_members(self.lobby_id if lobby_id is None else int(lobby_id))

    def data(self, key, lobby_id=None):
        return self.api.get_lobby_data(self.lobby_id if lobby_id is None else int(lobby_id), key)

    def publish_p2p_room(self, host_steam_id, game_port, *, map_name='', gametype='', ping_loc=''):
        """Advertise this lobby as a Steam P2P custom room (no port forwarding required)."""
        if not self.lobby_id:
            return False
        ok = self.api.set_lobby_data(self.lobby_id, MODE_KEY, 'p2p')
        ok = self.api.set_lobby_data(self.lobby_id, HOST_STEAMID_KEY, str(int(host_steam_id))) and ok
        ok = self.api.set_lobby_data(self.lobby_id, PORT_KEY, str(int(game_port))) and ok
        ok = self.api.set_lobby_data(self.lobby_id, MAP_KEY, str(map_name or '')) and ok
        ok = self.api.set_lobby_data(self.lobby_id, GAMETYPE_KEY, str(gametype or '')) and ok
        ok = self.api.set_lobby_data(self.lobby_id, PING_LOC_KEY, str(ping_loc or '')) and ok
        return ok

    def clear_p2p_room(self):
        """Remove P2P custom room metadata from this lobby."""
        if not self.lobby_id:
            return False
        ok = True
        for key in (MODE_KEY, HOST_STEAMID_KEY, PORT_KEY, MAP_KEY, GAMETYPE_KEY, PING_LOC_KEY):
            ok = self.api.set_lobby_data(self.lobby_id, key, '') and ok
        return ok


__all__ = ['BUILD_KEY', 'CHANNEL_KEY', 'CONNECT_KEY', 'MODE_KEY', 'HOST_STEAMID_KEY', 'PORT_KEY',
           'MAP_KEY', 'GAMETYPE_KEY', 'PING_LOC_KEY', 'MAX_MEMBERS', 'LobbySession',
           'LOBBY_CREATED_CALLBACK', 'decode']
