"""Transport-agnostic economy and progression domain service.

All business rules live here — independent of Demonware TCP framing or HTTP JSON serialization.
"""
import hashlib
import json
import random
import time
import uuid
from typing import Callable, Dict, List, Optional, Tuple

from .models import (
    CHALLENGE_TIERS,
    CONSUMABLE_ITEM_IDS,
    CURRENCY_CP,
    CURRENCY_EHP,
    CURRENCY_GP,
    CURRENCY_HP,
    DAILY_TURN_UTC,
    DURATION_UNIT_SECONDS,
    ERR_CONFLICT,
    ERR_FUNDS,
    ERR_INVALID,
    ERR_MAX_OWNED,
    ERR_NOT_FOUND,
    ERR_STALE,
    ERR_TASK_FAILED,
    ERR_TOO_MANY_REROLLS,
    ITEM_LOADOUT4,
    ITEM_LOADOUT5,
    ITEM_RENAME_CARD,
    ITEM_SUPPLY_ADVANCED,
    ITEM_SUPPLY_BASIC,
    MAX_DAILY_REROLLS,
    MAX_ITEM_ID,
    MAX_SUPPLY_BATCH,
    MODE_PROGRESSION,
    MODE_UNLOCK_ALL,
    VALID_MODES,
    BoostSummary,
    DailyChallengeDef,
    EconomyError,
    InventoryRow,
    SupplyDropEntry,
    SupplyDropPool,
)
from .port import EconomyRepository
from .tables import (
    load_badge_id_map,
    load_daily_challenges,
    load_level_rewards,
    load_random_reward_tiers,
    load_rank_table,
    rank_for_xp,
)

# Safe signed-int32 ceiling for non-depleting infinite wallets (EA319_WALLET is int32).
INFINITE_CURRENCY = 999_999_999
DEFAULT_WALLET_UNLOCK_ALL = {
    CURRENCY_GP: INFINITE_CURRENCY,
    CURRENCY_CP: INFINITE_CURRENCY,
    CURRENCY_HP: INFINITE_CURRENCY,
    CURRENCY_EHP: INFINITE_CURRENCY,
}
DEFAULT_WALLET_PROGRESSION = {
    CURRENCY_GP: 5000,
    CURRENCY_CP: 500,
    CURRENCY_HP: 0,
    CURRENCY_EHP: 0,
}
FALLBACK_CHALLENGE_POOL = tuple(range(1, 31))


def challenge_window(now: int) -> Tuple[int, int]:
    """(start, end) unix seconds for the client's 21:00 UTC challenge turnover (sub_4F0C40)."""
    start = (int(now) - DAILY_TURN_UTC) // 86400 * 86400 + DAILY_TURN_UTC
    return start, start + 86400


def _pick_challenge_id(user_id: int, day_start: int, tier: str, pool: Tuple[int, ...],
                       salt: int = 0, exclude=()) -> int:
    choices = [cid for cid in pool if cid not in exclude] or list(pool)
    digest = hashlib.sha256(f'{user_id}|{day_start}|{tier}|{salt}'.encode()).digest()
    return choices[int.from_bytes(digest[:4], 'little') % len(choices)]


def _normalize_duration_and_expiry(now: int, have: Optional[InventoryRow],
                                   duration_s: Optional[int], qty: int,
                                   max_owned: Optional[int] = None) -> Tuple[int, Optional[int], int]:
    """Compute (quantity_after, expires_at, granted_delta) respecting permanent & rental stacking."""
    if duration_s is not None and int(duration_s) > 0:
        dur = int(duration_s) * max(1, int(qty))
        if have and have.expires_at is None and have.quantity > 0:
            # Already owned permanently; rental does not downgrade it.
            return have.quantity, None, 0
        start = max(now, have.expires_at) if (have and have.expires_at and have.expires_at > now) else now
        return max(1, have.quantity if have else 1), start + dur, 1

    # Permanent or stackable consumable
    is_perm_upgrade = bool(have and have.expires_at is not None and have.expires_at > now)
    current = 0 if is_perm_upgrade else (have.quantity if (have and (have.expires_at is None or have.expires_at > now)) else 0)
    if max_owned is not None and max_owned > 0 and current + qty > max_owned:
        raise EconomyError(ERR_MAX_OWNED, f'exceeds max_owned {max_owned}',
                           details={'current': current, 'requested': qty, 'max_owned': max_owned})
    return current + qty, None, qty


