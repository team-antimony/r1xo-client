# CoD Online 3.19.26.22 (Build 1649370) Economy & Progression Contract

Clean-room specification derived strictly from the user's retail 3.19.26.22 decompilation
(`D:\r1xo-dev\.ida_work\cod319_decomp\`), retail `mp_coMarketplaceItems319.csv`, and locally
unpacked retail 3.19 CSV tables (`dailychallengestable.csv`, `item_tok.csv`, `badgeTable.csv`,
`levelrewards.csv`, `randomrewardstier.csv`, `rankexptable.csv`). No third-party backend code,
prices, or catalog dumps are used.

---

## 1. Demonware Marketplace Service (`80`) Tasks

All 17 `sub_BA72C0(80, <task>, 1024, 0x80000)` registrations found in `shard_0058_00B7A540_00B95420.c`:

| Task | Client Builder | Caller(s) | Purpose / Status |
|---:|---|---|---|
| `1` | `sub_B86870` | `0x4A7930` | Marketplace init / session sync (empty success fallback accepted) |
| `70` | `sub_B86A40` | `0x4A80C0` | Paged SKU catalog query (`page`, `page_size`, filters) — **implemented** (`catalog319.py`) |
| `107` | `sub_B86D10` | `0x4A7E80` | Product definitions query (`product_id`, `version`) — **implementing** |
| `110` | `sub_B86F80` | `0x4A8680` | Auxiliary marketplace query (unresolved exact response layout; empty success safe) |
| `119` | `sub_B86E80` | `0x4A82B0` | Discounts / sales metadata (client queries only when dvar set) — **implementing** |
| `130` | `sub_B86970` | `0x4A67C0`, `0x4A6900` | Wallet balances (`u8 currency_id, u32 balance`) — **implemented** (`store319.py`) |
| `140` | `sub_B872F0` | `0x4A9530` | Unresolved secondary market write/query (empty success fallback) |
| `142` | `sub_B87460` | `0x4A9480` | Unresolved secondary market query (empty success fallback) |
| `150` | `sub_B87610` | `0x4A2BE0` | Coupon transfer / secondary coupon op (unresolved; empty success fallback) |
| `151` | `sub_B87770` | `0x4A2EB0` | Coupon list / query (unresolved; empty success fallback) |
| `154` | `sub_B87130` | `0x4A26F0`, `0x4A8930` | Purchase SKU (`sku`, `quantity` at tagged fields 2 & 4) — **upgrading** (bundles, rentals, packs, discounts, idempotency) |
| `155` | `sub_B87AC0` | `0x4A30A0` (`vfunc_MKT_RedeemCoupon_1`) | Redeem coupon — unresolved payload; tracked for future wire capture |
| `173` | `sub_B87900` | `0x4A29A0` (`vfunc_MKT_RefreshCoupon_1`) | Refresh coupon list (empty success fallback accepted by client) |
| `174` | `sub_B879E0` | `0x4A2AB0` | Auxiliary coupon query (empty success fallback accepted) |
| `203` | `sub_B87210` | `0x4A8FA0`, `0x4A90A0` | Inventory list (`u64 uid, "", ITEM...`) — **implemented** (capped at `MAX_REPLY = 0x7FFE3`) |
| `230` | `sub_B87C00` | `0x4A7110`, `0x4A71B0` | Player summary (uid + wallet + inventory) — **implemented** |
| `232` | `sub_B87550` | `0x4A6E50` (`vfunc_AS_FetchClanEntitlement_1`) | Clan / player entitlement check (empty success fallback accepted) |

**Reply size ceiling:** `0x80000` (512 KiB) passed to `sub_BA72C0`; backend enforces `MAX_REPLY = 0x7FFE3`.
**Error codes:** `8001` (not found / unknown SKU), `8003` (invalid request / quantity), `8007` (insufficient funds).

---

## 2. Retail Currencies (Verified in `shard_0011_005DC0A0_00603CF0.c`)

At `shard_0011:2943-2982`, the client switches on `currency_id`:

| ID | Loc Key | Meaning | Notes |
|---:|---|---|---|
| `1` | `@SF_UI_GP` | GP (primary soft currency) | Earned in matches, daily challenges, level rewards |
| `2` | `@SF_UI_CP` | CP (COD Points / premium currency) | Client also reads optional `cc` / `cp` sub-fields |
| `8` | `@SF_UI_HP` | HP (Honor / Event currency) | Verified UI label |
| `9` | `@SF_UI_EHP` | EHP (Elite Honor currency) | Verified UI label |

Note: Localized string `SF_UI_CURRENCY_SHARD` ("Arms Coins") and `item_tok.csv` row `currency_shard`
correspond to the shard/dust exchange concept. Additional numeric currency IDs (e.g. `6`, `7`, `10`, `11`)
are **not** switched in `shard_0011:2943-2982` and remain **unresolved** until confirmed in retail 3.19
UI or wire traffic.

---

## 3. Reward Events Service (`139`, Task `4`)

Client sender `sub_B909A0` (`shard_0058:17124`), response dispatcher `sub_4B0B80` (`shard_0005:4498`).

- Envelope: `""`, `u16 count (1..10)`, repeated `(i32 1, json_string)`.
- Reply: one record per event `(i32 1, json_string)`. Error aborts the batch.
- Client error codes: `5` (task failed), `8001` (supply drop not found), `8007` (insufficient funds),
  `13950` (too many rerolls), `13951` (stale challenge selection; re-fetch).

### 3.1 `ConsumeSupplyDrop` (`sm_ConsumeSupplyDrop`, `0x004AF7C0`, parser `sub_4AFB10`)
Batch limit: `10` per request.
Request JSON:
```json
{"Version":0,"Action":"ConsumeSupplyDrop","ClientTx":"<24>","SupplyDropID":60216}
```
Response JSON fields parsed by `sub_4AFB10`:
- `Action`: `"ConsumeSupplyDrop"`
- `Status`: `"ok"` (checked by `sub_4B0B00`)
- `SupplyDropID`: int
- `ClientTx`: string (max 24 chars + NUL)
- `ConsumedItems[]` (max 1): `{ "item_id", "item_quantity", "expire_date_time" }`
- `GrantedItems[]` (max 10): `{ "item_id", "item_quantity", "item_quantity_delta", "expire_date_time", "duration", "duration_unit", "alternative_granted" (optional bool), "alternative": { "currency_id", "amount" } (when alternative_granted=true) }`
- `GrantedProducts[]` (optional, max 1): `{ "product_id", "product_quantity" }`
- `GrantedCurrencies[]` (max 1): `{ "currency_id", "balance_before", "balance_delta" }`

`duration_unit` defaults to `5` (seconds) when `0` or omitted in client `sub_4AFB10`.

### 3.2 Related AS3 Supply-Drop / Reward Bindings (`shard_0016`)
- `AS_ConsumeSupplyDrop` (`0x6A8690`)
- `AS_GetSupplyDropSampleItems` (`0x6A8750`)
- `AS_GetSupplyDropFeaturedItems` (`0x6A8810`)
- `AS_SupplyDropFeaturedItemEnabled` (`0x6A88D0`)
- `AS_GetSupplyDropFeaturedItemProgress` (`0x6A8990`)
- `AS_IsSupplyDropForSale` (`0x6A8A50`)
- `AS_GetSupplyDropDustExchangeRatio` (`0x6A8B10`)
- `AS_IsSupplyDropMultipleConsumable` (`0x6A8BD0`)
- `AS_GetSupplyDropDustSku` (`0x6A8C90`)
- `AS_GetSupplyDropDustInfo` (`0x6A8D50`)
- `AS_ChangeASDPoints` / `AS_ChangeBSDPoints` / `AS_ChangeLSDPoints` (`0x6A8E10`–`0x6A8F90`)
- `AS_RerollDailyChallenge` (`0x6A9050`)
- `AS_GetAARRandomRewardScore` / `AS_GetAARRandomRewardTier` (`0x68FFA0`/`0x690060`)
- `AS_GetLevelRewards` (`0x68FB20`), `AS_GetMatchChallengeRewards` (`0x68FE20`), `AS_GetRewardsForModeAndMap` (`0x68FA60`)

### 3.3 `GetChallenges` & `RerollChallenge`
- Daily turnover: `21:00 UTC` (`05:00` China time, `sub_4F0C40`).
- Six tiers: `pvp_easy`, `pvp_medium`, `pvp_hard`, `pve_easy`, `pve_medium`, `pve_hard`.
- Max rerolls per day: `3`.
- Retail table: `mp/dailychallengestable.csv` (145 rows):
  - Col 0: ref name, Col 4: 1-based id (`1..145`), Cols 7/9/11: tier targets,
    Cols 8/10/12: XP rewards (`1000`/`2250`/`3500`), Cols 25/26/27: GP rewards (`100`/`150`/`200`),
    Col 35: mode bitmask (`1` PvP, `4`/`8`/`12`/`16`/`20` PvE/Survival/Cyborg/ZM).
- Note: `mp/allchallengestable.csv` has 905 rows (max id < 990 in the 3.19 dump inspected). The `daily_challenge_config.info` slot join remains controlled by the publisher INI `[YYYYMMDD] challenge_1..10` and `reward_1..4`.

---

## 4. Retail Consumable & Token Inventory (`mp_coMarketplaceItems319.csv` & `mp/item_tok.csv`)

Verified IDs from `mp_coMarketplaceItems319.csv`:

| Item ID | Internal Name | Type / Group | Role |
|---:|---|---|---|
| `50000` | `token` | `itm`/`tok` | Respawn / self-revive token (`MPUI_RESPAWN_TOKEN`) |
| `50001` | `cnc_token` | `itm`/`cnc` | Rename card (`MPUI_CNCTOKEN_NAME`) |
| `60027` | `loadout4enable` | `itm`/`cac` | Custom loadout slot 4 unlock |
| `60028` | `loadout5enable` | `itm`/`cac` | Custom loadout slot 5 unlock |
| `60134` | `repair_kit` | `itm`/`tok` | Repair kit (`MPUI_REPAIR_KIT`) |
| `60178`–`60185` | `wild_*` | `itm`/`wld` | Wildcards (Perk Greed, Overkill, Gunfighter, Tactician, Danger Close) |
| `60207` | `teamRevive` | `itm`/`etk` | Team revive token (`MPUI_CONSUMABLE_TEAM_REVIVE`) |
| `60208` | `ammoRefill` | `itm`/`etk` | Ammo refill token (`KIOSKS_AMMO_REFILL`) |
| `60216` | `supply_basic` | `itm`/`sup` | Basic supply drop crate |
| `60217` | `supply_advanced` | `itm`/`sup` | Advanced supply drop crate |

Additional tokens listed in `mp/item_tok.csv` **without** matching IDs in `mp_coMarketplaceItems319.csv`
(marked **unresolved** until found in retail patch zones): `small_loudspeaker`, `big_loudspeaker`,
`stat_reset_token`, `challenge_reroll_token`, `currency_shard`, `rampage_token`, `warmround_token`,
`dmzl_token`.

---

## 5. Boost Cards (`mp/badgeTable.csv`) & Match Progression Tables

- `mp/badgeTable.csv` (35 rows): defines `xpboost` (`0.03`–`1.0`), `gpboost` (`0.005`–`0.1`),
  `weaponxpboost` (`0.05`–`0.15`), `lastStandExtraTime` (`+5 s`), `headshotDamageMultiplier` (`+0.25`),
  `revivorDamageReduction` (`0.5`), `meleeDamageMultiplier` (`0.05`–`0.25`), `killcamSkip`, `killcamSmiley`.
- `mp/randomrewardstier.csv` (21 rows): PvE score→tier thresholds (e.g. `zm_asylum_sh`: `6000/40000/65000`,
  `za_island`: `3500/14500/30000`, `survival`: `3000/9000/14250`).
- `mp/levelrewards.csv` (42 rows): `uf_prestige_rank` milestone GP/CP/item unlocks (ranks `1..469`).
- `mp/rankexptable.csv` (70 rows): cumulative XP curves per rank tier.

---

## 6. Gap Audit (Baseline Before Implementation)

1. **`store319.py`**: Only currencies `1`/`2`; no append-only ledger; no `refund`/`credit`/`debit` API; no `max_owned` enforcement; no `unlock_all` vs `progression` mode switch; no idempotent `client_tx` on `80/154`; `80/107` always empty; `80/119`, `80/173`, `80/174`, `80/232` unhandled.
2. **`catalog319.py`**: Nominal `price=1, currency=1` single-item permanent offers only; no bundles, rentals, consumable packs, tags, or discount entries.
3. **`rewards319.py`**: `ConsumeSupplyDrop` returns `8001`; daily pool hardcoded `1..30` instead of `mp/dailychallengestable.csv`; no `reward_1..4` claims; no pity/dust exchange.
4. **`publisher319.py`**: `market_ui.info` supply-drop sections always empty; no `[tags]`, `[supply_drop_samples]`, or `[supply_drop_featured]` builder.
5. **Match-report ingestion**: `r1xo-server`'s `codol_match_report.c` writes `match_report.q.*.json` (XP, lifetime counters, `challenges[1000]` deltas, `progression.weapons`) to `codol_profilePath`, **but nothing in `r1xo-client/backend/local_auth/` reads or applies it**.
6. **In-match consumable tokens**: No HTTP client / async queue in `r1xo-server`, no GSC token builtins, and no ZM/Zarena/Survival backend-backed revive/respawn/team-revive/ammo consumption hooks.
7. **External-backend seam**: `lobby.py` talks directly to SQLite singletons (`Store319`, `Rewards319`). No repository port, HTTP API, or HMAC auth contract exists for swapping to a remote hosted backend.
