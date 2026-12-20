"""Core domain models and retail 3.19.26.22 economy constants.

Currency IDs and item IDs come exclusively from retail 3.19.26.22 decomp (shard_0011:2943-2982)
and mp_coMarketplaceItems319.csv / mp/item_tok.csv. Unresolved IDs are intentionally omitted.
"""
from dataclasses import dataclass, field
from typing import Dict, List, Optional, Tuple

# Verified retail 3.19.26.22 currencies (shard_0011:2943-2982)
CURRENCY_GP = 1    # @SF_UI_GP
CURRENCY_CP = 2    # @SF_UI_CP
CURRENCY_HP = 8    # @SF_UI_HP
CURRENCY_EHP = 9   # @SF_UI_EHP
DEFAULT_CURRENCIES = (CURRENCY_GP, CURRENCY_CP, CURRENCY_HP, CURRENCY_EHP)
CURRENCY_NAMES = {
    CURRENCY_GP: 'GP',
    CURRENCY_CP: 'CP',
    CURRENCY_HP: 'HP',
    CURRENCY_EHP: 'EHP',
}

# Verified retail 3.19.26.22 consumable / utility item IDs (mp_coMarketplaceItems319.csv)
ITEM_RESPAWN_TOKEN = 50000     # token (MPUI_RESPAWN_TOKEN)
ITEM_RENAME_CARD = 50001       # cnc_token (MPUI_CNCTOKEN_NAME)
ITEM_LOADOUT4 = 60027          # loadout4enable
ITEM_LOADOUT5 = 60028          # loadout5enable
ITEM_REPAIR_KIT = 60134        # repair_kit
ITEM_TEAM_REVIVE = 60207       # teamRevive
ITEM_AMMO_REFILL = 60208       # ammoRefill
ITEM_SUPPLY_BASIC = 60216      # supply_basic
ITEM_SUPPLY_ADVANCED = 60217   # supply_advanced

CONSUMABLE_ITEM_IDS = frozenset((
    ITEM_RESPAWN_TOKEN,
    ITEM_RENAME_CARD,
    ITEM_REPAIR_KIT,
    ITEM_TEAM_REVIVE,
    ITEM_AMMO_REFILL,
    ITEM_SUPPLY_BASIC,
    ITEM_SUPPLY_ADVANCED,
))

# Demonware / retail error codes (store319 / rewards319 / sub_4AFA00)
ERR_TASK_FAILED = 5
ERR_NOT_FOUND = 8001
ERR_INVALID = 8003
ERR_FUNDS = 8007
ERR_CONFLICT = 8009
ERR_MAX_OWNED = 8010
ERR_TOO_MANY_REROLLS = 13950
ERR_STALE = 13951

# Economy modes
MODE_UNLOCK_ALL = 'unlock_all'
MODE_PROGRESSION = 'progression'
VALID_MODES = frozenset((MODE_UNLOCK_ALL, MODE_PROGRESSION))

# Duration tiers (seconds)
DURATION_1D = 86400
DURATION_3D = 259200
DURATION_7D = 604800
DURATION_14D = 1209600
DURATION_30D = 2592000
DURATION_90D = 7776000
STANDARD_DURATIONS = (DURATION_1D, DURATION_3D, DURATION_7D, DURATION_14D, DURATION_30D, DURATION_90D)

# Retail sub_4AFB10 duration_unit default = 5 (seconds)
DURATION_UNIT_SECONDS = 5

# Challenge tiers (order matches retail 3.19 GetChallengesResponse)
CHALLENGE_TIERS = ('pvp_easy', 'pvp_medium', 'pvp_hard', 'pve_easy', 'pve_medium', 'pve_hard')
MAX_DAILY_REROLLS = 3
DAILY_TURN_UTC = 21 * 3600  # 05:00 China time = 21:00 UTC (sub_4F0C40)

MAX_ITEM_ID = 0xFFFE
MAX_SUPPLY_BATCH = 10


class EconomyError(Exception):
    """Domain error carrying a retail-compatible numeric code."""

    def __init__(self, code: int, reason: str, *, details: Optional[dict] = None):
        super().__init__(reason)
        self.code = int(code)
        self.reason = str(reason)
        self.details = details or {}


@dataclass(frozen=True)
class OfferItem:
    item_id: int
    qty: int = 1
    duration_s: Optional[int] = None
    max_owned: int = 1


@dataclass(frozen=True)
class Offer:
    sku_id: int
    name: str
    currency_id: int
    price: int
    items: Tuple[OfferItem, ...]
    product_id: int = 0
    tag: str = ''
    discount_pct: int = 0
    description: str = ''
    version: int = 1


@dataclass(frozen=True)
class LedgerEntry:
    id: int
    tx_key: str
    user_id: int
    currency_id: int
    delta: int
    balance_after: int
    reason: str
    ref_type: str
    ref_id: str
    created_at: int


@dataclass(frozen=True)
class InventoryRow:
    item_id: int
    quantity: int
    xp: int = 0
    expires_at: Optional[int] = None


@dataclass(frozen=True)
class SupplyDropEntry:
    item_id: int
    weight: int
    qty: int = 1
    duration_s: Optional[int] = None
    rarity: str = 'common'
    duplicate_currency_id: int = CURRENCY_GP
    duplicate_amount: int = 100
    featured: bool = False


@dataclass(frozen=True)
class SupplyDropPool:
    drop_id: int
    name: str
    entries: Tuple[SupplyDropEntry, ...]
    slot_count: int = 3
    pity_threshold: int = 30
    dust_currency_id: int = CURRENCY_GP
    dust_requirement: int = 500
    enabled: bool = True
    version: int = 1


@dataclass(frozen=True)
class DailyChallengeDef:
    challenge_id: int
    ref: str
    name_key: str
    desc_key: str
    targets: Tuple[int, ...]
    xp_rewards: Tuple[int, ...]
    gp_rewards: Tuple[int, ...]
    mode_mask: int = 1

    @property
    def is_pve(self) -> bool:
        return bool(self.mode_mask & ~1)

    @property
    def is_pvp(self) -> bool:
        return self.mode_mask == 0 or bool(self.mode_mask & 1)


@dataclass
class BadgeEffect:
    item_id: int
    name: str
    kind: str
    value: float


@dataclass
class BoostSummary:
    xp_mult: float = 1.0
    gp_mult: float = 1.0
    weapon_xp_mult: float = 1.0
    last_stand_extra_time: float = 0.0
    headshot_damage_bonus: float = 0.0
    revivor_damage_reduction: float = 0.0
    melee_damage_bonus: float = 0.0
    active_items: List[int] = field(default_factory=list)

    def to_dict(self) -> Dict[str, object]:
        return {
            'xp_mult': round(self.xp_mult, 4),
            'gp_mult': round(self.gp_mult, 4),
            'weapon_xp_mult': round(self.weapon_xp_mult, 4),
            'last_stand_extra_time': self.last_stand_extra_time,
            'headshot_damage_bonus': self.headshot_damage_bonus,
            'revivor_damage_reduction': self.revivor_damage_reduction,
            'melee_damage_bonus': self.melee_damage_bonus,
            'active_items': list(self.active_items),
        }
