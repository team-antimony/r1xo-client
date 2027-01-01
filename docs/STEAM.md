# Steam friends, presence and invites

r1xo can optionally attach the local account backend to Steam for identity, rich presence, a
friends-only lobby and invite-to-join. Steam is an adapter, never a dependency: with `steam=0`,
with no Steamworks SDK, or with Steam not running, the client and backend behave exactly as they
do without this feature.

The tracker is `ROADMAP.md` §3.7; the decision record and alternatives are in
`work/steam-friends-integration.md` (untracked).

## Process boundary

```text
r1xo.exe (launcher)               backend/local_auth (64-bit Python)          game
  reads r1xo.ini steam=             steam/ worker thread                      r1xo.dll
  discovers steam_api64.dll  --->   load -> SteamAPI_Init                     (no Steam code)
  exports R1MOD_STEAM* env          presence + lobby + manual dispatch pump
  one log line                      validated invite -> control.run_join ---> existing StartGame push
```

- The Steam adapter lives in the bundled backend, not in `r1xo.dll` and not in the game. The game
  keeps its Demonware loopback path and never loads a Valve library.
- The backend's Python is 64-bit (`python.exe` is PE32+), so the adapter loads `steam_api64.dll`
  through the official Steamworks C flat API (`ctypes.WinDLL`). It never loads the game's 32-bit
  `steam_api.dll`, and it does not copy the x64 vtable shim from mw2-recompiled.
- One worker thread owns the Steam API. It initialises, pumps
  `SteamAPI_ManualDispatch_RunFrame`, handles callbacks and drains a bounded command queue. The
  lobby/control/game threads only enqueue work; they never call into Steam.
- Callback payloads are decoded from `CallbackMsg_t` with fixed `ctypes.Structure` layouts and
  checked against `sizeof` before use. The ABI subset follows `steam_api_flat.h` and
  `steam_api.json` from the installed SDK; `loader.validate_sdk_json()` can compare the resolved
  export names against a user-supplied `steam_api.json` (no Valve file is committed).

## Locating the SDK

Search order (first hit wins):

1. `steam_sdk_dir` in `r1xo.ini` (a directory or a full `steam_api64.dll` path; configured in `r1xo.ini` or via `--set`, never a UI path picker), exported by the
   launcher as `R1MOD_STEAM_SDK_DIR`.
2. `$STEAM_SDK_DIR`.
3. The staged client folder (`<staging>\client\steam_api64.dll`).

A file whose PE machine is not x86-64 is refused (`0x14c` is reported as a 32-bit DLL). Nothing is
copied into the repository. `steam_api*.dll`, `steam_appid.txt` and Steam logs are ignored by git.

## App id

`SteamAPI_Init` only succeeds for a licensed/configured app id. r1xo uses:

- `steam_app_id` in `r1xo.ini`, exported as `R1MOD_STEAM_APPID`; or
- the backend's `--steam-app-id`.

The default is **42750** (Call of Duty: Modern Warfare 3 Dedicated Server): it is free in every
Steam library and widely used as a base app id for mods, so Steamworks friends, presence and
lobbies work without buying a separate app id. An empty `steam_app_id=` also resolves to 42750;
use `steam=0` to turn the adapter off. `480` (Spacewar) is accepted when written explicitly and is
logged as development-only. Both 42750 and 480 are shared app ids: lobby membership is not
authentication, and Steam cannot launch r1xo from an invite under either (it would start the MW3
dedicated server or Spacewar; the friend must already be running r1xo).

The backend writes a generated `steam_appid.txt` in its working directory for the duration of the
process, because that is the documented development mechanism. If the backend created it, it is
removed on shutdown; if a file already existed with other content, its previous content is
restored instead of deleting the user's file. It is never committed or shipped. The adapter does
not set `SteamAppId` / `SteamGameId` environment variables and does not call
`SteamAPI_RestartAppIfNecessary` (which would relaunch through `steam://run/<AppID>`).

## Identity

