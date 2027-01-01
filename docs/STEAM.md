# Steam Friends, Presence & P2P Relays

r1xo can optionally connect its local backend to Steam for **identity**, **rich presence**, a **friends-only lobby**, **in-game Steam friends**, and **zero-port-forward P2P custom games**.

> [!NOTE]
> **100% optional:** Steam is an adapter, never a dependency. With `steam=0`, no Steamworks SDK, or Steam closed, r1xo works identically without it.

## Quick setup (3 steps)

1. **Supply a 64-bit `steam_api64.dll` (Steamworks SDK 1.50+):** Copy one from a 64-bit Steam game you own (for example TF2, CS2, Dota 2, VRChat, Warframe, or Lethal Company) into `<staging>\client\steam_api64.dll` — or set `steam_sdk_dir=` in `r1xo.ini`.
2. **Keep Steam running** while launching r1xo.
3. **Verify `r1xo.ini`:** `steam=auto` and `steam_app_id=42750` (default) work out of the box.

## Configuration (`r1xo.ini`)

```ini
[r1xo]
; auto = enable when a 64-bit SDK is found and Steam is running
; 0    = off (never loads Steam)
; 1    = force try and log why it could not start
steam=auto

; Folder or full path to steam_api64.dll (empty = $STEAM_SDK_DIR -> <staging>\client\)
steam_sdk_dir=

; Steam App ID: 42750 = MW3 Dedicated Server (default, free in every Steam library)
; 480 = Spacewar (dev testing only when set explicitly)
steam_app_id=42750

; 1 = unlock the 3.19 Friends panel (TCLS gate) while Steam is active; 0 = keep hidden
steam_tcls=1

; auto = enable Steam P2P custom-room relay when ISteamNetworkingMessages is available
; 0    = disable P2P relay (keep friends/presence); 1 = force try
steam_p2p=auto
```

The backend also accepts `--steam-p2p auto|0|1` (or `R1MOD_STEAM_P2P`) and `--steam-app-id` (or `R1MOD_STEAM_APPID`).

### Startup status log lines

The launcher resolves Steam settings once before starting the backend and logs one line:

```text
steam: off (steam=0)
steam: auto, no steam_api64.dll found; off
steam: auto, SDK C:\...\steam_api64.dll; on (dev, 0.1.0-dev.39, app 42750)
steam: on (steam=1, app 480, beta)
```

An externally started backend without `R1MOD_VERSION` / `R1MOD_CHANNEL` reports `unknown` for both so it cannot spoof a release identity.

## Process boundary

```text
r1xo.exe (launcher)               backend/local_auth (64-bit Python)          game
  reads r1xo.ini steam=             steam/ worker thread                      r1xo.dll
  discovers steam_api64.dll  --->   load -> SteamAPI_Init                     (no Steam code)
  exports R1MOD_STEAM* env          presence + lobby + manual dispatch pump
  writes one status line            validated invite -> control.run_join ---> existing StartGame push
```

- **Zero Valve DLLs in the game:** The adapter runs inside the 64-bit Python backend, never in `r1xo.dll` or the 32-bit game process.
- **Direct 64-bit flat API:** Loads `steam_api64.dll` via `ctypes.WinDLL` using the official Steamworks C flat API (`SteamAPI_ManualDispatch_RunFrame`). 32-bit `steam_api.dll` (`0x14c`) is rejected automatically.
- **Single worker thread:** One dedicated thread owns all Steam API calls, callback decoding (`CallbackMsg_t` with `sizeof` checks), and a bounded command queue. Lobby/control threads only enqueue work.
- **SDK verification:** `loader.validate_sdk_json()` can verify resolved exports against a user-supplied `steam_api.json` (no Valve file is committed).

## SDK search order & App ID rules

**SDK lookup (first match wins):**

1. `steam_sdk_dir` in `r1xo.ini` (exported as `R1MOD_STEAM_SDK_DIR`)
2. `$STEAM_SDK_DIR`
3. `<staging>\client\steam_api64.dll`

**App ID behavior:**

- **Default (`42750`):** Call of Duty: Modern Warfare 3 Dedicated Server — free in every Steam library. Empty `steam_app_id=` also resolves to `42750`.
- **Dev option (`480`):** Spacewar, accepted when set explicitly and logged as development-only.
- **Temporary `steam_appid.txt`:** Written in the backend working directory while running and cleaned up (or restored to prior content) on shutdown. Never committed or shipped.
- **No relaunch hijacking:** The adapter never sets `SteamAppId` / `SteamGameId` env vars or calls `SteamAPI_RestartAppIfNecessary`.

