# r1xo Economy & Progression Backend HTTP API (`v1`)

Transport-agnostic contract implemented by `backend/economy/http_api.py` (local SQLite adapter)
and consumed by `r1xo-server` (`codol_backend_tokens.c`) and future remote backends (e.g.
Cloudflare Workers + D1 or Postgres). See [economy_openapi.json](economy_openapi.json) for the
machine-readable OpenAPI 3.1 specification.

## Authentication
- When `secret` is configured (`--economy-api-secret` / `R1_ECONOMY_SECRET`), every endpoint except
  `GET /health` requires either:
  - `X-R1-Token: <secret>` (constant-time compare), **or**
  - `X-R1-Timestamp: <unix_s>` + `X-R1-Signature: <hex HMAC-SHA256(secret, "<ts>.<raw_body>")>`
    (clock skew limit: `300 s`).
- When `secret` is empty, only loopback peers (`127.0.0.1` / `::1`) are accepted.

## Idempotency
Every mutating endpoint accepts a caller-supplied unique key (`tx_key`, `client_tx`, or
`report_id`). Replaying the same key returns the cached result without double-debiting,
double-granting, or double-consuming. Reusing a `tx_key` with mismatched parameters returns `409`.

## Economy Modes
- `unlock_all` (default sandbox compatibility): pre-seeds retail inventory + 99 of each consumable
  and lets consumable token spends succeed without dipping below zero.
- `progression`: starts players with modest starter balances (`5000 GP`, `500 CP`), gates items
  and loadout slots 4/5 by ownership, strictly decrements tokens, and credits match/challenge/level
  rewards via the append-only ledger.

## Endpoints
| Method & Path | Purpose |
|---|---|
| `GET /health` | Liveness, active mode, `supply_drops_enabled` |
| `GET /v1/players/{uid}/wallet` | All currency balances (`1=GP`, `2=CP`, `8=HP`, `9=EHP`) |
| `GET /v1/players/{uid}/ledger` | Append-only ledger history (`?currency_id=&limit=`) |
| `GET /v1/players/{uid}/entitlements` | Owned non-expired items and consumable quantities |
| `GET /v1/players/{uid}/boosts` | Effective multipliers computed from owned `bdg` cards |
| `GET /v1/players/{uid}/challenges` | Current day's 6-tier daily challenge selection |
| `POST /v1/purchases` | Atomic bundle/rental/pack purchase |
| `POST /v1/consumables/consume` | Atomic idempotent in-match token consume |
| `POST /v1/consumables/refund` | Idempotent refund for an aborted consume `tx_key` |
| `POST /v1/supply-drops/open` | Open 1 supply drop crate (returns `sub_4AFB10` JSON) |
| `POST /v1/supply-drops/exchange-dust` | Spend dust currency to mint 1 crate |
| `POST /v1/match-reports` | Ingest `format: 1` match report from `codol_match_report.c` |

## Swapping to a Remote Backend
1. Implement the OpenAPI contract backed by Postgres / D1.
2. Point `r1xo-server` cvars `codol_backendUrl` and `codol_backendSecret` at the remote service.
3. Swap `local_auth`'s repository port from `SqliteEconomyRepository` to a remote HTTP adapter
   (`economy/http_client.py`). Neither the Demonware wire format nor GSC scripts change.
