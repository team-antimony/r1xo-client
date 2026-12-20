"""Abstract repository port for the r1xo economy backend.

Implementations:
  - SqliteEconomyRepository (local/single-node runtime, default)
  - Future: Postgres / Cloudflare D1 / remote service adapter behind the same contract.
"""
from abc import ABC, abstractmethod
from contextlib import contextmanager
from typing import Dict, Iterator, List, Optional, Tuple

from .models import InventoryRow, LedgerEntry


class EconomyRepository(ABC):
    """Transactional storage contract for economy state."""

    @contextmanager
    @abstractmethod
    def transaction(self) -> Iterator[object]:
        """Yield an opaque transaction handle committed atomically on normal exit."""

    # --- seeding / policy ---
    @abstractmethod
    def get_seed_policy(self, tx, user_id: int) -> Optional[Tuple[int, str]]:
        """-> (version, mode) or None."""

    @abstractmethod
    def set_seed_policy(self, tx, user_id: int, version: int, mode: str) -> None:
        pass

    @abstractmethod
    def prune_items(self, tx, item_ids: List[int]) -> None:
        pass

    # --- idempotency ---
    @abstractmethod
    def get_idempotency(self, tx, scope: str, key: str, user_id: int) -> Optional[Tuple[int, str]]:
        """-> (status_code, response_json) or None."""

    @abstractmethod
    def save_idempotency(self, tx, scope: str, key: str, user_id: int,
                         status_code: int, response_json: str, now: int) -> None:
        pass

    # --- wallet & append-only ledger ---
    @abstractmethod
    def get_balance(self, tx, user_id: int, currency_id: int) -> int:
        pass

    @abstractmethod
    def list_balances(self, tx, user_id: int) -> List[Tuple[int, int]]:
        pass

    @abstractmethod
    def seed_balance_if_absent(self, tx, user_id: int, currency_id: int, balance: int) -> None:
        pass

    @abstractmethod
    def set_balance(self, tx, user_id: int, currency_id: int, balance: int) -> None:
        pass

    @abstractmethod
    def append_ledger(self, tx, *, tx_key: str, user_id: int, currency_id: int, delta: int,
                      balance_after: int, reason: str, ref_type: str, ref_id: str,
                      now: int) -> LedgerEntry:
        pass

    @abstractmethod
    def list_ledger(self, tx, user_id: int, *, currency_id: Optional[int] = None,
                    limit: int = 50) -> List[LedgerEntry]:
        pass

    # --- inventory ---
    @abstractmethod
    def get_item(self, tx, user_id: int, item_id: int) -> Optional[InventoryRow]:
        pass

    @abstractmethod
    def list_inventory(self, tx, user_id: int) -> List[InventoryRow]:
        pass

    @abstractmethod
    def upsert_item(self, tx, user_id: int, item_id: int, quantity: int,
                    xp: int, expires_at: Optional[int], now: int) -> None:
        pass

    @abstractmethod
    def seed_item_if_absent(self, tx, user_id: int, item_id: int, quantity: int,
                            xp: int, expires_at: Optional[int], now: int) -> None:
        pass

    @abstractmethod
    def record_inventory_event(self, tx, user_id: int, item_id: int, delta: int,
                               reason: str, ref_id: str, now: int) -> None:
        pass

    # --- purchases ---
    @abstractmethod
    def record_purchase(self, tx, *, receipt_id: str, user_id: int, sku_id: int,
                        currency_id: int, price: int, balance_after: int, now: int) -> None:
        pass

    @abstractmethod
    def record_purchase_item(self, tx, *, receipt_id: str, item_id: int, granted: int,
                             quantity_after: int, expires_at: Optional[int]) -> None:
        pass

    # --- consumable holds (server token consume/refund) ---
    @abstractmethod
    def get_consumable_hold(self, tx, tx_key: str) -> Optional[dict]:
        pass

    @abstractmethod
    def create_consumable_hold(self, tx, *, tx_key: str, user_id: int, item_id: int,
                               qty: int, match_id: str, state: str, now: int) -> None:
        pass

    @abstractmethod
    def update_consumable_hold_state(self, tx, tx_key: str, state: str, now: int) -> None:
        pass

    # --- supply drop state ---
    @abstractmethod
    def get_supply_state(self, tx, user_id: int, drop_id: int) -> dict:
        pass

    @abstractmethod
    def save_supply_state(self, tx, user_id: int, drop_id: int, state: dict, now: int) -> None:
        pass

    # --- daily challenges ---
    @abstractmethod
    def get_daily_selection(self, tx, user_id: int) -> Optional[dict]:
        pass

    @abstractmethod
    def save_daily_selection(self, tx, user_id: int, sel: dict) -> None:
        pass

    # --- progression & match report receipts ---
    @abstractmethod
    def get_progression(self, tx, user_id: int) -> dict:
        pass

    @abstractmethod
    def save_progression(self, tx, user_id: int, prog: dict, now: int) -> None:
        pass

    @abstractmethod
    def get_match_report_receipt(self, tx, report_id: str) -> Optional[dict]:
        pass

    @abstractmethod
    def save_match_report_receipt(self, tx, report_id: str, source: str,
                                  summary_json: str, now: int) -> None:
        pass

    # --- player display name / metadata ---
    @abstractmethod
    def get_player_meta(self, tx, user_id: int) -> Dict[str, object]:
        pass

    @abstractmethod
    def save_player_meta(self, tx, user_id: int, meta: Dict[str, object], now: int) -> None:
        pass
