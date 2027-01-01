# r1xo reference

Commands, dvars, hooks and engine behaviour for r1xo. Building and running are in the top-level README.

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

**Key bindings:** the lobby's "检测到有重要操作命令未绑定按键" (an important command has no key) came from
`+reload`: the engine's defaults bind `r` to IW4's combined `+usereload`, but CoDOL splits use (`+activate`, `e`)
from reload, and its settings list (41 commands at `dword_CE1E50`, mirrored to playerdata `keyBindings`) only has
`+reload`. Before the lobby opens, the DLL binds `r` to `+reload` when `+reload` has no key and `r` is free or still
`+usereload` (`apply_default_binds`, bind table `dword_1A2762C`). It runs every launch, so it does not depend on the
engine writing the binding back to playerdata or its encrypted `players\config_mp.cfg`.

`tools\dev\launch.py` (frida) and `tools\dev\inject.py [dll]` still work for late injection; the STUN redirect is then too late
and only the frida hooks cover it.

## Console

A console window opens in the game process with 24-bit ANSI/VT colour styling (the in-game ImGui overlay console uses the same palette). Commands can also be appended to `r1-mod_in.txt`
(next to the DLL; only lines appended while the game runs are executed); output goes to the window, the overlay console, and `r1xo.log` (plain text without ANSI escapes, rotated to `r1xo.log.old` every launch with a session environment header for bug reports).
Every whole line appended since the last look (every 200 ms) runs, in order, one line per frame on the game thread
(a line without its newline yet waits); while no frame runs (start-up, a map load) a line runs at once. Output
reaches `r1xo.log` within about 100 ms (`cx_logflush` writes it at once).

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
| `cx_chat`, `cx_chat test <text>` | in a match the chat box and the message mode send `say` / `say_team` to the game server instead of the lobby's chat channel (which is each player's own local backend). `cx_chat` says whether that is on and how many lines went; `test` sends a line through the same function. `chat_to_server=0` in `r1xo.ini` leaves the game's own behaviour |
| `cx_chatbox`, `cx_chatbox 0`, `cx_chatbox 1` | 3.19: which chat input the chat keys open in a match: 0 (default) the IW message line, 1 the Scaleform chat box. Saved as `chat_box` in `r1xo.ini` |
| `cx_card`, `cx_card 0` / `1` / `send` / `list` | 3.19: the playercard other players see in a killcam. In a match r1xo sends its rank, prestige, emblem, title, background, nameplate (name colour) and frame to the server (`r1card`, as rows of the `mp/callsign*.csv` tables), once when the match starts and again when one changes; the server puts them in this player's client entry. `cx_card` prints the values; `0` / `1` turn the sending off / on, `send` sends now, `list` prints what every player's client entry carried in the last snapshot. Needs an r1xo-server with `r1card` |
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
| `cx_textcolors [game\|iw4x\|iw4]` / `server <r g b>` / `show [0\|1]` | IW4x's colour codes in all of the game's text, on both builds: `^0`..`^9` as before, `^:` rainbow, `^;` the server's colour (`^<` too, see COMPATIBILITY.md), and IW4x's extra colours `^=` real yellow, `^>` dark purple, `^?` teal, `^A` olive, `^B` blurple, `^C`/`^D`/`^E` pure red/green/blue, `^F` maroon, `^G` hot pink, `^H` mint, `^I` peach, `^J` pastel green, `^K` light red; on 3.19 also its own `^a` gold. The argument picks the palette of `^0`..`^7`: the build's own (default), IW4x's `cg_newColors` one or IW4's, saved as `text_colors` in `r1xo.ini`. `server r g b` (0..1) sets the `^;` colour by hand (it is otherwise read from the server's getinfo when a join starts, QA only); `show` draws a line of every code above the banner |
| `cx_crashtest` | crash the main thread on purpose, to try the crash handler. Every crash nothing else handles writes `minidumps
1-mod-<qa\|319>-<date>-<time>-<ms>.dmp` and a `.txt` (version, build, exception, IDA address, module) next to the DLL; a crash on the main thread after the first frame is turned into `Com_Error(ERR_DROP)`, which puts the game back in the menu (at most 3 times a session, a minute apart, as h1-mod does). Other crashes go to the game's own handling as before. `debug_crash_dumps=0` / `debug_crash_recovery=0` in `r1xo.ini` turn either off. Both builds |
| `cx_drawfps [0-4]` / `cx_drawping [0-4]` | set `r1_drawFps` / `r1_drawNet` (see "HUD info" below) and print the current frame rate or ping. Both builds |
| `cx_camera` | print the camera (origin, angles, horizontal and vertical fov, viewport) and copy `x y z pitch yaw roll fov` to the clipboard. In a match only. Both builds |
| `cx_collision` / `near [n]` / `aim` | the collision settings (see "Debug collision" below), whether cheats are on, the frame-sync state (snapshots made, markers run), the map's brush count, the last frame's brushes, polygons and vertices, every contents kind the brushes have with how many use it, and the materials used, to pick a filter. `near` lists the n (default 10) brushes nearest the camera with their numbers, `aim` the brush under the crosshair, for `r1_drawCollisionIndex`. 3.19 only, drawn on cheats servers only |
| `cx_path` / `clear` | the path trail settings (see "Path trail" below) and how many points it holds; `clear` forgets the trail. 3.19 only, cheats servers only |
| `cx_devgui` / `status` / `reset` / `tab <0-3>` | open or close the DevGui (F8, see "DevGui" below); `status` lists what it changed and the map's own sun; `reset` puts every change back; `tab` opens it on Lighting, Sun and time, Collision or Path. 3.19 only |
| `cx_devgui sun <yaw> <pitch>` / `suncolor <r> <g> <b> [intensity]` / `time <hour> [minutes per day]` | the sun's direction (degrees), its colour, or the day cycle (minutes 0 = the hour stays); `off` after any of them ends it. In a match only with `sv_cheats` 1 |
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

The version line: QA's is drawn bottom-left every frame in every connection state by a call-site hook at 0x47010F
(the per-frame 2D pass) that queues text with R_AddCmdDrawText (0xAA61A0)
(`r1xo <version> | codoMP 3.3.3.3 build 983545 | <name>`). On 3.19 the game draws it itself from the string dvar
`version`: `Com_Init` (0x4FCEE0, at 0x4FD31F) composes `codoMP release 0x0 1649370 May  8 2021 21:20:01 win-x86` from
`buildconfig.ini` (`main_version`, `stream`), `dwauth.ini`'s fifth `%x` and the compiled build number and
`__DATE__`/`__TIME__`. `r1xo.dll` retargets that one `va` call (0x4FD353) before `Com_Init`, so the engine
composes and publishes `r1xo MP <version> 0x<compat> <stamp> win-x86` itself and the front end
reads it exactly as it read the retail line. The launcher still ships a `buildconfig.ini` with our name as the
fallback for an exe where that site is not recognised (the dvar is then replaced after start-up).

The game part is read at run time (`engine_build_label`, game.c): the name is the module name in the exe's export table up to its first `_`
(every client build names itself `codoMP_client_shipRetail.exe` there, renamed or not; no debug data is read), the release number is `<Version>` in `TCLS\mmog_data.xml` next to the exe (the exe does not hold it; left
out when missing) and the build is the last part of the version resource's ProductVersion.

**Dvar protection:** the console `set` path passes source 1/2 to `Dvar_SetValueCore` (0x632150), which refuses
dvars whose flags include 0x2800 (`name` is 0x2000). Engine-side sets use source 0, so r1xo calls the
function directly for protected dvars.

## Rooms and starting a match

The room host runs `sub_6E7260` every frame. With every member Ready (and at least the mode's minimum player
count) it starts at once (`sub_6E4A20`: a FIND_SERVERS query the local backend leaves empty, then
`dwRoomMessageStartGame`); with some members Ready it broadcasts `StartCountingDown(dw_startGameCountingDown)`
(60 s, `sub_6E4CD0`) and starts when that runs out; when a Ready is withdrawn during the countdown it broadcasts
`StartCountingDown(-1)` (`sub_6E4D30`). `dw_lockLobbyCountingDown` (5 s) locks the room before the start. The local
backend turns the countdown into a StartGame push when it ends and drops it on -1 (`schedule_start` in `backend\local_auth`;
before 2026-11-03 a -1 read as "start now"). Alone in a Team Deathmatch room (4–12 players) Ready never starts the
match, so `cx_start` is the way to start a solo room.