## Identity, presence & lobbies

- **Read-only identity:** Reads your SteamID64 and persona name and links them in memory to your local `profiles.sqlite` account (`profiles.user_id`) without modifying database rows.
- **Change-only rich presence:** Sets `r1xo` (build string), `r1xo_channel` (`release`/`beta`/`dev`), and `connect` (`connect <host>:<port>` when a reachable address exists), then clears all keys on shutdown.
- **Friends-only lobby:** Creates an 18-slot `k_ELobbyTypeFriendsOnly` lobby at startup and handles `GameLobbyJoinRequested` on the worker thread.

### Strict invite validation

Before any Steam invite reaches `control.run_join()`, all 4 checks must pass:

1. **Build & channel match:** Lobby `r1xo` and `r1xo_channel` must match this client exactly.
2. **Owner check:** The lobby must be your own or owned by the inviting friend.
3. **Strict `connect` syntax:** Must match `connect <host>[:<port>] [password]` (host 1–253 safe chars, port `1..65535`, optional password ≤ 63 safe chars with no shell/console metacharacters or extra tokens).
4. **Silent reject on failure:** Invalid invites log once with the reason and never touch the game.

## In-game Friends panel (TCLS login gate)

The 3.19 client only shows its Friends panel when `AS_IsTCLSLogOn` (`dword_331C5C0 == 1`) is true.

- **Lightweight bridge:** With `steam_tcls=1` (default when Steam is active), `src/client/component/steam_bridge.c` unlocks that single flag — no TCLS service, shared memory, or `--tcls-*` args are created.
- **Merged friends list:** `friends319.py` merges cached Steam friends (refreshed every 10 s on the worker thread) beside local Demonware players. The patched UI (`codo.gfx.bps`) shows **Game Friends** on tab 1 and **Steam Friends** on tab 2 (Tencent QQ is bypassed).
- **Party invites:** Sending an in-game party invite to a Steam friend calls `InviteUserToLobby` on the Steam worker.
- **Opt-out:** Set `steam_tcls=0` to keep the panel hidden.

## Steam P2P custom-room relay (`ISteamNetworkingMessages`)

When hosting a Custom Game (`game_server=auto`) with Steam and `steam_p2p` enabled, `backend/local_auth/steam/p2p.py` tunnels loopback UDP over Valve's **Steam Datagram Relay (SDR)** so friends can join without port forwarding or sharing your public IP.

- **Host (`P2PHostRelay`):** Starts automatically when a room server spawns, publishes `r1xo_mode=p2p`, `r1xo_host_steamid`, `r1xo_port`, `r1xo_map`, `r1xo_gametype`, and `r1xo_ping_loc` to the lobby, and assigns each authorized member an isolated ephemeral loopback socket to `127.0.0.1:<game_port>`.
- **Joiner (`P2PClientRelay`):** Verifies `r1xo_host_steamid == lobby_owner`, estimates pre-join SDR ping, opens a local relay socket (`127.0.0.1:<ephemeral_port>`), stays in the host's lobby while active, and hands that local address to `control.run_join()`.
- **Security & fallback:** Inbound P2P sessions are strictly allowlisted to current lobby members (host) or the active host SteamID64 (joiner). Idle peer sockets expire after 60 s. Missing `ISteamNetworkingMessages` exports fail soft to direct `host:port`.
- **Diagnostics & signaling:** Handles `SteamNetworkingMessagesSessionFailed_t` (`1252`), exposes SDR status/ping/PoP via `SteamRelayNetworkStatus_t` (`1281`), routes SDK warnings to `steam_sdk_warning`, and supports compact JSON lobby signals (`ready`, `start`, `chat`, `state`, ≤ 1024 B — never raw console commands).

## Known limits

- **No cold launch on shared App IDs:** Under `42750` or `480`, accepting a Steam invite cannot launch r1xo from cold (Steam would launch MW3 Dedicated Server or Spacewar). Your friend must already have r1xo open.
- **Shared App IDs are not a trust boundary:** All lobby joins are re-verified for build, channel, ownership, and `connect` syntax.
- **Out of scope:** In-game Steam Overlay, host migration, second Steam instances on one machine, and Flatpak/Snap sandboxed Steam namespaces.
- **Why not `ValvePython/steam`?** It requires Steam credentials/Steam Guard, conflicts with the running Steam client's CM session, and lacks Steamworks lobbies and P2P relays. The Steamworks flat API covers every requirement cleanly.

> [!NOTE]
> Roadmap tracker: `ROADMAP.md` §3.7. Architecture decision record: `work/steam-friends-integration.md` (untracked).
