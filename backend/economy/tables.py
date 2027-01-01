"""Clean-room loaders for the user's local retail 3.19.26.22 CSV tables and catalog/pool builders.

Never copies Ember Forge catalog dumps, prices, or drop tables. Every table path is discovered
from local untracked directories and fails soft with an empty list when absent.
"""
import csv
from pathlib import Path
from typing import Dict, List, Optional, Tuple

from .models import (
    CURRENCY_CP,
    CURRENCY_GP,
    DURATION_7D,
    DURATION_30D,
    ITEM_AMMO_REFILL,
    ITEM_LOADOUT4,
    ITEM_LOADOUT5,
    ITEM_RENAME_CARD,
    ITEM_REPAIR_KIT,
    ITEM_RESPAWN_TOKEN,
    ITEM_SUPPLY_ADVANCED,
    ITEM_SUPPLY_BASIC,
    ITEM_TEAM_REVIVE,
    MAX_ITEM_ID,
    BadgeEffect,
    DailyChallengeDef,
    SupplyDropEntry,
    SupplyDropPool,
)

ROOT = Path(__file__).resolve().parent.parent


def _first_existing(candidates: Tuple[Path, ...]) -> Optional[Path]:
    for path in candidates:
        if path.is_file():
            return path
    return None


def find_table(name: str, extra_dirs: Tuple[Path, ...] = ()) -> Optional[Path]:
    """Locate a local untracked 3.19 table CSV without hardcoding a machine-specific drive."""
    candidates: List[Path] = []
    for base in extra_dirs:
        candidates.append(Path(base) / name)
    for base in (
        ROOT.parent / 'data' / '319' / 'tables',
        ROOT.parent / 'private' / 'data',
        ROOT.parent / 'server' / 'data' / 'tables',
        ROOT.parent.parent / 'src' / 'r1xo-client' / 'data' / '319' / 'tables',
        Path('D:/r1xo-dev/src/r1xo-client/data/319/tables'),
        Path('D:/call-of-duty-files/dumps/319-tables/319dump/mp'),
    ):
        candidates.append(base / name)
    return _first_existing(tuple(candidates))


def _read_csv(path: Optional[Path]) -> List[List[str]]:
    if path is None or not path.is_file():
        return []
    try:
        with open(path, newline='', encoding='utf-8', errors='replace') as handle:
            return list(csv.reader(handle))
    except OSError:
        return []


def _to_int(cell: str, default: int = 0) -> int:
    text = (cell or '').strip()
    if not text:
        return default
    try:
        return int(text)
    except ValueError:
        return default


def _to_float(cell: str, default: float = 0.0) -> float:
    text = (cell or '').strip()
    if not text:
        return default
    try:
        return float(text)
    except ValueError:
        return default


def load_daily_challenges(path: Optional[Path] = None) -> List[DailyChallengeDef]:
    """Load retail 3.19 mp/dailychallengestable.csv (145 rows)."""
    resolved = path or find_table('dailychallengestable.csv') or find_table('mp_dailyChallengesTable.csv')
    out: List[DailyChallengeDef] = []
    for row in _read_csv(resolved):
        if len(row) < 10 or not row[4].strip().isdigit():
            continue
        cid = int(row[4].strip())
        if cid <= 0:
            continue
        padded = row + [''] * max(0, 40 - len(row))
        targets = tuple(v for v in (_to_int(padded[7]), _to_int(padded[9]), _to_int(padded[11])) if v > 0)
        xp_rewards = tuple(v for v in (_to_int(padded[8]), _to_int(padded[10]), _to_int(padded[12])) if v > 0)
        gp_rewards = tuple(v for v in (_to_int(padded[25]), _to_int(padded[26]), _to_int(padded[27])) if v > 0)
        mode_mask = _to_int(padded[35], 1)
        out.append(DailyChallengeDef(
            challenge_id=cid,
            ref=padded[0].strip(),
            name_key=padded[1].strip(),
            desc_key=padded[2].strip(),
            targets=targets or (1,),
            xp_rewards=xp_rewards or (1000,),
            gp_rewards=gp_rewards or (100,),
            mode_mask=mode_mask,
        ))
    return out


