"""Optional Steam adapter (identity, presence, friends-only lobby, invites).

See ``docs/STEAM.md``. Importing this package does not load a Valve library;
``SteamService.start()`` does that on its worker thread and fails soft.
"""
from .client import SteamService, parse_mode, start_steam
from .invites import InviteError, parse_connect_line, read_join_request, route_join, validate_join_request
from .loader import (DLL_NAME, GameLobbyJoinRequested, LobbyCreated, SteamApi, SteamUnavailable, find_steam_api,
                     pe_machine, validate_sdk_json)
from .lobby import BUILD_KEY, CHANNEL_KEY, CONNECT_KEY, LobbySession
from .presence import Presence

__all__ = [
    'BUILD_KEY', 'CHANNEL_KEY', 'CONNECT_KEY', 'DLL_NAME', 'GameLobbyJoinRequested', 'InviteError', 'LobbyCreated',
    'LobbySession', 'Presence', 'SteamApi', 'SteamService', 'SteamUnavailable', 'find_steam_api',
    'parse_connect_line', 'parse_mode', 'pe_machine', 'read_join_request', 'route_join', 'start_steam',
    'validate_join_request', 'validate_sdk_json',
]