Class edits are written straight into playerdata (everything is owned, so `WL_EquipWeapon` is not a preview) and
reach the server with the stats the client sends when it connects.

**Class caches.** The engine also keeps the classes in two caches (character classes at 0x2E16E54, filled from
playerdata by `sub_593700`; weapon classes at 0x2E88F1C, by `sub_593B20`) and writes them back over playerdata with
`sub_6D90C0`: on connect (`CL_ConnectToHost`; `CL_CheckForResend` and the profile upload `sub_6D8560`, both through
the profile sanitizer `sub_6D8A70`), on gamestate and on some server commands. The caches are filled before r1xo
applies `r1-mod_playerdata.bin`, so until 2026-11-03 they held the engine's default classes (M4 / Vector / L86 with
M9), and the first StartGame wrote those over every class; r1xo then saved that over the file. Found with a hardware
write breakpoint on class 0's primary. r1xo now reloads both caches right after applying the file, on the game
thread (the onboarding check hook); loads from other threads (`cx_playerdata`, "engine blanked it") ask `sub_5E2630`
for its state 9, which runs the same two functions and is what the engine uses after a disconnect.

**Rooms made with Create Room in the menu** preload the room's mode and map. The client's configstring type table
(`g_csTypes`) then differs from the one the native server encodes with (`codol_qaTypesPath`), and
`CL_ParseConfigStrings` stops with `XBOXLIVE_CANTJOINSESSION` ("Unable to join game session") when the server sends
a full string at an index the client has typed. Seen 2026-11-02 with a Crash room against a Seatown server. Rooms
from `cx_room` / `cx_match` load nothing beforehand and join fine. Not solved yet: the server would need the type
table of the room's mode and map.

**loadoutVersion:** the engine's profile validation (`sub_6985E0`, run by `sub_5E2630` when the lobby is ready)
treats a profile whose `loadoutVersion` is below dvar `3294` (3) as an old class layout and, once onboarding is
complete, puts the default classes in every slot (`sub_698030`), then sets the version to 3. The seed and every saved
file had 0 and the profile now has `onboard_complete`, so a validation pass after the file is applied would reset all
classes. Not the cause of the resets above (the trace never saw it run), but r1xo raises `loadoutVersion` (int at
+13318) whenever it applies the file.

## GSC mods

r1xo-server adds a preprocessor (`#define`, `#if`, `#insert`), the ternary `?:`, `replaceFunc( old, new )` and a
few builtins and helpers to the language; see `scripts/r1/README-gsc.md` in the r1xo-server repository.

GSC runs only on the native server (`r1xo-server`, `codoMP_319`), which compiles each script from the first source root
that has it (`codol_script_source.c`): the **script mods** (`codol_scriptMods`), then `codol_scriptNativeOverlay`,
`codol_scriptOverlay`, `codol_scriptPath`, and last r1xo-server's own `scripts\r1` (`codol_scriptR1Path`).
(`tools\dev\run_native.ps1` sets the three plain roots to the collated 1.1.1.13 set, `...\home\codol_rawfiles`.) The dvars
are read on every script load, and a full `map_restart` reloads the level (`SV_LoadLevel`), so changing them and
restarting changes the scripts without touching the server binary.