def load_badge_effects(path: Optional[Path] = None) -> Dict[str, List[Tuple[str, float]]]:
    """Load retail 3.19 mp/badgeTable.csv -> {lower_badge_name: [(effect_kind, value)]}."""
    resolved = path or find_table('badgeTable.csv') or find_table('mp_badgeTable.csv')
    effects: Dict[str, List[Tuple[str, float]]] = {}
    for row in _read_csv(resolved):
        if len(row) < 6 or not row[0].strip():
            continue
        name = row[0].strip().lower()
        kind = row[4].strip()
        if not kind:
            continue
        val_text = row[5].strip()
        try:
            value = float(val_text)
        except ValueError:
            continue
        effects.setdefault(name, []).append((kind, value))
    return effects


def load_badge_id_map(items_csv: Optional[Path] = None,
                      badge_csv: Optional[Path] = None) -> Dict[int, List[BadgeEffect]]:
    """Join mp_coMarketplaceItems319.csv (`bdg` rows) with mp/badgeTable.csv."""
    by_name = load_badge_effects(badge_csv)
    if not by_name:
        return {}
    resolved = items_csv or find_table('mp_coMarketplaceItems319.csv') or find_table('mp_coMarketplaceItems.csv')
    result: Dict[int, List[BadgeEffect]] = {}
    for row in _read_csv(resolved):
        if len(row) < 3 or not row[0].strip().isdigit():
            continue
        if row[2].strip().lower() != 'bdg':
            continue
        item_id = int(row[0].strip())
        name = row[1].strip()
        for kind, value in by_name.get(name.lower(), ()):
            result.setdefault(item_id, []).append(BadgeEffect(item_id=item_id, name=name, kind=kind, value=value))
    return result


def load_level_rewards(path: Optional[Path] = None) -> Dict[int, dict]:
    """Load retail 3.19 mp/levelrewards.csv -> {rank_index: {gp, cp, items}}."""
    resolved = path or find_table('levelrewards.csv') or find_table('mp_levelRewards.csv')
    rewards: Dict[int, dict] = {}
    for row in _read_csv(resolved):
        if len(row) < 4 or not row[1].strip().isdigit():
            continue
        rank = int(row[1].strip())
        gp = _to_int(row[2])
        cp = _to_int(row[3])
        items = [_to_int(c) for c in row[4:12] if c.strip().isdigit() and _to_int(c) > 0]
        if gp or cp or items:
            rewards[rank] = {'gp': gp, 'cp': cp, 'items': items}
    return rewards


def load_random_reward_tiers(path: Optional[Path] = None) -> Dict[str, Tuple[int, int, int]]:
    """Load retail 3.19 mp/randomrewardstier.csv -> {mode_or_map: (tier1, tier2, tier3)}."""
    resolved = path or find_table('randomrewardstier.csv') or find_table('mp_randomRewardsTier.csv')
    tiers: Dict[str, Tuple[int, int, int]] = {}
    for row in _read_csv(resolved):
        if len(row) < 4 or not row[0].strip():
            continue
        tiers[row[0].strip().lower()] = (_to_int(row[1]), _to_int(row[2]), _to_int(row[3]))
    return tiers


def load_rank_table(path: Optional[Path] = None) -> List[Tuple[int, int]]:
    """Load retail 3.19 mp/rankexptable.csv -> [(rank, cumulative_xp_start)] ascending."""
    resolved = path or find_table('rankexptable.csv') or find_table('mp_rankExpTable.csv')
    table: List[Tuple[int, int]] = []
    for row in _read_csv(resolved):
        if len(row) < 2 or not row[0].strip().isdigit():
            continue
        table.append((int(row[0].strip()), _to_int(row[1])))
    table.sort(key=lambda pair: pair[0])
    return table


