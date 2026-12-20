"""Clean-room, transport-agnostic economy and progression domain for r1xo (CoD Online 3.19.26.22).

Designed so both the local Demonware TCP adapter (local_auth) and dedicated game servers
(r1xo-server) can run against local SQLite today and swap to a remote HTTP/JSON service later
with zero wire-protocol changes.
"""
from .models import (
    CURRENCY_CP,
    CURRENCY_EHP,
    CURRENCY_GP,
    CURRENCY_HP,
    DEFAULT_CURRENCIES,
    ERR_CONFLICT,
    ERR_FUNDS,
    ERR_INVALID,
    ERR_MAX_OWNED,
    ERR_NOT_FOUND,
    ERR_STALE,
    ERR_TASK_FAILED,
    ERR_TOO_MANY_REROLLS,
    ITEM_AMMO_REFILL,
    ITEM_LOADOUT4,
    ITEM_LOADOUT5,
    ITEM_RENAME_CARD,
    ITEM_REPAIR_KIT,
    ITEM_RESPAWN_TOKEN,
    ITEM_SUPPLY_ADVANCED,
    ITEM_SUPPLY_BASIC,
    ITEM_TEAM_REVIVE,
    MODE_PROGRESSION,
    MODE_UNLOCK_ALL,
    EconomyError,
)
from .port import EconomyRepository
from .service import EconomyService
from .sqlite_store import SqliteEconomyRepository

__all__ = [
    'CURRENCY_GP', 'CURRENCY_CP', 'CURRENCY_HP', 'CURRENCY_EHP', 'DEFAULT_CURRENCIES',
    'ERR_TASK_FAILED', 'ERR_NOT_FOUND', 'ERR_INVALID', 'ERR_FUNDS', 'ERR_CONFLICT',
    'ERR_MAX_OWNED', 'ERR_TOO_MANY_REROLLS', 'ERR_STALE',
    'ITEM_RESPAWN_TOKEN', 'ITEM_RENAME_CARD', 'ITEM_LOADOUT4', 'ITEM_LOADOUT5',
    'ITEM_REPAIR_KIT', 'ITEM_TEAM_REVIVE', 'ITEM_AMMO_REFILL',
    'ITEM_SUPPLY_BASIC', 'ITEM_SUPPLY_ADVANCED',
    'MODE_UNLOCK_ALL', 'MODE_PROGRESSION',
    'EconomyError', 'EconomyRepository', 'EconomyService', 'SqliteEconomyRepository',
]