A mod is a folder under `[r1xo] mod_dir` (default `<dll dir>\mods`; the build copies the repository's `mods\`
there) with the same layout as the script set, holding only the files it replaces. Mods layer: `codol_scriptMods` is a
`|`-separated list of mod folders, first one first, and everything beneath (the native overlay such as `client_overlay`,
the user overlay, the base scripts, r1xo-server's own) stays visible, so a mod replaces only the files it holds.

| Command | |
|---|---|
| `cx_mod` | list the mods (`(running)`, what each requires, whether it has client files) |
| `cx_mod <name>` | run that mod and the mods it requires, alone |
| `cx_mod add <name>` / `remove <name>` | stack another mod in front / take one out |
| `cx_mod off` | back to the server's own scripts |

**mod.ini** (optional, in the mod folder):

```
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

**A mod that does not compile.** A script compile error stops the level load: the server is left without a level, no
longer answers rcon, and loading a map in that process crashes it (tested 2026-11-21 with a mod whose `_r1_main.gsc` is
garbage; a rollback that cleared the mod dvars and reloaded the map was tried and removed because of that crash). `cx_mod`
then says the server did not come back within 60 s and what to look for (`script compile error` in its `qconsole.log`).
The mod was set at run time, so restarting the server starts without it. Try new GSC on a spare server first. A mod that
fails while running (a runtime error mid-match) leaves the server as it is.

**Older server binaries** (no `codol_scriptMods`) have only the native overlay: `cx_mod <name>` then replaces that root
with the mod's folder (remembering the old one as `mod_base_overlay` in `r1xo.ini`; `off` goes back), `add` / `remove`
are refused, and a mod whose `mod.ini` has `init` or `requires` is refused (nothing would start it). Both builds of
the client have `cx_mod`; the rcon target must be the server and `net_rcon_password` right (`cx_mod` warns when the server is
not on this PC and the password is still `r1modlocal`).

The server prints compile and runtime errors to its `qconsole.log`. Limits: the client has no `fs_game` and no mod
fastfile (QA), so a mod can only use assets the zones already hold (models, materials, sounds, weapons, localized
strings), and IW4 script menus exist only in-game (class select); hud elems, `iPrintLn` and buttons are what a mod
has for UI. Every distinct string given to a hud elem's `setText` takes a configstring until the next map, so
countdowns belong in `setTimer`/`setValue`. A path with a space may be split by rcon (`cx_mod` warns).

| Mod | |
|---|---|
| `r1dbg` | Test tools for development, in any mode: give weapons and step through weapon, model and animation lists, profile classes, view models, bodies/heads/attachments, dummies (copies of a player, world models, turntable), animations and emotes on dummies, a numeric readout. Commands through `cx_rcon set r1dbg <command>`: `mods\r1dbg\README.md` |

## Client mods

A client mod is a folder under `mod_dir` (default `<dll dir>\mods`, the same folders `cx_mod` uses for GSC) that
holds files laid out like the game's `main\` folder: `images\*.iwi`, `models\...`, `sound\...`, and `ui\...` for
Scaleform movies. `mod_client=<name>` in `r1xo.ini` loads it at start; `cx_clientmod <name>` / `off` switches in the
lobby. One `mods\<name>` can carry a GSC mod for the server and the client files together.

How it attaches: the QA build kept IW4's file system. Its search-path builder (`sub_627D30`) is called from
`FS_InitFilesystem` (0x62815F) and `FS_Restart` (0x62821A); both calls are hooked, and after the engine's paths
r1xo adds the mod folder through the engine's own `sub_627430` (ecx = folder, one stack argument = base path), so it
is searched first. Every file read walks those paths (`sub_626230`) and the loose-file exe opens them with `fopen`, so
a file in the mod replaces the game's. `cx_clientmod` in the lobby runs `FS_Restart` (`sub_628210`) on the game
thread and then `vid_restart`; `vid_restart` alone does not rebuild the paths (it restarts the file system only while
0x1A2A578 > 0). IW4's own `fs_game` (dvar `1006`) is not used, because the engine also keeps the player's config in
that folder. UI files are looked for in `mods\<name>\ui\` before `<dll dir>\ui_qa\`.

Limits: assets inside the fastfiles (rawfiles, string tables, weapon definitions, `.cfg` files run by `exec`, which
reads rawfiles only) do not go through the file system, and QA has no `mod.ff`.

**On 3.19.26.22** (`mod_client=`, `cx_clientmod`, `cx_fspath`, `cx_fsfind`, `r1_clientMod`). 3.19 kept
the same file system at other addresses: the path builder `sub_4F65E0` is called from FS_InitFilesystem (0x4F6A12)
and FS_Restart (`sub_4F6A90`, 0x4F6AB4), and the mod folder is added through `sub_4F5C90` (ecx = folder, push flag 0,
push base). Adding the folder is not enough there. With `enable_iips=1` the read mode 0xE56FE0 is 1, and the open
loop (`sub_4F4A90`) hands every search path's full path to IIPS. IIPS strips `fs_basepath` and looks the rest up in
its `.ifs` archives as an encrypted `LooseFileStream`, so a folder outside the install is never found (and a plain
file would not decode). Both readers take the mode as an argument: the exists check `sub_66AA20` (esi = path, push
mode) and the open `sub_66A8B0` (ecx = mode, edi = path). r1xo hooks their calls in the open loop (0x4F4B4B,
0x4F4C17) and passes mode 0 (`stat`, `fopen` -> `StdFileStream`) for paths inside the mod folder; every other file
still comes from IIPS. Directory listings are unchanged, so a file only the mod has is opened by name but not
listed. On 3.19 `cx_fsfind` only checks the directories on disk (3.19's FS_FOpenFileRead is not mapped).

**Zones from a mod (3.19).** `mods\<name>\zone\<zone>.ff` replaces the game's zone of that name, or adds one the
game does not have (a map, say). Zones do not go through the search paths: DB_LoadXFile (`sub_49ED40`) formats
`<zone>.ff` and opens it with `sub_776F00` (disk, `CreateFileA` overlapped + no buffering) or `sub_776FA0` (IIPS,
`client_shipRetail\<language>\`), by the global read mode. Both return the handle in eax and in dl whether it is an
IIPS handle; the zone reader (`sub_484760`) uses IIPS or `ReadFileEx` by that byte for each zone. r1xo hooks both
open calls (0x49ED94, 0x49EDA3): when the loaded client mod has the zone, it is opened as a file (dl = 0) whatever
the mode is, and `r1xo.log` says `zone <zone>.ff from <path>`. The three calls of `sub_4A0410` ("is this zone
installed", 0x58F535, 0x59B091, 0x5BFC56) also see the mod's zones. The loader takes a mod zone like any other:
`IWff0100`, version 461, through its signature/encryption check (`sub_483B40`); unsigned `IWffu100` zones are
refused, so for now a mod zone has to be a retail-format zone. The loading bar's size sum (`sub_484C10`) is
unchanged. `cx_fspath` counts the zones served from the mod.

**`mod.ff` auto-loading (3.19).** Placing a fastfile at `mods\<name>\mod.ff` (or `mods\<name>\zone\mod.ff`) causes
`r1xo` to automatically load it via `DB_LoadXAssets` (`0x49E160`, `alloc_flags = 0x80` / `DB_ZONE_MOD`) when the
client mod is activated (`mod_client=`, `cx_clientmod <name>`, or server-pushed `r1_clientMod`), and automatically
unload it (`free_flags = 0x80`) when switching mods, running `cx_clientmod off`, or disconnecting from a server that
pushed `r1_clientMod`. `cx_clientmod` reports whether `mod.ff` is present and loaded.

**HTTP FastDL (3.19).** Servers (`codoMP_319`) can advertise an HTTP/HTTPS download base URL by setting
`sv_wwwDownload 1` and `sv_wwwBaseURL "https://dl.example.com/r1xo"` (or passing `-FastDl` / `-Mod` to
`start-server.ps1`). The server includes `r1_fastdl`, `r1_clientMod`, and `r1_usermap` in its `getinfo` reply. Before
joining a server, when `r1_allowDownload` is `1` (default), `r1xo` checks whether the required usermap or client mod
is missing/outdated, fetches `<base_url>/<mods|usermaps>/<name>/manifest.json` (generated with
`tools\make-fastdl-manifest.py` in `r1xo-server`, or falls back to `<map>.ff` / `mod.ff` on 404), verifies SHA-256
and `IWff0100`/`IWffu100` magic headers on a background WinHTTP thread while showing an ImGui progress overlay, rescans
usermaps / activates the client mod, and resumes the join. Only `http://` / `https://` URLs and allowlisted asset
extensions (`.ff`, `.iwi`, `.cfg`, `.wav`, `.mp3`, `.txt`, and extensionless `models/<name>`) are accepted. Console:
`cx_fastdl status | cancel | test <url> <mod|usermap> <name>`.

**Usermaps (3.19).** `<dll dir>\usermaps\<folder>\*.ff` (`mod_usermaps_dir` in `r1xo.ini` moves the root) are indexed at
start-up and served by file name through the same two open hooks, after the loaded client mod's own `zone\` folder and
whether or not a mod is loaded. A folder is one map or one pack: `usermaps\mp_foo\` holds `mp_foo.ff` and every other
zone the map's zone list asks for (`mp_foo_load`, `localized_mp_foo`, ...). A zone named like a game zone replaces it;
two folders with the same zone name keep the first (alphabetical), `cx_usermaps rescan` says which one is hidden.
`cx_usermaps` lists the zones and whether unsigned zones load; `rescan` picks up a file added while the game runs.

Unsigned zones: Atlas writes `IWffu100` zones, and `sub_483DB0` refused them: after the header magic it makes a "signed"
flag (1 for `IWff0100`), compares it with `edi` (0) and jumps to the error when they are equal (`jz` at 0x483EC1, bytes
`74 1C`). r1xo writes two NOPs there, so an unsigned zone goes on to `sub_483B40` with mode 0, whose `else` branch sets
up plain inflate. Retail zones are signed and take the same path as before. `mod_unsigned_zones=0` leaves the check alone.
The version must still be 461.

To play one: the server needs the zone as well, so start it with `+set codol_usermapsPath <root>` (codoMP_319, a
semicolon list of roots; `<root>\<map>\<map>.ff`), then `cx_devmap <map> [gametype]` or `map <map>` on a server that has
it. Weapons are zones too and are served the same way, but a weapon that is not in the zones the match loads is not
loaded by it: that part is not done (the server's weapon table and the client's 1224-entry table are built from the
zones of the start-up and the match, see "3.19 guns at start-up").

**A server's mod.** r1xo-server sends `r1_clientMod` with the movement dvars. When it names a mod other than the loaded
one while the client is in a match and `mod_dir` has that folder, r1xo disconnects, loads it in the lobby (not saved
to `r1xo.ini`) and rejoins the same server; without the folder it says so once and plays on. Back in the lobby the
dvar is cleared. On the server, `reset r1_clientMod` clears it (over rcon an empty `set` loses its quotes). Verified 2026-11-10: with `set r1_clientMod r1test` on the server, joining loaded `mods\r1test` and
rejoined by itself, and the mod's file was served from it. On 3.19 the dvar is registered through `sub_770C60` (value at +0x0C) and followed by the keep thread, like QA; not yet seen live there.

Whenever the loaded client mod changes (`cx_clientmod`, `cx_mod`, or a server's `r1_clientMod`), the mod that goes away has its `client_off.cfg` run, so client dvars its scripts set are put back.

Verified 2026-11-10 in a running client: a mod-only `images\r1test_only.iwi` and an overriding `images\$black.iwi`
were opened by the game's own `FS_FOpenFileRead` from the mod (search path 0) while `$white.iwi` still came from
`main`; `cx_clientmod off` and back rebuilt the paths both ways in the lobby without a restart.

## Stats overlay

The secure playerdata (`mp/playersecuredata.def`) holds rank, prestige and the unlock flags. The backend serves the
player's own profile with service 8 task 2 (`secure319.py`): the map gate slots of the typical PvP modes
(`war dm dom sd conf cha`) are raised to 100 so those map selections unlock, and rows of the PvE modes keep their
gates. Everything else in the buffer is the stored profile or zero. r1xo also writes the values it is asked for
into the buffer (offsets in `component/stats.c`). Every value it
replaces keeps the value that was there (when the engine or backend changes a value behind the overlay, that becomes
the profile's value), and each pass every 2 s writes what the settings want and puts back every value no setting wants
any more: lowering a setting, removing an override or `cx_stats 0` restores the profile's own values. The overlay's
values reach the server with the stats the client sends on connect; neither r1xo nor the backend stores them.
Weapon XP is not written to the buffer: the item-info stub answers it per weapon (`weapon <name> <xp>`, else
`weaponxp`). Verified 2026-11-10: off restored rank 0, `uf_ak47_mp_rank` 0 and a raw field; `weapon ak47_mp 5000`
gave 5000 through the game's own item info (`sub_695BC0`) while other weapons kept the blanket value.

## Weapon swap style

`bg_weaponSwapStyle` is a match variable: the server sends it like the movement dvars, and it returns to 0 in the
lobby. 0 is QA. 1 asks for IW4's quick drop and raise: a switch from a primary to a pistol is a quick drop, and IW4
played separate `_quick` clips there (the gun goes away below the hip), where every QA weapon definition puts its
regular putaway (the over-the-shoulder flip).

How it attaches: `sub_556760` (plays view-model clip slot N, scaled to the weapon's time for that slot) is detoured
at its entry; for slots 22 (quick raise) and 23 (quick drop) it points the view model's anim set at
`<clip>_quick` when the asset table holds a loaded clip of that name with frames and bones. The timing stays the
weapon's, so prediction and server agree.

**Where the clips come from.** QA's zones do not contain the IW4 quick clips: the names exist in the client only as
placeholders (0 frames, no bones), and an early build that played them exploded the arms. The 1.1.1.13 zones have
them, and they animate the same bones as QA's own clips (QA's `viewmodel_cheytac_putaway` is 1.1.1.13's 35-frame clip
with the sleeve bones stripped). r1xo-server's `codol_xanim_export` exports them from your 1.1.1.13 install
into `iw4_quick_xanims.bin` (R1XA: each clip's serialized zone bytes plus its bone and
notify names as text). At start the client rebuilds each clip as an `XAnimParts`: arrays copied to aligned memory,
names turned into its own script strings with `SL_GetStringOfSize` (0x5F73A0, as the zone loader `sub_485710` does);
a clip with a back-referenced array or a delta part is refused. The bundle is looked for in the client mod folder,
then next to the DLL; without it style 1 changes nothing.

Verified 2026-11-10 on Seatown: 42 clips built; with style 1 the Intervention's quick drop to the M9 played
`viewmodel_cheytac_putaway_quick` (the gun goes below the hip) and looked right in game; no errors. Pistols have no quick
pullout in either build, so the pistol's own raise follows.

## Reload clip families

`bg_weaponAnimFix` (default 1; a server can send 0 for stock QA): a part can swap a gun's clips for its own set (the
vertical grip: `viewmodel_m1014_grip_*`), and QA ships some sets incomplete. The gripped M1014 has `grip_reload_loop`
but no grip intro or outro, so a reload went base intro (hand on the pump), grip loop (hand on the grip), base outro.
With the fix a staged reload keeps the family of its start clip: when the reload, reload-empty or the two other stage
slots (9-12) name another family than the start clip (slot 13, else the end clip 14), the same stage of the start's
family is used if loaded (`viewmodel_m1014_reload_loop` for the grip loop). Timing is unchanged. `cx_swapstyle` lists
what it replaced. Slot numbers come from the clip timing table (`dword_CDD6E0`: 9 `iReloadTime`, 11
`iReloadEmptyTime`, 13 `iReloadStartTime`, 14 `iReloadEndTime`).

## Movement dvars

iw4x's movement dvars, with iw4x's names, values and defaults. The server decides movement (the native server runs
its own C1 pmove) and the client predicts it, so each rule exists twice: in the server's pmove
(`r1xo-server\src\codol\player\codol_movement_dvars.c`) and in the QA client's prediction
(`src\client\component\movement.c`). The server sends each client its values (`s <name> "<value>"`) when the client
joins and whenever one changes; set them on the server (`cx_rcon set bg_bounces 1`). Back in the lobby the client
returns to the defaults. `cx_movement` prints what the client has. The server sends them to every active client from
its per-frame client loop (`SV_SendClientMessages`), spawned or not; until 2026-11-10 it sent them only from
`ClientEndFrame`'s playing path, so a player on the class screen or spectating got nothing until it spawned, which is
why the swap style once looked broken after a rejoin.

| Dvar | Default | Effect | Client site (IDA) |
|---|---|---|---|
| `bg_bounces` | 0 | 1: a jump step may land on a non-walkable slope (the IW3 bounce IW4 removed); 2: also keep the jump state where `Jump_ApplySlowdown` would clear it, for double bounces | `PM_StepSlideMove` 0x4219D8; `Jump_ApplySlowdown` 0x40E5E3 |
| `bg_bouncesAllAngles` | 0 | 1: `PM_ProjectVelocity` always projects; 2: with `bg_bounces`, steep surfaces (normal z < 0.3) are taken too | 0x415C94; 0x4219D8 |
| `bg_disableLandingSlowdown` | 0 | landing keeps the velocity | `PM_CrashLand` call 0x418731 |
| `bg_bunnyHopAuto` | 0 | holding jump jumps again on landing | `Jump_Check` 0x40EB0D |
| `bg_playerCollision` | 1 | 0: players move through each other (shots still hit) | `CG_ClipMoveToEntity` call 0x458EDE |
| `bg_playerEjection` | 1 | overlapping players are pushed apart at `g_playerCollisionEjectSpeed` (25); server only | — |
| `bg_climbAnything` | 0 | every surface is a ladder | `PM_CheckLadderMove` traces 0x41C39B, 0x41C44B |
| `bg_elevators` | 0 | iw4x's elevators: 1 normal (IW4: a spot found to leave a solid is taken even when the trace down from it starts solid), 2 easy (also a spot that is itself solid; on the server stance changes also ignore headroom); 0 is QA's own behaviour | `PM_CorrectAllSolid` 0x418240 (3.19 0x416AE0) |
| `player_duckedSpeedScale` | 0.65 | crouch speed scale | `PM_CmdScaleForStance` 0x416960 constants |
| `player_proneSpeedScale` | 0.15 | prone speed scale | same |
| `cg_noclip_scaler` | 3 | noclip speed scale | move scales 0x416670, 0x416820, 0x416AA0 |
| `cg_ufo_scaler` | 6 | ufo speed scale | same |
| `bg_rocketJump`, `bg_rocketJumpScale` | 0, 64 | rockets push the shooter back along the shot (not exclusive launchers such as killstreaks); server only | — |

How the client attaches: the constants (3.0, 6.0, 0.65, 0.15) are operands that now read the dvar's value at +0x0C,
the `fmul m64` ones turned into `fmul m32` (same length); the tests are short jumps to stubs that check the dvar and
continue at the original branch targets; `PM_CrashLand`, the two ladder traces and the entity clip are call-site hooks.
Each site is checked against its expected bytes; the log line `r1xo: movement dvars registered, 20 pmove sites
patched` says all matched. The dvars are registered and the sites patched on the game thread (`cx_movement install`,
queued once at start), because `Dvar_Register*` keeps state in the caller's thread-local storage.

Verified 2026-11-03 against the native server: all 20 sites patch, rcon `set`s reach the client within a frame or two
(`cx_movement`), and spawning, dying and respawning on the patched pmove log no errors or prediction corrections. The
movement itself (bounces, auto hop, collision, ejection) was not exercised yet; it needs a player at the right spots.

On 3.19.26.22 (2026-11-17) the same dvars, `cx_movement`, `cx_yawspeed` and `cx_pitchspeed` work too: each QA pmove
function was matched to its 3.19 copy in IDA (most are 95-100 % the same instruction sequence) and the sites carried
over; the log line there says `24 pmove sites patched` (no weapon change-back site, the server runs 3.19's own
weapon code). Turn speeds are the same dvars `965`/`966` (pointers 0x3330D5C / 0x7575098). Addresses and the
playerState shifts are in the header of `src/client/component/movement.c`. Not yet tried in a match.

Not ported: `bg_disableBarrierClips` (the QA client's contents bits for player clip are not mapped yet),
`bg_ladderFixedInput`, `bg_sprintIgnoreRepress`, omnimovement and dive.

Before this, the native server's `StuckInClient` was empty (no ejection at all) and every player-fired rocket pushed
the shooter back by 64 (the CoD4 kick). With the defaults, ejection is now on and the rocket push off, as in iw4x and
stock QA.

## HUD info

Text for players and mod developers, drawn like the version line (the dev font, white, half scale, values coloured
with `^2` / `^3` / `^1`) and stacked in one corner. Real dvars on both builds, so `r1_drawCamera 1` works in the
console, a config or a bind; changes are saved in `r1xo.ini` (key in brackets).

| dvar | values |
|---|---|
| `r1_drawFps` (`ui_draw_fps`) | 0 off, 1 frame rate, 2 + frame time, 3 + the slowest frame of the last second, 4 IW4's verbose layout: `(lowest-highest, hitches) N FPS` over `(shortest-longest) X.XX cg ms/frame`, all over the last second (a hitch is a frame longer than twice that second's average), plus IW4's viewpos line (x/y/z position and pitch/yaw/roll) |
| `r1_drawNet` (`ui_draw_ping`) | in a match: 0 off, 1 ping, 2 + jitter and packet loss (last 5 s), 3 + packets per second in and out, 4 + KB/s in and out and the server address, map and game type |
| `r1_drawSpeed` (`ui_draw_speed`) | in a match: 0 off, 1 horizontal speed in units/s, 2 + vertical speed and the peak of the last 2 s |
| `r1_drawCamera` (`ui_draw_camera`) | in a match: 0 off, 1 camera origin, angles (pitch yaw roll) and fov (horizontal x vertical), 2 + forward vector, viewport and `cg_fov` / `cg_fovScale`, 3 + the predicted player state (origin, view angles, velocity, view height) |
| `r1_hudInfoOnScores` (`ui_hud_on_scores`) | 0 (default) always draw; 1: in a match the r1_draw* text shows only while the scoreboard key is held. Keyboard and mouse keys only, not a controller button |
| `r1_hudInfoCorner` (`ui_hud_corner`) | 0 top right (right-aligned), 1 top left, 2 bottom right, 3 bottom left (above the version line), 4 top centre, 5 bottom centre (default) |
| `r1_hudInfoScale` (`ui_hud_scale`) | text scale 0.2 to 2, 0.5 = the version line's |

Where the values come from:

- Ping is the value the snapshot parser stores (3.19 client state +0x3B9C, QA +0x3544; client state = pointer
  0x76638F4 / 0x1A2E838 xor 0x6891D1C7). Jitter is the smoothed change between ping samples 50 ms apart.
- Packets are counted in the game's packet send and receive functions (the ones direct connect hooks), so Demonware
  and direct peers both count. Loss is the gaps in the server's netchan sequence numbers; a jump of 1000 or more is
  a resync, and when resyncs are common the figure reads `n/a`.
- The camera is the refdef inside cg (QA cg+0xAE4E4, 3.19 cg+0xB7E7C): viewport, tanHalfFov, view origin and axis.
  The angles come from the axis, so they follow whatever the game renders (killcam, spectating, third person); the
  player state's own angles are on `r1_drawCamera 3`.

The game's own `cg_drawFPS` (the frame-time graph) is a separate dvar and unchanged.

### Strafe HUD (CGaz), 3.19 only

A bar under the crosshair, in the style of Quake's CGaz, that shows for the keys being held where to point the view
to gain speed. The crosshair is the current wish direction (the view turned by the forward / strafe keys). Grey: no
gain (too close to the velocity); dark green: some gain; green: the full acceleration step lands, with a yellow
tick at the optimum; red: the step slows you down. It uses the game's own movement rules: wish speed from
`PM_CmdScale` (keys, stance, ADS, lean, sprint, the weapon's move scale), acceleration 1 in the air and 9 / 12 / 19
standing / crouched / prone on the ground (a quarter just after landing), at least 100 units/s per step, and the
frame time of the client's own commands. On the ground the game's friction (`PM_Friction`: 5.5, at least
100 units/s, less just after landing, more while the jump slowdown lasts) runs before the step, so the zones there
show which directions make up what friction takes. With no movement key held the bar assumes forward. Drawn in a
match while alive, not in noclip or ufo and not while spectating another player. **The bar and the speed number
under it draw only while the server allows cheats** (`sv_cheats` 1, e.g. after `cx_devmap`), because they coach
movement; the compass draws anywhere. Real dvars, saved in `r1xo.ini` (key in brackets).

| dvar | values |
|---|---|
| `r1_drawCgaz` (`cgaz`) | 0 off (default), 1 in the air, 2 on the ground too |
| `r1_drawCgazSpeed` (`cgaz_speed`) | 1 (default) horizontal speed under the bar, green while gaining, red while losing; 0 off |
| `r1_cgazY` (`cgaz_y`) | bar centre in the 480-high virtual screen, default 260 (240 = the crosshair) |
| `r1_cgazHeight` (`cgaz_height`) | bar height, default 8 |
| `r1_cgazAlpha` (`cgaz_alpha`) | opacity, default 0.6 |
| `r1_cgazMinSpeed` (`cgaz_min_speed`) | no bar below this horizontal speed, default 1 |
| `r1_drawCompass` (`compass`) | 1: a compass strip that turns with your view: the four map quadrants (yaw 0-90 yellow, 90-180 green, 180-270 blue, 270-360 red), long ticks on the axes and short ones at 45 degrees. Works with `r1_drawCgaz` off. Default 0 |
| `r1_compassY` (`compass_y`) / `r1_compassHeight` (`compass_height`) | the compass strip's centre (default 292, under the speed) and height (default 6); its opacity is `r1_cgazAlpha` |

### Debug collision, 3.19 only

The brushes of the loaded collision map (the clip the player, bullets and missiles hit) drawn over the view: each
brush near you is rebuilt into its faces from its planes, the faces turned towards you are filled and outlined,
nearer brushes on top. There is no depth test, so walls do not hide them (an x-ray view). Colour by what the brush
blocks (its contents): orange player only, blue missiles and bullets, purple both (a full clip), yellow vehicles,
light blue water, teal solid world, grey the rest. **Drawn only while the server allows cheats** (`sv_cheats` 1,
e.g. after `cx_devmap`): seeing the invisible clip is an edge in play. It is drawn by the overlay (Dear ImGui, on
the render thread) with the camera of the very frame being rendered, so it holds still against the world; the first
version used the game's 2D command queue, which holds about 2000 quads for the whole HUD, and dropped the rest.
Real dvars, saved in `r1xo.ini` (key in brackets).

| dvar | values |
|---|---|
| `r1_drawCollision` (`collision`) | 0 off (default), 1 faces and edges, 2 edges only, 3 faces only |
| `r1_drawCollisionFilter` (`debug_collision_filter`) | words: a brush is drawn when any face material name contains one, or its contents are the kind a word names (`player` `missile` `shot` `vehicle` `item` `water` `sky` `nosight` `solid`). Default `clip player missile shot vehicle`; `""` draws every brush; e.g. `player` for player clip only |
| `r1_drawCollisionDist` (`debug_collision_dist`) | only brushes within this distance, default 1500 |
| `r1_drawCollisionMax` (`debug_collision_max`) | at most this many brushes, the nearest, default 1000 |
| `r1_drawCollisionAlpha` (`debug_collision_alpha`) | face opacity, default 0.25 (edges 2.5 times it) |
| `r1_drawCollisionIndex` (`debug_collision_index`) | brush numbers and ranges, `"12 40-55"`: only those brushes are drawn (the other filters still apply); `""` (default) no limit. `cx_collision near` / `aim` and the DevGui's Collision tab give the numbers |

### Path trail, 3.19 only

Where you went and how fast: the predicted origin is recorded every frame (at most every 15 ms, and only when it
moved) and drawn as a line coloured by horizontal speed: blue slow, then cyan, green, yellow, red at
`r1_drawPathSpeed`. The velocity is a white line from your feet to where you would be in a quarter of a second, with
its horizontal part in the speed colour. A jump of more than 512 units (a spawn) starts a new trail. Drawn with the
debug collision scene, so the same rules hold: x-ray, the frame's own camera, **cheats servers only**.

| dvar | values |
|---|---|
| `r1_drawPath` (`path`) | 0 off (default), 1 trail, 2 velocity, 3 both |
| `r1_drawPathTime` (`debug_path_time`) | seconds of trail shown, default 10 (1-120) |
| `r1_drawPathSpeed` (`debug_path_speed`) | horizontal speed drawn red, default 400 units/s |

### DevGui, 3.19 only

F8 (`input_devgui_key` in `r1xo.ini`) or `cx_devgui` opens a panel with four tabs:

- **Lighting**: about 80 of the renderer's dvars by group: light grid, primary light, MW3's hero lighting, surfaces
  (specular, environment maps, the colour, normal and light maps), shadows, film tweaks, glow, depth of field, the
  sun's sprite and flare, fog and draw distance. 3.19 registers most dvars under numbers; the panel shows IW4's name
  for each (from `tools/data/dvars319.tsv`) and the engine's number when you hover it. Sliders use the dvar's own
  range. A changed row gets a `reset` button.
- **Sun and time**: the sun's direction (yaw, pitch) and colour, through the renderer's own script sun overrides
  (`R_SetSunDirection` 0xBF8E50, `R_SetSunlight` 0xBF8DB0, MW3's `SetSunDirection` / `SetSunlight`), and a day cycle:
  the hour sets the sun's height and side, its colour (warm near the horizon, a weak blue moon light at night) and
  the light grid's intensity, and it can run at a chosen number of minutes per day. The direction moves the sun's
  shadows and shine; the light maps and the light grid are baked into the map, so the cycle only scales the latter.
  The panel shows the map's own sun as read from the renderer.
- **Collision**: the debug collision settings, the brush under the crosshair, and the nearest 40 brushes with
  buttons to draw only one of them or add it to `r1_drawCollisionIndex`.
- **Path**: the path trail settings.

Changes are local. In the lobby they apply freely (the menu's backdrop); **in a match they need `sv_cheats` 1**,
because light can be used to see into dark corners. Every dvar's value before the DevGui first changed it is kept,
and all of them and the sun are put back when you leave the match, when cheats go off, or with `Reset all`. Nothing is
saved: the next start uses the game's own values.

## Loose UI files

The frontend is one Scaleform movie, `scaleform/default/codo.gfx`, a rawfile in `ui_mp.ff`. Every file the UI opens
goes through the game's `FileOpener` (vtable 0xC7C4C8, slot 1 = 0x6B94A0). DllMain replaces that slot: when
`ui_qa\<path>` exists next to `r1xo.dll` (for the frontend `ui_qa\scaleform\default\codo.gfx`; QA client only, a 3.19 `ui\` folder is never read), it is served in a
Scaleform `MemoryFile` the same way the original serves the rawfile; otherwise the original runs. Each file is read
once per session and logged (`r1xo: UI file ... loaded from ...`).

## Live UI inspection (3.19)

`cx_uitree [visible] [file]` reads the running frontend movie's GFx display tree from inside the client and writes a
read-only JSON snapshot (default `<r1xo dir>\ui-tree.json`). It never calls engine methods, sends input, or writes
game memory. Offsets are pinned to build 1649370 (`cod319_1649370_unpacked.exe`, base 0x400000) and gated before any
pointer is followed: the PE header must match and 17 code/data byte probes at the decompiled display-object, name,
text, alpha, matrix, bounds and viewport functions must match (a mismatch aborts with the failing VA).

The capture is bounded (20000 nodes, depth 80, 32 MiB reads, 1 MiB chars, 16384 field chars, 8192 children,
1024 paragraphs, 512 issues) and rereads every descriptor, pointer table and string; an observed change retries
alpha/geometry up to 3 times, then records an issue. A field that cannot be read is `null` plus an `issues` entry,
never an empty value. `structure_complete`, `text_complete` and `complete` are derived from the issue classes.
`visible` prunes verified-hidden subtrees (`capture_scope: native_visible_scene`, `hidden_subtrees_not_sampled`),
preserving unknown descendants explicitly.

Per node: `address`, `index`, `path` (container child-index path), `vtable`, `native_flags`, `kind`
(`text_field`/`container`/`display_object`), `name` (UTF-8 interned string), `text` (UTF-16LE paragraphs joined),
`visible`/`effective_visible`, `alpha`/`alpha_offset`/`effective_alpha`/`effective_alpha_offset`,
`render_candidate` (visible bits + non-zero alpha only; clipping/occlusion/position unmeasured),
`local_matrix_2d`/`stage_matrix_2d` (2x4 row-major `[a b 0 tx c d 0 ty]`, twips; 20 twips = 1 AS3 pixel; 3D
transforms are rejected), `text_bounds_*` (local/stage twips, AS3 global pixels, native mouse-event pixels, client
pixels when the client rectangle matches the viewport buffer), `child_count`, `children`, `children_complete`.
Top level adds `image_gate`, `state.connstate`, `state.dvars` (`ui_theme`, menu switches), `movie`/`movie_root`/
`native_root`, `viewport_mapping` (`stage_twips_to_event_pixels` 8-float matrix, buffer/viewport words, client size
check), completeness flags, `issues`, byte/char/node counters and `limits`. This is a sequential sample on the game
thread, not a stopped-process atomic snapshot.

`cx_uifind <text>` runs the same read-only traversal without writing a file and prints each matching node (name or
text, case-insensitive): path, kind, name/text, visibility, render candidate and whether AS3 pixel bounds resolved.

Theming verification uses the snapshot:

```powershell
python tools/scaleform_preview/theme_verify.py ui-tree.json --theme 6 --screen auto
```

It extracts the expected layout/strings from the patched AS3 (`as3_sync.extract_live_theme_state`, patches root from
`R1_PRIVATE_UI319` or `D:\r1-mod\private\ui319`) and checks the image gate, completeness, viewport/client size,
`ui_theme` dvar, rendered nav/footer/home texts, footer band, blade header bounds, blade row x bounds and
`rowH + rowGap` stride, label/subtitle pairing and switch pill x ranges. Exit code 0 = pass. It cannot see vector
fill colours (AS3 `graphics.beginFill`) or occlusion; check those with the previewer or a client screenshot.

## In-game console and server browser

The QA build compiled IW4's drop-down console out (CL_InitRenderer 0x467E20 still loads the `console`
material and `fonts/consoleFont`, but nothing draws them) and has no server browser. r1xo draws both
with Dear ImGui 1.92.7 (`deps\imgui`, MIT) in `src\client\component\overlay.cpp`.

| Key | Panel |
|---|---|
| `` ` `` / `~` | console; Shift+`` ` `` makes it taller, Esc closes. Tab completes commands and dvars (matches are listed under the console: name, type in its own colour, value, and what the dvar accepts: `0 / 1`, a range, an enum's options, text or `r g b a`; the default follows when the value differs); for a command, its argument forms and what it does, from this file's command tables (`tools/gen_command_usage.py` writes `command_usage.h`; run it after changing a command row), Up/Down walk the history (kept in `r1-mod_history.txt`), PageUp/PageDown scroll, `clear` or Ctrl+L empties it. The frame rate shows next to the version |
| F6 (or `cx_browser`) | server browser: Internet / Favourites / Recent tabs, Refresh (F5), sort by column, compatible only, hide empty/full, maximum ping, search; double-click, Enter or Join joins as `cx_match` does, with the map and mode the browser already read. A server with a password (`pswrd` 1) asks for it first (not echoed or logged). Servers a 3.19 client cannot join are greyed out with the reason: another client build (`gamename`), or composed weapons that start elsewhere than this client will number them on that map (`r1_wfirst` against the client's own `r1-mod_ncs319_<map>.tsv`; the join would end in error 181). Right-click a server to add it to the favourites; favourites and recent joins are kept in `r1-mod_servers.txt` next to the DLL and asked even when the master does not list them. Servers that do not answer are asked once more; a failed refresh keeps the last list |

Text and spacing scale up on screens taller than 1080 pixels.

The console shows r1xo output and the game message windows (chat, obituaries, server prints: the 7
callers of 0x45B070 are hooked; the QA build has no Com_Printf). Lines run through the same line
runner as the external console. A game message repeated back to back is shown once and then counted
("(repeated N more times)" when another line arrives); every 500 repeats `r1xo.log` gets the call site, message
window and a stack. That found the announcer flood of 2026-11-03: on mp_rust_long "我们上吧" (subtitle of
`UK_1mc_boost`) ~950 times a second. Window 3 is sound subtitles: QA prints an alias' subtitle each time the sound
starts (sub_444430, from the sound update `sub_70C660`), and it restarts an entity's loop sound every frame (cgame
frame 0x529114: `if (ent->loopSound /* +0x17C */) sub_5019B0`). The native server sent loop sounds as C1 sound
slots, which named the announcer line in QA's table; it now translates them (`r1xo-server\src\sv_snapshot.c`).

The browser asks the master in `[r1xo] net_master=` (default `R1_DEFAULT_MASTER` in `src/common/brand.h`,
`master.imaginary.network:20810`) for `getservers <gamename> 6 full empty`
(`CoDOL319` on 3.19, `CoDOLQA` on QA), then each listed server for `getinfo`, and shows host name, map,
mode, humans/slots (+bots) and ping. Public deployments of `backend/local_auth/master.py` can enable
`--allow-gamename`, `--require-compat`, `--require-reachable`, `--deny-file`, and an optional read-only
HTTP JSON API (`GET /api/v1/servers`, `GET /health`); see `backend/deploy/master/README.md`. The bundled
backend starts a local master only when `net_master` is a loopback address (for example `127.0.0.1:20810`);
otherwise `master.imaginary.network` is used and no local master runs. The native
server heartbeats to that master when started with `+set sv_master1 <host:port>` (`start-server.ps1`
uses `-Master`, `R1_MASTER`, or `r1xo.ini`'s `net_master=`, and re-resolves DNS hourly). Joining
uses the lobby's StartGame path: the backend first asks the server for its match key (`getmatchkey`, with
`net_join_password` from `r1xo.ini`) and puts it in the StartGame, so any reachable r1xo-server can be joined. A server on
this PC that does not answer gets the older local key file instead.

`r1xo.ini` keys: `input_console_key` and `input_browser_key` (Windows virtual-key codes, defaults 0xC0 and 0x75),
`net_master`.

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

`r1xo.dll` also recognises the 3.19.26.22 retail client (file version 1649370). There it starts the console,
the in-game console, the version line and the parts of r1xo listed below; the rest of this file is QA's:

- the console window and `r1-mod_in.txt` take lines; `dvar <name>`, `cmdlist [filter]`, `cx_dvar`, `r1mod`;
- any other line goes to the game's command buffer, so engine commands run and `<dvar> <value>` sets a dvar
  (the engine's own `Dvar_Command`);
- the in-game console (`` ` ``, Shift+`` ` `` taller, Tab completes, the same ImGui panel as on QA) with r1xo's
  output; `cx_version [0|1]` (the version line at the bottom left: the game's own text, fed into dvar `version`
  from `buildconfig.ini` and r1xo's build stamp) and `cx_shot <file.bmp>`. The server browser (F6, `cx_browser`) runs here too and joins through `cx_match`: `room.leave`, `room.create`
  (both are engine commands in 3.19 as in QA), then the backend's StartGame push from `startgame.trigger`. A server on
  this PC needs no `getmatchkey` (the backend writes `backend\state\securitykey.bin`, which the server reads through
  `codol_securityKeyPath`); a remote one needs an r1xo-server that answers it. 3.19's room pool is not mapped, so the
  QA free-slot wait is skipped. The
  game's own message windows (chat, obituaries) are not in it;
- the stats overlay and the F7 stats panel (`cx_stats`, `cx_statspanel`): level, prestige and unlock flags as on
  QA (the secure-field offsets are found at run time through the engine's own setter, 0x50F120), plus COD points
  and coins (`cx_stats cp N coins N`, the wallet table 0xC8E4078); `cx_unlock` (sub_5E3550, QA's sub_695A10);
- `cx_chatbox [0|1]`: in a match `chatmodepublic` / `chatmodeteam` (Enter, the team-chat key, or any key bound to
  them) open the engine's IW message line ("Say: " above the HUD; 0, default, `chat_box` in `r1xo.ini`) instead
  of the Scaleform chat box (1). 3.19 kept the whole message mode (keycatcher 0x20, field 0x7508B98, Enter handler
  0x5B57E0, the HUD's "Say: " line); only its entry was replaced by UI menu 12. The two command handlers (0x528300,
  0x528320) jump to r1xo, which opens the field as IW4 does (iw4mp 0x5A2140); outside a match the game's own
  handler runs. The typed line leaves through 0x5B57E0, so with `cx_chat 1` it is a `say` to the game server;
- `cx_chat [0|1]`: in a match the chat box sends `say` / `say_team` to the game server (1, default, `chat_to_server`)
  instead of the Demonware room the lobby backend relays from (0, the game's own: room flood limit and relay delay).
  One branch in the message mode's Enter handler 0x5B57E0: the jz at 0x5B58C0 after the room's "channel up" check
  becomes a jmp, so the game's own server path runs;
- the IW4x text colour codes and `cx_textcolors` (same codes as on QA, plus 3.19's own `^a`; the code checks are at
  0xBDE0F0 / 0xBDE820 (glyph loops), 0xBE9080 / 0xBE91D0 / 0xBE93B0 (width) and 0x7748B0 (stripper), ColorIndex 0x7741B0
  and the colour function 0xBDD850 are replaced);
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
- **Administrator rights are no longer needed** (live-verified 2026-11-17): the `version.dll` proxy loads
  `r1-iips.dll` before `r1xo.dll` (source `src/versionproxy/main.c`). Only Tencent's IIPS wanted admin, not
  the game: `IIPS\iips.dll` asks for SeCreateGlobalPrivilege (a UAC-filtered token never has it), makes shared
  memory and mutexes named `Global\IIPSShareState_MMF_...`, `Global\ReadBitMapInfos_...` and so on, and starts
  `IIPS\IIPSHostApp.exe`, whose manifest says requireAdministrator. Without help a non-elevated client stops with
  "IIPS init error". In a non-elevated process `r1-iips.dll` patches the imports of every module from `IIPS\` so
  `Global\` names become `Local\` (both processes run in the user's session, so they still meet), reports the
  privilege as granted, and starts IIPSHostApp with CreateProcessW under `__COMPAT_LAYER=RunAsInvoker` (no UAC
  prompt); `IIPS\version.dll` loads it into that process. An elevated run is left exactly as before. Log:
  `r1xo-iips.log` in `R1MOD_HOME` (or next to the DLL). Do not mix the two: an elevated IIPSHostApp left over from an admin run uses
  the `Global\` names, so close it before starting without admin.
- Auth is the HTTPS JSON `POST /auth/` on 8443 (TLS 1.0, old OpenSSL ciphers); the 3.19 folder's `cacert.pem` must
  trust the backend's certificate. The reply is QA's plaintext ticket.
- The lobby on 3075 opens with (200, 200, 210, 220) and accepts protocol 210 back; the QA service handlers answer
  everything it asks at login.
- After login the client probes **UDP 3074** for its address (a default built into it, not its lobby port); with no
  answer it logs "Address Fail" and about 20 s later ends with `@SF_UI_DW_LIVE_DISCONNECTED` ("lost connection to
  the lobby service"). The backend answers there with `--discovery-port 3074`.

Joining an r1xo-server goes the QA way: the player creates a room (开始游戏 Start Game -> 自定义 Custom -> 创建房间
Create Room), which creates the room's chat channel (lobby 11/13); a StartGame room push (`backend\startgame.trigger`
"ip port", or the room's own start) sends the client to the server, and the client opens a bdDTLS association with
the StartGame's security key. Differences from QA, and where they are handled:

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

The frontend's 3D backdrop is a real map, `mp_ui_viewer`. Its world is inside `ui_mp.ff` (3.19 has no viewer zone of
its own). The viewer (sub_616F60 -> sub_456510) loads `maps/mp/mp_ui_viewer.d3dbsp` as a local world, spawns its 60
`script_origin`s and puts the camera and characters on them by targetname, through `mp/cameraPosTable.csv` in
`code_post_gfx_mp` (team_lobby = `team_camera_urb` + `s1_place1..9`, weapon_loadout = `weapon_pos`/`weapon_camera`,
...). The engine also branches on the map name (`strstr(mapname, "ui_viewer")` in cgame set-up), so the name stays.

`menu_scene=<map>` in `r1xo.ini` (`src\client\component\menu_scene.c`, installed from DllMain):

- appends `<map>` to the ui_mp zone list (call 0x4FCE4F in sub_4FCD50, same alloc flags as `ui_mp`), so it loads
  right after `ui_mp` and is freed with it. `gfx_map` (21), `com_map` (16), `glass_map` (17) and `fx_map` (20) are
  singletons (pool = one static struct, alloc handler table 0xE5C280 returns it, init/free are nullsubs), so the
  later zone overwrites them and the viewer's lookup of `mp_ui_viewer` renders the other map. `col_map_mp` (15) and
  `map_ents` (19) have pools of 2: the viewer keeps its own clipmap and entities.
- rewrites the viewer's entity string when CM_LoadMap (sub_662D90) fetches its clipmap (calls 0x662E10 / 0x662E47;
  MapEnts at clipMap +0x98). The origins fall into ~10 stations a thousand or more units apart. Each one is moved
  rigidly so its camera stands on one spot of the new map, facing the way the spot faces: `menu_scene_spot=<classname>
  <index>` (default `mp_tdm_spawn 0`) or `menu_scene_pos=<x> <y> <z> <yaw>`. `cx_menuscene [classname]` lists the
  map's spawns and intermission points.

Not verified live yet. Open questions: the match transition (both zones free the shared world singletons), pool
limits with a whole map's models next to ui_mp, and how the ui_viewer vision/cfg look on another map.

### 3.19: the gametype zone in the frontend (`menu_lobby_gametype_zone`)

The same ui_mp zone list hook (0x4FCE4F) also appends `common_gametype_mp` with its `patch_` and `localized_` zones,
named the way the match loader's `sub_49E540` names them, and with ui_mp's alloc flags. This happens whether or not
`menu_scene` is set, and only when the zone is not already loaded (`sub_49F180`). `menu_lobby_gametype_zone=0` in
`r1xo.ini` turns it off.

Why: the client numbers weapons itself, in net-const order. 1135 come from `common_mp` and 88 more from
`common_gametype_mp`; a composed gun (`*a <id> ...`) takes the next index (`sub_42F3E0` -> `sub_42F1E0`, counter
0x827F738). A match started from a room preloads the gametype zone (`sub_49E600`), so composed guns start at 1224,
which is what codoMP_319 uses. A join from the server browser gets a StartGame pushed by the backend, and the client
preloads nothing: its gamestate held only the lobby's zones, the first composed gun got 1136, and the join ended with
`181 <name> <client index> <server slot>` (`sub_59B560`). With the zone loaded in the frontend, both paths count the
same.

No zone is loaded twice: the frontend start (`sub_4FE740`) frees flags 0x1E and the match loader frees flags 6
before loading, and `sub_49E540` skips a zone that is still loaded. The start-up log line `common_gametype_mp loaded
with the frontend (N loads so far)` reports it.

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
- Invites: while a `cx_match`/`connect` target exists, the activity carries
  `party{id,size:[1,18]}` and `secrets.join = "r1xo:<host>:<port>"`; the party id is a short stable
  hash of the target so it never matches the join secret (Discord rejects that with code 5005).
  A friend's Join/Risk It sends
  `ACTIVITY_JOIN` back on the same pipe; the secret is validated as exactly `r1xo:<host>:<port>`
  and passed to `match_join()` (the normal join/preload path). `ACTIVITY_JOIN_REQUEST` is accepted
  with `SEND_ACTIVITY_JOIN_INVITE`. Discord does not launch the game; it must already be running.
  No SDK is linked, and the secret never bypasses join validation or carries a password.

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
- The Friends panel itself is gated on the client's TCLS login flag; `src/client/component/
  steam_bridge.c` keeps that one flag on (`dword_331C5C0`) without creating a TCLS session. The
  backend friends store then lists local friends plus the Steam adapter's cached friend snapshot,
  and a party invite to a Steam friend becomes `InviteUserToLobby`. No Tencent service is called.
  The frontend's second Friends tab is patched from Tencent QQ to **Steam Friends**
  (`ui_319/scaleform/default/codo.gfx.bps`): Game Friends shows local Demonware friends and the
  Steam Friends tab shows SteamID64 rows (`17-digit id starting 7656119`), while
  `DataID.FRIENDS` keeps the full merged list so party invites still see both. No QQ/TCLS
  service is called by the second tab.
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

English UI text is longer than the Chinese originals and can overflow fixed Scaleform fields (HUD prompts,
weapon stat labels, spectator text, pickups). Fix the localization value first (shorten/abbreviate); change
the Scaleform field only when a terse string still does not fit; never ellipsis-truncate. Action prompts stay
verb-first (`Press`, `Hold`, `Grab`, `Kill`, `Loot`, ...) and keep the `Hold/Press <key> to <verb>` form:
drop articles/filler and trailing punctuation (`Hold ^2[{+activate}]^7 to pick up the ^3Portable Radar^7.` becomes
`Hold ^2[{+activate}]^7 to pick up ^3Portable Radar^7`); never replace ` to ` with a colon.
Keep `^0..^9`/`^^` color codes and every `&&1..&&9`, `##1..`, `[{+...}]` token; placeholder masks must match
the reference table. Localization data and budgets stay local/untracked (only these generic tools are in git).

`tools/check_localization.py` keeps its usual checks and adds optional per-key UI budgets:

```sh
python tools/check_localization.py <loc.txt> --min-entries 0 --budgets ui_budgets.json
```

The budgets file is `{"keys": {"KEY": {"max_chars": N, "max_line": M, "note": "..."}}}` (or a list of
`{"key": ...}` entries). `max_chars` limits visible characters: `^n` color codes, tabs and CRs are ignored,
`^^` counts as one caret, newlines are not counted, and each `&&1..&&9` placeholder counts as
`--budget-placeholder-width` characters (default 4). `max_line` limits the longest line after splitting on
`\n`. A budget key missing from the localization file is an error.

`tools/loc_audit.py` is the static companion to the in-game AVM2 overflow audit. It scans GSC `&"KEY"` and
AS3 `"@KEY"` / `Dict*.CONST` references (resolving class descendants/ancestors for inherited Scaleform
symbols), classifies keys `P0` (action prompts, weapon stats), `P1` (spectator/HUD/GSC) and `P2` (menus),
reports missing keys and visible metrics, and estimates rendered width where a `this.field.text = ...`
assignment maps exactly to a text field in `codo.gfx`/`codoingame.gfx` using the per-glyph advances/emUnits
already parsed by `scaleform_preview/gfx_parser._parse_font` and the field bounds/font size from the symbol
tree (`_collect_fields` follows placement names and scale). Outputs are local:

```sh
python tools/loc_audit.py --loc <r1xo-english.txt> --scripts <overlay319> --ui319 <private/ui319> \
  --gfx <dir with codo.gfx/codoingame.gfx> \
  --out-json ui_text_audit.json --out-tsv ui_text_audit.tsv --p0-out p0_seed.tsv
```

Width estimates are approximations for ranking (fields without a numeric font id fall back to 0.56 em per
character); the live AVM2 `textWidth`/`width` audit is authoritative. Workflow: `loc_audit.py` -> local P0
seed -> rewrite English in a local override table (`text_files=`, last wins in `localize.c`) -> port final
values into the localization generator source -> derive `ui_budgets_*.json` from the proposed values ->
`check_localization.py --budgets` -> Scaleform layout patches only where needed.

The live AVM2 audit is a dev-only AS3 patch in the private ui319 tree (`codo.base.BaseMain` in both movies):
while `ui_scaleform_log` is non-zero it walks visible display objects every 0.7 s and reports every non-empty
`TextField` whose `textWidth`/`textHeight` exceeds `width`/`height` by more than 0.5 px as
`R1_UI_OVERFLOW path=... side=W|H|WH textW=.. w=.. textH=.. h=.. fs=.. auto=.. wrap=.. text="..."`. The full
report (`R1_UI_TEXT_AUDIT nodes=N overflows=K`) is kept in a transparent TextField named `r1UiAuditDump`
(alpha 0, excluded from the walk) so a full `cx_uitree` capture reads it, and each line is also sent through
`PrintLog`. Enable with `ui_scaleform_log=1` in `r1xo.ini` or `set ui_scaleform_log 1`; it costs nothing while
the dvar is 0. Caps: 30000 nodes, depth 64, 200 lines, 12000 chars.

### 3.19: Voice chat (`voice_enabled=1`, experimental / untested)

`src\client\component\voice.c` adds an optional, **untested / experimental** client-side voice chat bridge for 3.19
(off by default). Retail 3.19 has no native IW voice code (GVoice only), so r1xo captures and plays back 16 kHz mono
audio through Win32 `waveIn`/`waveOut` on a dedicated worker thread, encodes self-contained 20 ms IMA-ADPCM frames
(164 bytes; 174-byte single-frame OOB `"v"` datagram), sends through the active match transport (both Demonware DTLS
and `cx_net direct`), and intercepts incoming OOB `"v"` packets in `direct_connect.c`.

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
