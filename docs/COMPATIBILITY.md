# Client / Server Protocol Compatibility

`r1xo-client` and `r1xo-server` release independently and meet only through the protocol below. Each side declares a compatibility integer, **`r1_compat`**, bumped by 1 whenever a wire item changes in a way the other side must know about.

**r1_compat: 1**

- **Client constant:** `R1_COMPAT` in `src/common/compat.h`
- **CI check:** `tools/check_compat.py` verifies `compat.h` matches the bold `r1_compat` line and release table in this file.

## How each side declares `r1_compat`

| Side | Where it appears | Since |
|---|---|---|
| **Client** | Connect userinfo: `r1_compat` (integer) and `r1_version` (SemVer, e.g. `0.5.0`) | 1 |
| **Server** | `getinfo` reply: `r1_compat` | `codoMP_319` builds from 2026-11-26 |

Before joining (`cx_match` or Server Browser), the client reads the server's `getinfo` reply:

- **Mismatch behavior:** A missing or mismatched number logs a console warning and flags the server in the browser tooltip, while still allowing the join.
- **Inspect live:** Run `cx_compat` in the console to print the client's number and the last server's number.

## Wire contract (`r1xo-client` ↔ `r1xo-server`)

Everything else (inspect animations, stats overlay, `cx_loc`, offline playerdata) stays client-only and does not depend on the server.

| Item | Direction | Details | Since |
|---|---|---|---|
| **Server list** | client → master | `getservers <gamename> 6 full empty` (`CoDOL319` / `CoDOLQA`) → `getserversResponse` (`--require-reachable` hides NAT-blocked servers) | 1 |
| **Server info** | client → server | `getinfo` keys read by the browser: `hostname`, `mapname`, `gametype`, `clients`, `g_humanplayers`, `sv_maxclients`, `pswrd` | 1 |
| **MOTD** | client → server | `getinfo` keys `hostname` and `sv_motd`, shown in the loading screen's first tip (`setLoadingHint`) | 1 |
| **Server text color** | client → server | `getinfo` key `sv_customTextColor` (`"r g b"` from `0` to `1`) for `^;` text | 1 |
| **Match key** | backend → server | `getmatchkey [password]` → `matchkey <32-hex key> <16-hex security id>`, `matchkey refused`, or `matchkey unavailable` (`backend/local_auth/matchkey.py`) | 1 |
| **Match variables** | server → client | One server command each (`s <name> "<value>"`): `bg_bounces`, `bg_bouncesAllAngles`, `bg_disableLandingSlowdown`, `bg_bunnyHopAuto`, `bg_playerCollision`, `bg_climbAnything`, `player_duckedSpeedScale`, `player_proneSpeedScale`, `cg_noclip_scaler`, `cg_ufo_scaler`, `bg_weaponSwapStyle`, `bg_weaponAnimFix`, `r1_clientMod` | 1 |
| **Chat** | client → server | Reliable commands `say "<text>"` and `say_team "<text>"` while in a match | 1 |
| **Player names** | client → server | Base64 `name` in userinfo; supports IW4x color codes (`^0`..`^K`, `^:` rainbow, `^;` server color). Because names cannot contain `;`, the server rewrites `^;` to `^<`, which the client renders as `^;` | 1 |
| **Host commands** | client → server (RCON) | `god`, `noclip`, `ufo [slot]`, `endgame`, `devmap <map>` (after `g_gametype` when provided) | 1 |
| **GSC mods (`cx_mod`)** | client → server (RCON) | Modern server: reads `codol_scriptMods`, `codol_scriptModInit`, `codol_scriptDialect`; checks `codol_scriptmodcheck <folder>`; sets `codol_scriptMods` & `codol_scriptModInit`; runs `map_restart`; reads `codol_scriptModsLoaded`. Legacy fallback: `codol_scriptNativeOverlay` / `codol_scriptOverlay` | 1 |
| **Compatibility number** | both | Client userinfo `r1_compat` + `r1_version`; server `getinfo` `r1_compat` | 1 |
| **Join preflight** | client → server | `getinfo` keys `gamename` (`CoDOL319` / `CoDOLQA`), `r1_wfirst` (first composed weapon index), and `r1_ncs` (FNV-1a of net-const weapon names). Browser blocks wrong-build or `r1_wfirst`-mismatched servers; `pswrd=1` also reflects `r1_joinPassword` | 1 |
| **Reachability probe** | server ↔ master, client → master | Master sends `getinfo r1probe-<token>` from a second socket; `getreach <port>` replies `reachResponse <ip>:<port> reachable\|unreachable\|probing\|unknown`. With `--require-reachable`, unreachable servers are omitted from `getservers` and `/api/v1/servers` | 1 |
| **Master HTTP API** | monitor / web → master | Optional read-only JSON (`--http-port`): `GET /api/v1/servers` (supports `?gamename=`) and `GET /health` | 1 |

## Release history

| r1_compat | r1xo-client | r1xo-server |
|---|---|---|
| 1 | 2026.11.11.3 | Not declared yet (builds from 2026-11-11 implement the items above without declaring the number) |
