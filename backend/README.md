# backend

The local Demonware backend for Call of Duty: Online 3.19.26.22: HTTPS auth on `127.0.0.1:8443`, the lobby on
`127.0.0.1:3075`, STUN on `127.0.0.1:8000`, rooms and the StartGame push, and publisher files. It is loopback-only
and stands in for Tencent's services; it is not an account service. The server-list master is external by default;
the backend starts a local one only when asked.

The r1-mod launcher starts it (`backend_cmd` in `r1xo.ini`) when nothing listens on 443 yet.

## Set up once

From this folder, with your unpacked QA game folder and CoD Online 1.1.1.13 install:

```
uv run --with cryptography python make_ca.py <game_dir>
uv run python make_playlists.py <1.1.1.13 install>
```

1. `make_ca.py` makes a local CA and the HTTPS certificate (`pki\`) and copies the CA over the game's `cacert.pem`
   (the original is kept as `cacert.pem.orig`), so the client trusts the local auth.
2. `make_playlists.py` builds the QA playlist publisher file from the 1.1.1.13 reference playlist
   (`publisher\mp_playlists_shipRetail_release.info`); `--solo` lets one player start a room, `--maps` keeps only
   maps both builds ship.
3. The menu-lock publisher file (`publisher\configs_s.info`, which greys out the PvE/co-op/store entry points) is
   served as-is when you place one there; r1-mod does not generate it.
4. The 3.19.26.22 client gets its publisher files from `publisher\319\` instead (its `configs_s.info` is encrypted
   for that client and is not built by r1-mod). `make_publisher319.py` writes the playlist (Team Deathmatch,
   Free-for-All, Domination, Search and Destroy, Kill Confirmed and Charge on the 22 maps both the 3.19 client and
   the QA server zones have), a 7-day daily-challenge rotation, the market UI file (no supply drops) and the
   telemetry/market switches. `MOTD.info` and `broadcast.info` are generated on each request unless one is placed
   there: a notice with debug information about this r1-mod build (branch and commit, client, player, backend
   uptime, and the game server's `getinfo` answer), and a one-line server message. The MOTD panel only renders
   colour as a web view (`format=2` loads the message as a URL), so the coloured notice is a page served on
   `http://127.0.0.1:8000` (`--content-port`, `local_auth/content.py`), next to a plain-text copy.

`pki\`, `publisher\`, `data\` (profiles), `state\` (the native server's home) and `logs\` are made locally and are
never committed.

## Run

```
uv run --with cryptography python -m local_auth.server --player <name> --lobby-port 3074 --stun-port 8000
```

A name selects a local profile (`data\profiles.sqlite3`); it is not a password. Do not expose or port-forward this
service. No Tencent account credentials are read.

The master (off by default): start one with `--master-port 20810`, or run `python -m local_auth.master` on its own.
The client and dedicated servers use `master=` / `net_master=` / `-Master`; a loopback value makes the launcher start
this bundled master. Game servers send `heartbeat <game>` once a minute (the native server does with
`+set sv_master1 127.0.0.1:20810`, as `run_native.ps1` sets) and `heartbeat flatline` when they stop. A heartbeat
is not trusted on its own: the master answers `getinfo <challenge>` and lists the server only when an
`infoResponse` with that challenge comes back from the same address (r1-server echoes it). A server is dropped
200 s after its last answer, or when it does not answer the challenge that follows a flatline. `getservers
[gamename] <protocol> [full] [empty]` returns the matching addresses (Quake 3 rules: full and empty servers only
when asked; the browser asks for both); r1-mod's server browser asks each server for its map and players. Each
source IP gets its own rate limit for heartbeats (burst 20, then one per 3 s) and server lists (burst 6, then one
per 3 s), plus global caps, and at most 32 servers listed or being checked; packets that are too large or malformed
are dropped and counted in a `master_dropped` log line once a minute. `--master-port 0` turns it off;
`python -m local_auth.master` runs it alone (standard library only, so the one file can run on another host).
The public master does not depend on this backend.

## 3.19 lobby services

For the 3.19.26.22 client the backend also answers these Demonware services; the behaviour was established from
live traffic against a third-party 3.19 platform (Ember Forge) and the client's own readers, with no third-party
source code. State is kept per player under `state\`.

The 3.19 data files are local and untracked:

- `data\319\tables\mp_coMarketplaceItems319.csv` — the 3.19 table (20,208 rows, ids 100..60,901).
  Copy it to both `src\r1xo-client\data\319\tables\` and `r1xo-client\data\319\tables\`.
- `data\319\playerdata_seed.bin` — an optional stored `8/3` public-profile record used for a
  first login. `python -m local_auth.classseed319 --from-record <record> --set 0.primary=<id>
  --out data\319\playerdata_seed.bin` patches class fields while preserving the record's
  counter and trailing definition fields. `R1_PROFILE_SEED` overrides the path.
- `state\store319_catalog.json` — `python -m local_auth.catalog319 --build` writes the 3,884-SKU
  storefront catalog from the staged table; the client pages it through task 70. It is runtime state, not committed.

Restart a running backend after changing Python or the staged data. The targeted `wat` policy is
`Store319(..., wat_weapons=[...])`: only attachment/camo rows whose name ends in that weapon's
base are added; the default remains every non-`wat` row with a spawnable definition.

- **Store** (`store319.py`, service 80, `state\store319.sqlite`): wallet balances, inventory and the player summary.
  A player starts owning the client's 3.19 `mp/coMarketplaceItems319.csv` non-`wat` rows that have a
  spawnable definition (3,982 items; the 7 `UNRESOLVABLE_ITEMS` rows with no WeaponDef are dropped; from
  `data\319\tables\`) with 500,000 COD points and coins. The 20,208-row table does not fit one client reply, and
  `wat` attachments are not inventory-managed by default. The seed policy is versioned, so a policy change re-seeds
  existing users without deleting the database. `python -m local_auth.catalog319 --build` writes the storefront
  catalog: non-`wat` offered rows, small categories first, paged by the client's page fields; prices are nominal because the
  economy is not service-driven. Purchases still debit the wallet and grant the sku's items when the catalog lists
  the sku.
- **Daily challenges and supply drops** (`rewards319.py`, service 139 task 4, `state\rewards319.sqlite`): the daily
  challenge selection (stable per player per day) and up to three rerolls. Opening a supply drop answers "not found"
  until r1-mod has reward pools. The ten daily challenges in the menu come from the publisher file; their progress
  is written by the game server.
- **Friends and presence** (`friends319.py`, services 9, 68, 6/5, 6/14, 12/10, `state\friends319.sqlite`): add by
  name, proposals, accept, reject, remove, friend chat, party invites and online / in-match status between players
  on the same backend. Changes reach the other player at once through Demonware pushes.
- **Secure playerdata** (`secure319.py`, service 8 task 2): the client's rank, prestige and unlock flags
  (`mp/playersecuredata.def`). The backend answers with the player's stored profile (`state\profiles\mpdata_s.<uid>`
  from the game server, else `mpdata_s`, else zeros) with the typical-PvP map gate slots raised to 100, so every map
  selection of `war dm dom sd conf cha` unlocks; rows of the PvE modes keep their gates. It also raises the
  `uf_<item>_rank` / `uf_<item>` gates of the granted inventory items. Rank/prestige are not rewritten:
  static 1649370 analysis shows `equipLevel` is a ProductObj/SKU display property, while `unlockFlagsNew`
  is the native gate. It reads the client's own `mp\coMapList.csv` and `mp\unlockFlags.csv` from
  `data\319\tables\` and serves the profile unstamped when they are missing.
- **Class profiles** (`dwprofiles.py`, service 8 tasks 1/3): the 32,764-byte `mp/playerdata.def` public profile.
  Stored per user; a missing user can fall back to the local, untracked `data\319\playerdata_seed.bin`. Create or
  patch one with `python -m local_auth.classseed319` (class offsets checked against a live 3.19 profile).
- **Match start** (`matchmaking319.py`, services 21 and 6/14 to the match server): the 3.19 client starts a room's
  match itself. On Ready the backend answers with the room message the client waits for; the client then searches
  for a server (21/5), and the backend puts `--game-server` on the room's map and mode (`map`, or `map_restart` for
  a fresh match when it is already there), waits until it answers on that map, and returns it. The client books it
  (`mmbook`), sends its start command (`mmstart`: mode, map, time limit applied over rcon) and broadcasts StartGame
  to the room, which the backend echoes back; that makes it join. A room on a map the server cannot load gets no
  server. `--room-autostart` is ignored for this client.

## Tests

```
uv run --with cryptography python -m unittest discover -s tests -v
```

The HTTPS test needs `pki\` (run `make_ca.py` first); it is skipped otherwise.