class EconomyService:
    """Core domain service coordinating wallet ledger, inventory, purchases, supply drops,
    daily challenges, boost computation, and match-report ingestion."""

    def __init__(
        self,
        repo: EconomyRepository,
        *,
        mode: str = MODE_UNLOCK_ALL,
        catalog_provider: Optional[Callable[[], dict]] = None,
        seed_items_provider: Optional[Callable[[], List[int]]] = None,
        blocked_items_provider: Optional[Callable[[], List[int]]] = None,
        seed_wallet: Optional[Dict[int, int]] = None,
        seed_policy_version: int = 2,
        supply_pools: Optional[Dict[int, SupplyDropPool]] = None,
        supply_drops_enabled: bool = False,
        daily_challenges: Optional[List[DailyChallengeDef]] = None,
        badge_map: Optional[dict] = None,
        level_rewards: Optional[dict] = None,
        reward_tiers: Optional[dict] = None,
        rank_table: Optional[list] = None,
        rng: Optional[random.Random] = None,
        clock: Optional[Callable[[], float]] = None,
        on_progression_updated: Optional[Callable[[int, dict], None]] = None,
    ):
        if mode not in VALID_MODES:
            raise ValueError(f'unsupported economy mode: {mode!r}')
        self.repo = repo
        self.mode = mode
        self._catalog_provider = catalog_provider or (lambda: {})
        self._seed_items_provider = seed_items_provider or (lambda: [])
        self._blocked_items_provider = blocked_items_provider or (lambda: [])
        if seed_wallet is not None:
            self.seed_wallet = dict(seed_wallet)
        elif mode == MODE_PROGRESSION:
            self.seed_wallet = dict(DEFAULT_WALLET_PROGRESSION)
        else:
            self.seed_wallet = dict(DEFAULT_WALLET_UNLOCK_ALL)
        self.seed_policy_version = int(seed_policy_version)
        self.supply_pools: Dict[int, SupplyDropPool] = dict(supply_pools or {})
        self.supply_drops_enabled = bool(supply_drops_enabled)
        self._daily_defs: Dict[int, DailyChallengeDef] = {}
        defs = daily_challenges if daily_challenges is not None else load_daily_challenges()
        for d in defs:
            self._daily_defs[d.challenge_id] = d
        self._badge_map = badge_map if badge_map is not None else load_badge_id_map()
        self._level_rewards = level_rewards if level_rewards is not None else load_level_rewards()
        self._reward_tiers = reward_tiers if reward_tiers is not None else load_random_reward_tiers()
        self._rank_table = rank_table if rank_table is not None else load_rank_table()
        self._rng = rng or random.SystemRandom()
        self._clock = clock or time.time
        self._on_progression_updated = on_progression_updated

    def _now(self, now: Optional[int] = None) -> int:
        return int(self._clock() if now is None else now)

    def _ensure_seeded(self, tx, user_id: int, now: int) -> None:
        current = self.repo.get_seed_policy(tx, user_id)
        if current is not None and current == (self.seed_policy_version, self.mode):
            return
        blocked = self._blocked_items_provider()
        if blocked:
            self.repo.prune_items(tx, blocked)
        for cur_id, bal in sorted(self.seed_wallet.items()):
            if self.mode == MODE_UNLOCK_ALL:
                cur_bal = self.repo.get_balance(tx, user_id, cur_id)
                if cur_bal < bal:
                    self.repo.set_balance(tx, user_id, cur_id, bal)
            else:
                self.repo.seed_balance_if_absent(tx, user_id, cur_id, bal)
        if self.mode == MODE_UNLOCK_ALL:
            for item_id in self._seed_items_provider():
                qty = 99 if item_id in CONSUMABLE_ITEM_IDS else 1
                self.repo.seed_item_if_absent(tx, user_id, item_id, qty, 0, None, now)
        self.repo.set_seed_policy(tx, user_id, self.seed_policy_version, self.mode)

    # ---------- Wallet & Append-Only Ledger ----------
    def get_wallet(self, user_id: int, *, now: Optional[int] = None) -> List[Tuple[int, int]]:
        ts = self._now(now)
        with self.repo.transaction() as tx:
            self._ensure_seeded(tx, user_id, ts)
            rows = self.repo.list_balances(tx, user_id)
            if self.mode == MODE_UNLOCK_ALL:
                return [(c, max(b, INFINITE_CURRENCY)) for c, b in rows]
            return rows

    def get_ledger(self, user_id: int, *, currency_id: Optional[int] = None,
                   limit: int = 50, now: Optional[int] = None) -> List[dict]:
        ts = self._now(now)
        with self.repo.transaction() as tx:
            self._ensure_seeded(tx, user_id, ts)
            entries = self.repo.list_ledger(tx, user_id, currency_id=currency_id, limit=limit)
            return [
                {
                    'id': e.id, 'tx_key': e.tx_key, 'currency_id': e.currency_id,
                    'delta': e.delta, 'balance_after': e.balance_after,
                    'reason': e.reason, 'ref_type': e.ref_type, 'ref_id': e.ref_id,
                    'created_at': e.created_at,
                }
                for e in entries
            ]

    def credit_currency(self, user_id: int, currency_id: int, amount: int, *,
                        tx_key: Optional[str] = None, reason: str = 'credit',
                        ref_type: str = '', ref_id: str = '', now: Optional[int] = None) -> dict:
        if amount <= 0:
            raise EconomyError(ERR_INVALID, 'credit amount must be positive')
        ts = self._now(now)
        key = tx_key or f'credit:{uuid.uuid4()}'
        with self.repo.transaction() as tx:
            self._ensure_seeded(tx, user_id, ts)
            cached = self.repo.get_idempotency(tx, 'ledger', key, user_id)
            if cached:
                return json.loads(cached[1])
            before = self.repo.get_balance(tx, user_id, currency_id)
            if self.mode == MODE_UNLOCK_ALL:
                after = max(before, INFINITE_CURRENCY)
                self.repo.set_balance(tx, user_id, currency_id, after)
                result = {'tx_key': key, 'currency_id': int(currency_id),
                          'balance_before': before, 'delta': 0, 'balance_after': after,
                          'infinite': True}
                self.repo.save_idempotency(tx, 'ledger', key, user_id, 0, json.dumps(result), ts)
                return result
            after = before + int(amount)
            self.repo.set_balance(tx, user_id, currency_id, after)
            self.repo.append_ledger(tx, tx_key=key, user_id=user_id, currency_id=currency_id,
                                    delta=int(amount), balance_after=after, reason=reason,
                                    ref_type=ref_type, ref_id=ref_id, now=ts)
            result = {'tx_key': key, 'currency_id': int(currency_id),
                      'balance_before': before, 'delta': int(amount), 'balance_after': after}
            self.repo.save_idempotency(tx, 'ledger', key, user_id, 0, json.dumps(result), ts)
            return result

    def debit_currency(self, user_id: int, currency_id: int, amount: int, *,
                       tx_key: Optional[str] = None, reason: str = 'debit',
                       ref_type: str = '', ref_id: str = '', now: Optional[int] = None) -> dict:
        if amount <= 0:
            raise EconomyError(ERR_INVALID, 'debit amount must be positive')
        ts = self._now(now)
        key = tx_key or f'debit:{uuid.uuid4()}'
        with self.repo.transaction() as tx:
            self._ensure_seeded(tx, user_id, ts)
            cached = self.repo.get_idempotency(tx, 'ledger', key, user_id)
            if cached:
                return json.loads(cached[1])
            before = self.repo.get_balance(tx, user_id, currency_id)
            if self.mode == MODE_UNLOCK_ALL:
                after = max(before, INFINITE_CURRENCY)
                self.repo.set_balance(tx, user_id, currency_id, after)
                result = {'tx_key': key, 'currency_id': int(currency_id),
                          'balance_before': before, 'delta': 0, 'balance_after': after,
                          'infinite': True}
                self.repo.save_idempotency(tx, 'ledger', key, user_id, 0, json.dumps(result), ts)
                return result
            if before < amount:
                raise EconomyError(ERR_FUNDS, 'insufficient funds',
                                   details={'balance': before, 'price': int(amount)})
            after = before - int(amount)
            self.repo.set_balance(tx, user_id, currency_id, after)
            self.repo.append_ledger(tx, tx_key=key, user_id=user_id, currency_id=currency_id,
                                    delta=-int(amount), balance_after=after, reason=reason,
                                    ref_type=ref_type, ref_id=ref_id, now=ts)
            result = {'tx_key': key, 'currency_id': int(currency_id),
                      'balance_before': before, 'delta': -int(amount), 'balance_after': after}
            self.repo.save_idempotency(tx, 'ledger', key, user_id, 0, json.dumps(result), ts)
            return result

    def transfer_currency(self, from_user: int, to_user: int, currency_id: int, amount: int, *,
                          tx_key: Optional[str] = None, reason: str = 'transfer',
                          now: Optional[int] = None) -> dict:
        if amount <= 0 or from_user == to_user:
            raise EconomyError(ERR_INVALID, 'invalid transfer')
        ts = self._now(now)
        key = tx_key or f'xfer:{uuid.uuid4()}'
        with self.repo.transaction() as tx:
            self._ensure_seeded(tx, from_user, ts)
            self._ensure_seeded(tx, to_user, ts)
            cached = self.repo.get_idempotency(tx, 'transfer', key, from_user)
            if cached:
                return json.loads(cached[1])
            src_before = self.repo.get_balance(tx, from_user, currency_id)
            dst_before = self.repo.get_balance(tx, to_user, currency_id)
            if self.mode == MODE_UNLOCK_ALL:
                src_after = max(src_before, INFINITE_CURRENCY)
                dst_after = max(dst_before, INFINITE_CURRENCY)
                self.repo.set_balance(tx, from_user, currency_id, src_after)
                self.repo.set_balance(tx, to_user, currency_id, dst_after)
                result = {
                    'tx_key': key, 'currency_id': int(currency_id), 'amount': int(amount),
                    'from_balance_after': src_after, 'to_balance_after': dst_after,
                    'infinite': True,
                }
                self.repo.save_idempotency(tx, 'transfer', key, from_user, 0, json.dumps(result), ts)
                return result
            if src_before < amount:
                raise EconomyError(ERR_FUNDS, 'insufficient funds',
                                   details={'balance': src_before, 'amount': int(amount)})
            src_after = src_before - int(amount)
            dst_after = dst_before + int(amount)
            self.repo.set_balance(tx, from_user, currency_id, src_after)
            self.repo.set_balance(tx, to_user, currency_id, dst_after)
            self.repo.append_ledger(tx, tx_key=f'{key}:out', user_id=from_user, currency_id=currency_id,
                                    delta=-int(amount), balance_after=src_after, reason=reason,
                                    ref_type='transfer_to', ref_id=str(to_user), now=ts)
            self.repo.append_ledger(tx, tx_key=f'{key}:in', user_id=to_user, currency_id=currency_id,
                                    delta=int(amount), balance_after=dst_after, reason=reason,
                                    ref_type='transfer_from', ref_id=str(from_user), now=ts)
            result = {
                'tx_key': key, 'currency_id': int(currency_id), 'amount': int(amount),
                'from_balance_after': src_after, 'to_balance_after': dst_after,
            }
            self.repo.save_idempotency(tx, 'transfer', key, from_user, 0, json.dumps(result), ts)
            return result

    def refund_currency(self, user_id: int, currency_id: int, amount: int, *,
                        orig_tx_key: str, reason: str = 'refund', now: Optional[int] = None) -> dict:
        return self.credit_currency(
            user_id, currency_id, amount,
            tx_key=f'refund:{orig_tx_key}', reason=reason,
            ref_type='refund', ref_id=orig_tx_key, now=now,
        )

    # ---------- Inventory & Consumables ----------
    def get_inventory(self, user_id: int, *, now: Optional[int] = None) -> List[InventoryRow]:
        ts = self._now(now)
        with self.repo.transaction() as tx:
            self._ensure_seeded(tx, user_id, ts)
            rows = self.repo.list_inventory(tx, user_id)
        return [r for r in rows if r.item_id <= MAX_ITEM_ID and (r.expires_at is None or r.expires_at > ts)]

    def get_item_count(self, user_id: int, item_id: int, *, now: Optional[int] = None) -> int:
        ts = self._now(now)
        with self.repo.transaction() as tx:
            self._ensure_seeded(tx, user_id, ts)
            row = self.repo.get_item(tx, user_id, item_id)
            if not row or (row.expires_at is not None and row.expires_at <= ts):
                return 0
            return row.quantity

    def has_loadout_slot(self, user_id: int, slot: int, *, now: Optional[int] = None) -> bool:
        if slot <= 3:
            return True
        if slot == 4:
            return self.mode == MODE_UNLOCK_ALL or self.get_item_count(user_id, ITEM_LOADOUT4, now=now) > 0
        if slot == 5:
            return self.mode == MODE_UNLOCK_ALL or self.get_item_count(user_id, ITEM_LOADOUT5, now=now) > 0
        return False

    def get_boosts(self, user_id: int, *, now: Optional[int] = None) -> BoostSummary:
        ts = self._now(now)
        summary = BoostSummary()
        if not self._badge_map:
            return summary
        for row in self.get_inventory(user_id, now=ts):
            effects = self._badge_map.get(row.item_id)
            if not effects:
                continue
            summary.active_items.append(row.item_id)
            for eff in effects:
                if eff.kind == 'xpboost':
                    summary.xp_mult += eff.value
                elif eff.kind == 'gpboost':
                    summary.gp_mult += eff.value
                elif eff.kind == 'weaponxpboost':
                    summary.weapon_xp_mult += eff.value
                elif eff.kind == 'lastStandExtraTime':
                    summary.last_stand_extra_time += eff.value
                elif eff.kind == 'headshotDamageMultiplier':
                    summary.headshot_damage_bonus += eff.value
                elif eff.kind == 'revivorDamageReduction':
                    summary.revivor_damage_reduction = max(summary.revivor_damage_reduction, eff.value)
                elif eff.kind == 'meleeDamageMultiplier':
                    summary.melee_damage_bonus += eff.value
        return summary

    def consume_item(self, user_id: int, item_id: int, qty: int = 1, *,
                     tx_key: str, match_id: str = '', reason: str = 'in_match_consume',
                     now: Optional[int] = None) -> dict:
        if qty <= 0 or qty > 100:
            raise EconomyError(ERR_INVALID, 'invalid consume quantity')
        if not tx_key:
            raise EconomyError(ERR_INVALID, 'tx_key is required')
        ts = self._now(now)
        with self.repo.transaction() as tx:
            self._ensure_seeded(tx, user_id, ts)
            existing = self.repo.get_consumable_hold(tx, tx_key)
            if existing is not None:
                if existing['user_id'] != user_id or existing['item_id'] != item_id or existing['qty'] != qty:
                    raise EconomyError(ERR_CONFLICT, 'tx_key reused with different parameters')
                cur = self.repo.get_item(tx, user_id, item_id)
                return {
                    'tx_key': tx_key, 'ok': True, 'idempotent': True,
                    'state': existing['state'], 'item_id': item_id, 'qty': qty,
                    'remaining': cur.quantity if cur else 0,
                }
            row = self.repo.get_item(tx, user_id, item_id)
            have = row.quantity if (row and (row.expires_at is None or row.expires_at > ts)) else 0
            if self.mode == MODE_UNLOCK_ALL:
                # Non-depleting unlock_all mode: all consumables remain usable without running out.
                keep = max(have, 99)
                self.repo.upsert_item(tx, user_id, item_id, keep, row.xp if row else 0, None, ts)
                self.repo.create_consumable_hold(tx, tx_key=tx_key, user_id=user_id,
                                                 item_id=item_id, qty=qty, match_id=match_id,
                                                 state='consumed', now=ts)
                return {
                    'tx_key': tx_key, 'ok': True, 'idempotent': False, 'sandbox': True,
                    'state': 'consumed', 'item_id': item_id, 'qty': qty, 'remaining': keep,
                }
            if have < qty:
                raise EconomyError(ERR_FUNDS, 'insufficient consumable quantity',
                                   details={'item_id': item_id, 'have': have, 'need': qty})
            remaining = have - qty
            self.repo.upsert_item(tx, user_id, item_id, remaining, row.xp if row else 0,
                                  row.expires_at if row else None, ts)
            self.repo.record_inventory_event(tx, user_id, item_id, -qty, reason, tx_key, ts)
            self.repo.create_consumable_hold(tx, tx_key=tx_key, user_id=user_id,
                                             item_id=item_id, qty=qty, match_id=match_id,
                                             state='consumed', now=ts)
            return {
                'tx_key': tx_key, 'ok': True, 'idempotent': False,
                'state': 'consumed', 'item_id': item_id, 'qty': qty, 'remaining': remaining,
            }

    def refund_item(self, user_id: int, *, tx_key: str, reason: str = 'in_match_refund',
                    now: Optional[int] = None) -> dict:
        if not tx_key:
            raise EconomyError(ERR_INVALID, 'tx_key is required')
        ts = self._now(now)
        with self.repo.transaction() as tx:
            self._ensure_seeded(tx, user_id, ts)
            hold = self.repo.get_consumable_hold(tx, tx_key)
            if hold is None:
                raise EconomyError(ERR_NOT_FOUND, 'consumable transaction not found')
            if hold['user_id'] != user_id:
                raise EconomyError(ERR_CONFLICT, 'tx_key belongs to another player')
            if hold['state'] == 'refunded':
                row = self.repo.get_item(tx, user_id, hold['item_id'])
                return {
                    'tx_key': tx_key, 'ok': True, 'idempotent': True, 'state': 'refunded',
                    'item_id': hold['item_id'], 'qty': hold['qty'],
                    'remaining': row.quantity if row else 0,
                }
            row = self.repo.get_item(tx, user_id, hold['item_id'])
            after = (row.quantity if row else 0) + hold['qty']
            self.repo.upsert_item(tx, user_id, hold['item_id'], after, row.xp if row else 0,
                                  row.expires_at if row else None, ts)
            self.repo.record_inventory_event(tx, user_id, hold['item_id'], hold['qty'],
                                             reason, tx_key, ts)
            self.repo.update_consumable_hold_state(tx, tx_key, 'refunded', ts)
            return {
                'tx_key': tx_key, 'ok': True, 'idempotent': False, 'state': 'refunded',
                'item_id': hold['item_id'], 'qty': hold['qty'], 'remaining': after,
            }

    def consume_rename_card(self, user_id: int, new_name: str, *, tx_key: str,
                            now: Optional[int] = None) -> dict:
        clean = (new_name or '').strip()
        if not 2 <= len(clean) <= 24:
            raise EconomyError(ERR_INVALID, 'name must be 2..24 characters')
        ts = self._now(now)
        res = self.consume_item(user_id, ITEM_RENAME_CARD, 1, tx_key=tx_key,
                                reason='rename_card', now=ts)
        with self.repo.transaction() as tx:
            meta = self.repo.get_player_meta(tx, user_id)
            meta['display_name'] = clean
            self.repo.save_player_meta(tx, user_id, meta, ts)
        res['display_name'] = clean
        return res

    # ---------- Store Purchases (Bundles, Rentals, Packs, Discounts) ----------
    def purchase(self, user_id: int, sku: int, quantity: int = 1, *,
                 client_tx: Optional[str] = None, now: Optional[int] = None) -> Tuple[int, dict]:
        """-> (error_code, note). Atomic, idempotent purchase handling bundles, rentals, & packs."""
        ts = self._now(now)
        catalog = self._catalog_provider() or {}
        offer = catalog.get(int(sku))
        if offer is None:
            return ERR_NOT_FOUND, {'reason': 'unknown sku'}
        if not 1 <= int(quantity) <= 1000:
            return ERR_INVALID, {'reason': 'quantity'}
        qty_mul = int(quantity)
        currency = int(offer.get('currency', CURRENCY_GP))
        unit_price = int(offer.get('price', 0))
        discount_pct = max(0, min(95, int(offer.get('discount_pct', 0))))
        if discount_pct > 0:
            unit_price = max(0, unit_price * (100 - discount_pct) // 100)
        price = unit_price * qty_mul
        idem_key = str(client_tx) if client_tx else ''

        try:
            with self.repo.transaction() as tx:
                self._ensure_seeded(tx, user_id, ts)
                if idem_key:
                    cached = self.repo.get_idempotency(tx, 'purchase', idem_key, user_id)
                    if cached:
                        return cached[0], json.loads(cached[1])
                balance = self.repo.get_balance(tx, user_id, currency)
                receipt = idem_key or str(uuid.uuid4())
                if self.mode == MODE_UNLOCK_ALL:
                    # Non-depleting infinite currency: purchases never fail for funds or deduct balance.
                    balance_after = max(balance, INFINITE_CURRENCY)
                    self.repo.set_balance(tx, user_id, currency, balance_after)
                    charged = 0
                else:
                    if balance < price:
                        return ERR_FUNDS, {'reason': 'insufficient funds', 'balance': balance, 'price': price}
                    balance_after = balance - price
                    charged = price
                    if charged > 0:
                        self.repo.set_balance(tx, user_id, currency, balance_after)
                        self.repo.append_ledger(
                            tx, tx_key=f'purchase:{receipt}', user_id=user_id, currency_id=currency,
                            delta=-charged, balance_after=balance_after, reason='store_purchase',
                            ref_type='sku', ref_id=str(sku), now=ts,
                        )
                granted = []
                details = []
                for item in offer.get('items', []):
                    item_id = int(item['item_id'])
                    grant_qty = int(item.get('qty', 1)) * qty_mul
                    duration_s = item.get('duration_s')
                    max_owned = item.get('max_owned')
                    have = self.repo.get_item(tx, user_id, item_id)
                    after, expires, delta = _normalize_duration_and_expiry(
                        ts, have, duration_s, grant_qty,
                        max_owned=int(max_owned) if max_owned is not None else None,
                    )
                    self.repo.upsert_item(tx, user_id, item_id, after, have.xp if have else 0, expires, ts)
                    self.repo.record_inventory_event(tx, user_id, item_id, delta, 'store_purchase', receipt, ts)
                    self.repo.record_purchase_item(
                        tx, receipt_id=receipt, item_id=item_id, granted=grant_qty,
                        quantity_after=after, expires_at=expires,
                    )
                    granted.append(item_id)
                    details.append({'item_id': item_id, 'qty_after': after, 'expires_at': expires})
                self.repo.record_purchase(
                    tx, receipt_id=receipt, user_id=user_id, sku_id=int(sku),
                    currency_id=currency, price=charged, balance_after=balance_after, now=ts,
                )
                note = {
                    'receipt': receipt, 'currency': currency, 'price': charged,
                    'balance_after': balance_after, 'items': granted, 'item_details': details,
                }
                if idem_key:
                    self.repo.save_idempotency(tx, 'purchase', idem_key, user_id, 0, json.dumps(note), ts)
                return 0, note
        except EconomyError as exc:
            return exc.code, dict(exc.details, reason=exc.reason)

    # ---------- Supply Drops (retail 139/4 sub_4AFB10) ----------
    def _weighted_pick(self, entries: Tuple[SupplyDropEntry, ...], *, force_featured: bool = False) -> SupplyDropEntry:
        pool = [e for e in entries if e.featured] if force_featured else list(entries)
        if not pool:
            pool = list(entries)
        total = sum(max(1, e.weight) for e in pool)
        roll = self._rng.randint(1, total)
        acc = 0
        for entry in pool:
            acc += max(1, entry.weight)
            if roll <= acc:
                return entry
        return pool[-1]

    def consume_supply_drop(self, user_id: int, drop_id: int, *, client_tx: str,
                            now: Optional[int] = None) -> dict:
        """Open one supply drop crate and return the exact JSON payload parsed by retail sub_4AFB10."""
        if not self.supply_drops_enabled:
            raise EconomyError(ERR_NOT_FOUND, 'supply drops are disabled')
        pool = self.supply_pools.get(int(drop_id))
        if pool is None or not pool.enabled or not pool.entries:
            raise EconomyError(ERR_NOT_FOUND, f'supply drop {drop_id} not found')
        tx_key = str(client_tx or f'sd:{uuid.uuid4().hex[:20]}')[:24]
        ts = self._now(now)

        with self.repo.transaction() as tx:
            self._ensure_seeded(tx, user_id, ts)
            cached = self.repo.get_idempotency(tx, 'supply_drop', tx_key, user_id)
            if cached:
                return json.loads(cached[1])
            crate = self.repo.get_item(tx, user_id, int(drop_id))
            have_crates = crate.quantity if (crate and (crate.expires_at is None or crate.expires_at > ts)) else 0
            if self.mode == MODE_UNLOCK_ALL:
                crates_after = max(have_crates, 99)
                self.repo.upsert_item(tx, user_id, int(drop_id), crates_after,
                                      crate.xp if crate else 0, None, ts)
            else:
                if have_crates < 1:
                    raise EconomyError(ERR_FUNDS, 'no supply drops owned', details={'drop_id': int(drop_id)})
                crates_after = have_crates - 1
                self.repo.upsert_item(tx, user_id, int(drop_id), crates_after,
                                      crate.xp if crate else 0, crate.expires_at if crate else None, ts)
                self.repo.record_inventory_event(tx, user_id, int(drop_id), -1, 'supply_drop_open', tx_key, ts)

            state = self.repo.get_supply_state(tx, user_id, int(drop_id))
            slots = max(1, min(MAX_SUPPLY_BATCH, int(pool.slot_count)))
            granted_items: List[dict] = []
            currency_deltas: Dict[int, int] = {}

            for _ in range(slots):
                state['opens_total'] = int(state.get('opens_total', 0)) + 1
                state['pity_counter'] = int(state.get('pity_counter', 0)) + 1
                state['featured_progress'] = int(state.get('featured_progress', 0)) + 1
                force_featured = state['pity_counter'] >= pool.pity_threshold and any(e.featured for e in pool.entries)
                pick = self._weighted_pick(pool.entries, force_featured=force_featured)
                if pick.featured:
                    state['pity_counter'] = 0

                have = self.repo.get_item(tx, user_id, pick.item_id)
                if self.mode == MODE_UNLOCK_ALL:
                    if pick.item_id in CONSUMABLE_ITEM_IDS:
                        # Consumables & stackable collectibles genuinely accumulate in inventory.
                        cur_qty = have.quantity if have else 0
                        after = min(9999, cur_qty + max(1, int(pick.qty)))
                        delta = after - cur_qty
                        self.repo.upsert_item(tx, user_id, pick.item_id, after,
                                              have.xp if have else 0, None, ts)
                        if delta:
                            self.repo.record_inventory_event(tx, user_id, pick.item_id, delta,
                                                             'supply_drop_grant', tx_key, ts)
                        granted_items.append({
                            'item_id': pick.item_id,
                            'item_quantity': after,
                            'item_quantity_delta': delta,
                            'expire_date_time': 0xFFFFFFFF,
                            'duration': 0,
                            'duration_unit': DURATION_UNIT_SECONDS,
                            'alternative_granted': False,
                        })
                        continue
                    # Non-consumable items are already unlocked via unlock-all: show clean permanent reveals
                    # without converting every card into a duplicate or altering permanent ownership.
                    qty_after = max(1, have.quantity if have else 1)
                    if have is None:
                        self.repo.upsert_item(tx, user_id, pick.item_id, qty_after, 0, None, ts)
                    granted_items.append({
                        'item_id': pick.item_id,
                        'item_quantity': qty_after,
                        'item_quantity_delta': 0,
                        'expire_date_time': 0xFFFFFFFF,
                        'duration': 0,
                        'duration_unit': DURATION_UNIT_SECONDS,
                        'alternative_granted': False,
                    })
                    continue
                already_perm = bool(have and have.quantity > 0 and have.expires_at is None and
                                    pick.item_id not in CONSUMABLE_ITEM_IDS)
                if already_perm:
                    # Convert duplicate permanent item to currency/dust alternative
                    cur_id = int(pick.duplicate_currency_id)
                    amt = int(pick.duplicate_amount)
                    currency_deltas[cur_id] = currency_deltas.get(cur_id, 0) + amt
                    state['dust_earned'] = int(state.get('dust_earned', 0)) + amt
                    granted_items.append({
                        'item_id': pick.item_id,
                        'item_quantity': have.quantity,
                        'item_quantity_delta': 0,
                        'expire_date_time': 0xFFFFFFFF,
                        'duration': 0,
                        'duration_unit': DURATION_UNIT_SECONDS,
                        'alternative_granted': True,
                        'alternative': {'currency_id': cur_id, 'amount': amt},
                    })
                else:
                    after, expires, delta = _normalize_duration_and_expiry(
                        ts, have, pick.duration_s, pick.qty,
                        max_owned=9999 if pick.item_id in CONSUMABLE_ITEM_IDS else None,
                    )
                    self.repo.upsert_item(tx, user_id, pick.item_id, after,
                                          have.xp if have else 0, expires, ts)
                    self.repo.record_inventory_event(tx, user_id, pick.item_id, delta,
                                                     'supply_drop_grant', tx_key, ts)
                    granted_items.append({
                        'item_id': pick.item_id,
                        'item_quantity': after,
                        'item_quantity_delta': delta,
                        'expire_date_time': 0xFFFFFFFF if expires is None else int(expires),
                        'duration': 0 if pick.duration_s is None else int(pick.duration_s),
                        'duration_unit': DURATION_UNIT_SECONDS,
                        'alternative_granted': False,
                    })

            self.repo.save_supply_state(tx, user_id, int(drop_id), state, ts)

            granted_currencies: List[dict] = []
            # sub_4AFB10 accepts at most 1 GrantedCurrencies entry per open.
            for cur_id, amt in sorted(currency_deltas.items())[:1]:
                before = self.repo.get_balance(tx, user_id, cur_id)
                if self.mode == MODE_UNLOCK_ALL:
                    after = max(before, INFINITE_CURRENCY)
                    self.repo.set_balance(tx, user_id, cur_id, after)
                    granted_currencies.append({
                        'currency_id': cur_id,
                        'balance_before': after,
                        'balance_delta': 0,
                    })
                else:
                    after = before + amt
                    self.repo.set_balance(tx, user_id, cur_id, after)
                    self.repo.append_ledger(
                        tx, tx_key=f'sd_dup:{tx_key}:{cur_id}', user_id=user_id,
                        currency_id=cur_id, delta=amt, balance_after=after,
                        reason='supply_drop_duplicate', ref_type='supply_drop', ref_id=str(drop_id), now=ts,
                    )
                    granted_currencies.append({
                        'currency_id': cur_id,
                        'balance_before': before,
                        'balance_delta': amt,
                    })

            reply = {
                'Action': 'ConsumeSupplyDrop',
                'Status': 'ok',
                'SupplyDropID': int(drop_id),
                'ClientTx': tx_key,
                'ConsumedItems': [{
                    'item_id': int(drop_id),
                    'item_quantity': crates_after,
                    'expire_date_time': 0xFFFFFFFF,
                }],
                'GrantedItems': granted_items[:MAX_SUPPLY_BATCH],
                'GrantedProducts': [],
                'GrantedCurrencies': granted_currencies,
                'ReplacedItems': [],
            }
            self.repo.save_idempotency(tx, 'supply_drop', tx_key, user_id, 0, json.dumps(reply), ts)
            return reply

    def exchange_dust(self, user_id: int, drop_id: int = ITEM_SUPPLY_ADVANCED, *,
                      tx_key: str, now: Optional[int] = None) -> dict:
        """Spend dust_requirement currency for 1 crate of drop_id."""
        pool = self.supply_pools.get(int(drop_id))
        if pool is None or not pool.enabled:
            raise EconomyError(ERR_NOT_FOUND, f'supply drop {drop_id} not found')
        ts = self._now(now)
        with self.repo.transaction() as tx:
            self._ensure_seeded(tx, user_id, ts)
            cached = self.repo.get_idempotency(tx, 'dust_exchange', tx_key, user_id)
            if cached:
                return json.loads(cached[1])
            before = self.repo.get_balance(tx, user_id, pool.dust_currency_id)
            if self.mode == MODE_UNLOCK_ALL:
                after_bal = max(before, INFINITE_CURRENCY)
                self.repo.set_balance(tx, user_id, pool.dust_currency_id, after_bal)
                spent = 0
            else:
                if before < pool.dust_requirement:
                    raise EconomyError(ERR_FUNDS, 'insufficient dust currency',
                                       details={'balance': before, 'required': pool.dust_requirement})
                after_bal = before - pool.dust_requirement
                spent = pool.dust_requirement
                self.repo.set_balance(tx, user_id, pool.dust_currency_id, after_bal)
                self.repo.append_ledger(
                    tx, tx_key=f'dust:{tx_key}', user_id=user_id, currency_id=pool.dust_currency_id,
                    delta=-spent, balance_after=after_bal,
                    reason='supply_dust_exchange', ref_type='supply_drop', ref_id=str(drop_id), now=ts,
                )
            have = self.repo.get_item(tx, user_id, int(drop_id))
            crates_after = (have.quantity if have else 0) + 1
            self.repo.upsert_item(tx, user_id, int(drop_id), crates_after,
                                  have.xp if have else 0, None, ts)
            self.repo.record_inventory_event(tx, user_id, int(drop_id), 1, 'dust_exchange', tx_key, ts)
            res = {
                'tx_key': tx_key, 'drop_id': int(drop_id), 'crates_after': crates_after,
                'currency_id': pool.dust_currency_id, 'spent': spent,
                'balance_after': after_bal,
            }
            self.repo.save_idempotency(tx, 'dust_exchange', tx_key, user_id, 0, json.dumps(res), ts)
            return res

    def set_item_quantity(self, user_id: int, item_id: int, quantity: int, *,
                          reason: str = 'stats_editor', tx_key: Optional[str] = None,
                          now: Optional[int] = None) -> dict:
        """Set an inventory slot's quantity directly (0..9999) and record an inventory event."""
        iid = int(item_id)
        if not 1 <= iid <= MAX_ITEM_ID:
            raise EconomyError(ERR_INVALID, 'invalid item_id')
        target = max(0, min(9999, int(quantity)))
        ts = self._now(now)
        key = str(tx_key or f'set:{iid}:{ts}:{uuid.uuid4().hex[:8]}')
        with self.repo.transaction() as tx:
            self._ensure_seeded(tx, user_id, ts)
            have = self.repo.get_item(tx, user_id, iid)
            before = have.quantity if have else 0
            delta = target - before
            self.repo.upsert_item(tx, user_id, iid, target, have.xp if have else 0, None, ts)
            if delta:
                self.repo.record_inventory_event(tx, user_id, iid, delta, reason, key, ts)
            return {'item_id': iid, 'before': before, 'quantity': target, 'delta': delta}

    def adjust_item_quantity(self, user_id: int, item_id: int, delta: int, *,
                             reason: str = 'stats_editor_delta', tx_key: Optional[str] = None,
                             now: Optional[int] = None) -> dict:
        """Add a signed pending delta (+N / -N) to an inventory slot (clamped 0..9999)."""
        iid = int(item_id)
        if not 1 <= iid <= MAX_ITEM_ID:
            raise EconomyError(ERR_INVALID, 'invalid item_id')
        step = int(delta)
        ts = self._now(now)
        key = str(tx_key or f'adj:{iid}:{ts}:{uuid.uuid4().hex[:8]}')
        with self.repo.transaction() as tx:
            self._ensure_seeded(tx, user_id, ts)
            have = self.repo.get_item(tx, user_id, iid)
            before = have.quantity if have else 0
            after = max(0, min(9999, before + step))
            actual_delta = after - before
            self.repo.upsert_item(tx, user_id, iid, after, have.xp if have else 0, None, ts)
            if actual_delta:
                self.repo.record_inventory_event(tx, user_id, iid, actual_delta, reason, key, ts)
            return {'item_id': iid, 'before': before, 'quantity': after, 'delta': actual_delta}

    # ---------- Daily Challenges ----------
    def _challenge_pool_for(self, tier: str) -> Tuple[int, ...]:
        if not self._daily_defs:
            return FALLBACK_CHALLENGE_POOL
        want_pve = tier.startswith('pve_')
        ids = [d.challenge_id for d in self._daily_defs.values()
               if (d.is_pve if want_pve else d.is_pvp)]
        return tuple(sorted(ids)) or tuple(sorted(self._daily_defs))

    def _ensure_daily(self, tx, user_id: int, now: int) -> dict:
        start, end = challenge_window(now)
        sel = self.repo.get_daily_selection(tx, user_id)
        if sel and sel['start'] == start:
            return sel
        ids: Dict[str, int] = {}
        for tier in CHALLENGE_TIERS:
            pool = self._challenge_pool_for(tier)
            ids[tier] = _pick_challenge_id(user_id, start, tier, pool, exclude=ids.values())
        sel = {'start': start, 'end': end, 'rerolls': 0, 'ids': ids, 'progress': {}, 'claimed': []}
        self.repo.save_daily_selection(tx, user_id, sel)
        return sel

    def get_daily_challenges(self, user_id: int, *, now: Optional[int] = None) -> dict:
        ts = self._now(now)
        with self.repo.transaction() as tx:
            self._ensure_seeded(tx, user_id, ts)
            sel = self._ensure_daily(tx, user_id, ts)
            daily = {'EndTimestamp': sel['end'], 'RerollCount': sel['rerolls']}
            daily.update((tier, sel['ids'][tier]) for tier in CHALLENGE_TIERS)
            return {'Action': 'GetChallengesResponse', 'Challenges': {'Daily': daily}}

    def reroll_daily_challenge(self, user_id: int, tier: str, expected_id: int, *,
                               now: Optional[int] = None) -> dict:
        ts = self._now(now)
        with self.repo.transaction() as tx:
            self._ensure_seeded(tx, user_id, ts)
            sel = self._ensure_daily(tx, user_id, ts)
            if tier not in CHALLENGE_TIERS or sel['ids'].get(tier) != int(expected_id):
                raise EconomyError(ERR_STALE, 'selection changed')
            if sel['rerolls'] >= MAX_DAILY_REROLLS:
                raise EconomyError(ERR_TOO_MANY_REROLLS, 'reroll limit')
            sel['rerolls'] += 1
            pool = self._challenge_pool_for(tier)
            sel['ids'][tier] = _pick_challenge_id(
                user_id, sel['start'], tier, pool,
                salt=sel['rerolls'], exclude=sel['ids'].values(),
            )
            self.repo.save_daily_selection(tx, user_id, sel)
            return {
                'Action': 'RerollChallengeResponse',
                'ChallengeType': 'Daily',
                'SequenceID': tier,
                'ChallengeID': sel['ids'][tier],
                'RerollCount': sel['rerolls'],
                'EndTimestamp': sel['end'],
            }

    def claim_daily_reward(self, user_id: int, slot: int, *, tx_key: str,
                           now: Optional[int] = None) -> dict:
        """Claim daily milestone reward_1..4 into the player's GP/XP totals."""
        if slot not in (1, 2, 3, 4):
            raise EconomyError(ERR_INVALID, 'daily reward slot must be 1..4')
        ts = self._now(now)
        reward_table = {
            1: (250, 500),
            2: (500, 1000),
            3: (750, 1500),
            4: (1250, 2500),
        }
        gp_amt, xp_amt = reward_table[slot]
        with self.repo.transaction() as tx:
            self._ensure_seeded(tx, user_id, ts)
            sel = self._ensure_daily(tx, user_id, ts)
            if slot in sel.get('claimed', []):
                return {'slot': slot, 'already_claimed': True, 'gp': 0, 'xp': 0}
            sel.setdefault('claimed', []).append(slot)
            self.repo.save_daily_selection(tx, user_id, sel)
            before = self.repo.get_balance(tx, user_id, CURRENCY_GP)
            if self.mode == MODE_UNLOCK_ALL:
                after = max(before, INFINITE_CURRENCY)
                self.repo.set_balance(tx, user_id, CURRENCY_GP, after)
                earned_gp_amt = 0
            else:
                after = before + gp_amt
                earned_gp_amt = gp_amt
                self.repo.set_balance(tx, user_id, CURRENCY_GP, after)
                self.repo.append_ledger(
                    tx, tx_key=f'daily:{tx_key}:{slot}', user_id=user_id, currency_id=CURRENCY_GP,
                    delta=earned_gp_amt, balance_after=after, reason='daily_challenge_reward',
                    ref_type='daily_slot', ref_id=str(slot), now=ts,
                )
            prog = self.repo.get_progression(tx, user_id)
            prog['xp'] = int(prog.get('xp', 0)) + xp_amt
            prog['rank'] = rank_for_xp(prog['xp'], self._rank_table)
            self.repo.save_progression(tx, user_id, prog, ts)
            return {'slot': slot, 'already_claimed': False, 'gp': earned_gp_amt, 'xp': xp_amt,
                    'balance_after': after, 'rank': prog['rank']}

    # ---------- Match-Report Ingestion & Reward Write-Back ----------
    def compute_aar_reward_tier(self, mode_or_map: str, score: int) -> int:
        key = (mode_or_map or '').strip().lower()
        tiers = self._reward_tiers.get(key)
        if not tiers:
            return 0
        t1, t2, t3 = tiers
        if score >= t3:
            return 3
        if score >= t2:
            return 2
        if score >= t1:
            return 1
        return 0

    def ingest_match_report(self, report: dict, *, report_id: Optional[str] = None,
                            source: str = 'spool', now: Optional[int] = None) -> dict:
        """Validate and fold a format-1 report from codol_match_report.c atomically & idempotently."""
        if not isinstance(report, dict) or report.get('format') != 1:
            raise EconomyError(ERR_INVALID, 'unsupported match report format')
        players = report.get('players')
        if not isinstance(players, list):
            raise EconomyError(ERR_INVALID, 'match report missing players array')
        ts = self._now(now)
        canonical = json.dumps(report, sort_keys=True, separators=(',', ':'))
        rid = str(report_id or hashlib.sha256(canonical.encode('utf-8')).hexdigest())
        mode_key = str(report.get('mode') or report.get('gametype') or report.get('map') or '').lower()

        updated_users: List[Tuple[int, dict]] = []
        player_summaries: List[dict] = []

        with self.repo.transaction() as tx:
            prior = self.repo.get_match_report_receipt(tx, rid)
            if prior is not None:
                return {'report_id': rid, 'idempotent': True, 'players': prior['summary'].get('players', [])}

            for row in players:
                if not isinstance(row, dict) or row.get('bot'):
                    continue
                raw_uid = row.get('uid')
                if raw_uid is None:
                    continue
                try:
                    user_id = int(str(raw_uid), 10)
                except ValueError:
                    continue
                if user_id <= 0:
                    continue
                self._ensure_seeded(tx, user_id, ts)

                # Compute active badge boosts
                inv_rows = [r for r in self.repo.list_inventory(tx, user_id)
                            if r.expires_at is None or r.expires_at > ts]
                xp_mult, gp_mult, wep_mult = 1.0, 1.0, 1.0
                for ir in inv_rows:
                    for eff in self._badge_map.get(ir.item_id, ()):
                        if eff.kind == 'xpboost':
                            xp_mult += eff.value
                        elif eff.kind == 'gpboost':
                            gp_mult += eff.value
                        elif eff.kind == 'weaponxpboost':
                            wep_mult += eff.value

                # XP
                xp_obj = row.get('xp') or {}
                raw_xp = max(0, int(xp_obj.get('total', 0) if isinstance(xp_obj, dict) else 0))
                earned_xp = int(round(raw_xp * xp_mult))
                prog = self.repo.get_progression(tx, user_id)
                old_rank = int(prog.get('rank', 0))
                prog['xp'] = int(prog.get('xp', 0)) + earned_xp
                new_rank = rank_for_xp(prog['xp'], self._rank_table)
                prog['rank'] = new_rank

                # Lifetime stats
                life = prog.setdefault('lifetime', {})
                for k, v in (row.get('lifetime') or {}).items():
                    if isinstance(v, (int, float)) and v > 0:
                        life[str(k)] = int(life.get(str(k), 0)) + int(v)
                for k, v in (row.get('consumables') or {}).items():
                    if isinstance(v, (int, float)) and v > 0:
                        life[str(k)] = int(life.get(str(k), 0)) + int(v)

                # Challenges + weapon XP
                prog_delta = row.get('progression') or {}
                ch_map = prog.setdefault('challenges', {})
                for cid_s, delta in (prog_delta.get('challenges') or {}).items():
                    if isinstance(delta, (int, float)) and delta > 0:
                        ch_map[str(cid_s)] = int(ch_map.get(str(cid_s), 0)) + int(delta)
                wep_map = prog.setdefault('weapons', {})
                for wname, wxp in (prog_delta.get('weapons') or {}).items():
                    if isinstance(wxp, (int, float)) and wxp > 0:
                        wep_map[str(wname)] = int(wep_map.get(str(wname), 0)) + int(round(wxp * wep_mult))

                self.repo.save_progression(tx, user_id, prog, ts)

                # Match GP/CP rewards: disabled in unlock_all (infinite non-depleting currency mode).
                score = max(0, int(row.get('score', 0)))
                tier = self.compute_aar_reward_tier(mode_key, score)
                if self.mode == MODE_UNLOCK_ALL:
                    total_gp = 0
                    level_cp = 0
                else:
                    win_bonus = 100 if row.get('outcome') == 'win' else 25
                    base_gp = max(50, (score // 20) + (earned_xp // 25) + win_bonus)
                    earned_gp = int(round(base_gp * gp_mult))
                    if tier > 0:
                        earned_gp += tier * 150

                    # Level-up milestone rewards (retail mp/levelrewards.csv)
                    level_gp = 0
                    level_cp = 0
                    if new_rank > old_rank:
                        for r in range(old_rank + 1, new_rank + 1):
                            rew = self._level_rewards.get(r)
                            if not rew:
                                continue
                            level_gp += int(rew.get('gp', 0))
                            level_cp += int(rew.get('cp', 0))

                    total_gp = earned_gp + level_gp
                    gp_before = self.repo.get_balance(tx, user_id, CURRENCY_GP)
                    gp_after = gp_before + total_gp
                    self.repo.set_balance(tx, user_id, CURRENCY_GP, gp_after)
                    self.repo.append_ledger(
                        tx, tx_key=f'match:{rid}:{user_id}:gp', user_id=user_id,
                        currency_id=CURRENCY_GP, delta=total_gp, balance_after=gp_after,
                        reason='match_reward', ref_type='match_report', ref_id=rid, now=ts,
                    )
                    if level_cp > 0:
                        cp_before = self.repo.get_balance(tx, user_id, CURRENCY_CP)
                        cp_after = cp_before + level_cp
                        self.repo.set_balance(tx, user_id, CURRENCY_CP, cp_after)
                        self.repo.append_ledger(
                            tx, tx_key=f'match:{rid}:{user_id}:cp', user_id=user_id,
                            currency_id=CURRENCY_CP, delta=level_cp, balance_after=cp_after,
                            reason='level_up_reward', ref_type='match_report', ref_id=rid, now=ts,
                        )

                updated_users.append((user_id, prog))
                player_summaries.append({
                    'user_id': user_id,
                    'xp_earned': earned_xp,
                    'rank_before': old_rank,
                    'rank_after': new_rank,
                    'gp_earned': total_gp,
                    'cp_earned': level_cp,
                    'aar_tier': tier,
                })

            summary = {'players': player_summaries}
            self.repo.save_match_report_receipt(tx, rid, source, json.dumps(summary), ts)

        if self._on_progression_updated:
            for user_id, prog in updated_users:
                try:
                    self._on_progression_updated(user_id, prog)
                except Exception:
                    pass

        return {'report_id': rid, 'idempotent': False, 'players': player_summaries}
