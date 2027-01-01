# r1xo Reference Manual

Complete reference for **r1xo** commands, dvars, hooks, and engine behavior. For quick setup and building, see [README.md](../README.md).

## Quick jump

| Category | Sections |
|---|---|
| **Setup & UI** | [Launcher](#launcher-team-antimonyr1xo-launcher) · [Console](#console) · [In-game console & server browser](#in-game-console-and-server-browser) · [Loose UI files](#loose-ui-files) · [Live UI inspection (3.19)](#live-ui-inspection-319) |
| **Matches & Mods** | [Rooms & starting a match](#rooms-and-starting-a-match) · [GSC mods](#gsc-mods) · [Client mods](#client-mods) · [Direct connect](#direct-connect) |
| **Gameplay & HUD** | [Stats overlay](#stats-overlay) · [Weapon swap style](#weapon-swap-style) · [Reload clip families](#reload-clip-families) · [Movement dvars](#movement-dvars) · [HUD info](#hud-info) |
| **3.19 Retail** | [3.19.26.22 overview](#3192622) · [Discord rich presence](#319-discord-rich-presence-discord1) · [Steam integration](#319-steam-friends-presence-and-invites-steamauto) · [UI text audit](#ui-text-audit-and-length-budgets) · [Voice chat](#319-voice-chat-voice_enabled1-experimental--untested) |

## Launcher ([team-antimony/r1xo-launcher](https://github.com/team-antimony/r1xo-launcher))

`r1xo.exe` is a cross-platform native Rust + WebView (`tao` + `wry`) launcher maintained in
[team-antimony/r1xo-launcher](https://github.com/team-antimony/r1xo-launcher) and downloaded from
[r1xo.imaginary.network/download](https://r1xo.imaginary.network/download) or
[team-antimony/r1xo-launcher/releases](https://github.com/team-antimony/r1xo-launcher/releases). It stages client and
server payloads under OS ProgramData (`C:\ProgramData\r1xo` on Windows, with `%LOCALAPPDATA%\r1xo` fallback only if
ProgramData is non-writable; `/var/lib/r1xo` or `$XDG_DATA_HOME/r1xo` on Linux; `/Library/Application Support/r1xo`
or `~/Library/Application Support/r1xo` on macOS):

1. On startup, checks the latest tagged GitHub Releases on `team-antimony/r1xo-launcher`, `team-antimony/r1xo-client`,
   and `team-antimony/r1xo-server` (falling back to Cloudflare R2 `https://releases.imaginary.network/channels/{release,beta}.json`, `schema: 2`)
   for independent **Launcher**, **Client**, and **Server** updates and fetches master metadata (`GET /health`,
   `GET /api/v1/servers`).
2. Verifies the selected **Game Directory** (`codoMP_client_shipRetail.exe`) using pure-Rust PE32 parsing (`pelite`)
   for build `1649370`, retail section/signature checks, and SHA-256. Unpacked or modified executables are strictly
   rejected.
3. Prepares `dwauth.ini` (`127.0.0.1`, ports `3075` / `8443`), `stun.ini` (`127.0.0.1`), `iips.ini` (`enable_iips=1`),
   `buildconfig.ini`, and `cacert.pem` (trusting the local CA), backing up stock files once as `<name>.orig`.
4. Starts the local Demonware backend (`backend/local_auth/server.py`, `CREATE_NO_WINDOW` on Windows, piping
   `[backend]` logs into the launcher's embedded log drawer and `<staging>\logs\backend.log`), installs
   `r1-version.dll` as `<game>\version.dll` and `<game>\IIPS\version.dll` (with `.orig` + `.sha256` verification),
   and starts `codoMP_client_shipRetail.exe` (natively on Windows, or via Wine/Proton/CrossOver/Whisky with
   `WINEDLLOVERRIDES="version=n,b"` on Linux/macOS).

### Window, command line and profiles

Started with no arguments, `r1xo.exe` opens the native WebView window with zero background console window
(`windows_subsystem = "windows"` on Windows):

- **Play**: Profile selector (`+ New`), Player Name, **Game Directory** (`Browse…` + `Re-check` + inline verified
  retail build badge), Skip Intro / Close-on-Launch, 3-column Video options (`+set r_mode`, `+set r_displayMode`,
  `+set r_displayRefresh`), `PLAY CLIENT` + `HOST SERVER`, and a collapsible log drawer.
- **Releases**: Independent **Launcher**, **Client**, and **Server** cards with `SHA-256 verified (HTTPS)` badges,
  download/verify actions, and 1-line Master status. (`r1xo-client-*.zip` contains no `r1xo.exe` binary and is also
  published on `team-antimony/r1xo-client` GitHub Releases; server zips are not distributed on GitHub.)
- **Settings**: Gameplay & Network (`game_server`, `master`, `game_args`, `lang`, `ui_theme`, `ui_hide_unsupported`,
  `input_raw`, `input_gamepad`, `client_disable_cef`), **Integrations** (Steam `auto`/`1`/`0`, `steam_app_id`
  defaulting to `42750`, `steam_tcls`; Discord Rich Presence & `discord_invite` pinned to the canonical r1xo
  Discord app), Updates
  (`channel`, `auto_update_client`, `auto_update_server`), and Appearance (built-in + `<staging>\themes\*.toml`
  presets, live accent/rounding/density customizer, WCAG contrast warnings). Staging and backend directory overrides
  are intentionally absent from the UI and controlled only via CLI/env.

Passed CLI options, `r1xo.exe` attaches to the parent terminal on Windows (`AttachConsole`) and runs headlessly when
requested:

| Option / Env | |
| --- | --- |
| `--staging-dir` / `R1XO_STAGING_DIR` | override the ProgramData / OS staging root (fails loudly if non-writable) |
| `--game-dir` / `R1XO_GAME_DIR` | override the retail `3.19.26.22` directory (`R1MOD_GAME_DIR` also read) |
| `--client-dir` / `R1XO_CLIENT_DIR` | override the staged client payload directory |
| `--server-dir` / `R1XO_SERVER_DIR` | override the staged dedicated server directory |
| `--master` / `R1XO_MASTER` | override the master server `host:port` (`R1_MASTER` also read) |
| `--manifest-url` / `R1XO_MANIFEST_URL` | override the Cloudflare R2 release manifest URL |
| `--channel` / `R1XO_CHANNEL` | release channel (`release` / `beta`) |
| `--auto-update` / `--no-auto-update` (`R1XO_NO_AUTO_UPDATE`) | force or disable automatic updates for this run |
| `--check-updates` / `--update-client` / `--update-server` | check or stage R2 releases headlessly and exit |
| `--launch-server` | launch the staged dedicated server (`codoMP_319.exe`) |
| `--wine` / `R1XO_WINE`, `--wineprefix` / `WINEPREFIX` | override Wine binary or prefix on Linux/macOS |
| `--gui` / `--cli` | force the WebView window or headless CLI launch |
| `--profile <name>` / `--list-profiles` | switch/clone profile or list profiles in `<staging>\profiles\` |
| `--set <key>=<value>` / `--no-launch` | update an `[r1xo]` setting in the active profile, or apply and exit |
| `--skip-intro` / `--intro` / `--no-wait` / `--help` | intro video override, return immediately, or print CLI help |

**Profiles & Config (`<staging>\r1xo.ini`, `[r1xo]`, schema 1):** `r1xo.ini` in `<staging>` is always the active
profile (`profiles\<name>.ini` stores saved copies; `launcher.json` stores update/theme preferences). Switching
profiles is blocked while a client or server process is running.

**Player name:** without a Demonware account name, `dw_username` stays `unknown_user` and `sub_6CA5B0` replaces it
with the first 9 characters of the Windows user name + "Client" (GetUserNameA, `sub_643770`), hence "aClient".
The `name` dvar defaults to `dw_username`. The launcher sets `dw_username`; the DLL also applies `player_name` from
`r1xo.ini` through `cx_name` if it differs. `dw_username` keeps 15 characters, `name` 31.

**Key bindings:** The lobby warning "检测到有重要操作命令未绑定按键" (*an important command has no key*) came from `+reload`:
- Retail engine defaults bind `r` to IW4's combined `+usereload`, but CoDOL splits use (`+activate`, `e`) from reload.
- Its 41-command settings list (`dword_CE1E50`, mirrored to playerdata `keyBindings`) only checks `+reload`.
- Before the lobby opens, `r1xo.dll` binds `r` to `+reload` whenever `+reload` is unbound and `r` is free or still `+usereload` (`apply_default_binds`, bind table `dword_1A2762C`). It runs every launch so it does not rely on `players\config_mp.cfg`.

`tools\dev\launch.py` (Frida) and `tools\dev\inject.py [dll]` still work for late injection; the STUN redirect is too late in that mode and only the Frida hooks cover it.

## Console

A console window opens in the game process with 24-bit ANSI/VT color styling (matching the in-game ImGui console). Output writes to the window, overlay console, and `r1xo.log` (plain text, rotated to `r1xo.log.old` each launch with a session header).

- **External input pipe (`r1-mod_in.txt`):** Append lines next to the DLL while the game runs. Every complete line (ending with a newline) is polled every 200 ms and executed in order, one line per frame on the game thread (or immediately during startup/map load).
- **Log flushing:** Output flushes to `r1xo.log` within ~100 ms; run `cx_logflush` to flush immediately.

| Command | What it does |
|---|---|
| `dvar <name>` | print a dvar's value, type, what it accepts and its default (via `Dvar_FindVar`): `com_maxfps = 250  (int; accepts 0 .. 1000; default 85)` |
| `cmdlist [filter]` | list registered engine commands |
| `help` | usage |
| anything else | sent to the game command buffer (`Cbuf_AddText`) |

Registered inside the game (usable from game scripts and the engine console path):

| Command | What it does |
|---|---|
| `r1mod` | module base and rebase delta |
| `cx_dvar <name>` | print a dvar |
| `connect <ip>[:port] [password]` | join a server: the same join as `cx_match` and the server browser (default port 28960) |
| `cx_net [direct <ip>[:port] \| off]` | packet counters; `direct` is the old raw UDP transport, unencrypted, for debugging only: it stays on (every lobby start goes to that target) until `cx_net off`. QA: registers the game dvars as soon as the connect starts (see `cx_gdvars`) |
| `cx_backend` | whether the local backend's control channel answers (`backend_control_port` in `r1xo.ini`, default 20812) |
| `cx_join_cancel` | stop a join that is still waiting for its room, preload or start |
| `cx_trace <text>` / `off` / `*` | log `Com_sprintf` results containing the text |
| `cx_gdvars` | run G_RegisterDvars (0x4E2AC0) so `g_gametype` and friends exist in a remote match |
| `cx_name [new name]` | show or set the player name (dvar `name`, userinfo `name`, 31 bytes max) |
| `cx_version [0\|1]` | show or hide the version line (on 3.19, publishes or clears dvar `version`, which the game's own UI draws) |
| `cx_menu` | skip the first-run operator screen by hand with dvar 3233 (normally not needed: see Launcher, step 6) |
| `cx_playerdata [reset\|list\|restore [n]]` | re-apply the saved playerdata (classes, tutorial flags); `reset` drops the saved file and reloads the seed. Every launch backs the file up to `playerdata_backups\` first (newest 20 kept); `list` shows them (1 = newest), `restore n` puts one back after backing up the current file. Class and character ints in the buffer are stored as `key ^ rotr(value, 8)` with a key the game picks every launch (stats object +37156, flag +37160); the file keeps that key and flag after the buffer (12-byte `R1PK` trailer) and r1xo puts them back on load. Files saved without it decode to garbage item ids, which crashed the class item lookup or reset every class |
| `cx_unlock [0\|1]` | mark every item owned (default on; create `r1-mod_nounlock.txt` to start with it off) |
| `cx_operator [name [1-12]]` | without arguments, list your 12 characters and all 27 operators. With a name (`cx_operator ghost`, `cx_operator cha_soap 3`), put that operator on a character, by default the current one. QA has only 12 character slots and the menu adds an owned operator only to a free one, so with all 12 taken the other operators never appear. The server dresses each player from `data\qa_operators.tsv` (`tools\data\gen_qa_operators.py`) |
| `cx_stats [0\|1]` / `cx_stats level N prestige N xp N flags N weaponxp N` | secure stats overlay, non-destructive: player level (default 70), prestige, XP within the rank, unlock-flag level for every gate flag (maps, modes, challenges, per-weapon attachment/camo tiers), weapon XP for items owned through `cx_unlock` (default max). `0` puts the profile's own values back. Saved to `r1-mod_stats.txt`; `r1-mod_nostats.txt` starts it off. See "Stats overlay" |
| `cx_stats flag <name\|index> <v>` / `weapon <name\|id> <xp>` / `raw <offset> <1\|2\|4> <v>` | one override: any unlock flag (state flags too), one weapon's XP, any field of the secure buffer by byte offset; `clear` as the value removes it, `clearall` removes all |
| `cx_stats show [flag X \| raw O B]` / `cx_stats find <text>` | settings and overrides, or a live value with the profile's own value; `find` lists the unlock flags whose name contains the text, with values |
| `cx_clientmod [<name>\|off]` | client mod: list the mods, or load or unload `<mod_dir>\<name>` on top of the game's files (saved as `mod_client` in `r1xo.ini`). See "Client mods" |
| `cx_fspath` / `cx_fsfind <file>` | the file system's search paths, first wins; open a file the way the game does and say which path serves it |
| `cx_statspanel` (F7) | stats panel: overlay on/off, level, prestige, XP, gate-flag level, weapon XP, and a searchable list of every unlock flag with its live value, the profile's value and an override to set or clear (each change is a `cx_stats` line). `input_stats_key` in `r1xo.ini` |
| `cx_swapstyle reloads` | for the current map's view models: each staged-reload stage whose clip family differs from the start clip's, and the clip `bg_weaponAnimFix` puts in (reads only) |
| `cx_swapstyle` | weapon swap style (`bg_weaponSwapStyle`) and reload clip fix (`bg_weaponAnimFix`), both set by the server, and the clips they replaced. See "Weapon swap style" and "Reload clip families" |
| `cx_match [ip[:port] [port] [password]]` | join a server through the real bdDTLS path without the lobby menu (default 127.0.0.1 28960). Over the backend's control channel: the backend asks the server for its match key first and the console says what happened (`refused` = wrong join password, `unreachable`, `unsupported_mode`); then the client leaves its old room, makes a new one, preloads the server's map and mode (3.19) and the backend pushes StartGame (`pushed`). Every step waits on the game's own state (room pointer, zones, connection state) with a timeout that names the step. With an older backend (no control port) it falls back to `startgame.trigger` in the backend folder and says so. In a match it disconnects first |
| `cx_room` | only the `room.create` half of `cx_match`: no start timer runs (r1xo keeps `dw_autoStartGame` off), so classes can be edited under Inventory for as long as needed. The console room has no screen of its own |
| `cx_start [ip [port]]` | only the start half: StartGame is pushed at once, with no countdown. See "Rooms and starting a match" |
| `cx_browser` | open or close the in-game server browser (see below) |
| `cx_fps [n\|off\|hybrid\|cod4\|qpc]` | show or set the frame rate cap or pacing mode (`com_maxfps`, QA dvar `1848`; 0 = no cap). r1xo unconditionally unlocks `com_maxfps`'s ceiling to `1000` (so native console `com_maxfps 125/250/333/240/0` and `config_mp.cfg` work even when `cx_fps` is `off`) and saves explicit overrides as `client_max_fps` / `client_fps_pacing` in `r1xo.ini`. On 3.19, r1xo replaces retail's `Sleep(1)` spin loop (`0x4FE312`) with a hybrid QPC + exact-ms limiter (`hybrid` default: jitter-free CoD4 exact integer-ms boundaries for `125`/`250`/`333`/`500`/`1000` so `PmoveSingle` velocity snapping matches CoD4 physics, and drift-compensated QPC deadlines for arbitrary caps like `144`/`240`/`300`/`360`; `cod4` forces integer-ms for all caps; `qpc` forces fractional QPC for all caps) and guards `0xBE0ABA` (`1000 / sub_4FE1F0()`) against divide-by-zero when `com_maxfps 0`. While connecting (`connstate` neither 0 nor 10), retail's 30 fps hold still applies |
| `cx_packets [n\|off]` | show or set how many packets a second the client sends: `cl_maxpackets` (3.19 registers it as dvar `969`; default 30, range 15 to 100). r1xo keeps it at 100 unless `net_max_packets` in `r1xo.ini` says otherwise (`net_max_packets=0` or `cx_packets off` hands it back to the game). At 30 an input waits up to 33 ms for the next packet; measured on a 30 fps codoMP_319 with a 280 fps client, 100 took the server's ping from 16 ms to 6 ms |
| `cx_chat`, `cx_chat test <text>` | in a match the chat box and the message mode send `say` / `say_team` to the game server instead of the lobby's chat channel (which is each player's own local backend). `cx_chat` says whether that is on and how many lines went; `test` sends a line through the same function. `chat_to_server=0` in `r1xo.ini` leaves the game's own behavior |
| `cx_chatbox`, `cx_chatbox 0`, `cx_chatbox 1` | 3.19: which chat input the chat keys open in a match: 0 (default) the IW message line, 1 the Scaleform chat box. Saved as `chat_box` in `r1xo.ini` |
| `cx_card`, `cx_card 0` / `1` / `send` / `list` | 3.19: the playercard other players see in a killcam. In a match r1xo sends its rank, prestige, emblem, title, background, nameplate (name color) and frame to the server (`r1card`, as rows of the `mp/callsign*.csv` tables), once when the match starts and again when one changes; the server puts them in this player's client entry. `cx_card` prints the values; `0` / `1` turn the sending off / on, `send` sends now, `list` prints what every player's client entry carried in the last snapshot. Needs an r1xo-server with `r1card` |
| `cx_chatsize`, `cx_chatsize <6-24>` | 3.19: text size of the IW chat line (its charHeight in 480-line units; default 10, IW4 used 16). Saved as `chat_line_size` in `r1xo.ini`, used the next time the line opens |
| `cx_emoji`, `cx_emoji 0` / `1` | 3.19: chat emojis. `:heart:` in a chat line becomes the game's own inline icon (a material it already loads, drawn like the `##` icons of its chat); without arguments it lists the names and how many resolve now. Other clients see the plain text. Saved as `chat_emoji` in `r1xo.ini` |
| `devmap <map> [gametype]` | your own private match with cheats, IW4x style: starts a private server (`net_private_server=` in `r1xo.ini`: a launcher called as `<launcher> <port> <map> <gametype> <rcon password>`, template `tools\dev\private_match.cmd`) on `127.0.0.1:net_private_port` (default 28970) if it is not running, loads the map on it with `sv_cheats 1` and joins it by creating a room that the local backend starts on that server (needs the local backend). Run again to change the map or mode on the same server; `cx_rcon`, `cx_god` and the rest then talk to it. The server ends when the game closes. It listens on `127.0.0.1` only; for friends over a VPN (Hamachi, Tailscale, Evolve) set `net_private_bind=` to your VPN address (or `0.0.0.0`), the rcon password is then random per session, and they join with `cx_match <your vpn ip> 28970` |
| `host <map> [mode] [public] [password]` | host your own match: starts your server on `net_private_port` (28970) with `map` (no cheats), a random rcon password and the join password you give (none = anyone may join), lists it with the master (`net_master=` in `r1xo.ini`) and joins it. `public` binds `0.0.0.0` and asks the master whether players outside can reach it (the master probes the server from another port; forward UDP 28970 if not). The launcher: `net_private_server=` in `r1xo.ini`, else `start-server.ps1` one folder above the game (the clean copy layout), else `tools\dev\private_match.cmd` |
| `cx_stopserver` | stop the server `devmap` or `host` started |
| `client_multi_instance=1` (r1xo.ini, 3.19, tests only) | renames the game's single-instance mutex (`Global\{{5BD75B76-...}}`, built before WinMain) so a second client starts beside the first. Not enough on its own yet: the second client logs in to its own backend but drops with `@SF_UI_DW_LIVE_DISCONNECTED` after ~20 s (it never sends the UDP address probe; the first client holds UDP 22011) |
| `cx_devmap <map> [gametype]` | host: load a map with cheats on through the server's `devmap` (sets the game type first when given). Needs the server's rcon password in `r1xo.ini`, like `cx_rcon`. `devmap` prints nothing and blocks the server while the map loads (about 6 s for a 3.19 map), so it then asks the server for `mapname` and `sv_cheats` (up to 40 s) and prints the result |
| `cx_god`, `cx_noclip`, `cx_ufo` `[slot]` | host: toggle god mode, noclip or ufo for a player, yourself by default (r1xo-server's `god`/`noclip`/`ufo <slot>`, no cheats needed; on 3.19 your slot is found in the server's `status` by your `r1xo.ini` name). Both builds |
| `cx_endgame` | host: end the match now (r1xo-server's `endgame`) |
| `cx_frametime [reset\|dump <file>]` | drawn-frame times over the last 65536 frames (or since `reset`): average and frame rate, median, 99th and 99.9th percentile, worst, frames over twice the median (hitches), the connection state (10 = in a match), and how long the window procedure held an input message while an overlay panel was open (`input wait`). `dump` writes every sample, oldest first, one per line in ms. Timed once per frame where the overlay draws, so it covers the whole frame. The samples are also exported from `r1xo.dll` (`r1_ft_ms`, `r1_ft_n`, `r1_ft_ring`) for reading from outside the game |
| `cx_logstats [reset]` | the log: lines given to it, the longest time a caller spent logging, the longest write of the writer thread, lines waiting, lines dropped. Lines are written to `r1xo.log` and the console window by a thread at most every 100 ms; errors and crashes write what is waiting at once |
| `cx_logflush` | write every waiting log line now |
| `cx_logverbose [0\|1]` | show or toggle verbose `DEBUG` log lines (missing-asset lookups, TerSafe byte dumps, filter takebacks); set `debug_log_verbose=1` in `r1xo.ini` or `R1MOD_LOG_VERBOSE=1` to start verbose |
| `cx_pumpstats [reset]` | 3.19: time the game thread spends in its message pump per frame (`pump`), in the blocking UI lock it takes per message (`lock`), handing each key to the Scaleform UI (`ui key`), and in the game's window procedure per message class (`wp key`, `wp mouse`, `wp other`): calls, total, average, longest, and how many took over 4 / 16 ms. A diagnostic for stutter while typing and moving the mouse |
| `cx_pumpfix [0\|1] [cap <n>]` | 3.19: the message pump runs on the render thread, which the game thread waits for each frame, and it called ShowOwnedPopups (with the IME window) for every message. With 1 (default) that call runs for IME messages as before and otherwise at most every 100 ms, and the IME window is cached per window for 100 ms. It also answers WM_NCHITTEST and WM_SETCURSOR, which Windows sends for every mouse movement, with DefWindowProc: the game's window procedure called SetThreadExecutionState and a UI handler for each of them first (about 0.1 and 0.3 ms per message). While the cursor stays inside the window WM_SETCURSOR is answered without resetting the cursor, and in a match with no console, menu or chat open WM_MOUSEMOVE does not reach the game's window procedure (the game aims from the cursor position it reads each frame, or raw input). `cap <n>` handles at most n messages per pump call and leaves the rest for the next frame (0 = no cap, default). Saved as `debug_pump_fix` / `debug_pump_cap` in `r1xo.ini` |
| `cx_logtest <lines> [error]` | log numbered lines; with `error` (3.19) the writer thread is paused and `Com_Error` follows, whose hook writes the log and then ends the process, to check that an error leaves every line in `r1xo.log` |
| `cx_uitree [visible] [file]` | 3.19: write a passive read-only JSON snapshot of the live frontend GFx display tree (`codo.gfx`) for theming verification: named nodes, TextField strings, native visible/alpha, composed 2D geometry (twips), text bounds in AS3/event/client pixels, viewport and `ui_theme` state. Default file `ui-tree.json` next to `r1xo.dll`; `visible` prunes verified-hidden subtrees. See "Live UI inspection" |
| `cx_uifind <text>` | 3.19: search the live frontend display tree for node names or TextField text containing `text` (case-insensitive), printing each match's path, kind, visibility/alpha and whether pixel bounds are available. Read-only, same exact-image gate as `cx_uitree` |
| `cx_console [0\|1]` | open or close the overlay console (the console key does the same); no argument toggles |
| `cx_yawspeed [n\|off]` / `cx_pitchspeed [n\|off]` | show or set how fast `+left`/`+right` and `+lookup`/`+lookdown` turn the view, in degrees per second: dvars `965` and `966` (IW4 `cl_yawspeed`, `cl_pitchspeed`, default 140; `+speed` multiplies them by dvar `967`, 1.5). r1xo keeps the value and saves it as `camera_yaw_speed` / `camera_pitch_speed` in `r1xo.ini`; `off` hands it back to the game |
| `cx_rcon <command>` | send a command to the game server over rcon and print its reply, e.g. `cx_rcon map mp_seatown`, `cx_rcon status`. The QA client has no rcon of its own. Server and password come from `net_rcon_address` (unset: the server last joined through `cx_match` or the browser, else `127.0.0.1:28960`) and `net_rcon_password` (default `r1modlocal`, as `tools\dev\run_native.ps1` sets) in `r1xo.ini` |
| `cx_mod [<name>\| add <name>\| remove <name>\| off]` | GSC mods on the server over rcon, layered over its own scripts (`cx_mod r1dbg`, `cx_mod add <name>`, `off`); with no argument it lists the mods and shows which run. Both builds. See "GSC mods" |
| `cx_movement` | show the movement dvars the server sent (`bg_bounces` and the rest; see "Movement dvars") |
| `cx_inspect` / `state` / `stop` | play the held gun's inspect animation (QA's inspect key does the same), with Modern Warfare Remastered's rules: gun ready, not aimed, one at a time. An akimbo gun plays both hands' clips (`viewmodel_<gun>_akimbo_inspect_r` / `_l`) on its two view models. `state` prints the weapon state, ADS fraction and whether an inspect plays; `stop` ends it. The clips come from `r1_xanims_319.bin` next to the DLL or in the client mod's folder, which r1xo does not include |
| `cx_loadout` / `<1-5> <primary\|secondary> <weapon> [attachment ...]` / `akimbo` | show the current operator's five classes, or set one weapon of a class and its attachments by name (`cx_loadout 5 secondary degold_mp akimbo`; `_mp` may be left out; a short attachment name is tried with the gun's name after it, `red_pst` -> `red_pstdegold`). `akimbo` lists the guns QA has an akimbo part for. The class caches are reloaded, so the menu and the next match use it; change classes in the lobby, the server reads them when you join. Akimbo needs an r1xo-server with QA akimbo |
| `cx_action <name\|index>` | run one key action (QA's bind actions are not console commands): `weapnext`, `weapprev`, `weapalt`, `toggleads` ... A `+` action needs a real key; bind one instead |
| `cx_loc` / `on` / `off` / `reload` / `apply` / `<KEY>` | English localization from `r1xo-english.txt` (`KEY<TAB>text`, `\n` escapes, `#` comments; shipped in `client\r1xo-english.txt`, with fallback to legacy `r1_english_319.txt` / `r1_english.txt` in a client mod or next to the DLL): whether it is on, how many strings it holds and how many are in use; `on` / `off` apply it or put the game's own text back (saved as `text_english` in `r1xo.ini`, the launcher's "English text overlay" box); read the file again, apply it again, or show one string. Applied at start and whenever the connection state changes. A line whose `&&1`..`&&9` placeholders differ from the game's own string is left out (a string the build changed). Both builds |
| `cx_loc files [<list>\|default\|none]` | user-supplied localizations: `custom_localization.txt` (same `KEY<TAB>text` format, not shipped by r1xo) is read after `r1xo-english.txt` when present so user-made changes or community language packs (e.g. Spanish or French) layer cleanly on top. `text_files=<file>;<file>;<folder>` in `r1xo.ini` (the launcher's "Localization files", default `custom_localization.txt`) names other files instead, read in that order; empty reads none. A folder gives every `*.txt` in it by name; a path is absolute or relative to the client mod's folder, then the DLL's. For a key in several files the last file wins. Without arguments: each file read and its line count; with a list (quote it: `;` ends a console command), set `localization` and reload. `on` / `off` cover every file |
| `cx_loc dump <file> [all]` | 3.19: every loaded string your file has no line for (`all`: every loaded string), written as `KEY<TAB>text` in the file's own form with the game's own text, to translate. It is game text: keep it to yourself |
| `cx_loc playlists [on\|off]` | 3.19: English playlist names, descriptions and category names from the publisher file's own `english` lines. The parser call is rewritten, so `loc_language`, localized zone paths and IIPS lookups are untouched; `text_playlist_english` in `r1xo.ini` (default follows `english`) and this command switch it. Applies the next time the playlist publisher is parsed |
| `cx_textcolors [game\|iw4x\|iw4]` / `server <r g b>` / `show [0\|1]` | IW4x's color codes in all of the game's text, on both builds: `^0`..`^9` as before, `^:` rainbow, `^;` the server's color (`^<` too, see COMPATIBILITY.md), and IW4x's extra colors `^=` real yellow, `^>` dark purple, `^?` teal, `^A` olive, `^B` blurple, `^C`/`^D`/`^E` pure red/green/blue, `^F` maroon, `^G` hot pink, `^H` mint, `^I` peach, `^J` pastel green, `^K` light red; on 3.19 also its own `^a` gold. The argument picks the palette of `^0`..`^7`: the build's own (default), IW4x's `cg_newColors` one or IW4's, saved as `text_colors` in `r1xo.ini`. `server r g b` (0..1) sets the `^;` color by hand (it is otherwise read from the server's getinfo when a join starts, QA only); `show` draws a line of every code above the banner |
| `cx_crashtest` | crash the main thread on purpose, to try the crash handler. Every crash nothing else handles writes `minidumps\r1-mod-<qa\|319>-<date>-<time>-<ms>.dmp` and a `.txt` (version, build, exception, IDA address, module) next to the DLL; a crash on the main thread after the first frame is turned into `Com_Error(ERR_DROP)`, which puts the game back in the menu (at most 3 times a session, a minute apart, as h1-mod does). Other crashes go to the game's own handling as before. `debug_crash_dumps=0` / `debug_crash_recovery=0` in `r1xo.ini` turn either off. Both builds |
| `cx_drawfps [0-4]` / `cx_drawping [0-4]` | set `r1_drawFps` / `r1_drawNet` (see "HUD info" below) and print the current frame rate or ping. Both builds |
| `cx_camera` | print the camera (origin, angles, horizontal and vertical fov, viewport) and copy `x y z pitch yaw roll fov` to the clipboard. In a match only. Both builds |
| `cx_collision` / `near [n]` / `aim` | the collision settings (see "Debug collision" below), whether cheats are on, the frame-sync state (snapshots made, markers run), the map's brush count, the last frame's brushes, polygons and vertices, every contents kind the brushes have with how many use it, and the materials used, to pick a filter. `near` lists the n (default 10) brushes nearest the camera with their numbers, `aim` the brush under the crosshair, for `r1_drawCollisionIndex`. 3.19 only, drawn on cheats servers only |
| `cx_path` / `clear` | the path trail settings (see "Path trail" below) and how many points it holds; `clear` forgets the trail. 3.19 only, cheats servers only |
| `cx_devgui` / `status` / `reset` / `tab <0-3>` | open or close the DevGui (F8, see "DevGui" below); `status` lists what it changed and the map's own sun; `reset` puts every change back; `tab` opens it on Lighting, Sun and time, Collision or Path. 3.19 only |
| `cx_devgui sun <yaw> <pitch>` / `suncolor <r> <g> <b> [intensity]` / `time <hour> [minutes per day]` | the sun's direction (degrees), its color, or the day cycle (minutes 0 = the hour stays); `off` after any of them ends it. In a match only with `sv_cheats` 1 |
| `cx_devgui set <dvar> <value ...>` / `unset <dvar>` | set one of the DevGui's rendering dvars by its name (`r_lightGridIntensity`) or the engine's number, the way the panel does, or put it back |
| `cx_cgaz [0-2]` | set `r1_drawCgaz` (see "Strafe HUD" below) and print what it reads this frame: speed, wish speed, acceleration, frame time, keys, ground or air. 3.19 only; the bar draws on cheats servers only |
| `cx_hudinfo` | every HUD info dvar with its value and `r1xo.ini` key, and the packet counts since start |
| `cx_thirdperson [0\|1]` / `range <n>` / `angle <n>` | third-person camera (`cg_thirdPerson`, `cg_thirdPersonRange`, `cg_thirdPersonAngle`). The dvars are cheat-protected, so in a match it is only on while the server's `sv_cheats` is 1 (e.g. after `cx_devmap`), and goes off by itself when cheats do. Saved as `camera_third_person*`. Both builds |
| `cx_bind <key> <command ...>` / `cx_unbind <key>` / `cx_binds` | any command on a key (`cx_bind f5 say !help`, `cx_bind mouse4 cx_thirdperson 1`), saved in `r1-mod_binds.txt`. Separate from the game's own bindings (a fixed list of actions saved in playerdata). Fires only when the game has no input catcher set (in a match, not in menus, chat or the console); the game does not also see a bound key; a `+command` runs `-command` on release. Keys: a-z, 0-9, f1-f12, kp_*, mouse3-5, mwheelup/down, ins/del/home/end/pgup/pgdn, arrows, punctuation. Both builds |
| `bind <key> <action or command ...>` / `unbind <key>` / `unbindall` | typed in the console (overlay console, console window or `r1-mod_in.txt`), the game's own binds are kept across restarts: r1xo saves them in `r1-mod_gamebinds.txt` and writes them back into the game's key table (3.19 0x7508CC4, QA 0x1A2762C) whenever the profile changes them. A game action (`bind mouse5 +left`, `bind 4 "+actionslot 1"`, `bind g weapnext`) goes into the game's table; anything else (`bind f5 say hi`) becomes a `cx_bind`. `bind <key>` shows what is on it. A kept key also wins over a rebind in the controls menu; `cx_bindforget <key\|all>` hands it back to the game. Both builds |
| `cx_bindforget <key\|all>` | stop keeping a console `bind` / `unbind`; the game's profile decides the key from its next load |
| `cx_rawinput [0|1]` | raw mouse input (IW4x's `m_rawinput`, default on, `input_raw` in `r1xo.ini`): the game's mouse move gets the mouse's own counts from `WM_INPUT` instead of cursor deltas, so Windows' pointer speed and acceleration no longer apply. Hooked at the call to CL_MouseEvent (QA 0x63DEE2 -> 0x45EE80, 3.19 0x77ADF2 -> 0x5B1490); menus, the cursor and the overlay are unchanged. Absolute devices (tablets, remote desktop) keep the game's own deltas. Both builds |
| `cx_gpad [0\|1]` | 3.19: game controller: Xbox pads (XInput, also DS4Windows or Steam Input), and DualSense / DualSense Edge / DualShock 4 read directly over USB or Bluetooth with no extra program (Cross A, Circle B, Square X, Triangle Y, Options Start, Create / Share and the touchpad click Back). Default on, `gamepad` in `r1xo.ini`; prints the pad's state. In a match the buttons run the game's key actions, the right stick turns the view in degrees per second (IW's turn-rate model) and the left stick moves in 8 directions at full speed (the network carries no more). In menus: A Enter, B and Start Escape, D-pad and left stick arrow keys, LB / RB Page Up / Down, X left click, right stick moves the cursor (`menu_cursor 0`: it does not). While the pad is the input used last, hints ("Press [X] to ...") name its buttons (`prompts`, see `cx_gpadset`); a key or mouse button gives the keyboard's names back. Polled once per frame; only while the game window is in front and the console is closed. 3.19 only |
| `cx_gpadbind [<button> [<action>\|menu\|none\|default]]` | 3.19: what a controller button does in a match, saved as `input_bind_<button>` in `r1xo.ini` `[r1xo]`. Buttons: a b x y lb rb lt rt l3 r3 up down left right start back. Actions are the game's key actions (the `cx_action319` names: `+attack`, `+speed_throw`, `weapnext`, `+actionslot 1`, ...); `menu` is the Escape key. Defaults: A `+gostand`, B `+stance`, X `+usereload`, Y `weapnext`, LB `+smoke`, RB `+frag`, LT `+speed_throw`, RT `+attack`, L3 `+breath_sprint`, R3 `+melee`, D-pad `+actionslot 1-4`, Start `menu`, Back `+scores` |
| `cx_gpadset [<setting> [<value>\|default]]` | 3.19: controller settings in `r1xo.ini` `[r1xo]`, each saved as `input_<setting>`: `deadzone` (0.2), `deadzone_outer` (0.02), `curve` (2, look response exponent), `yaw` / `pitch` (260 / 90 deg/s from the hip), `yaw_ads` / `pitch_ads` (90 / 55 while the aim button is held), `sensitivity` (1), `accel` (1200 deg/s², how fast turning speeds up; 0 = at once), `invert` (0), `trigger` (0.13), `cursor_speed` (1200 px/s in menus), `prompts` (1: hints name the pad's buttons while the pad is the input used last, Xbox or PlayStation names by the pad; 0 off, 2 always Xbox, 3 always PlayStation), `menu_cursor` (1: the right stick moves the cursor in menus; 0 = D-pad and left stick only), `rumble` (1: strength 0..1; the game has no rumble of its own, so r1xo makes it from your shots, damage, death and hard landings, in a match while the pad is the input used last; Xbox pads through XInput, DualSense / DualShock 4 directly over USB or Bluetooth). The DevGui's Controller tab (F8) shows a drawn pad with the live buttons, triggers and sticks, every setting and every binding |
| `cx_gpad rumble [<heavy> <light> <ms>]` | 3.19: a test rumble (0..1 per motor, default 1 0.5 600), in menus too, scaled by `cx_gpadset rumble`. `cx_gpad` alone also shows the motors and what the rumble reads from the player state |
| `cx_gpad keyname <command>` / `pretend [0\|1]` | 3.19, for tests: the key name hint text gets for a command, through the same hook as the game's six hint sites; `pretend 1` gives the prompts as if a pad were the input used last |
| `cx_csaccept [0|1]` | 3.19: when the server sends a full configstring for a slot this client holds as a net-const, keep the server's string and go on (1, default, `net_accept_netconst`) instead of ending the join with `XBOXLIVE_CANTJOINSESSION` (0). The client rebuilds its net-const table per gamestate from what it has loaded, so the slots differ with map and mode. The game may still answer such a slot from its own table |
| `cx_compat` | this client's compatibility number (`r1_compat`, sent in the connect userinfo with `r1_version`) and the last server's, from its info reply before a join. See [COMPATIBILITY.md](COMPATIBILITY.md) |
| `cx_cs [0\|1]` | configstring checksum check ignored (1, default) or enforced (0); prints the client's computed value. The value depends on the mode the client loaded, so a private server cannot know it in advance |
| `cx_voice [status\|on\|off\|mute\|unmute\|vol <0..2>\|gain <0..4>\|mode <ptt\|vad>\|ptt <key>\|loopback <0\|1>\|mute_player <slot>\|unmute_player <slot>]` | 3.19 (experimental, untested, off by default): client-side voice chat over OOB `"v"` (`voice_enabled=1` in `r1xo.ini` or `cx_voice on` to opt in). Hold `z` (or bind `+talk` via `cx_bind`) for push-to-talk; `cx_voice loopback 1` tests local capture/codec/playback |
| `cx_voiceprobe` | 3.19 (experimental): send one silent 164-byte IMA-ADPCM OOB `"v"` voice packet over the active match transport |

Automatic on load: onboarding skip (disable with `r1-mod_noskip.txt`), playerdata seed/persistence (`r1-mod_playerdata.bin`, seeded from `data\qa_playerdata.bin`),
unlock-all, secure stats overlay.

**Version line:**
- **QA:** Drawn bottom-left every frame by a call-site hook at `0x47010F` via `R_AddCmdDrawText` (`0xAA61A0`): `r1xo <version> | codoMP 3.3.3.3 build 983545 | <name>`.
- **3.19:** Drawn by the game from dvar `version` (`Com_Init` `0x4FCEE0` at `0x4FD31F`). `r1xo.dll` retargets the `va` call (`0x4FD353`) before `Com_Init` so the engine composes `r1xo MP <version> 0x<compat> <stamp> win-x86` natively. The launcher also ships a fallback `buildconfig.ini` when that site is not recognized.
- **Runtime build label (`engine_build_label`, `game.c`):** Reads the module name from the exe export table up to `_` (`codoMP_client_shipRetail.exe`), `<Version>` from `TCLS\mmog_data.xml`, and the build number from `ProductVersion`.

**Dvar protection:** The console `set` path passes source `1`/`2` to `Dvar_SetValueCore` (`0x632150`), which rejects dvars with flags `0x2800` (`name` is `0x2000`). Engine-side sets use source `0`, so r1xo calls `Dvar_SetValueCore` directly for protected dvars.

## Rooms and starting a match

The room host runs `sub_6E7260` every frame:
- **All members Ready** (and at least the mode's minimum player count): Starts immediately (`sub_6E4A20` → `dwRoomMessageStartGame`).
- **Some members Ready:** Broadcasts `StartCountingDown(dw_startGameCountingDown)` (60 s, `sub_6E4CD0`) and starts when it expires. Withdrawing Ready broadcasts `StartCountingDown(-1)` (`sub_6E4D30`).
- **Lock & solo start:** `dw_lockLobbyCountingDown` (5 s) locks the room before launch. The local backend turns the countdown into a `StartGame` push and cancels on `-1` (`schedule_start` in `backend\local_auth`). Solo in a Team Deathmatch room (4–12 players), Ready never starts the match — use `cx_start`.

Class edits write directly into playerdata (everything is owned, so `WL_EquipWeapon` is not a preview) and upload to the server on connect.

**Class caches:** The engine mirrors classes in two caches — character classes (`0x2E16E54`, filled by `sub_593700`) and weapon classes (`0x2E88F1C`, filled by `sub_593B20`) — and writes them back over playerdata (`sub_6D90C0`) on connect, gamestate, and certain server commands.
- Because those caches loaded before `r1-mod_playerdata.bin`, they previously overwrote saved classes with default loadouts on the first `StartGame`.
- r1xo now reloads both caches right after applying playerdata on the game thread (or via `sub_5E2630` state 9 from other threads).

**Create Room preloading:** Rooms created from the menu preload the room's mode and map. If the client's configstring type table (`g_csTypes`) differs from the server's (`codol_qaTypesPath`), `CL_ParseConfigStrings` aborts with `XBOXLIVE_CANTJOINSESSION`. Rooms created via `cx_room` / `cx_match` skip preloading and join cleanly.

**`loadoutVersion`:** Profile validation (`sub_6985E0`) resets all classes to defaults (`sub_698030`) if `loadoutVersion` is below dvar `3294` (`3`) once onboarding completes. r1xo bumps `loadoutVersion` (int at `+13318`) whenever it applies playerdata.

## GSC mods

`r1xo-server` adds a preprocessor (`#define`, `#if`, `#insert`), ternary `?:`, `replaceFunc( old, new )`, and extra builtins/helpers; see `scripts/r1xo/README-gsc.md` in `r1xo-server`.

- **Root search order (`codol_script_source.c`):** `codol_scriptMods` → `codol_scriptNativeOverlay` → `codol_scriptOverlay` → `codol_scriptPath` → `codol_scriptR1Path` (`scripts\r1xo`).
- **Reloading:** Roots are read on every script load, so changing them and running `map_restart` reloads scripts without restarting the server binary.
- **Mod layout:** Place a folder under `[r1xo] mod_dir` (default `<dll dir>\mods`) holding only the files it replaces. `codol_scriptMods` is a `|`-separated list searched left to right while all lower roots remain visible.

| Command | What it does |
|---|---|
| `cx_mod` | list the mods (`(running)`, what each requires, whether it has client files) |
| `cx_mod <name>` | run that mod and the mods it requires, alone |
| `cx_mod add <name>` / `remove <name>` | stack another mod in front / take one out |
| `cx_mod off` | back to the server's own scripts |

**`mod.ini`** (optional, inside the mod folder):

```ini
[mod]
init=maps/mp/gametypes/_custom   ; script the server starts after r1xo-server's own start scripts: path or path::function
requires=r1dbg                   ; mods loaded with this one, searched after it
uses=ternary replacefunc         ; script features the mod needs; refused when codol_scriptDialect lacks one
```

`init` is what a mod used to get from a copy of `_r1_main.gsc`: the server runs `maps/mp/gametypes/_r1_main::init()`
after every game type's start-up, and after it each `init` named in `codol_scriptModInit`, dependencies first. A mod
that carries its own `_r1_main.gsc` still works (it shadows r1xo-server's), as `r1dbg` does. The server
publishes `codol_scriptDialect` (what its script compiler accepts: `ternary preprocessor insert replacefunc mods`).

`cx_mod <name>`, step by step:

1. asks the server for `codol_scriptMods`, `codol_scriptModInit` and `codol_scriptDialect`;
2. resolves `requires`, checks `uses`, and asks the server (`codol_scriptmodcheck <folder>`) whether it can see each
   folder, so a mod that is on this PC's disk only (a remote server) stops here, before anything changed;
3. sends the lines of `mods\<name>\mod.cfg` (server commands, `//` comments) for mods newly in the chain, and runs
   `client_off.cfg` for mods that left it;
4. sets `codol_scriptModInit` and `codol_scriptMods`, reads them back, and sends `map_restart` (a client in a match is
   disconnected first and rejoins with `cx_match`; the QA client does not follow a reload);
5. reads `codol_scriptModsLoaded` (the mod folders the server found) and reports a mismatch. When the mod folder also has client files (`images`, `models`, `sound`, `ui`, `zone`) it is loaded on the
   client as well (`cx_clientmod <name>`, saved), and unloaded again by `cx_mod off` / `remove`.

> [!CAUTION]
> **A mod that fails to compile halts level load.** The server stops answering RCON and needs a process restart (because `cx_mod` applies mods at runtime, restarting starts cleanly without the broken mod). `cx_mod` times out after 60 s and points you to `script compile error` in `qconsole.log`. Always test new GSC on a spare port first.

- **Older server binaries (no `codol_scriptMods`):** `cx_mod <name>` swaps the native overlay root (saving the old value in `mod_base_overlay`); `add`/`remove`, `init`, and `requires` are refused.
- **Asset & HUD limits:** Compile/runtime errors log to `qconsole.log`. On QA, mods can only reference already-loaded zone assets; use `setTimer`/`setValue` for countdowns so distinct `setText` strings do not exhaust configstrings. Avoid spaces in mod folder paths.

| Mod | |
|---|---|
| `r1dbg` | Test tools for development, in any mode: give weapons and step through weapon, model and animation lists, profile classes, view models, bodies/heads/attachments, dummies (copies of a player, world models, turntable), animations and emotes on dummies, a numeric readout. Commands through `cx_rcon set r1dbg <command>`: `mods\r1dbg\README.md` |

## Client mods

A client mod is a folder under `mod_dir` (default `<dll dir>\mods`) laid out like `main\`: `images\*.iwi`, `models\...`, `sound\...`, and `ui\...` for Scaleform movies.

- Set `mod_client=<name>` in `r1xo.ini` to load on startup, or switch in the lobby with `cx_clientmod <name>` / `off`. One `mods\<name>` folder can hold both server GSC and client files.

**How it attaches (QA):**
- Hooks `sub_627D30` from `FS_InitFilesystem` (`0x62815F`) and `FS_Restart` (`0x62821A`), inserting the mod folder first via `sub_627430`.
- `cx_clientmod` runs `FS_Restart` (`0x628210`) on the game thread followed by `vid_restart`. (`fs_game` dvar `1006` is intentionally unused because it redirects player configs.)
- UI files check `mods\<name>\ui\` before `<dll dir>\ui_qa\`. Fastfile-only assets (rawfiles, string tables, weapon defs, `exec` configs) bypass the filesystem, and QA has no `mod.ff`.

**How it attaches (3.19.26.22):**
- Hooks the 3.19 path builder (`sub_4F65E0` from `0x4F6A12` / `0x4F6AB4`) and registers the mod folder via `sub_4F5C90`.
- Because `enable_iips=1` (`0xE56FE0`) routes file opens into encrypted `.ifs` archives, r1xo hooks the exists check (`sub_66AA20` at `0x4F4B4B`) and file open (`sub_66A8B0` at `0x4F4C17`) to force plain disk mode (`0` / `StdFileStream`) for paths inside the mod folder while leaving all other files in IIPS.
- Directory listings are not hooked, so mod-only files open by exact path. `cx_fsfind` checks disk directories only.

**Mod zones (3.19):**
- `mods\<name>\zone\<zone>.ff` replaces or adds a zone. `DB_LoadXFile` (`sub_49ED40`) opens zones via `sub_776F00` (disk) or `sub_776FA0` (IIPS); r1xo hooks both calls (`0x49ED94`, `0x49EDA3`) to open mod zones from disk (`dl = 0`), logging `zone <zone>.ff from <path>`.
- Zone-installed checks (`sub_4A0410` at `0x58F535`, `0x59B091`, `0x5BFC56`) also see mod zones, and `cx_fspath` counts served zones.

**`mod.ff` auto-loading (3.19):**
- Placing `mods\<name>\mod.ff` (or `mods\<name>\zone\mod.ff`) auto-loads it via `DB_LoadXAssets` (`0x49E160`, `alloc_flags = 0x80` / `DB_ZONE_MOD`) on activation (`mod_client=`, `cx_clientmod`, or server-pushed `r1_clientMod`) and auto-unloads (`free_flags = 0x80`) on switch, `cx_clientmod off`, or disconnect.

**HTTP FastDL (3.19):**
- Servers advertise `sv_wwwDownload 1` and `sv_wwwBaseURL "https://dl.example.com/r1xo"` (or `-FastDl` / `-Mod`), exposing `r1_fastdl`, `r1_clientMod`, and `r1_usermap` in `getinfo`.
- With `r1_allowDownload 1` (default), r1xo fetches `<base_url>/<mods|usermaps>/<name>/manifest.json` (generated by `tools\make-fastdl-manifest.py` in `r1xo-server`, falling back to `<map>.ff`/`mod.ff` on 404), verifies SHA-256 and `IWff0100`/`IWffu100` headers on a background WinHTTP thread with an ImGui progress overlay, then resumes joining.
- Allowlisted extensions only: `.ff`, `.iwi`, `.cfg`, `.wav`, `.mp3`, `.txt`, and extensionless `models/<name>`. Console: `cx_fastdl status | cancel | test <url> <mod|usermap> <name>`.

**Usermaps (3.19):**
- `<dll dir>\usermaps\<folder>\*.ff` (relocatable via `mod_usermaps_dir`) are indexed at startup and served after the active client mod's `zone\` folder. First alphabetical folder wins on name collisions (`cx_usermaps rescan` reports shadowed zones).
- **Unsigned zones (`IWffu100`):** r1xo NOPs the `jz` at `0x483EC1` (`74 1C`) in `sub_483DB0` so unsigned version-461 zones inflate normally while retail signed zones (`IWff0100`) keep their stock path (`mod_unsigned_zones=0` restores signature enforcement).
- **Hosting:** Start `codoMP_319` with `+set codol_usermapsPath <root>` (semicolon-separated roots), then run `cx_devmap <map>` or `map <map>`.

**Server-pushed `r1_clientMod`:**
- When `r1xo-server` sends a different `r1_clientMod` mid-match and `mod_dir` contains that folder, r1xo disconnects, loads it in the lobby (without saving to `r1xo.ini`), and rejoins automatically.
- Whenever a client mod unloads, r1xo executes its `client_off.cfg` to restore any client dvars. On the server, clear it with `reset r1_clientMod`.

*(Verified 2026-11-10: mod-only `images\r1test_only.iwi` and overriding `images\$black.iwi` served from search path 0 while `$white.iwi` stayed in `main`; `cx_clientmod off`/on rebuilt paths without restarting.)*

## Stats overlay

Secure playerdata (`mp/playersecuredata.def`) stores rank, prestige, and unlock flags. The backend (`secure319.py`, service 8 task 2) unlocks PvP map gate slots (`war dm dom sd conf cha` → `100`) while preserving PvE gates and your stored profile.

- **Non-destructive writes:** r1xo writes requested overrides into the buffer (`component/stats.c`) every 2 s while remembering the original profile values. Lowering a setting, removing an override, or running `cx_stats 0` restores your profile values.
- **Weapon XP:** Answered directly by the item-info stub (`weapon <name> <xp>`, fallback `weaponxp`) rather than written to the buffer. *(Verified 2026-11-10: `cx_stats 0` restored rank 0 and `uf_ak47_mp_rank` 0; `weapon ak47_mp 5000` returned 5000 via `sub_695BC0`.)*

## Weapon swap style

`bg_weaponSwapStyle` is a server-pushed match variable (resets to `0` in the lobby): `0` is stock QA; `1` enables IW4's `_quick` drop/raise animations (slots 22 and 23) by detouring `sub_556760` while keeping weapon timing identical so prediction matches the server.

- **Clip bundle (`iw4_quick_xanims.bin`):** QA zones only hold empty placeholders for IW4 quick clips. Export them from a 1.1.1.13 install using `r1xo-server`'s `codol_xanim_export` (`R1XA` format) and place the bundle in the client mod folder or next to the DLL.
- **Startup loading:** Rebuilds each clip as `XAnimParts` via `SL_GetStringOfSize` (`0x5F73A0`); without the bundle, style `1` is a no-op. *(Verified 2026-11-10 on Seatown: 42 clips built; Intervention quick-drop to M9 played `viewmodel_cheytac_putaway_quick` cleanly.)*

## Reload clip families

`bg_weaponAnimFix` (default `1`; server can send `0` for stock QA) keeps staged reloads inside one animation family so incomplete attachment sets (like the gripped M1014 missing grip intro/outro clips) do not snap between hand positions.

- When reload stages (slots `9–12`) use a different family than the start clip (slot `13`, fallback end clip `14`), r1xo substitutes the matching stage from the start clip's family if loaded. Timing (`dword_CDD6E0`) is unchanged; inspect replacements with `cx_swapstyle`.

## Movement dvars

IW4x-compatible movement dvars with matching names and defaults. Because the server is authoritative (`r1xo-server\src\codol\player\codol_movement_dvars.c`) and the client predicts locally (`src\client\component\movement.c`), the server pushes every dvar via `s <name> "<value>"` on join and on change (`SV_SendClientMessages`).

- **Configure on server:** `cx_rcon set bg_bounces 1` (resets to defaults in the lobby).
- **Inspect locally:** Run `cx_movement`.

| Dvar | Default | Effect | Client site (IDA) |
|---|---|---|---|
| `bg_bounces` | 0 | 1: a jump step may land on a non-walkable slope (the IW3 bounce IW4 removed); 2: also keep the jump state where `Jump_ApplySlowdown` would clear it, for double bounces | `PM_StepSlideMove` 0x4219D8; `Jump_ApplySlowdown` 0x40E5E3 |
| `bg_bouncesAllAngles` | 0 | 1: `PM_ProjectVelocity` always projects; 2: with `bg_bounces`, steep surfaces (normal z < 0.3) are taken too | 0x415C94; 0x4219D8 |
| `bg_disableLandingSlowdown` | 0 | landing keeps the velocity | `PM_CrashLand` call 0x418731 |
| `bg_bunnyHopAuto` | 0 | holding jump jumps again on landing | `Jump_Check` 0x40EB0D |
| `bg_playerCollision` | 1 | 0: players move through each other (shots still hit) | `CG_ClipMoveToEntity` call 0x458EDE |
| `bg_playerEjection` | 1 | overlapping players are pushed apart at `g_playerCollisionEjectSpeed` (25); server only | — |
| `bg_climbAnything` | 0 | every surface is a ladder | `PM_CheckLadderMove` traces 0x41C39B, 0x41C44B |
| `bg_elevators` | 0 | iw4x's elevators: 1 normal (IW4: a spot found to leave a solid is taken even when the trace down from it starts solid), 2 easy (also a spot that is itself solid; on the server stance changes also ignore headroom); 0 is QA's own behavior | `PM_CorrectAllSolid` 0x418240 (3.19 0x416AE0) |
| `player_duckedSpeedScale` | 0.65 | crouch speed scale | `PM_CmdScaleForStance` 0x416960 constants |
| `player_proneSpeedScale` | 0.15 | prone speed scale | same |
| `cg_noclip_scaler` | 3 | noclip speed scale | move scales 0x416670, 0x416820, 0x416AA0 |
| `cg_ufo_scaler` | 6 | ufo speed scale | same |
| `bg_rocketJump`, `bg_rocketJumpScale` | 0, 64 | rockets push the shooter back along the shot (not exclusive launchers such as killstreaks); server only | — |

**How the client attaches:**
- Constants (`3.0`, `6.0`, `0.65`, `0.15`) are patched to read the dvar's value at `+0x0C` (`fmul m64` → `fmul m32`). Branches jump to stubs checking the dvar; `PM_CrashLand`, the two ladder traces, and entity clip are call-site hooks.
- Every site verifies its expected bytes on the game thread (`cx_movement install`): `20 pmove sites patched` on QA, `24 pmove sites patched` on 3.19 (`965`/`966` at `0x3330D5C` / `0x7575098`).
- **Not ported:** `bg_disableBarrierClips`, `bg_ladderFixedInput`, `bg_sprintIgnoreRepress`, omnimovement, and dive. With defaults, player ejection is on and rocket kickback is off (matching IW4x/stock QA).

## HUD info

Player and mod-dev telemetry drawn in one corner using the dev font (white, half scale, values colored with `^2` / `^3` / `^1`). All are real dvars on both builds and save to `r1xo.ini` (key in brackets).

| dvar | values |
|---|---|
| `r1_drawFps` (`ui_draw_fps`) | 0 off, 1 frame rate, 2 + frame time, 3 + the slowest frame of the last second, 4 IW4's verbose layout: `(lowest-highest, hitches) N FPS` over `(shortest-longest) X.XX cg ms/frame`, all over the last second (a hitch is a frame longer than twice that second's average), plus IW4's viewpos line (x/y/z position and pitch/yaw/roll) |
| `r1_drawNet` (`ui_draw_ping`) | in a match: 0 off, 1 ping, 2 + jitter and packet loss (last 5 s), 3 + packets per second in and out, 4 + KB/s in and out and the server address, map and game type |
| `r1_drawSpeed` (`ui_draw_speed`) | in a match: 0 off, 1 horizontal speed in units/s, 2 + vertical speed and the peak of the last 2 s |
| `r1_drawCamera` (`ui_draw_camera`) | in a match: 0 off, 1 camera origin, angles (pitch yaw roll) and fov (horizontal x vertical), 2 + forward vector, viewport and `cg_fov` / `cg_fovScale`, 3 + the predicted player state (origin, view angles, velocity, view height) |
| `r1_hudInfoOnScores` (`ui_hud_on_scores`) | 0 (default) always draw; 1: in a match the r1_draw* text shows only while the scoreboard key is held. Keyboard and mouse keys only, not a controller button |
| `r1_hudInfoCorner` (`ui_hud_corner`) | 0 top right (right-aligned), 1 top left, 2 bottom right, 3 bottom left (above the version line), 4 top center, 5 bottom center (default) |
| `r1_hudInfoScale` (`ui_hud_scale`) | text scale 0.2 to 2, 0.5 = the version line's |

**Data sources:**
- **Ping & jitter:** Read from the snapshot parser (3.19 client state `+0x3B9C`, QA `+0x3544`; pointer `0x76638F4` / `0x1A2E838` XOR `0x6891D1C7`). Jitter smooths changes between 50 ms samples.
- **Packets & loss:** Counted in the packet send/receive hooks (both Demonware and direct peers). Loss measures netchan sequence gaps (jumps ≥ 1000 count as resyncs).
- **Camera:** Read from `cg` refdef (QA `cg+0xAE4E4`, 3.19 `cg+0xB7E7C`); `r1_drawCamera 3` adds predicted player state. Stock `cg_drawFPS` is untouched.

### Strafe HUD (CGaz), 3.19 only

Quake-style CGaz bar under the crosshair showing where to aim to gain speed while strafing (**requires `sv_cheats 1`**; compass draws anywhere).

- **Colors:** Gray = no gain · Dark green = some gain · Green = full acceleration (yellow tick = optimum) · Red = slowing down.
- **Physics:** Uses `PM_CmdScale` wish speed, air accel `1`, ground accel `9`/`12`/`19` (stand/crouch/prone), and `PM_Friction` (`5.5`). Draws while alive in a match (not noclip/ufo/spectating). Real dvars saved in `r1xo.ini` (key in brackets):

| dvar | values |
|---|---|
| `r1_drawCgaz` (`cgaz`) | 0 off (default), 1 in the air, 2 on the ground too |
| `r1_drawCgazSpeed` (`cgaz_speed`) | 1 (default) horizontal speed under the bar, green while gaining, red while losing; 0 off |
| `r1_cgazY` (`cgaz_y`) | bar center in the 480-high virtual screen, default 260 (240 = the crosshair) |
| `r1_cgazHeight` (`cgaz_height`) | bar height, default 8 |
| `r1_cgazAlpha` (`cgaz_alpha`) | opacity, default 0.6 |
| `r1_cgazMinSpeed` (`cgaz_min_speed`) | no bar below this horizontal speed, default 1 |
| `r1_drawCompass` (`compass`) | 1: a compass strip that turns with your view: the four map quadrants (yaw 0-90 yellow, 90-180 green, 180-270 blue, 270-360 red), long ticks on the axes and short ones at 45 degrees. Works with `r1_drawCgaz` off. Default 0 |
| `r1_compassY` (`compass_y`) / `r1_compassHeight` (`compass_height`) | the compass strip's center (default 292, under the speed) and height (default 6); its opacity is `r1_cgazAlpha` |

### Debug collision, 3.19 only

X-ray overlay of nearby collision brushes drawn via Dear ImGui using the exact rendered frame's camera (**requires `sv_cheats 1`**).

- **Colors by contents:** Orange = player clip · Blue = missile/bullet · Purple = full clip · Yellow = vehicle · Light blue = water · Teal = solid world · Gray = other.
- Real dvars saved in `r1xo.ini` (key in brackets):

| dvar | values |
|---|---|
| `r1_drawCollision` (`collision`) | 0 off (default), 1 faces and edges, 2 edges only, 3 faces only |
| `r1_drawCollisionFilter` (`debug_collision_filter`) | words: a brush is drawn when any face material name contains one, or its contents are the kind a word names (`player` `missile` `shot` `vehicle` `item` `water` `sky` `nosight` `solid`). Default `clip player missile shot vehicle`; `""` draws every brush; e.g. `player` for player clip only |
| `r1_drawCollisionDist` (`debug_collision_dist`) | only brushes within this distance, default 1500 |
| `r1_drawCollisionMax` (`debug_collision_max`) | at most this many brushes, the nearest, default 1000 |
| `r1_drawCollisionAlpha` (`debug_collision_alpha`) | face opacity, default 0.25 (edges 2.5 times it) |
| `r1_drawCollisionIndex` (`debug_collision_index`) | brush numbers and ranges, `"12 40-55"`: only those brushes are drawn (the other filters still apply); `""` (default) no limit. `cx_collision near` / `aim` and the DevGui's Collision tab give the numbers |

### Path trail, 3.19 only

Records your predicted origin every frame (at most every 15 ms, only while moving) and draws a speed-colored x-ray trail (**requires `sv_cheats 1`**).

- **Colors:** Blue (slow) → cyan → green → yellow → red (at `r1_drawPathSpeed`). Velocity draws as a white vector to your 0.25 s future position; teleports > 512 units start a fresh trail.

| dvar | values |
|---|---|
| `r1_drawPath` (`path`) | 0 off (default), 1 trail, 2 velocity, 3 both |
| `r1_drawPathTime` (`debug_path_time`) | seconds of trail shown, default 10 (1-120) |
| `r1_drawPathSpeed` (`debug_path_speed`) | horizontal speed drawn red, default 400 units/s |

### DevGui, 3.19 only

F8 (`input_devgui_key` in `r1xo.ini`) or `cx_devgui` opens a panel with four tabs:

- **Lighting**: about 80 of the renderer's dvars by group: light grid, primary light, MW3's hero lighting, surfaces
  (specular, environment maps, the color, normal and light maps), shadows, film tweaks, glow, depth of field, the
  sun's sprite and flare, fog and draw distance. 3.19 registers most dvars under numbers; the panel shows IW4's name
  for each (from `tools/data/dvars319.tsv`) and the engine's number when you hover it. Sliders use the dvar's own
  range. A changed row gets a `reset` button.
- **Sun and time:** Overrides sun yaw/pitch and color (`R_SetSunDirection` `0xBF8E50`, `R_SetSunlight` `0xBF8DB0`) plus a configurable day cycle (scales sun angle, color, and light-grid intensity; baked lightmaps stay fixed).
- **Collision:** Debug collision controls, crosshair brush lookup, and the nearest 40 brushes with one-click isolation (`r1_drawCollisionIndex`).
- **Path:** Path trail toggles and speed-scale settings.

> [!NOTE]
> **Cheats gating & reset:** Changes are local and apply freely in the lobby, but **require `sv_cheats 1` in a match**. Leaving a match, disabling cheats, or clicking **Reset all** restores every original dvar and sun value; nothing persists across restarts.

## Loose UI files

The frontend is one Scaleform movie (`scaleform/default/codo.gfx` inside `ui_mp.ff`). `DllMain` hooks `FileOpener` (vtable `0xC7C4C8`, slot 1 = `0x6B94A0`) on QA builds:
- If `ui_qa\<path>` exists next to `r1xo.dll`, it serves the loose file via Scaleform `MemoryFile` (logged once per session). Otherwise the stock rawfile loads normally. (3.19 never reads a `ui\` folder through this hook.)

## Live UI inspection (3.19)

`cx_uitree [visible] [file]` captures a passive, read-only JSON snapshot of the live frontend GFx display tree (`codo.gfx`, default `<r1xo dir>\ui-tree.json`). It never calls engine methods, sends input, or writes game memory.

- **Exact-image gate:** Pinned to build `1649370` (base `0x400000`); validates the PE header and 17 code/data byte probes before following any pointer (aborts with the failing VA on mismatch).
- **Safety bounds:** Capped at 20,000 nodes, depth 80, 32 MiB reads, 1 MiB chars, 16,384 field chars, 8,192 children, 1,024 paragraphs, and 512 issues. Unreadable fields emit `null` + an `issues` entry. `visible` prunes verified-hidden subtrees.
- **Per-node fields:** `address`, `index`, `path`, `vtable`, `native_flags`, `kind` (`text_field`/`container`/`display_object`), `name`, `text`, `visible`/`effective_visible`, `alpha*`, `render_candidate`, `local_matrix_2d`/`stage_matrix_2d` (2×4 twips; 20 twips = 1 AS3 px), `text_bounds_*`, `child_count`, `children`, `children_complete`. Top-level includes `image_gate`, `state`, `viewport_mapping`, completeness flags, and `issues`.
- **`cx_uifind <text>`:** Runs the same read-only walk without writing a file and prints matching node paths, kinds, visibility, and pixel-bound status.

### Automated theming verification

```powershell
python tools/scaleform_preview/theme_verify.py ui-tree.json --theme 6 --screen auto
```

Checks image gate, completeness, viewport/client size, `ui_theme`, nav/footer/home strings, blade bounds/stride, and switch pill ranges (exit `0` = pass). Vector fills (`graphics.beginFill`) and occlusion still require the previewer or a screenshot.

## In-game console and server browser

r1xo draws the drop-down console and Server Browser with Dear ImGui 1.92.7 (`deps\imgui`, MIT) in `src\client\component\overlay.cpp`. Text and spacing scale automatically above 1080p.

| Key | Panel |
|---|---|
| `` ` `` / `~` | console; Shift+`` ` `` makes it taller, Esc closes. Tab completes commands and dvars (matches are listed under the console: name, type in its own color, value, and what the dvar accepts: `0 / 1`, a range, an enum's options, text or `r g b a`; the default follows when the value differs); for a command, its argument forms and what it does, from this file's command tables (`tools/gen_command_usage.py` writes `command_usage.h`; run it after changing a command row), Up/Down walk the history (kept in `r1-mod_history.txt`), PageUp/PageDown scroll, `clear` or Ctrl+L empties it. The frame rate shows next to the version |
| F6 (or `cx_browser`) | server browser: Internet / Favorites / Recent tabs, Refresh (F5), sort by column, compatible only, hide empty/full, maximum ping, search; double-click, Enter or Join joins as `cx_match` does, with the map and mode the browser already read. A server with a password (`pswrd` 1) asks for it first (not echoed or logged). Servers a 3.19 client cannot join are grayed out with the reason: another client build (`gamename`), or composed weapons that start elsewhere than this client will number them on that map (`r1_wfirst` against the client's own `r1-mod_ncs319_<map>.tsv`; the join would end in error 181). Right-click a server to add it to the favorites; favorites and recent joins are kept in `r1-mod_servers.txt` next to the DLL and asked even when the master does not list them. Servers that do not answer are asked once more; a failed refresh keeps the last list |

- **Message deduplication:** Hooks the 7 callers of `0x45B070` to display game chat/obituaries/server prints in the console. Consecutive duplicates collapse into `(repeated N more times)` and log a stack to `r1xo.log` every 500 repeats.
- **Master queries & joining:** Queries `[r1xo] net_master=` (default `master.imaginary.network:20810`) for `getservers <gamename> 6 full empty` (`CoDOL319` / `CoDOLQA`), then queries each server's `getinfo`. A local master runs only when `net_master` is loopback. Joining fetches a `getmatchkey` via the local backend (or reads the local key file) and pushes `StartGame`.
- **`r1xo.ini` keys:** `input_console_key` (default `0xC0`), `input_browser_key` (default `0x75`), and `net_master`.

How it attaches:
- **Drawing:** on the render thread, inside the last scene of each frame: the call to 0xAD3DA0 right before the
  EndScene of the end-of-frame function 0xA986B0 (site 0xA98795) is hooked, and the panels are drawn on the back
  buffer of `dx.device` (0x103208C). The device object is not touched: swapping its vtable crashed the renderer
  (0xA945F8), and the game presents through neither Present nor PresentEx of the device.
- **Input:** the game window (0x3749AAC) is subclassed. While a panel is open, keyboard and mouse messages
  go to ImGui (key and button releases also reach the game, so nothing stays held) and keyCatchers
  (0x1A2E7E4) bit 0, IW4's KEYCATCH_CONSOLE, is set: IN_MouseMove (0x45EE80) then frees the cursor
  instead of re-centring it.

## Direct connect

`cx_net direct <ip>[:port]` (default port 28960) swaps the Demonware transport for one UDP socket for that peer. It is
for debugging only: `connect` joins through the backend like `cx_match`.
Verified 2026-10-29 against `tools\net\udp_listen.py`: the client sends `getchallenge 0 "<id>"` every
3 s, and replies from the listener reach the engine (`cx_net` shows sent/received counters).

Hooks (call sites patched, each checks the original target first):

| Site | Replaces | Behavior for the direct peer |
|---|---|---|
| 0x46BA49 | `DW_XNADDR_ToNetadr` | fills netadr {4, ip, port, handle 0x7FFFFFFF} |
| 0x46BA6A, 0x640CC0, 0x6D6337, 0x6D63F7 | `DW_NetadrToString` (0x6D6A40) | name "direct" |
| 0x465C55, 0x685D80, 0x685E11, 0x6E75A8 | `DW_PeerState` (0x6D61D0) | reports connected (2) |
| 0x6429C0 | `DW_SendPacket` | `sendto` |
| 0x598915, 0x598AE5 | `DW_RecvPacket` | non-blocking `recvfrom` first |

The handle must be out of range for both signed (`< 157`) and unsigned (`<= 0x9C`) table checks;
`0xFFFFFFFF` crashed in `DW_NetadrToString`.

Test loop: `tools\net\udp_listen.py 28969 udp_listen.log [--reply]` answers or logs what the client sends.

## 3.19.26.22

`r1xo.dll` recognizes the 3.19.26.22 retail client (file version `1649370`) and enables the console, overlays, version line, and the 3.19 subsystems below:

- the console window and `r1-mod_in.txt` take lines; `dvar <name>`, `cmdlist [filter]`, `cx_dvar`, `r1mod`;
- any other line goes to the game's command buffer, so engine commands run and `<dvar> <value>` sets a dvar
  (the engine's own `Dvar_Command`);
- **In-game console, browser & screenshots:** ImGui console (`` ` ``), `cx_version [0|1]`, `cx_shot <file.bmp>`, and Server Browser (`F6` / `cx_browser`) joining via `cx_match` (`room.leave` → `room.create` → backend `StartGame`). Local servers read `backend\state\securitykey.bin`; remote servers answer `getmatchkey`.
- **Stats overlay (`F7`):** `cx_stats` / `cx_statspanel` (secure offsets resolved via `0x50F120`), wallet (`cx_stats cp N coins N`, table `0xC8E4078`), and `cx_unlock` (`sub_5E3550`).
- **Chat line (`cx_chatbox [0|1]`):** `0` (default, `chat_box`) opens the IW `Say:` line (`0x528300`/`0x528320` → `0x5B57E0`); `1` restores the Scaleform chat box. With `cx_chat 1`, typed lines send `say` / `say_team` directly to the server (`0x5B58C0`).
- `cx_chat [0|1]`: in a match the chat box sends `say` / `say_team` to the game server (1, default, `chat_to_server`)
  instead of the Demonware room the lobby backend relays from (0, the game's own: room flood limit and relay delay).
  One branch in the message mode's Enter handler 0x5B57E0: the jz at 0x5B58C0 after the room's "channel up" check
  becomes a jmp, so the game's own server path runs;
- the IW4x text color codes and `cx_textcolors` (same codes as on QA, plus 3.19's own `^a`; the code checks are at
  0xBDE0F0 / 0xBDE820 (glyph loops), 0xBE9080 / 0xBE91D0 / 0xBE93B0 (width) and 0x7748B0 (stripper), ColorIndex 0x7741B0
  and the color function 0xBDD850 are replaced);
- the player name: `player_name=` in r1xo.ini goes into dw_username and the name dvar (`cx_name`), and `cx_notutorial`
  turns the lobby's onboarding help overlays off (dvar 3402);
- the first-run onboarding skipped (`UiCppOnboarding`'s step machine finds onboard_complete and
  onboard_character_selected set);
- NULL guards on `_atof`, `_atol`/`_atoi`, `_strstr` and `_strncpy`: the client reads its publisher config
  (configs_s.info, encrypted, which the local backend serves empty) without null checks and ended itself; and
  `Com_Error`, `Sys_Error` and CRT invalid-parameter (`__invoke_watson`) calls are logged with their arguments;
- `connect <ip>[:port]` (direct UDP, the QA hook set at 3.19's addresses) and `cx_cs` (the configstring checksum
  check skipped; 3.19's value is 4290080126). When the client first builds its net-const configstring tables it
  writes `r1-mod_ncs319.tsv` and `r1-mod_cstypes319.bin` next to the DLL (`cx_ncs319`), for r1xo-server.

The frame hooks are the QA ones at the same places in 3.19's code (`render.c`, rows in `engine_map_319.h`):

| | QA 3.3.3.3 | 3.19.26.22 |
|---|---|---|
| end of the 2D pass, main thread: version line (QA), window subclass, key catcher | 0x47010F -> 0xAA7300 | 0x47550C -> 0xBEC880 |
| right before the frame's EndScene, render thread: ImGui, `cx_shot` | 0xA98795 -> 0xAD3DA0 | 0xBE08D5 -> 0xC1AE70 |
| `dx.device` | 0x103208C | 0x11C0E8C |
| main window / keyCatchers / connState | 0x3749AAC / 0x1A2E7E4 / 0x1A2E7EC | 0x81AA758 / 0x76446A8 / 0x76446B0 |
| R_AddCmdDrawText / small dev font / ScreenPlacement | 0xAA61A0 / 0x1A1AD98 / 0x1A32500 | 0xBEB720 / 0x1C1F6C8 / 0x1C2B1A0 |

Each call site is checked (an `E8` to the expected function) before it is patched; a different exe gets no hook
and a line in the log. 3.19 creates its device with `Direct3DCreate9Ex` when d3d9.dll has it, which ImGui's DX9
backend handles as a plain device.

Everything else in this file (server browser, `cx_match`, playerdata, intro skip, UI files, movement dvars,
weapon animations, the kept settings) is QA 3.3.3.3 only: those components hold QA addresses and are not started.

How it attaches (`src\client\game\game.c`, addresses in `engine_map_319.h`):

- `engine_detect` tells the builds apart by code: QA by the first bytes of `Cbuf_AddText`, 3.19 by `Cmd_Argv`
  (0x443F60), whose bytes hold the addresses of the command level and argc table. The exe has no relocations.
- 3.19 has no `Cbuf_AddText` function (it is inlined at about 49 sites), so r1xo appends to `cmd_text[0]`
  (0x76595A4: `{data, maxsize, cmdsize}`) itself, under the engine's lock (0x81A55A0).
- One command list (0x33303B0) instead of QA's two; the executor moves the command it runs to the front, so
  r1xo checks that its nodes stayed in after linking them.
- Dvars are laid out as in QA where the console reads them: name +0, type +8, value +0xC, hash chain +0x48.

### Launching 3.19 with r1xo.exe

`r1xo.exe` can start the 3.19 client itself (set `build=319` in `r1xo.ini`, or pass `--319`). The retail
`codoMP_client_shipRetail.exe` is LZ4-packed and guarded by Tencent's protection module, so the launcher does
not run it directly; it runs the **statically unpacked image** (`cod319_1649370_unpacked.exe`, sha256
`55f067ac...`, base 0x400000, no relocations). r1xo.ini keys:

- `game_dir` - the real 3.19 install folder; it becomes the client's working directory, so
  `codoMP_client_shipRetailBase.dll`, the zones, `cacert.pem`, bink/cef/D3DX etc. resolve from there.
- `game_exe` - the unpacked image (default `cod319_1649370_unpacked.exe`): an absolute path, or a filename
  looked up inside `game_dir` (drop the unpacked exe into the install, or point at it wherever it lives).
- `game_args` - appended after `-q`.

#### Load path: the `version.dll` proxy

The packed retail exe (`codoMP_client_shipRetail.exe`) has a static import directory at RVA `0x0E5DC635` (with
`Size=0`, which hides it from `objdump` while Windows still loads it): it statically imports
`codoMP_client_shipRetailBase.dll`, which statically imports `libcef.dll`, which statically imports `VERSION.dll`.
Because `VERSION.dll` is not a KnownDLL, placing `r1-version.dll` as `<game>\version.dll` causes the Windows PE
loader to load it **before the `.tp3` packer's entry point runs**.

The launcher installs `r1-version.dll` as `<game>\version.dll` and `<game>\IIPS\version.dll` (backing up any
pre-existing file to `*.orig` with SHA-256 verification) and launches the game normally (`CreateProcessA`, flags
`0`) with `R1MOD_HOME`, `R1MOD_GAME_DIR`, `R1MOD_TARGET_EXE`, and `R1MOD_RUNTIME_UNPACK_319=1` in the environment.

- `TerSafe.dll` stays 100% unmodified retail on disk, so TenProtect's file integrity check passes.
- In `DllMain`, `version.dll` checks `R1MOD_HOME` and the host executable name: for the game exe it loads
  `r1-iips.dll` then `r1xo.dll` from `R1MOD_HOME`; for `IIPSHostApp.exe` it loads `r1-iips.dll`; for any other
  process (e.g. `cef_process.exe`, `bugreport.exe`) it loads nothing and only forwards all 16 documented
  `version.dll` exports to `%SystemRoot%\System32\version.dll`. Attach and load status for the target client and
  `IIPSHostApp.exe` is logged to `r1xo-version.log` in `R1MOD_HOME`.
- `r1xo.dll`'s `DllMain` arms `tersafe_bypass.c` in-process before the packer runs, just as before.
- No process is opened, no foreign memory is written, and no remote thread or `CREATE_SUSPENDED` hold is used.

The launcher also starts the local backend for 3.19 (`backend_cmd`, empty = the default: auth 8443, lobby 3075,
address discovery 3074, STUN 8000, the 3.19 certificate and profile database under `build\`; point `backend_dir`
at the repository's `backend` folder). The 3.19 folder's own `dwauth.ini` (127.0.0.1 3075 / 8443) and `stun.ini`
(127.0.0.1) are left as they are; `game_skip_intro` is QA-only.

### 3.19: login, lobby, and joining an r1xo-server

What the 3.19 client needs from the machine and the backend (all live-verified 2026-11-16):

- `iips.ini` in the 3.19 folder must say `enable_iips=1` (with 0 the client looks for loose files 3.19 does not ship
  and stops on a missing images/default.iwi).
- **No administrator rights required** *(verified 2026-11-17)*: `r1-version.dll` loads `r1-iips.dll` before `r1xo.dll` (`src/versionproxy/main.c`).
  - Only Tencent's IIPS requested admin (`SeCreateGlobalPrivilege`, `Global\IIPSShareState_MMF_*`, elevated `IIPSHostApp.exe`).
  - In a non-elevated process, `r1-iips.dll` rewrites `IIPS\` `Global\` names to `Local\`, spoofs the privilege check, and launches `IIPSHostApp.exe` under `__COMPAT_LAYER=RunAsInvoker` (logged to `r1xo-iips.log`). Close any leftover elevated `IIPSHostApp.exe` before launching non-elevated.
- Auth is the HTTPS JSON `POST /auth/` on 8443 (TLS 1.0, old OpenSSL ciphers); the 3.19 folder's `cacert.pem` must
  trust the backend's certificate. The reply is QA's plaintext ticket.
- The lobby on 3075 opens with (200, 200, 210, 220) and accepts protocol 210 back; the QA service handlers answer
  everything it asks at login.
- After login the client probes **UDP 3074** for its address (a default built into it, not its lobby port); with no
  answer it logs "Address Fail" and about 20 s later ends with `@SF_UI_DW_LIVE_DISCONNECTED` ("lost connection to
  the lobby service"). The backend answers there with `--discovery-port 3074`.

Joining an `r1xo-server` follows the QA flow: create a room (`开始游戏` Start Game → `自定义` Custom → `创建房间` Create Room), receive a `StartGame` push, and open `bdDTLS` with the match security key. Key 3.19 wire differences:

| | QA 3.3.3.3 | 3.19.26.22 | handled in |
|---|---|---|---|
| StartGame host address (bdCommonAddr) | 6 slots, 37 bytes | 11 slots, 67 bytes (sub_B95C50 takes no other size: "1102 2 <n>") | backend `rooms.py`, by the lobby header |
| bdDTLS COOKIE_ECHO | 189 bytes | 219 bytes (the 67-byte address) | r1xo-server `codol_network.c` folds it |
| DATA records, stats upload | QA scheme | the same | - |
| gamestate configstrings | 13-bit index (7058), block-3 count 10 bits | 14-bit index (12761), 11 bits; every range moved | r1xo-server `codol_319Gamestate` |
| net-const checksum | 3852334052 | 4290080126 | `cx_cs` skips the check |

With all of the above a 3.19 client reaches the server's gamestate. The configstring numbering (QA -> 3.19) is in
r1xo-server's `codol_319_csmap.h`; snapshots and player state have not been compared yet.

The client can also be injected manually if it is already running unpacked (e.g. started by another launcher):
`uv run --with frida python tools\dev\inject.py <dll> <process name or pid>`.

State 2026-11-16: the frame hooks, the in-game console, login, the lobby, onboarding, stats, the wallet and the
join path up to the gamestate were seen working in a live 3.19 client.

State 2026-11-15: the detection and every address in `engine_map_319.h`, and the two launch patches above, were
checked against the unpacked 3.19 exe and the QA exe on disk. The launcher's 3.19 path builds and is
statically verified but has **not been run in a live 3.19 client yet** (pending: spawn the unpacked image, see
the console attach). First live boot is the next step.

### 3.19: a different 3D scene behind the menus (`menu_scene`)

The frontend's 3D backdrop is the map `mp_ui_viewer` (inside `ui_mp.ff`), loaded by `sub_616F60` → `sub_456510` with camera/character stations mapped in `mp/cameraPosTable.csv`.

`menu_scene=<map>` in `r1xo.ini` (`src\client\component\menu_scene.c`):
- **Zone append:** Appends `<map>` to the `ui_mp` zone list (`0x4FCE4F`) so singleton world pools (`gfx_map`, `com_map`, `glass_map`, `fx_map`) render the chosen map while `mp_ui_viewer` keeps its own clipmap and entities.
- **Station alignment:** Rewrites viewer entity origins in `CM_LoadMap` (`sub_662D90`) to face `menu_scene_spot=<classname> <index>` (default `mp_tdm_spawn 0`) or `menu_scene_pos=<x> <y> <z> <yaw>`. List spawns with `cx_menuscene [classname]`.

### 3.19: the gametype zone in the frontend (`menu_lobby_gametype_zone`)

The `ui_mp` zone hook (`0x4FCE4F`) also appends `common_gametype_mp` (with `patch_` and `localized_` zones) unless already loaded (`sub_49F180`). Disable with `menu_lobby_gametype_zone=0`.

- **Why it matters:** `common_mp` registers 1,135 weapons and `common_gametype_mp` adds 88 more (`1,224` total before composed guns). Preloading `common_gametype_mp` in the frontend ensures browser joins number composed guns identically to `codoMP_319` instead of failing with error `181`.
- **No double-load:** Startup logs `common_gametype_mp loaded with the frontend (N loads so far)`; `sub_49E540` skips zones already loaded.

### 3.19: Discord rich presence (`discord=1`)

`src\client\component\discord.c` talks to the Discord desktop client over its local pipe
(`\\.\pipe\discord-ipc-0..9`). Each frame is an opcode, a length and JSON. The handshake
`{"v":1,"client_id":"<id>"}` is answered with READY, and after that `SET_ACTIVITY` frames set what friends see. No
Discord SDK is used.

- `r1xo.ini`: `discord=1`, `discord_app_id=<Application ID>`, `discord_image=<asset key>` (default
  `logo`), and `discord_invite=1` (default) for the party/Join button.
- The Application ID comes from a Discord application at discord.com/developers/applications. Its name is what
  appears after "Playing". Images go under Rich Presence > Art Assets, named by the asset key.
- Shown in the menus: "In the menus". While loading or in a match: "`<mode>` on `<map>`", using the game's own
  LocalizeEntry strings for the gametype (for example `war` -> `MPUI_TEAM_DEATHMATCH`) and the map's
  `mp/coMapList.csv` key (for example `mp_mountain` -> `MPUI_SUMMIT` -> "Summit"), with a title-cased filename
  fallback for custom maps. The map key lookup is cached per map name, and each displayed string is capped to
  Discord's 128-character field limit. Also shown: the time since the match or the menus began.
- The line under the details names the version (`R1_VERSION_LONG` without `-dirty`: `1.0.0` for a release,
  `1.0.0-dev.39+f1fd4ea` between releases), with `Loading - ` in front until the match runs (connection state
  10). The image hover text has the full `R1_VERSION_LONG`.
- It checks every 5 s and sends only on a change; Discord allows 5 updates per 20 s. It reconnects when Discord
  restarts and clears the status on `cx_discord 0`.
- A wrong ID is answered with `{"code":4000,"message":"Invalid Client ID"}`, which `cx_discord` shows.
- **Invites:** While connected to a target, presence publishes `party{id,size:[1,18]}` (hashed ID) and `secrets.join = "r1xo:<host>:<port>"`. Incoming `ACTIVITY_JOIN` secrets are strictly validated and routed to `match_join()`; `ACTIVITY_JOIN_REQUEST` replies with `SEND_ACTIVITY_JOIN_INVITE`. Discord cannot cold-launch the game.

### 3.19: Steam friends, presence and invites (`steam=auto`)

The backend can attach the local account to Steam for a SteamID64/persona, rich presence, one
friends-only lobby and validated invite-to-join. It is optional and lives entirely in
`backend\local_auth\steam\` on one 64-bit worker thread; `r1xo.dll` and the game never load a Valve
library, and LAN/relay invites and direct connect are unchanged. See [STEAM.md](STEAM.md) for the
design and limits.

- `r1xo.ini`: `steam=auto|0|1` (default `auto`), `steam_sdk_dir=` (folder with `steam_api64.dll`,
  or the DLL path), `steam_app_id=` (default `42750`, the free MW3 dedicated server base app id;
  `480` is Spacewar, development only; empty also resolves to `42750`), and `steam_tcls=1` (keep
  the 3.19 Friends panel unlocked while Steam is on; `0` leaves it hidden). Use `steam=0` to turn
  the adapter off; an absent SDK or a Steam client that is not running only produces a log line.
- **Friends panel (TCLS gate):** `src/client/component/steam_bridge.c` unlocks `dword_331C5C0` without starting a TCLS session. `friends319.py` merges cached Steam friends beside local Demonware friends, and `codo.gfx.bps` renames tab 2 from Tencent QQ to **Steam Friends** (SteamID64 rows) while `DataID.FRIENDS` keeps the full list for party invites (`InviteUserToLobby`).
- The launcher decides once before starting the backend, exports `R1MOD_STEAM`,
  `R1MOD_STEAM_APPID`, `R1MOD_STEAM_SDK_DIR` and `R1MOD_VERSION`, and logs one `steam:` line.
- Presence: `r1xo` = the build string, `r1xo_channel` = `release`/`beta`/`dev`, and `connect` =
  `connect <host>:<port>` when a concrete `game_server` is configured; all are change-only and
  cleared on exit. The channel is out-of-protocol: `R1_VERSION` (and the connect userinfo
  `r1_version`) keeps `0.1.0`, `0.1.0-ptb.N` or `0.1.0-dev.N`, and `r1_compat` does not change.
- Invites: the lobby data carries the build, channel and join line. `GameLobbyJoinRequested` is
  accepted only from this player's own lobby or its owner, only for this build and channel, and
  only after the join line passes a strict `connect host[:port] [password]` check. It then enters
  the normal control/`run_join` path, so the match key and StartGame push are the same as a menu
  join.
- Steam cannot launch r1xo from an invite under app 42750 or 480; the friend must already be
  running it.

## UI text audit and length budgets

English strings are often longer than Chinese originals and can overflow fixed Scaleform fields.

- **Rules:** Shorten the localization string first (patch Scaleform only if a terse string still overflows; never ellipsis-truncate). Keep action prompts verb-first (`Hold/Press <key> to <verb>`), drop filler articles/trailing periods, and preserve all `^0..^9`, `^^`, `&&1..&&9`, `##1..`, and `[{+...}]` tokens.

### 1. Budget checker (`tools/check_localization.py`)

```sh
python tools/check_localization.py <loc.txt> --min-entries 0 --budgets ui_budgets.json
```

Validates `max_chars` (ignoring `^n` color codes and counting each `&&1..&&9` as `--budget-placeholder-width`, default `4`) and `max_line` (longest `\n`-split line).

### 2. Static width auditor (`tools/loc_audit.py`)

```sh
python tools/loc_audit.py --loc <r1xo-english.txt> --scripts <overlay319> --ui319 <private/ui319> \
  --gfx <dir with codo.gfx/codoingame.gfx> \
  --out-json ui_text_audit.json --out-tsv ui_text_audit.tsv --p0-out p0_seed.tsv
```

Scans GSC `&"KEY"` and AS3 `"@KEY"` / `Dict*.CONST` references, prioritizes `P0` (prompts/weapon stats), `P1` (HUD/GSC), and `P2` (menus), and estimates rendered width from `codo.gfx` / `codoingame.gfx` font metrics.

### 3. Live AVM2 overflow audit (`ui_scaleform_log=1`)

Authoritative runtime check in `codo.base.BaseMain`: walks visible `TextField`s every `0.7 s` (capped at 30,000 nodes / depth 64 / 200 lines) and logs any overflow > `0.5 px` as `R1_UI_OVERFLOW` via `PrintLog` and `r1UiAuditDump` (readable by `cx_uitree`). Zero overhead when `ui_scaleform_log=0`.

### 3.19: Voice chat (`voice_enabled=1`, experimental / untested)

Optional, **experimental / untested** client voice bridge (`src\client\component\voice.c`, off by default). Captures and plays 16 kHz mono audio via Win32 `waveIn`/`waveOut` on a worker thread, sending 20 ms IMA-ADPCM frames (164 bytes; 174-byte OOB `"v"` packet) over the active match transport.

- **Opt-in (off by default):** set `voice_enabled=1` in `r1xo.ini`, run `cx_voice on`, or set `r1_voice 1`. While
  off, no microphone or playback device is opened and no voice packets are sent.
- **Push-to-talk & VAD:** hold `z` in a match (`voice_ptt_key=z`, changeable via `cx_voice ptt <key>` or by binding
  `+talk` with `cx_bind`). Switch to voice-activated mic with `cx_voice mode vad` (`r1_voiceMode 1`,
  `r1_voiceVadThreshold`, default `0.02`).
- **Controls & `r1xo.ini`:** `r1_voice` (`voice_enabled`, default `0`), `r1_voiceVolume` (`voice_volume`, `0..2`),
  `r1_voiceMicGain` (`voice_mic_gain`, `0..4`), `r1_voiceMode` (`voice_mode`, `0` PTT / `1` VAD), `r1_voiceMute`
  (`voice_mute`), `r1_voiceLoopback` (local mic/codec/playback test), and `cx_voice mute_player <slot>` /
  `unmute_player <slot>`.
- **Status:** untested in live two-player matches; server-side voice relay also requires `sv_voice 1` and a server
  update so `SV_SendClientVoiceData` runs on the 3.19 snapshot path.

## Notes

- Commands need a node in both lists: `0x2E0111C` (walked by the executor `0x58D910`) and `0x2E01224`
  (`Cmd_FindCommand`). A node in only one list is found but never run, or run but not found.
- Commands sent while the client is busy (e.g. `vid_restart`) can be delayed or lost; wait a few seconds.
- Not done yet: answering the challenge (needs a QA-compatible game server), `disconnect`, Com_Error output
  mirroring, mod fastfiles (client mods replace loose files only: see "Client mods").