After `SteamAPI_Init` the adapter reads the SteamID64 and persona name. They are exposed read-only
through the backend status/event log and mapped in memory to the canonical local account
(`profiles.sqlite` `profiles.user_id`, the game's xuid). The mapping never rewrites `profiles`
rows: SteamID64 is an optional external link, not a replacement for the local id.

## Presence

Rich presence is set with change-only updates (the Discord component follows the same rule):

- `r1xo` = build string (`R1MOD_VERSION`, e.g. `0.1.0-dev.39`) so other players on a shared app id
  without this key are not treated as r1xo players.
- `r1xo_channel` = `release`, `beta` or `dev` (`R1MOD_CHANNEL`). This is an out-of-protocol
  identity: the public testing branch still carries `-ptb.N` in `R1_VERSION`, so the connect
  userinfo `r1_version` and `r1_compat` are untouched. `R1_VERSION` already distinguishes the
  three builds (`0.1.0`, `0.1.0-ptb.N`, `0.1.0-dev.N`); the explicit channel also covers a
  release build made from a dev tree and makes the launcher line unambiguous.
- `connect` = the validated join line (`connect <host>:<port>`), only when a concrete game server
  address is configured. With `game_server=auto` (an on-demand local server) there is no stable
  advertised address and the key is absent; the invite then carries only the lobby and the host
  must share a reachable address.
- All keys are cleared on shutdown.

## Lobby and invites

At startup the worker creates one friends-only lobby (`k_ELobbyTypeFriendsOnly`, 18 members) and
publishes `r1xo` = build, `r1xo_channel` = channel and `connect` = join line. `InviteUserToLobby`
is available through the worker queue for a future UI; `GameLobbyJoinRequested` is handled on the
worker.

Validation before any join is attempted:

1. The lobby's `r1xo` data must equal this build and `r1xo_channel` must equal this channel; a
   missing or different value is refused.
2. The lobby must be this player's own lobby, or the inviting friend must be the lobby owner.
3. The `connect` value is parsed strictly: `connect <host>[:<port>] [password]`, where the host is
   1-253 characters of `A-Z a-z 0-9 . - _`, the port is 1-65535, and the optional password is at
   most 63 characters of a conservative set that excludes whitespace, `;"'\\`$()<>|&^` and all
   control characters. Anything else, including extra tokens, is refused without echoing the
   value.
4. A refused invite is logged once with the reason and never reaches the game.

An accepted invite becomes a normal backend join: `control.run_join()` fetches the match key and
pushes the StartGame over the client's existing lobby connection. LAN/relay invites and direct
connect are unchanged.

## The TCLS login gate (friends UI)

The 3.19 client draws its Friends panel (Game Friends / Tencent QQ, friend invite) only while its
TCLS login state is on. The Scaleform builtin `AS_IsTCLSLogOn` returns `dword_331C5C0 == 1`
(0x331C5C0 in the retail image); the retail TCLS launcher is gone, so r1xo never set it and the
panel stayed hidden.

When the launcher decided Steam is on, `src/client/component/steam_bridge.c` keeps that one gate
on (`steam_tcls=1`, the default). This is a bridge, not a TCLS emulation: no shared memory,
`--tcls-*` arguments or Tencent service is created. The social data comes from the backend:

- the friends store (`friends319.py`) answers the client's friend list, and merges the Steam
  adapter's cached friend snapshot (SteamID64 as the user id, persona as the name, persona state as
  online) beside the local players;
- a party invite (service 6 task 14) addressed to a Steam friend id calls
  `InviteUserToLobby` on the Steam worker instead of being relayed locally; the friend then
  accepts through `GameLobbyJoinRequested`, which uses the validated `connect` line;
- `steam_tcls=0` restores the hidden panel and leaves the game exactly as before.

## Steam P2P custom-room relay (`ISteamNetworkingMessages`)

When a player hosts a custom game (`game_server=auto`) with Steam active and `steam_p2p` enabled,
`backend/local_auth/steam/p2p.py` bridges standard loopback UDP traffic from `codoMP_319` /
`r1xo.dll` over Valve's Steam Datagram Relay (SDR) so friends can join without port forwarding or
sharing a public IP:

- **Host (`P2PHostRelay`):** `CustomGameServers` triggers `steam.start_p2p_host(port, map_name, mode)`
  when a room server starts or is reused, publishing `r1xo_mode=p2p`, `r1xo_host_steamid`,
  `r1xo_port`, `r1xo_map`, `r1xo_gametype`, and (when `ISteamNetworkingUtils` has a ready ping
  location) `r1xo_ping_loc` on the Steam lobby. Each authorized lobby member gets an isolated
  ephemeral loopback UDP socket talking to `127.0.0.1:<game_port>` so the server sees distinct
  client ports. Stopping, idling, or orphaning the server calls `steam.stop_p2p_host()` and clears
  the P2P lobby metadata.
- **Joiner (`P2PClientRelay`):** Accepting a P2P lobby invite (`GameLobbyJoinRequested` →
  `LobbyEnter` → `invites.validate_join_request`) verifies `r1xo_host_steamid == lobby_owner`,
  estimates pre-join SDR latency from `r1xo_ping_loc` via
  `ISteamNetworkingUtils::EstimatePingTimeBetweenTwoLocations`, opens a loopback UDP relay at
  `127.0.0.1:<ephemeral_port>`, stays in the host's Steam lobby while the relay is active (so the
  host's lobby-membership allowlist accepts its packets), and hands that local endpoint to
  `control.run_join()` for the normal 3.19 `StartGame` push. Disconnecting or shutting down leaves
  the host's lobby and tears down the client relay socket.
- **Diagnostics & resilience:** `SteamNetworkingMessagesSessionFailed_t` (`1252`) immediately evicts
  broken peers and emits `steam_p2p_session_failed` (with end reason, debug text, and relay PoP);
  `SteamRelayNetworkStatus_t` (`1281`) and `GetSessionConnectionInfo` expose SDR readiness, ping,
  quality, and relay PoP in `status()` (polled on the Steam worker thread); `ISteamUtils::SetWarningMessageHook`
  routes Steamworks SDK warnings to `steam_sdk_warning` events.
- **Lobby signaling:** Compact validated JSON messages (`ready`, `start`, `chat`, `state`, ≤ 1024 B)
  travel over `SendLobbyChatMsg` / `GetLobbyChatEntry` and emit `steam_lobby_signal` events; no raw
  console command is ever executed from lobby chat.
- **Security & fallback:** Inbound P2P sessions and packets are strictly allowlisted to current
  lobby members (host) or the active host SteamID64 (joiner); unauthorized peers on shared app IDs
  (`42750`/`480`) are dropped and their session closed. Idle peer sockets expire after 60 s.
  All Steam API calls stay on the single Steam worker thread (1 ms polling while a relay is active;
  10 ms when idle). Missing `ISteamNetworkingMessages` exports fail soft to direct `host:port`.

Steam friend rows are read-only and refreshed on the worker every 10 s; no Steam call runs on the
lobby/game thread. Local friends, LAN/relay invites and the Demonware protocol are unchanged.
The panel's second tab is patched to **Steam Friends** (`codo.gfx.bps`): the Game Friends tab
shows local Demonware friends, the Steam Friends tab shows SteamID64 rows, and the full merged
list remains in `DataID.FRIENDS` for party invites. The Tencent QQ panel is bypassed, not queried.

## Configuration

```ini
[r1xo]
; auto = on when a 64-bit Steamworks SDK is found and Steam is usable;
; 0 = off (Steam never loads); 1 = try, and log why it could not start.
steam=auto
; folder holding steam_api64.dll (or a full path to the DLL); empty = $STEAM_SDK_DIR, then the
; launcher folder
steam_sdk_dir=
; Steam app id; 42750 = MW3 dedicated server base (default, free in every Steam library);
; 480 = Spacewar, development only; empty also uses 42750
steam_app_id=42750
; 1 = keep the 3.19 Friends panel (TCLS login gate) unlocked while Steam is on; 0 = hidden
steam_tcls=1
; auto = enable Steam P2P custom-room relay when Steam + ISteamNetworkingMessages are available;
; 0 = disable P2P relay while keeping Steam friends/presence; 1 = try
steam_p2p=auto
```

The backend also accepts `--steam-p2p auto|0|1` (or `R1MOD_STEAM_P2P`).

The launcher decides once, before spawning the backend, exports `R1MOD_STEAM` (`0`/`1`),
`R1MOD_VERSION`, `R1MOD_CHANNEL` (`release`/`beta`/`dev`), `R1MOD_STEAM_APPID` and
`R1MOD_STEAM_SDK_DIR` when set, and writes one line:

```text
steam: off (steam=0)
steam: auto, no steam_api64.dll found; off
steam: auto, SDK C:\...\steamapi64.dll; on (dev, 0.1.0-dev.39, app 42750)
steam: on (steam=1, app 480, beta)
```

An external backend that was not started by the launcher has no `R1MOD_VERSION`/`R1MOD_CHANNEL`;
it uses `unknown` for both, so it cannot claim a release identity.

## Limits

- Shared app ids (42750, 480) are not a trust boundary. The adapter only acts on joins from its own
  lobby or from the lobby's owner and revalidates the join line.
- Steam cannot start r1xo from an invite under an app id that is not r1xo's own; the friend must
  already be running r1xo. A production AppID is a partner/user decision.
- The in-game Steam overlay and host migration are out of scope. Steam P2P relay uses
  `ISteamNetworkingMessages` (UDP-over-SDR); direct `host:port` connects remain unchanged.
- Second Steam instances on one machine and Flatpak/snap namespaces are not handled by this adapter.
- `ValvePython/steam` (MIT) was evaluated as option B: it is a CM/protobuf client for friends,
  presence and messaging, but it needs account credentials and Steam Guard, opens a second CM
  session that can conflict with the running Steam client, and exposes neither Steamworks lobbies
  nor P2P transport. It is not a dependency and is not implemented; the Steamworks flat API
  (option A) covers every requirement here.
