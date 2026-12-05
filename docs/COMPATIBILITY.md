# Compatibility with r1-server

r1-mod (the client) and r1-server (the dedicated server) are developed and released separately. They meet only
through the protocol below. Each side declares a **compatibility number**, `r1_compat`, raised by one whenever an item
here changes in a way the other side has to know about. A client and a server with the same number agree on every
item; with different numbers, the items added after the lower number may not work.

**r1_compat: 1**

r1-mod's number is `R1_COMPAT` in `src/common/compat.h`. `tools/check_compat.py` checks it against the line above, and
CI runs that check.

## How each side declares it

| Side | Where | Since |
|---|---|---|
| Client | the connect userinfo: `r1_compat` (the number) and `r1_version` (r1-mod's SemVer, e.g. `1.0.0-dev.39`) | 1 |
| Server | its `getinfo` reply: `r1_compat` | codoMP_319 / r1-server builds from 2026-11-26 |

Before a join (`cx_match`, the server browser) the client reads the server's `getinfo` reply. A server that declares
no number, or a different one, gets a console line; the join goes ahead either way. The server browser marks servers
on another number, and its tooltip shows each server's. `cx_compat` prints the client's number and the last
server's.

## What r1-mod expects from a server

| Item | Direction | Details | Since |
|---|---|---|---|
| Server list | client → master | `getservers <gamename> 6 full empty` (`CoDOL319` / `CoDOLQA`), answered with `getserversResponse` (`--require-reachable` hides NAT-blocked servers on public masters) | 1 |
| Server info | client → server | `getinfo` reply keys read by the browser: `hostname`, `mapname`, `gametype`, `clients`, `g_humanplayers`, `sv_maxclients`, `pswrd` | 1 |
| Message of the day | client → server | `getinfo` keys `hostname` and `sv_motd`, shown in the loading screen's first tip (`setLoadingHint` on QA and 3.19) | 1 |
| Server text colour | client → server | `getinfo` key `sv_customTextColor`, `"r g b"` from 0 to 1, for `^;` text | 1 |
| Match key | backend → server | `getmatchkey [password]`, answered with `matchkey <32 hex key> <16 hex security id>`, `matchkey refused` or `matchkey unavailable` (`backend/local_auth/matchkey.py`) | 1 |
| Match variables | server → client | one server command each, `s <name> "<value>"`: `bg_bounces`, `bg_bouncesAllAngles`, `bg_disableLandingSlowdown`, `bg_bunnyHopAuto`, `bg_playerCollision`, `bg_climbAnything`, `player_duckedSpeedScale`, `player_proneSpeedScale`, `cg_noclip_scaler`, `cg_ufo_scaler`, `bg_weaponSwapStyle`, `bg_weaponAnimFix`, `r1_clientMod` (a folder name, or empty) | 1 |
| Chat | client → server | `say "<text>"` and `say_team "<text>"` reliable commands while in a match | 1 |
| Player names | client → server | the game's base64 `name` in the userinfo. Colour codes `^0`..`^K` (IW4x's set: `^:` rainbow, `^;` server colour, `^=`..`^K` fixed colours) may be in it. A name cannot hold `;`, so the server turns `^;` into `^<`, which the client draws as `^;` | 1 |
| Host commands | client → server, rcon | `god`, `noclip`, `ufo` `[slot]`; `endgame`; `devmap <map>` (after `g_gametype` when one is given) | 1 |
| GSC mods (`cx_mod`) | client → server, rcon | server with script mods: reads `codol_scriptMods`, `codol_scriptModInit`, `codol_scriptDialect`; asks `codol_scriptmodcheck <folder>`; sets `codol_scriptMods "<folder>\|<folder>"` and `codol_scriptModInit "<script> ..."`; `map_restart`; reads `codol_scriptModsLoaded`. Older server: reads `codol_scriptNativeOverlay` and `codol_scriptOverlay`, sets `codol_scriptNativeOverlay "<folder>"`, then `map_restart` | 1 |
| Compatibility number | both | client: userinfo `r1_compat`, `r1_version`; server: `getinfo` `r1_compat` | 1 |
| Join check | client → server | `getinfo` keys `gamename` (`CoDOL319` for codoMP_319, `CoDOLQA` for the QA build), `r1_wfirst` (codoMP_319: the first composed weapon number) and `r1_ncs` (FNV-1a of the net-const weapon names before it). The browser refuses a server for the other build, or one whose `r1_wfirst` differs from the client's own table for that map. `pswrd` is 1 when `r1_joinPassword` is set too | 1 |
| Reachability | server ↔ master, client → master | the master sends a listed server `getinfo r1probe-<token>` from a second port; `getreach <port>` answers `reachResponse <ip>:<port> reachable\|unreachable\|probing\|unknown` (r1-mod `host public`). With `--require-reachable`, unreachable servers are excluded from `getservers` and `/api/v1/servers` while `getreach` still reports their state | 1 |
| Master HTTP API | monitor / web → master | optional read-only HTTP JSON (`--http-port`): `GET /api/v1/servers` (supports `?gamename=`) and `GET /health` | 1 |

Everything else the client does (inspect animations, the stats overlay, `cx_loc`, playerdata) stays on the client and
does not depend on the server.

## Releases

| r1_compat | r1-mod | r1-server |
|---|---|---|
| 1 | 2026.11.11.3 | not declared yet (builds of 2026.11.11 implement the items above without declaring the number) |