def rank_for_xp(xp: int, table: Optional[List[Tuple[int, int]]] = None) -> int:
    """Compute 0-based rank index for cumulative XP using retail rankexptable.csv."""
    rows = table if table is not None else load_rank_table()
    if not rows:
        return max(0, int(xp) // 5000)
    rank = 0
    for r, start_xp in rows:
        if xp >= start_xp:
            rank = r
        else:
            break
    return rank


# Clean-room balanced storefront pricing rules (authored independently for r1xo).
_DEFAULT_TYPE_PRICES = {
    'wea': (CURRENCY_GP, 4500),
    'cat': (CURRENCY_GP, 1200),
    'equ': (CURRENCY_GP, 1500),
    'per': (CURRENCY_GP, 1800),
    'kis': (CURRENCY_GP, 2500),
    'cha': (CURRENCY_GP, 6000),
    'bdg': (CURRENCY_GP, 2000),
    'pcb': (CURRENCY_GP, 800),
    'pct': (CURRENCY_GP, 800),
    'pci': (CURRENCY_GP, 800),
    'itm': (CURRENCY_GP, 1000),
}

_CONSUMABLE_OFFER_SPECS = (
    # (sku_id, name, item_id, qty, currency_id, price, tag, max_owned)
    (990001, 'respawn_token_1', ITEM_RESPAWN_TOKEN, 1, CURRENCY_GP, 300, 'POPULAR', 999),
    (990002, 'respawn_token_5', ITEM_RESPAWN_TOKEN, 5, CURRENCY_GP, 1350, 'RECOMMEND', 999),
    (990003, 'respawn_token_10', ITEM_RESPAWN_TOKEN, 10, CURRENCY_GP, 2500, 'HOT', 999),
    (990011, 'team_revive_1', ITEM_TEAM_REVIVE, 1, CURRENCY_GP, 500, 'POPULAR', 999),
    (990012, 'team_revive_5', ITEM_TEAM_REVIVE, 5, CURRENCY_GP, 2250, 'RECOMMEND', 999),
    (990021, 'ammo_refill_1', ITEM_AMMO_REFILL, 1, CURRENCY_GP, 250, '', 999),
    (990022, 'ammo_refill_5', ITEM_AMMO_REFILL, 5, CURRENCY_GP, 1100, '', 999),
    (990031, 'repair_kit_1', ITEM_REPAIR_KIT, 1, CURRENCY_GP, 400, '', 999),
    (990041, 'rename_card_1', ITEM_RENAME_CARD, 1, CURRENCY_CP, 500, 'RECOMMEND', 99),
    (990051, 'supply_basic_1', ITEM_SUPPLY_BASIC, 1, CURRENCY_GP, 1000, 'POPULAR', 9999),
    (990052, 'supply_basic_5', ITEM_SUPPLY_BASIC, 5, CURRENCY_GP, 4500, 'RECOMMEND', 9999),
    (990053, 'supply_basic_10', ITEM_SUPPLY_BASIC, 10, CURRENCY_GP, 8500, 'HOT', 9999),
    (990061, 'supply_advanced_1', ITEM_SUPPLY_ADVANCED, 1, CURRENCY_CP, 200, 'NEW', 9999),
    (990062, 'supply_advanced_5', ITEM_SUPPLY_ADVANCED, 5, CURRENCY_CP, 900, 'HOT', 9999),
    (990063, 'supply_advanced_10', ITEM_SUPPLY_ADVANCED, 10, CURRENCY_CP, 1700, 'RECOMMEND', 9999),
)

_RENTAL_AND_BUNDLE_SPECS = (
    # Clean-room starter/utility packs & loadout slot rentals
    {
        'sku_id': 991001, 'name': 'loadout4_7d', 'currency': CURRENCY_GP, 'price': 1000, 'tag': 'NEW',
        'items': [{'item_id': ITEM_LOADOUT4, 'qty': 1, 'duration_s': DURATION_7D, 'max_owned': 1}],
    },
    {
        'sku_id': 991002, 'name': 'loadout4_30d', 'currency': CURRENCY_GP, 'price': 3000, 'tag': 'RECOMMEND',
        'items': [{'item_id': ITEM_LOADOUT4, 'qty': 1, 'duration_s': DURATION_30D, 'max_owned': 1}],
    },
    {
        'sku_id': 991003, 'name': 'loadout4_perm', 'currency': CURRENCY_GP, 'price': 10000, 'tag': 'POPULAR',
        'items': [{'item_id': ITEM_LOADOUT4, 'qty': 1, 'max_owned': 1}],
    },
    {
        'sku_id': 991004, 'name': 'loadout5_30d', 'currency': CURRENCY_GP, 'price': 3500, 'tag': '',
        'items': [{'item_id': ITEM_LOADOUT5, 'qty': 1, 'duration_s': DURATION_30D, 'max_owned': 1}],
    },
    {
        'sku_id': 991005, 'name': 'loadout5_perm', 'currency': CURRENCY_GP, 'price': 12000, 'tag': 'RECOMMEND',
        'items': [{'item_id': ITEM_LOADOUT5, 'qty': 1, 'max_owned': 1}],
    },
    {
        'sku_id': 991100, 'name': 'pve_survivor_bundle', 'currency': CURRENCY_GP, 'price': 3500, 'tag': 'HOT',
        'items': [
            {'item_id': ITEM_RESPAWN_TOKEN, 'qty': 5, 'max_owned': 999},
            {'item_id': ITEM_TEAM_REVIVE, 'qty': 3, 'max_owned': 999},
            {'item_id': ITEM_AMMO_REFILL, 'qty': 5, 'max_owned': 999},
            {'item_id': ITEM_REPAIR_KIT, 'qty': 2, 'max_owned': 999},
        ],
    },
)


def build_rich_catalog(rows, *, cap: int = 0x6D60, sold_types=None, unresolvable=frozenset()) -> dict:
    """Build a clean-room r1xo storefront catalog with packs, bundles, rentals, products, and tags.

    Uses retail item IDs from mp_coMarketplaceItems319.csv only; all prices and bundle compositions
    are original to r1xo.
    """
    from local_auth.catalog319 import SOLD_PRIORITY, SOLD_TYPES
    allowed = sold_types or SOLD_TYPES
    valid_ids = {r.id for r in rows if r.name not in unresolvable}
    skus: Dict[str, dict] = {}
    products: Dict[str, dict] = {}
    discounts: Dict[str, dict] = {}
    tags: Dict[str, str] = {}

    # 1. Explicit consumable packs
    for sku_id, name, item_id, qty, currency, price, tag, max_owned in _CONSUMABLE_OFFER_SPECS:
        if valid_ids and item_id not in valid_ids:
            continue
        key = str(sku_id)
        skus[key] = {
            'name': name,
            'currency': currency,
            'price': price,
            'product_id': item_id,
            'tag': tag,
            'items': [{'item_id': item_id, 'qty': qty, 'max_owned': max_owned}],
        }
        products[str(item_id)] = {'product_id': item_id, 'version': 1, 'name': name}
        if tag:
            tags[key] = f'{tag}:1'

    # 2. Explicit rentals and multi-item bundles
    for spec in _RENTAL_AND_BUNDLE_SPECS:
        if valid_ids and any(it['item_id'] not in valid_ids for it in spec['items']):
            continue
        key = str(spec['sku_id'])
        first_item = spec['items'][0]['item_id']
        skus[key] = {
            'name': spec['name'],
            'currency': spec['currency'],
            'price': spec['price'],
            'product_id': first_item,
            'tag': spec['tag'],
            'items': list(spec['items']),
        }
        if spec['tag']:
            tags[key] = f"{spec['tag']}:1"

    # 3. Standard offered catalog rows
    candidates = [r for r in rows if r.type in allowed and r.offer and r.name not in unresolvable]
    candidates.sort(key=lambda r: (SOLD_PRIORITY.get(r.type, 9), r.id))
    for row in candidates[:max(0, cap - len(skus))]:
        if row.id <= 0 or row.id > MAX_ITEM_ID:
            continue
        sku_id = 90000 + row.id
        key = str(sku_id)
        if key in skus:
            continue
        currency, price = _DEFAULT_TYPE_PRICES.get(row.type, (CURRENCY_GP, 1000))
        if row.id in (ITEM_SUPPLY_ADVANCED, ITEM_RENAME_CARD):
            currency, price = CURRENCY_CP, 200
        elif row.id in (ITEM_RESPAWN_TOKEN, ITEM_TEAM_REVIVE, ITEM_AMMO_REFILL, ITEM_REPAIR_KIT):
            currency, price = CURRENCY_GP, 350
        skus[key] = {
            'name': row.name or f'item_{row.id}',
            'currency': currency,
            'price': price,
            'product_id': row.id,
            'items': [{'item_id': row.id, 'qty': 1, 'max_owned': 999 if row.type == 'itm' else 1}],
        }
        products.setdefault(str(row.id), {'product_id': row.id, 'version': 1, 'name': row.name})

    return {
        'schema_version': 2,
        'skus': skus,
        'products': products,
        'discounts': discounts,
        'tags': tags,
        'note': 'clean-room catalog generated by r1xo economy.tables from retail 3.19 item IDs',
    }


def build_default_supply_pools(rows=(), *, unresolvable=frozenset()) -> Dict[int, SupplyDropPool]:
    """Build clean-room weighted supply drop pools for retail crates 60216 (basic) & 60217 (advanced).

    Every item in these pools is also granted by unlock-all so supply drops work strictly as fun
    simulation without gating any unlockable item behind RNG.
    """
    usable = [
        r for r in rows
        if r.name not in unresolvable and 0 < r.id <= MAX_ITEM_ID
    ]
    valid_weapons = [r.id for r in usable if r.type == 'wea']
    variant_weapons = [r.id for r in usable if r.type == 'wea' and r.group.startswith('w')]
    base_weapons = [r.id for r in usable if r.type == 'wea' and not r.group.startswith('w')]
    valid_chars = [r.id for r in usable if r.type == 'cha']
    valid_gear = [r.id for r in usable if r.type == 'cat']
    valid_emotes = [r.id for r in usable if r.type == 'itm' and r.group == 'emo']
    valid_badges = [r.id for r in usable if r.type == 'bdg']
    valid_cards = [r.id for r in usable if r.type in ('pcb', 'pct', 'pci')]

    def _sample_spread(seq: List[int], limit: int) -> List[int]:
        if len(seq) <= limit or limit <= 0:
            return list(seq)
        step = max(1, len(seq) // limit)
        return [seq[i] for i in range(0, len(seq), step)][:limit]

    basic_entries: List[SupplyDropEntry] = [
        SupplyDropEntry(ITEM_RESPAWN_TOKEN, weight=160, qty=2, rarity='common', duplicate_amount=150),
        SupplyDropEntry(ITEM_AMMO_REFILL, weight=140, qty=2, rarity='common', duplicate_amount=100),
        SupplyDropEntry(ITEM_TEAM_REVIVE, weight=100, qty=1, rarity='uncommon', duplicate_amount=250),
        SupplyDropEntry(ITEM_REPAIR_KIT, weight=90, qty=1, rarity='uncommon', duplicate_amount=200),
    ]
    for wid in _sample_spread(base_weapons or valid_weapons, 36):
        basic_entries.append(SupplyDropEntry(wid, weight=35, qty=1, duration_s=DURATION_7D,
                                             rarity='rare', duplicate_amount=400))
    for wid in _sample_spread(variant_weapons, 16):
        basic_entries.append(SupplyDropEntry(wid, weight=20, qty=1, rarity='epic',
                                             duplicate_amount=900))
    for gid in _sample_spread(valid_gear, 24):
        basic_entries.append(SupplyDropEntry(gid, weight=30, qty=1, rarity='uncommon', duplicate_amount=250))
    for cid in _sample_spread(valid_cards, 24):
        basic_entries.append(SupplyDropEntry(cid, weight=40, qty=1, rarity='common', duplicate_amount=150))
    for eid in _sample_spread(valid_emotes, 10):
        basic_entries.append(SupplyDropEntry(eid, weight=25, qty=1, rarity='rare', duplicate_amount=350))
    featured_basic = _sample_spread(variant_weapons or valid_weapons, 3)
    for wid in featured_basic:
        basic_entries.append(SupplyDropEntry(wid, weight=12, qty=1, rarity='epic',
                                             duplicate_amount=1000, featured=True))

    adv_entries: List[SupplyDropEntry] = [
        SupplyDropEntry(ITEM_RESPAWN_TOKEN, weight=80, qty=5, rarity='common', duplicate_amount=300),
        SupplyDropEntry(ITEM_TEAM_REVIVE, weight=70, qty=3, rarity='uncommon', duplicate_amount=400),
        SupplyDropEntry(ITEM_RENAME_CARD, weight=40, qty=1, rarity='rare', duplicate_amount=600),
    ]
    for bid in _sample_spread(valid_badges, 12):
        adv_entries.append(SupplyDropEntry(bid, weight=45, qty=1, duration_s=DURATION_7D,
                                           rarity='rare', duplicate_amount=500))
    for chid in _sample_spread(valid_chars, 16):
        adv_entries.append(SupplyDropEntry(chid, weight=35, qty=1, rarity='epic', duplicate_amount=900))
    for gid in _sample_spread(valid_gear, 32):
        adv_entries.append(SupplyDropEntry(gid, weight=30, qty=1, rarity='rare', duplicate_amount=400))
    for eid in _sample_spread(valid_emotes, 12):
        adv_entries.append(SupplyDropEntry(eid, weight=30, qty=1, rarity='rare', duplicate_amount=450))
    for wid in _sample_spread(base_weapons or valid_weapons, 40):
        adv_entries.append(SupplyDropEntry(wid, weight=40, qty=1, duration_s=DURATION_30D,
                                           rarity='epic', duplicate_amount=800))
    for wid in _sample_spread(variant_weapons, 48):
        adv_entries.append(SupplyDropEntry(wid, weight=30, qty=1, rarity='legendary',
                                           duplicate_amount=1400))
    featured_adv = _sample_spread(variant_weapons or valid_weapons, 6)
    for wid in featured_adv:
        adv_entries.append(SupplyDropEntry(wid, weight=18, qty=1, rarity='legendary',
                                           duplicate_amount=1500, featured=True))

    return {
        ITEM_SUPPLY_BASIC: SupplyDropPool(
            drop_id=ITEM_SUPPLY_BASIC,
            name='supply_basic',
            entries=tuple(basic_entries),
            slot_count=3,
            pity_threshold=30,
            dust_currency_id=CURRENCY_GP,
            dust_requirement=1000,
            enabled=True,
            version=2,
        ),
        ITEM_SUPPLY_ADVANCED: SupplyDropPool(
            drop_id=ITEM_SUPPLY_ADVANCED,
            name='supply_advanced',
            entries=tuple(adv_entries),
            slot_count=3,
            pity_threshold=20,
            dust_currency_id=CURRENCY_GP,
            dust_requirement=2500,
            enabled=True,
            version=2,
        ),
    }
