# Changelog

Versions are SemVer 2.0.0: `MAJOR.MINOR.PATCH`, tagged `vX.Y.Z` in both repositories. MAJOR rises when saved
data/config or the mod API breaks, MINOR for a feature, PATCH for a fix. Beta releases keep the normal tag and
carry "(beta N)" in the release title and notes; they are not GitHub pre-releases. Builds between releases carry
the channel and premake's build counter (`0.1.0-dev.39`, `0.1.0-ptb.39`) and the git commit as build metadata;
`src/common/version.h` holds the base version. The dated `YYYY.MM.DD` sections below are history from the
previous scheme.

## 0.10.3 - 2027-01-01

- Fixed (in-game exit): choosing Exit Game as the listen host no longer leaves a `Leaving...` message on screen, and
  pressing OK on the quit warning now closes that popup the same way Cancel does (`LeaveInGameController`,
  `FsgQuitGameWarningPopupViewContent` in `codoingame.gfx`, shipped as `codoingame.gfx.bps`).
- Fixed (player names): empty `clientInfo[slot].name` entries are repaired from `CS[2452+slot]` on the main thread and
  the scoreboard cache is refreshed right after (`sync_clientinfo_names_319`, `src/client/component/r1xo_qol.c`).
- Added (ultrawide / demo recording): `r1xo_res <width> <height> [aspect]` and `r1xo_aspect <ratio|W:H|auto>`; the
  aspect override is kept in `r1xo.ini` (`custom_aspect`). (`src/client/component/r1xo_qol.c`)
- Known (not fixed): throwing-knife kills in round-ending killcams. The in-game result of these changes had not been
  checked on a live match when this version was cut.

- Added (CLI): `r1xo.exe --version` prints version, build channel, and `r1_compat` and exits `0`;
  `r1xo.exe --connect <ip[:port]>` validates the target and hands `R1XO_CONNECT` to `r1xo.dll` to auto-join once the
  client reaches the lobby (`src/launcher/main.c`, `src/client/component/direct_connect.c`).
- Added (AMD FSR 1.0 Upscaling & Sharpening): Added native Direct3D 9 Shader Model 3.0 AMD FidelityFX Super
  Resolution 1.0 (EASU spatial upscaling + RCAS contrast-adaptive sharpening) for 3.19.26.22. Runs on the 3D scene
  resolve pass before 2D HUD, Scaleform UI, and overlay composition across fullscreen, borderless, windowed, and
  ultrawide resolutions, with presets (`r1xo_fsr_mode` `0..5`: Off, Ultra Quality 77%, Quality 67%, Balanced 59%,
  Performance 50%, Native RCAS 100%), `r1xo_fsr_rcas` (`0|1`), `r1xo_fsr_sharpness` (`0.0..2.0` stops, default `0.2`),
  `r1xo_fsr` console command, `r1xo.ini` persistence, and a dedicated **FSR 1** tab in DevGui (`F8`). Built and
  verified via automated shader/math/binary-contract tests; pending in-game visual sign-off
  (`src/client/component/r1xo_fsr1.cpp`, `src/client/shaders/r1xo_fsr1_*.hlsl`, `src/client/component/overlay.cpp`).
- Experimental client-side voice chat for 3.19 (**opt-in, off by default**): opt in with `voice_enabled=1` in
  `r1xo.ini`, `cx_voice on`, or `r1_voice 1`. Uses Win32 `waveIn`/`waveOut` on a dedicated worker thread with
  self-contained 16 kHz mono 20 ms IMA-ADPCM frames (164 bytes; 174-byte single-frame OOB `"v"` packet) over the
  active Demonware DTLS or `cx_net direct` transport, with push-to-talk (`z` / `+talk`), VAD mode, volume/gain/mute
  controls, per-player mute, HUD talking indicator, and `cx_voice loopback 1` local testing. Paired with server
  `sv_r1xo_voice 1` + `sv_voice 1`. (`src/client/component/voice.{c,h}`, `src/client/component/direct_connect.c`,
  `src/client/component/render.c`, `docs/CLIENT.md`)
- Added (tools): `tools/loc_audit.py` static UI text audit (GSC `&"KEY"` and AS3 `@KEY`/`Dict.*` usage,
  P0/P1/P2 surface classes, Scaleform field width estimates from `gfx_parser` font advances, local JSON/TSV and
  P0 seed outputs) and `tools/check_localization.py --budgets` per-key visible-length budgets (color codes
  ignored, `&&n` counted at `--budget-placeholder-width`, `max_chars`/`max_line`). The "UI text audit and
  length budgets" section of `docs/CLIENT.md` documents the workflow and the verb-first action-prompt
  convention. 9 new unit tests
  (`tools.test_localization_tools`). Game text and budgets stay local/untracked. The private ui319
  `BaseMain` patch (both movies) runs the live AVM2 `textWidth`/`height` overflow audit when
  `ui_scaleform_log` is non-zero (dump node `r1UiAuditDump` + `PrintLog` `R1_UI_OVERFLOW` lines).
- Added (3.19 UI inspection): `cx_uitree [visible] [file]` writes a read-only JSON snapshot of the live Scaleform
  frontend display tree (named nodes, TextField text, native visibility/alpha, 2D geometry in twips, text bounds in
  AS3/event/client pixels, viewport mapping and `ui_theme` state) after an exact-image gate (PE header plus 17
  code/data probes), bounded reads and descriptor reread checks. `cx_uifind <text>` searches the live tree from the
  console. `tools/scaleform_preview/theme_verify.py` checks a capture against the patched AS3 theme state (theme
  dvar, rendered labels, footer band, blade row stride/bounds, pill ranges). Built and unit-tested; live capture
  verification pending. (`src/client/component/ui_inspect.c`, `src/client/component/components.h`,
  `src/client/main.c`, `tools/scaleform_preview/theme_verify.py`, `tools/scaleform_preview/test_preview.py`,
  `docs/CLIENT.md`)

## 0.10.2 - 2026-12-31

- Fixed (CI Release Packaging): Normalized single-wrapper `r1xo-listen-*.zip` extraction in `.github/workflows/build.yml`
  so `r1xo-client/listen/bin/r1-listen.dll` and `manifest.json` stage cleanly into the release package.

## 0.10.1 - 2026-12-31

- Changed (Built-in Listen Server & MOTD): Bundled `r1xo-server` `v0.10.1` in-process listen server (including the
  automatic `mp_dwarf_sh` bounce pad fix alongside 3.19 UFO/noclip parity and human-first round start) and updated the
  in-game Notifications default release string to `0.10.1` (`backend/local_auth/motd.py`).

## 0.10.0 - 2026-12-31

- Fixed (Custom Match & Listen Server RCON / Human-First Round Start): Cleared stale `devmap`/`host` RCON overrides
  when starting a custom match (`map`), added an active-slot fallback in `own_slot_from_status()` so `cx_god`,
  `cx_ufo`, and `cx_noclip` work reliably on custom/listen servers (`src/client/component/rcon.c`), and enabled
  `scr_r1xo_wait_for_human 1` for both in-process listen and direct custom-server launches
  (`backend/local_auth/custom_server.py`).
- Added (3.19 QoL & Precise FPS Limiter): Added hybrid QPC + exact-ms FPS limiter (`com_maxfps 0..1000`, CoD4
  physics cadence at `125/250/333/500/1000`), ultrawide aspect ratio fix, unfocused audio mute/attenuation, IW4x
  unified world+viewmodel FOV & ADS scaling, listen-host Leave Game -> `endgame` + main-thread `cppCloseAll`
  dismissal of the `"Leaving..."` modal, and Tencent bloat removal (`r1xo_fps_pacing.c`, `r1xo_qol.c`,
  `menu_features.c`).
- Added (Expanded 3.19 UI Playlists & Built-In Listen Server): Bundled `listen/` (`r1-listen.dll` + scripts/config +
  `manifest.json`) directly in `r1xo-client`, expanded 3.19 UI playlists (PVP, PVE Normal/Hero/Unlimited/Plus,
  Brave Game/DMZ, Zombie Hunter, Training/Firing Range) with retail `PlayListType` flags, synthesized missing
  localization entries from `r1xo-english.txt`, auto-wired the local economy API for revive tokens, and hardened
  RW->RX code caves + PE version info.
- Fixed (In-process Listen Server Diagnostics): Forward `Com_PrintError` (`"Error:"`) and `"CoDOL map "` lines from
  `r1xo-listen.dll` in `on_listen_log()` (`src/client/component/listen.c`) so archive mount failure reasons always
  surface in `r1xo.log` (paired with `r1xo-server` `fix/listen-map-archive-va`).
- Added (In-process Listen Server): Added `src/client/component/listen.{h,c}` + `src/common/r1xo_listen_api.h` to load
  `r1xo-listen.dll` inside the 3.19 client (`listen=1` / `R1_LISTEN`, fail-soft when absent), pre-warm startup archives
  and cached v461 tables in the background during menu login, expose `cx_listen` and `killserver`, route `devmap` /
  non-public `host` / `cx_stopserver` (`rcon.c`) and zero-syscall `LISTEN_HANDLE` SPSC loopback packets
  (`direct_connect.c`) in-process, and serve a token-authenticated loopback TCP control channel
  (`state/listen_server.json`) so `CustomGameServers` (`backend/local_auth/custom_server.py`) runs custom games
  in-process with zero `codoMP_319.exe` subprocess spawns while preserving automatic fallback to external worker mode.
- Fixed: a Team Deathmatch room's kill limit reaches the match server. Needs an r1xo-server that counts one point per
  kill in `war`. (`backend/local_auth/matchmaking319.py`)

## 0.9.3 - 2026-12-23

- Fixed (Custom Games on Proton & SteamOS/Linux): Replaced the `powershell.exe` / `start-server.ps1` dependency under
  Wine/Proton (where Wine's `powershell.exe` is a no-op stub) with direct pure-Python server preparation and
  `codoMP_319(.exe)` execution, fixed `start-server.sh` command generation to pass named flags (`-Mode private`,
  `-Port`, `-Map`, `-Gametype`, `-Rcon`, `-BindIp`, `-NoMaster`, `-Cheats`) instead of legacy positional arguments,
  fixed `_PosixProcessGroup.active_processes()` to reap finished process-group leaders so early exits fail fast instead
  of stalling until timeout, added managed Kron4ek/Soda/GE-Proton/system-Wine runner + prefix auto-discovery with
  `CUPS_SERVER=/nonexistent.sock` and `CODOL_HEADLESS=1` on POSIX hosts, extended Wine/Proton cold-start headroom to
  120 s, and captured `launcher.log` output on failure. Verified with 399 Windows Python unit tests, 37 Linux unit
  tests, and live Arch WSL2 end-to-end `mp_killhouse_sh` (`war`) boots under both native Linux + Kron4ek
  `wine-proton-11.0-3` and Windows `python.exe` inside Wine/Proton. (`backend/local_auth/custom_server.py`,
  `backend/tests/test_custom_server.py`)

## 0.9.2 - 2026-12-23

- Fixed (Wine/Proton IIPS): Pass `R1MOD_IIPS_LOCAL=1` from `r1-iips.dll` when spawning `IIPSHostApp.exe` so the child
  always matches its parent's `Local\` shared-memory namespace even under Wine/Proton (which honors
  `IIPSHostApp.exe`'s `requireAdministrator` manifest despite `__COMPAT_LAYER=RunAsInvoker`), preventing
  `WIN_IIPS_INIT_FAILED`. Built Release Win32 (0 warnings) and verified live in Arch WSL2 with Kron4ek
  `wine-proton-11.0-3`. (`src/iips/main.c`)
- Fixed (Backend lifecycle): Added `SIGTERM`/`SIGINT` cleanup handlers, `daemon_threads = True` on the auth HTTPS
  server, `allow_reuse_address = True` on the loopback control channel, `health` and `shutdown` control ops for clean
  launcher readiness/teardown checks, cached `repo_version()` git probes in MOTD generation, and POSIX process-group +
  `start-server.sh` support in `custom_server.py`. Unit-tested on Windows (Python 3.14) and verified live for `SIGTERM`
  and control `health`/`shutdown` cleanup in Arch WSL2. (`backend/local_auth/server.py`, `backend/local_auth/control.py`,
  `backend/local_auth/motd.py`, `backend/local_auth/custom_server.py`)

## 0.9.1 - 2026-12-22

- Fixed (MOTD): Prefer the highest installed SemVer over stale `installed.json` metadata when resolving the
  displayed release version, aligned MOTD defaults to `0.9.1`, fixed Chromium 49 chamfer borders and changelog
  formatting, and kept master server fallback working cleanly. (`backend/local_auth/motd.py`,
  `backend/local_auth/motd_page.html`, `backend/tests/test_motd.py`)

## 0.9.0 - 2026-12-21

- Fixed (Weapons): Restored IW4 hip quick-swap xanims, instant YY cancel, room toggle sync, and the 0.5 s idle
  blend (`weapAnim 1`) on double-tap cancel. (`dce2a98`, `82bec3b`, `cc8f536`, `c2f1420`)
- Added (UI): All playlists, game modes and maps are unlocked at menu start-up (`ui_unlock_allplaylists=1`),
  independent of `ui_hide_unsupported`; the unlock dvar is awaited before the lobby-build command is issued.
  Modes the backend has no server for stay visible but remain refused cleanly by `UNSUPPORTED_MODES` on room
  search, join and `mmstart`, without sending the client to an invalid server. (`src/client/component/menu_features.c`)

- Added (Custom Games): Choose Survival, Zombie Siege, and Zombie Arena in Create Room on eligible maps.
  Room updates preserve the selected Survival mission zone and Zombie Arena map. Scaleform build and backend
  tests passed; in-game menu verification pending. (`ui_319/scaleform/default/codo.gfx.bps`,
  `backend/local_auth/matchmaking319.py`)

 - Fixed (DMZ): The voice indicator waits for the gear-score HUD widget before positioning itself on join.
 - Fixed (DMZ): `devmap mp_battlecity dmz` no longer stops at the room search with `room_mode_unsupported` /
   `no server runs gametype dmz`; `dmz` is accepted as a known mode and routed to the DMZ asset category.

- Changed (Scaleform UI): The 3.19 Friends panel's second tab is now **Steam Friends** instead of
  Tencent QQ. `FriendView` splits the Demonware friends list by SteamID64 range into local and
  Steam vectors and reuses the existing `MemberListPanel`; `SelectorPanel` labels the tab and its
  single sub-channel "Steam Friends". The full merged list stays in `DataID.FRIENDS` for party
  invites and `FriendItemForParty`. Built with `build_ui.py codo` (0 non-DoABC diffs; 20 DoABC
  changed, including `FriendView` and `SelectorPanel`); BPS delta regenerated (79,193 -> 83,604
  bytes); deployed to the game and staged client with matching SHA-256
  `80963c0aff5eb160…`. In-game visual check pending. (`ui_319/scaleform/default/codo.gfx.bps`,
  `docs/CLIENT.md`, `docs/STEAM.md`)

- Fixed (Discord): Match/join status updates no longer fail with Discord error code 5005 (`secrets cannot match the
  party id`). The activity now uses a stable short party id derived from the current target instead of reusing the
  join secret; details/state/large_text are capped to Discord's 128-character field limit without splitting UTF-8.
  Also shows localized game-mode and map titles from the loaded `LocalizeEntry` slots and `mp/coMapList.csv` (with
  aliases for `mp_fav_tropical`, `mp_storm_spring` and `mp_clash_killhouse_sh`, plus title-cased fallback), caching
  the map-key lookup per map name. Built, not yet observed in a live Discord client.
  (`src/client/component/discord.c`)

- Changed (Steam): The Steam adapter now defaults to app id `42750` (Call of Duty: Modern Warfare 3 Dedicated
  Server, free in every Steam library) in the client/launcher defaults and backend; an empty `steam_app_id=` also
  resolves to `42750`, and `steam=0` remains the off switch. A pre-existing `steam_appid.txt` is restored on shutdown
  instead of being deleted, the backend can find `steam_api64.dll` in the staged client folder, and a remote
  `JoinLobby` failure is refused immediately. Built and unit-tested; live two-account Steam verification still
  pending. (`src/launcher/main.c`, `backend/local_auth/steam/client.py`, `backend/local_auth/server.py`,
  `docs/STEAM.md`)

- Changed (Logging): Backend console events now classify `rejected` / `denied` / `invalid` events as `WARN`, quote
  field values that contain spaces, and keep the console writer to one write per styled line; the overlay console
  caps an unterminated partial line instead of letting it grow. Built, not yet run in a match.
  (`backend/local_auth/server.py`, `src/client/component/console.c`, `src/client/component/overlay.cpp`)
- Changed (Logging): The structured line parser/formatter/severity rules moved into a portable
  `component/log_format` module shared by `console.c` and `overlay.cpp`; the overlay now keeps the separator space
  before untagged (`CMD`/raw) bodies. Covered by a standalone C test and `tools/logging_rig.py`, which feeds
  client, server and backend samples through the launcher drawer parser.
  (`src/client/component/log_format.c`, `src/client/component/log_format.h`, `tests/test_log_format.c`)

## 0.8.0 - 2026-12-17

- Fixed (Weapons & stability): Resolved composed alt-fire weapon slot collisions, reload/remap clobbering, and
  zone-reload mismatches on transforming and underbarrel weapons (such as Freedom, Destroyer, and attached grenade
  launchers/shotguns) by preserving the composed null guard flags and clearing the weapon cache on remap; guarded null
  glass piece arrays to prevent crashes on zero-glass maps such as `mp_killhouse_sh`.
  (`src/client/component/checksum.c`)
- Added (Private matches & RCON): Added warm private-match server worker support (reloading maps over RCON instead of
  restarting the server process), expanded private-match bot options up to 18 slots, and added an owned custom-game
  RCON proxy (`cx_endgame`, `cx_god`, `cx_noclip`, `cx_ufo`, `cx_devmap`, `cx_rcon`, `cx_mod`) over the local control
  channel. (`backend/local_auth/custom_server.py`, `backend/local_auth/control.py`, `src/client/component/backend_ctl.c`,
  `src/client/component/rcon.c`)
- Changed (Welcome / MOTD & notices): Redesigned the in-game welcome/MOTD page for Chromium 49 with safe layout
  wrapping, quick-help defaults, live What's New notes loaded from `CHANGELOG.md`, Quake color stripping, and opt-in
  cached remote MOTD/broadcast notices (`R1MOD_NOTICE_URL` / `R1XO_NOTICE_URL`). (`backend/local_auth/motd.py`,
  `backend/local_auth/motd_page.html`)
- Fixed (Profiles): Automatically merges legacy `build/profiles319.sqlite3` accounts into `ProfileStore` on startup so
  older local progression carries over cleanly. (`backend/local_auth/profiles.py`)
- Changed (Localization & packaging): Renamed the standard shipped English localization file to `r1xo-english.txt`
  (`BRAND_ENGLISH_FILE`, read first by `localize.c` with fallback to legacy `r1_english_319.txt` / `r1_english.txt`
  for older setups and mods). `custom_localization.txt` remains unshipped and reserved for user-supplied overrides or
  third-party language packs layered on top of `r1xo-english.txt`. Trimmed client release zips and updated `NOTICE.md`
  with a pre-release disclaimer.
  (`src/common/brand.h`, `src/client/component/localize.c`, `.github/workflows/build.yml`, `NOTICE.md`)

## 0.7.4 - 2026-12-13

- Fixed (Localization & Scaleform packaging): Bundled the full 3.19 English localization (`client/r1_english_319.txt`,
  22,900 entries covering 20,848/20,848 retail 3.19 `LocalizeEntry` strings with zero `&&1..&&9` placeholder skips)
  back into every `r1xo-client-<version>.zip` release after `v0.6.1`–`v0.7.2` omitted it, gated CI builds with
  `tools/check_localization.py`, and moved `ui_319/` Scaleform BPS1 patches under `client/ui_319/` to match
  `R1MOD_HOME`. (`.github/workflows/build.yml`, `tools/check_localization.py`)
- Packaging & CI: Tagged `v*` releases now assert `src/common/version.h` matches the tag and publish directly to
  GitHub Releases from `CHANGELOG.md`, aligned with `r1xo-launcher` `0.7.4` and `r1xo-server` `0.7.4`.

## 0.7.2 - 2026-12-10

- Packaging: CI now builds and publishes `r1xo-client-<version>.zip` directly (with bundled portable Python 3.14 +
  `cryptography`, `client/*.dll`, `backend/local_auth`, `ui_319` BPS1 patches, `mods/r1dbg`, and `CHANGELOG.md`)
  instead of a separate `r1xo.zip`, matching `r1xo-launcher` out-of-the-box. (`.github/workflows/build.yml`)
- Version alignment release matching `r1xo-server` `0.7.2`.

## 0.7.1 - 2026-12-10

- Version alignment release matching `r1xo-server` `0.7.1` (3.19 CaC attachments, underbarrels, Marathon unlimited
  sprint, Nova Gas / Flashbang / Sentry / Killhouse minimap fixes). Includes all `0.7.0` changes below (BPS1
  in-memory Scaleform UI patches, dynamic MOTD version/notes, unified structured client logs).

## 0.7.0 - 2026-12-09

- Shipped 3.19 Scaleform UI patches out-of-the-box via runtime-applied BPS1 binary deltas: `scaleform.c` now checks
  `<mod>\ui\<path>.bps` and `<home>\ui_319\<path>.bps` when no loose `.gfx` override exists, patches the player's own
  fastfile `Scaleform::MemoryFile` in memory with CRC-32 verification (failing soft to untouched retail on mismatch),
  and packages `ui_319/scaleform/default/{codo,codoingame}.gfx.bps` (79 KB / 2.2 KB, zero retail `.gfx` binaries in git)
  via `tools/data/make_gfx_bps.py` and `.github/workflows/build.yml`. (`src/client/component/scaleform.c`,
  `tools/data/make_gfx_bps.py`, `ui_319/scaleform/default/*.bps`, `.github/workflows/build.yml`)

- Dynamic MOTD version and release notes: `backend/local_auth` now reads the installed version metadata and
  `CHANGELOG.md` instead of hard-coded release copy. (`backend/local_auth/`)

- Unified satellite client logs (`r1xo-version.log`, `r1xo-iips.log`, and `backend.log`) on the structured
  `[HH:MM:SS.mmm] [LEVEL] [tag] message` format: `r1-version.dll` and `r1-iips.dll` now honor `R1MOD_LOG_DIR`, rotate
  per launch, and gate per-DLL/rename chatter behind `R1MOD_LOG_VERBOSE=1`; `backend/local_auth/server.py` keeps full
  JSONL in `local-auth.jsonl` while formatting concise, redacted lifecycle lines to stdout (`backend.log` and the
  launcher Activity Log drawer). (`src/versionproxy/main.c`, `src/iips/main.c`, `backend/local_auth/server.py`)

## 0.6.2 - 2026-12-09

- Improved FastDL, usermap syncing, and asset diagnostics: usermaps now sync against `manifest.json` SHA-256 hashes
  instead of skipping whenever `<map>.ff` exists and trigger `FS_Restart` (`cx_usermaps rescan_fs`) so newly downloaded
  `images/*.iwi` enter search paths; `cx_clientmod` waits deterministically for `FS_Restart` and `mod.ff` load instead
  of a fixed sleep; missing mid-session `r1_clientMod` routes through FastDL when `r1_allowDownload` is enabled;
  upgraded the ImGui FastDL transfer window with overall + per-file progress bars, live speed, ETA, persistent error +
  Retry/Close controls, and working cursor visibility; added read-only `cx_zone pools [all]` for 3.19 asset pool
  headroom inspection. (`src/client/component/fastdl.{h,c}`, `src/client/component/fsmod.c`,
  `src/client/component/overlay.cpp`, `src/client/component/zone.c`, `src/client/game/engine_map_319.h`)

- Moved the cross-platform Rust WebView launcher (`launcher/` and `.github/workflows/launcher-linux.yml`) into its own
  public repository at `https://github.com/team-antimony/r1xo-launcher` (preserving full git history) and updated
  `README.md`, `docs/CLIENT.md`, and `docs/ARCHITECTURE.md` to reference the new repository.

- Launcher release discovery now queries the latest tagged GitHub Releases on `team-antimony/r1xo-client` (launcher and
  client) and `team-antimony/r1xo-server` (server) with inline SHA-256 / `SHA256SUMS.txt` verification, falling back to
  the Cloudflare R2 manifest if GitHub is unreachable or rate-limited (explicit `--manifest-url` / `R1XO_MANIFEST_URL`
  overrides still target that manifest directly). (`launcher/src/releases.rs`)

- Bug-report-ready client logger with rich-text console and overlay output: `r1xo.log` now rotates to `r1xo.log.old` on
  every launch, writes a structured session environment header (version, compat, OS/Wine, hardware, build, config),
  normalizes lines to `[HH:MM:SS.mmm] [LEVEL] [tag] message`, gates noisy startup diagnostics behind `cx_logverbose` /
  `debug_log_verbose=1`, and renders 24-bit ANSI/VT colors in the Windows console and matching `brand_palette.h` colors
  in the in-game ImGui overlay while keeping `r1xo.log` clean plain text. Supports `R1MOD_LOG_DIR` so launcher runs
  write `r1xo.log` directly into `<staging>/logs/`. (`src/client/component/console.c`,
  `src/client/component/overlay.cpp`, `src/client/component/matsort.c`, `src/client/component/tersafe_bypass.c`,
  `src/client/component/crashdump.c`, `src/client/component/name.c`, `src/common/r1cfg.c`, `docs/CLIENT.md`)

- Launcher UI polish, path/INI sanitization, process controls, and support-log bundling: added canonical `r1xo` brand
  palette assets (`branding/r1xo/palette.json`, `palette.css`, `BRAND.md`, `src/common/brand_palette.h`), atomic
  config/prefs writes, filename/path/INI sanitization, live client/server stop controls, persistent window sizing,
  rich-text Activity Log drawer, `R1MOD_LOG_DIR` forwarding, and `r1xo.log`/crash-summary bundling in support log
  exports. (`branding/r1xo/`, `src/common/brand_palette.h`, `launcher/src/`, `launcher/assets/ui/`,
  `launcher/themes/default.toml`)

- Simplified private/custom server launching: `devmap`/`host` (`rcon.c`) now auto-detects `.ps1` in
  `net_private_server=`, searches both `<parent>\start-server.ps1` and `<parent>\server\start-server.ps1`, and
  `r1xo` launcher and `custom_server.py` target `start-server.ps1` directly without `START-PRIVATE.cmd` or legacy QA
  3.3.3.3 `tools\dev\private_match.cmd` fallbacks. Retired the legacy QA 3.3.3.3 dev scripts in `tools/dev/`.
  (`src/client/component/rcon.c`, `launcher/src/launch.rs`, `backend/local_auth/custom_server.py`)

## 0.6.1 - 2026-12-09

- Client log filenames renamed to match the `r1xo` brand: `r1xo.log` (and rotated `r1xo.log.old`),
  `r1xo-iips.log`, and `r1xo-version.log` (replacing `r1-mod.log`, `r1-iips.log`, and `r1-version.log`;
  `R1MOD_*` environment variables, `r1-mod_*` data files, and `r1-mod.ini` migration are unchanged).
  (`src/common/brand.h`, `src/client/component/console.c`, `src/iips/main.c`, `src/versionproxy/main.c`,
  `docs/CLIENT.md`)

## 0.6.0 - 2026-12-09

- Retail 3.19 custom-game options (`sv_post_options`): private matches now decode the full 64-byte retail options
  blob (round/win limits, round switch, lives, respawn and wave delays, bomb/plant/defuse timers, max health, regen
  time/rate, friendly fire, spectate, killcam, hardcore, force UAV, headshots-only, and retail AI Toggle
  `BOTS_ADD_ALL`) and apply R1 room options before any trailing `fast_restart`. Explicit bot count is capped at 17
  to reserve a slot for the host. (`backend/local_auth/matchmaking319.py`, `backend/local_auth/lobby.py`,
  `backend/local_auth/control.py`, `src/client/component/scaleform.c`)

- Master server access and publish controls: hosts can configure separate IP/CIDR include and exclude lists for
  master server access and server listing publication, with live reload and example policy files under
  `backend/deploy/master/`. (`backend/local_auth/master.py`, `backend/deploy/master/`)

- Native launcher improvements: adds port-conflict detection, automatic `game_dir` scanning, support log export,
  silenced TLS warning, `backend/pki/ca.pem` detection fix, Linux x86_64/aarch64 builds, and 7-char release tag
  commit shorthand versioning. (`launcher/`, `.github/workflows/launcher-linux.yml`)

## 0.1.0 - 2026-12-05

- Optional Steam adapter (`steam=auto` in `r1xo.ini`): when a 64-bit Steamworks SDK and an app id
  are configured, the backend reads SteamID64/persona (mapped read-only to the local profile id),
  publishes the `r1xo` build, an out-of-protocol `r1xo_channel` (`release`/`beta`/`dev`) and a
  `connect` join line as change-only rich presence, keeps one friends-only lobby, and routes a
  validated `GameLobbyJoinRequested` through the existing
  control/join path. With `steam_tcls=1` (default) `steam_bridge.c` keeps the client's TCLS login
  gate on so the Friends panel is drawn without a Tencent session; the backend merges Steam
  friends into the friend list and turns an invite to a Steam friend into `InviteUserToLobby`.
  No Valve binary ships, `r1xo.dll` and the game never load Steam, and no SDK, app-id file,
  profile or credential is committed; without Steam the behaviour is unchanged apart from one
  `steam:` log line. (`backend/local_auth/steam/`, `src/client/component/steam_bridge.c`,
  `src/launcher/main.c`, `docs/STEAM.md`)

- Discord invites and richer status over the existing local IPC path (no SDK): while a
  `cx_match`/`connect` target exists the activity carries `party` and a `secrets.join =
  "r1xo:<host>:<port>"`, and `ACTIVITY_JOIN`/`ACTIVITY_JOIN_REQUEST` from Discord are validated
  and routed through `match_join()`. `discord_invite=0` turns it off.
  (`src/client/component/discord.c`, `match.c`, `docs/CLIENT.md`)

- First unified `r1xo-client` / `r1xo-server` release, published as **v0.1.0 (beta 1)**; both
  repositories carry the same `v0.1.0` tag.

- Launcher: the window keeps one fixed width in both themes, so the anon skin now draws its avatar and
  bust inside the same frame (character art stays a low-opacity backdrop and the white panel stays
  opaque). The UI uses a 15 px monospace face chosen at runtime (Consolas / Lucida Console on Windows,
  Courier New for corefonts and Wine) for readable settings text at 100-150% DPI. The anon skin shows
  the profile avatar at the header's left and a randomly picked character (bust, point or sit) as a
  faint backdrop on the panel; fields and buttons stay opaque over it. Settings and the log grow vertically only. The profile row gains Save / Cancel next to a
  shortened name field (Enter saves, Esc or an outside click cancels), and the cursor is a hand only
  over controls, an I-beam over editable fields and an arrow over static text. The header shows only
  the launcher version; the selected game executable is hashed against the retail 3.19.26.22 image and
  shows the build number from its version resource with a green check, a struck-through gray number and warning
  icon when unsupported, or a red x when missing (tooltip carries the hash verdict), with the same check repeated
  before launch. Hover
  animation repaints only the changed rectangles over a cached backdrop. (`src/launcher/gui.c`,
  `src/launcher/main.c`)

- Config: settings moved to `r1xo.ini` `[r1xo]`, schema 1, with one `area_setting` key per setting.
  The first start backs up an existing `r1-mod.ini` as `r1-mod.ini.bak`, migrates its `[r1-mod]` /
  `[launcher]` values under the new names, and leaves the original; old keys and sections stay readable
  for one release, while every write goes to the new key. Profiles remain `profiles\<name>.ini`.
  `r1xo.dll`, the launcher, the dev scripts and the site use the new path. (`src/common/r1cfg.{c,h}`,
  `premake5.lua`, `src/client/component/*`, `docs/CLIENT.md`, `site/js/content/install.js`)

- A class gun whose composed weapon slot the server and the client number one apart no longer aborts
  CG_Init with error 181. The composed-name registration site (`0x59B596`) now keeps the definition the
  name resolved to on the expected slot, so the gun renders from its real definition instead of hitting
  Com_Error(181) or a NULL weapon index. (`src/client/component/checksum.c`)

- Joining from inside a match (or with `cx_match`) now waits for the 3.19 zone loader to finish before
  it disconnects and preloads. The client returns to the menu before the loader has rebuilt its zone
  and asset tables, so a join started in that window paired the previous map's tables with the new
  gamestate and ended at error 181 / "Waiting for other players". The join now waits up to 60 s for the
  loader's pending flag (`0x239B11C`) to clear. (`src/client/component/match.c`)

- Advanced Options: every row now keeps its value when the view is rebuilt. The r1_opt_* dvars were
  written from the console command's (game) thread while the Scaleform UI reads them on the render thread,
  so they kept reading back their defaults; reopening the view reset Cheats, bots and Legacy Weapon Feel
  and the next Apply sent the reset values (the server then started with `bg_legacyTimings 0` and the
  MW2 double-tap switch-back never reached it). `cx_room_opts` now stores the last options and
  `scaleform_frame_319` publishes them from the render thread, the same way the server-browser dvars are
  written. (`src/client/component/scaleform.c`)

- Lobby: changing the map (or mode) in the room after pressing Ready now moves the room's owned server to
  the new one before its StartGame. The search had already loaded the old map while the client starts
  loading the room's current map, so Ready on `mp_killhouse_sh` followed by `mp_raid` loaded raid on the
  client and killhouse on the server. The start now re-prepares the on-demand or owned server and leaves a
  `map` command out when it already runs it; a Zombies server and a devmap room keep their own map as
  before. (`backend/local_auth/lobby.py`, `backend/tests/test_matchmaking319.py`)

- Inventory: the `SCALEFORM_MEMORY_EXCEEDED` crash ("Scaleform memory segments exceeded") that could end
  the session while browsing gear such as gloves. The enlarged zone reservation (default 512 MB) moved the
  frontend arena, but Scaleform's custom SysAlloc still bounded every allocation to the stock 256 MB pool
  when mapping it back to its 4 MB segment, so every free was rejected and segments accumulated until the
  64-segment cap. Its Free, GetFootprint and Clear paths now use the enlarged pool size.
  (`src/client/component/menu_scene.c`)

- Backend: the default marketplace seed no longer owns catalogue rows the game has no WeaponDef
  for — `spbcgunship_mp`, `l86gunship_mp`, `minigungunship_mp`, `mortar_pro_mp`, `dogs_pro_mp` and
  `emo_UNUSED1/2` (3,982 granted, was 3,989). Seed policy version 2 prunes those ids from an
  existing inventory, and the storefront applies the same exclusion. The stale melee names
  `hazmatknife_mp`/`tacknife_mp` stay: their WeaponDefs exist under `melhazmat_mp`/`meltacknife_mp`.
  (`backend/local_auth/store319.py`, `backend/local_auth/catalog319.py`)

- Message of the day on 3.19: the loading screen's `setLoadingHint` command (0x5F53E0, UI command
  table pair at 0xDAA698/0xDAA69C) is wrapped like QA's, so the server's name and `sv_motd` replace the first
  loading tip after the game picks it from `mp/loadingscreenhints.csv`. The keys are LocalizeEntry
  names, resolved through the new `localize_entry_slot` on either build's asset database.
  (`src/client/component/match.c`, `src/client/component/localize.c`,
  `src/client/component/components.h`)

- Playlist text: the 3.19 publisher parser call (`sub_50EBC0 -> sub_75ED90`) is hooked so playlist names,
  descriptions and `catinfo` category names use the file's own `english` lines instead of the selected language.
  `loc_language` is untouched, so localized zone and IIPS paths still resolve `client_shipRetail\chinese`.
  `playlist_english` in `r1-mod.ini` (default follows `english`) and `cx_loc playlists [on|off]` switch it; the
  rewrite covers `mp_playlists.info`, `playlists_allmaps.info` and every other file through that parser.
  (`src/client/component/localize.c`, `src/client/main.c`, `src/client/component/components.h`,
  `src/client/component/command_usage.h`, `docs/CLIENT.md`)

- Launcher: the default theme now follows `site/css/tokens.css` and the r1xo wordmark (matte charcoal surfaces,
  one electric-blue accent, flat 2-4px corners, mono eyebrow labels), the optional anon skin's character is fitted
  inside its column, and the Night and Clean themes are gone. Both remaining palettes pass the 4.5:1 / 3:1 check in
  `tools/assets/contrast.py`. The main view adds launch-resolution, window-mode and refresh-rate selects
  (`video_resolution`, `video_window_mode`, `video_refresh`), passed as `+set r_mode` / `r_displayMode` /
  `r_displayRefresh`. (`src/launcher/gui.c`, `src/launcher/main.c`, `src/launcher/launcher.rc`, `assets/launcher/`,
  `tools/assets/`, `build.bat`, `README.md`, `docs/CLIENT.md`)
- Version numbering is now SemVer 2.0.0 (`src/common/version.h`): the version line, console title, launcher,
  Discord status, crash dumps and the `r1_version` connect userinfo show `0.1.0`, a dev build
  `0.1.0-dev.<build>+<commit>` (public testing branch: `-ptb.<build>`), and a release tag is `v0.1.0`. The
  separate build counter is folded into the version instead of printed next to it. (`src/common/version.h`,
  `premake5.lua`, `tools/check_commit_style.py`)

## 2026.12.02

- Binaries renamed to `r1xo.dll` / `r1xo.exe` (and the launcher PDB to `r1xo-launcher.pdb`); the launcher looks
  for `r1xo.dll` and `version.dll`'s proxy loads it. Configuration and runtime names are unchanged: `r1-mod.ini`,
  `r1-mod.log`, the `r1-mod_*` data files, `R1MOD_*` environment variables and the `r1_compat` / `r1_version` wire
  keys. Replace an older `r1-mod.dll` / `r1-mod.exe` install in place; there is no compatibility shim.
  (`premake5.lua`, `src/launcher/main.c`, `src/versionproxy/main.c`, `README.md`, `docs/`)
- Launcher load path without process injection: the packed retail 3.19 exe statically imports
  `codoMP_client_shipRetailBase.dll` -> `libcef.dll` -> `VERSION.dll` (IMPORT RVA `0x0E5DC635`, `Size=0`), and
  `IIPSHostApp.exe` also statically imports `VERSION.dll`. The launcher now installs `r1-version.dll` as
  `<game>\version.dll` and `<game>\IIPS\version.dll` (backing up any pre-existing file with SHA-256 verification)
  and launches the game normally (`CreateProcessA`, flags `0`). `version.dll` forwards all 16 `winver.h` exports
  to `%SystemRoot%\System32\version.dll` and loads `r1-iips.dll` + `r1-mod.dll` from `R1MOD_HOME` only for the
  target client / `IIPSHostApp.exe`. `TerSafe.dll` stays 100% stock retail on disk; `r1-mod.dll` arms
  `tersafe_bypass.c` in-process before the `.tp3` packer's entry point runs. No `OpenProcess`/`WriteProcessMemory`/
  `CreateRemoteThread`/`VirtualAllocEx`, no `CREATE_SUSPENDED` entry-point hold, no staged copies in
  `%LOCALAPPDATA%`. (`src/versionproxy/`, `src/launcher/main.c`, `premake5.lua`)
- Launcher QA removal: `build=` / `--qa` / the QA launch path are gone; the launcher, GUI and backend now target
  3.19.26.22 only (`game_dir_319`, `game_exe_319`, auth `8443` / lobby `3075` / discovery `3074` / STUN `8000`).
  (`src/launcher/main.c`, `src/launcher/gui.c`)
- Launcher window: compact dark UI with theme palettes (`Default` / `Anon` / `Night` / `Clean`), per-setting text
  fields, and localization mode labels. (`src/launcher/gui.c`)
- Backend: the player's secure playerdata (rank, prestige, unlock flags) is served on Demonware service 8 task 2,
  which the 3.19 client asks for at login and which the backend answered empty: the map gate slots of the typical
  PvP modes (`war dm dom sd conf cha`) are raised to 100, so every map those modes list is selectable instead of
  being spliced out of the map list, while the PvE rows (`cf_ch_coop_*`, `zm_*`, `zsurv`/`zhunt`/`zchamp`) keep
  their gates. The answer is the game server's own `mpdata_s.<uid>` profile when it exists, zeroed otherwise.
  (`backend/local_auth/secure319.py`, `backend/local_auth/lobby.py`, `backend/tests/test_secure319.py`, `docs/CLIENT.md`)
- Backend: Control TCP gains `room_options` (cheats, bots, botfill, bot difficulty) applied to the on-demand
  custom-game server at `Ready` (`set scr_codol_bots/botfill`, `sv_botDifficulty`, `ensure(..., cheats=...)`);
  the pre-warm path is removed so a server only starts from room search or the console `map` command, with
  single-packet `getstatus` probing and job-object liveness checks. (`backend/local_auth/control.py`,
  `backend/local_auth/custom_server.py`, `backend/local_auth/lobby.py`)
- Master server hardening and ops: gamename-scoped `getservers` (`CoDOL319` / `CoDOLQA`), reachable-only listing
  (`--require-reachable`), IP/CIDR denylist (`--deny-file`, reload on SIGHUP / file change), tightened
  `getservers` rate burst, info key/value length caps, and an optional read-only HTTP JSON API
  (`--http-port`: `GET /api/v1/servers`, `GET /health`); `backend/deploy/master/` documents systemd deployment.
  (`backend/local_auth/master.py`, `backend/deploy/master/`)
- Welcome / MOTD page refresh with PTB theming and a `publisher319.py` generator registry.
  (`backend/local_auth/motd.py`, `backend/local_auth/motd_page.html`, `backend/local_auth/lobby.py`)
- HTTP FastDL (3.19): servers advertising `sv_wwwDownload 1` + `sv_wwwBaseURL` (or `start-server.ps1 -FastDl`)
  sync `mods/<name>` or `usermaps/<name>` over HTTP before the join, with manifest SHA-256 checks, per-file
  (512 MB) and package (2 GB) caps, path-traversal and extension allowlisting, and an ImGui progress overlay.
  `r1_allowDownload 0|1`, `cx_fastdl [status|cancel|test <url> <mod|usermap> <name>]`. (`src/client/component/fastdl.c`,
  `src/client/component/match.c`, `src/common/brand.h`)
- Client mods layer `mods/<name>/mod.ff` automatically via `DB_LoadXAssets` (`0x49E160`, `DB_ZONE_MOD 0x80`) when
  the client mod activates, and unload it on mod switch / `cx_clientmod off` / disconnect from an
  `r1_clientMod` server. (`src/client/component/fsmod.c`)
- Scaleform bridge: loose `<client_mod>\ui\...` files (then `<home>\ui_319\...`) override fastfile `codo.gfx` /
  `codoingame.gfx` / fonts / IME / XML through the hooked `FileOpener::OpenFile` slot, cached per session.
  (`src/client/component/scaleform.c`)
- 3.19: `cx_predlog [0|1|status]` logs every `playerState_t` field where retail prediction disagrees with the
  server snapshot to `r1-mod_predlog.tsv`, with per-field mismatch counters on `status`. (`src/client/component/checksum.c`)
- Legacy weapon fixes: bolt-action reloads no longer clamp `weaponDelay` when `iRechamberBoltTime == 0`
  (`rebolt_rule`); state-12 reload-end delay and akimbo dual-ammo re-split now match IW4 retail behavior.
  (`src/client/component/legacy_anims.c`)
- Menu start-up controls: `ui_theme` (0-6, adds `Custom`), hide-unsupported toggles, and CP / complaint / scaleform /
  hudkit lock dvars applied from `r1-mod.ini` (`cx_menu` reports them). (`src/client/component/menu_features.c`)
- `cx_dx`: read-only Direct3D 9 device and Scaleform arena inspector (3.19 only).
  (`src/client/component/render.c`)
- Diagnostics: `cx_weappredict` server/native note, zone queue counters in `cx_zone status`, reachability text and
  gamename filtering in `COMPATIBILITY.md`, r1xo branding centralised in `src/common/brand.h` (`BRAND_NAME`,
  `BRAND_LOG_PREFIX`, `R1_DEFAULT_MASTER`), Release packages `mods/r1dbg` (`build.yml`), branding in-memory icon
  patcher (`branding.c`), `tools/test_fastdl.c` harness, `deploy.ps1` copies `r1-version.dll`.
- `cx_snap` (3.19): read-only dump of the accepted snapshot and playerState — header, 440-byte PS, out-of-block
  words (quick-melee knife row, weapon-view entity/flags, killcam replay offset/entity); faults print
  "unavailable", never zero-filled. (`src/client/component/snapshot319.c`)
- `disable_cef=1` in `r1-mod.ini` stubs the 3.19 client's embedded Chromium (CEF init, web-view texture,
  `cef_process.exe` popups), guarded at six call sites plus one Scaleform NULL deref; off by default.
  (`src/client/component/cef.c`)
- Server-browser → frontend bridge: ImGui browser list syncs into `r1_browser_meta` / `r1_browser_p0..p7` dvars
  for patched `codo.gfx`; `cx_sf_join <ip:port> [password]` joins from the frontend; `ui_debug_tools=1` unlocks
  the frontend F9 ScaleformDebugger / F10 grid. (`src/client/component/scaleform.c`)

## 2026.12.01

- Public Testing Branch (`ptb`): version bumped to `2026.12.01` (non-dev release), MOTD channel updated to
  `Public Testing Branch`, and `broadcast.info` updated to a bilingual English / Simplified Chinese Public Testing
  Branch notice.
- Fixed (3.19): in a killcam the killer's card showed level 1 with the default emblem, title, background and name
  colour. The 3.19 client takes all of them from the killer's client entry in the snapshot (fields 43 rank, 49
  prestige, 51..55 icon, title, background, nameplate, frame rows), which codoMP_319 never filled: it has no 3.19
  profile of its own for the player. r1-mod now sends the player's own values once in each match and on a change
  (`r1card`, `cx_card`), and r1-server puts them in the entry. Needs a codoMP_319 with `r1card`. Built, not yet seen
  in a match.
- Client packet rate: r1-mod keeps `cl_maxpackets` (dvar `969` on 3.19) at 100 instead of the game's 30, so inputs
  leave within 10 ms instead of 33 and reach the server in smaller lumps. `max_packets=` in `r1-mod.ini` sets another
  value (15 to 100, `0` = the game's own), `cx_packets [n|off]` shows or changes it. Measured on a 30 fps
  codoMP_319: 29 -> 93 packets a second, server ping 16 -> 6 ms, upstream 1.7 -> 4.2 kB/s (spectating client).
  Seen working on 3.19; the QA build's dvar address is not yet run.

- The launcher no longer needs a DLL in the game folder: it copies `r1-mod.dll` and `r1-iips.dll` to
  `%LOCALAPPDATA%\r1-mod\run\<pid>-<tick>\` and injects the copies (`stage_dll=0` in `r1-mod.ini` loads them in place).
  `r1-mod.exe` can run from `build\bin\Win32\Release\`, a rebuild is not blocked by a running game, and old copies are
  deleted at the next launch. The DLL finds `r1-mod.ini`, the log and its data through `R1MOD_HOME` (the launcher's
  folder; `r1_home_dir()`), `r1-iips.dll` takes the game folder from `R1MOD_GAME_DIR`. `build.bat deploy` keeps 2 backups
  per file instead of 5. Built, not yet run in a client.
- 3.19 usermaps: `usermaps\<folder>\*.ff` (next to the DLL, or `usermaps_dir` in `r1-mod.ini`) are served by zone
  name whichever client mod is loaded, so a ported map is `usermaps\mp_foo\mp_foo.ff` plus the zones its list names
  (`mp_foo_load`, `localized_mp_foo`, ...). The loader no longer refuses unsigned (`IWffu100`) zones, which is what Atlas
  writes (`unsigned_zones=0` in `r1-mod.ini` puts the check back). `cx_usermaps` lists what was found, `cx_usermaps
  rescan` indexes again without a restart. codoMP_319 reads the same layout from `codol_usermapsPath`. Built, not yet
  loaded by a running client.
- `cx_mod` works on 3.19 and mods layer. A server with `codol_scriptMods` (codoMP_319, r1-server) searches the chosen mod
  folders first and keeps the native overlay (`overlay319`), the user overlay and its own scripts beneath, so `cx_mod
  <name>`, `cx_mod add <name>`, `cx_mod remove <name>` and `cx_mod off` replace only the files a mod holds. A mod's
  `mod.ini` names the script the server starts (`init=`, instead of a copy of `_r1_main.gsc` in every mod), the mods it
  needs (`requires=`) and the script features it uses (`uses=`, checked against the server's `codol_scriptDialect`).
  Before it changes anything, `cx_mod` asks the server whether it can see the folder (`codol_scriptmodcheck`), after the
  restart it reads back what the server loaded (a mod that does not compile still stops the server's level load; `cx_mod`
  says so after 60 s). A folder with client files is loaded on the client too, and `client_off.cfg` runs
  whenever a client mod goes away (also for `cx_clientmod` and a server's `r1_clientMod`, which now works on 3.19). Older
  server binaries keep the one-mod native-overlay mode; `azza` and `codol_prodiigy_v1` need the new build.
- 3.19 controller rumble: shots (a kick for single shots, a lighter buzz in bursts), damage by how much, death and
  hard landings, made by r1-mod from the player state (3.19 has no rumble). Xbox pads through XInput, DualSense and
  DualShock 4 over USB or Bluetooth with no extra program. `cx_gpadset rumble 0..1`, test with `cx_gpad rumble`.
- 3.19: DevGui (F8, `cx_devgui`): about 80 of the renderer's dvars by group (light grid, primary and hero lighting,
  surfaces, shadows, film tweaks, glow, depth of field, sun flare, fog) with their own ranges, the sun's direction
  and colour through the renderer's own sun overrides, and a day cycle (sun height, side and colour, light grid
  intensity, running at a chosen speed). In a match only on servers with `sv_cheats` 1; every change is put back when
  you leave the match, cheats go off, or with Reset all. `cx_devgui sun / suncolor / time / set` do the same from the
  console.
- 3.19: debug collision draws only chosen brushes (`r1_drawCollisionIndex "12 40-55"`); `cx_collision near` and
  `aim` give the numbers, and the DevGui's Collision tab lists the nearest brushes and the one under the crosshair.
- 3.19: path trail (`r1_drawPath`, `cx_path`): your origin over the last seconds as a line coloured by speed, and
  the velocity; cheats servers only.
- English text is a setting: `english` in `r1-mod.ini` and an "English text" box in the launcher; `cx_loc on` /
  `off` switch at any time and put the game's own text back. It now works on 3.19 too (`r1_english_319.txt` first,
  else `r1_english.txt`); a line whose `&&1` placeholders differ from the game's string is left out, and
  `cx_loc dump` writes the 3.19 strings your file lacks, to translate.
- Custom localizations: `custom_localization.txt` (client mod folder or next to the DLL) is read after
  `r1_english.txt` when it is there, and wins for a key both have, so a file of fixes or another language sits on top.
  `localization=<file>;<file>;<folder>` in `r1-mod.ini` (the launcher's "Text files" field) names other files instead,
  read in that order; a folder gives every `*.txt` in it by name, an empty value reads none. `cx_loc files` lists what
  was read, `cx_loc files "a.txt;b.txt"` (or `default` / `none`) sets the list and reloads. The launcher's "English
  text" box is now "Custom text" (still `english`) and covers every file. Built, not yet run in a client.
- 3.19 controller: hints name the pad's buttons while the pad is the input used last (Xbox or PlayStation names,
  `cx_gpadset prompts`), `menu_cursor 0` keeps the right stick off the menu cursor, and the DevGui has a Controller
  tab with a drawn pad (live buttons, triggers and sticks), every setting and every binding.
- `r1_drawFps 4`: IW4's verbose layout, `(lowest-highest, hitches) N FPS` over `(shortest-longest) X.XX cg
  ms/frame` for the last second.
- `devmap <map> [gametype]`: a private match with `sv_cheats 1` from the console, as in IW4x. It starts your own server through the launcher named by `private_server=` in `r1-mod.ini` (template `tools/dev/private_match.cmd`), loads the map with `devmap`, then creates a room that the local backend starts on that server; run it again to change map or mode. The server stops when the game closes (`cx_stopserver` stops it sooner).
- `cx_devmap` no longer ends with "no reply" when the map did load: the server is blocked for several seconds while a map loads, longer than the 3 s the client waited. It now waits for the server to come back and prints the map and the `sv_cheats` value.
- 3.19: debug collision (`r1_drawCollision`, `cx_collision`): the map's clip brushes near you drawn over the view,
  faces and edges coloured by what the brush blocks (player, missiles and bullets, both, vehicles, water, solid),
  see-through. Drawn by the overlay with the camera of the frame being rendered, so it does not flicker.
  `r1_drawCollisionFilter` picks brushes by material name or contents kind, `r1_drawCollisionDist` /
  `r1_drawCollisionMax` limit how many, `cx_collision` lists the map's contents kinds and materials.
- 3.19: the strafe bar and debug collision draw only on servers that allow cheats (`sv_cheats` 1, e.g. after
  `cx_devmap`), since they are an edge in play; the compass and the plain HUD info are not restricted.
- 3.19: strafe HUD (`r1_drawCgaz`, `cx_cgaz`), a Quake-style CGaz bar under the crosshair that shows where to aim
  the wish direction to gain speed in the air (or on the ground too with 2, friction included), worked out from
  the game's own acceleration, friction and wish-speed rules; it assumes forward when no key is held and hides
  while spectating another player or below `r1_cgazMinSpeed`; with the horizontal speed under it in green while gaining and red while losing
  (`r1_drawCgazSpeed`). Position, height and opacity: `r1_cgazY`, `r1_cgazHeight`, `r1_cgazAlpha`. A compass
  strip (`r1_drawCompass`, `r1_compassY`, `r1_compassHeight`) shows the map's four quadrants and 45-degree ticks
  turning with your view, with or without the strafe bar.
- 3.19: game controller support (XInput), after IW4x's design. In a match the buttons run the game's key actions
  (`cx_gpadbind`), the right stick aims in degrees per second with a deadzone, response curve, hip / ADS turn rates
  and turn acceleration (`cx_gpadset`), and the left stick moves in 8 directions (the network has no walking speeds).
  Menus take the pad as arrow keys, Enter and Escape, with the right stick as the mouse cursor. `cx_gpad 0`
  (`gamepad=0` in `r1-mod.ini`) turns it off.
  DualSense, DualSense Edge and DualShock 4 work directly over USB or Bluetooth, without DS4Windows.
- 3.19: raw mouse input (`cx_rawinput`) no longer makes the game lag while the mouse moves. Every mouse report was a
  window message through the game's message loop, which takes a lock shared with other game threads and runs input
  method checks for each one; r1-mod now reads those messages itself before the loop runs.
- Changing your player name no longer resets your classes, rank and stats. The backend used to key your account
  (user id, the xuid servers store progress under) by name, so a new name was a new player. Each launcher profile
  now has an account key (`[launcher] account=` in `r1-mod.ini`, made on the first launch and passed to the backend
  as `R1MOD_ACCOUNT`); the name is only what you are shown as. The first launch keeps the profile your current name
  already had. A new launcher profile is a new player.
- 3.19: in a match the chat keys (`chatmodepublic` / `chatmodeteam`) open the IW message line ("Say: ") instead
  of the Scaleform chat box, and the line goes to the game server as `say` / `say_team`. `cx_chatbox 1` (`chat_box`
  in `r1-mod.ini`) brings the chat box back. T and Y are chat (public / team) by default, as in MW2: r1-mod
  bindings set once (`chat_keys_default` in `r1-mod.ini`), `cx_unbind t` / `y` to undo. A key r1-mod takes no
  longer also types its letter.
- `mods\azza`: a trickshot lobby menu (`cx_mod azza`, ADS + actionslot 2): bots that stand where you put them,
  save/load position, explosive bullets, actionslot binds for canswap, instaswap, nac and clip tricks, slow motion,
  killcam length and final-kill slow motion, lobby movement dvars, crates and bounces, bolt movement. It starts
  r1dbg too and adds its commands to r1dbg's bus; the build copies r1dbg's scripts into it.
- 3.19: legacy (MW2) weapon behaviour, three switches set by the server (0 in the lobby): `bg_legacyTimings` gives MW2 guns MW2's times
  (reload, add-ammo point, rechamber and bolt point, raise / drop / quick raise and drop, ADS in / out, sprint,
  melee, the empty reload's add-ammo point) for every 3.19 gun that is an MW2 gun, its skins and attachment builds
  included; `bg_legacyDoubleTap`: switching back to the gun being put away cancels the change and the gun is ready
  at once (double tap); `bg_legacyAnims`: a bolt-action reload rebolts the gun
  at its bolt point, so a reload cut after it leaves the gun ready; quick drop and quick raise play the below-the-hip
  clip where `iw4_quick_xanims.bin` has one; any offhand (a throwing knife too) may cut a melee short. With either
  `bg_legacyTimings` or `bg_legacyAnims` on, switching to an MW2 gun is a quick drop only when MW2 calls it a pistol
  (the TMP, G18 and PP2000 are SMGs there, so a CheyTac -> TMP swap goes over the shoulder).
- `cx_weaptimes319` also dumps the sprint and ADS times.
- The launcher has a window: started from Explorer, a shortcut, Steam or Proton, `r1-mod.exe` opens a settings
  window (player name, game folders and exes, extra arguments, backend, intro, 3.19 options) with a log and a Launch
  button. It uses only plain Win32 controls, so it works the same under Wine / Proton. Started from a terminal or
  with any option it launches from the command line as before; `--gui` / `--cli` pick either way.
- Launcher profiles: `profiles\<name>.ini` keeps whole sets of settings; the window's profile box switches, creates
  (New copies the active one), renames and deletes them, `--profile <name>` and `--list-profiles` do the same from
  the command line. `r1-mod.ini` stays the active profile, so r1-mod.dll and `cx_` commands save into it as before.
- `--set key=value` (repeatable) changes a setting in the active profile, `--no-launch` only applies `--profile` /
  `--set`, `--help` lists the options; an unknown option is now an error.
- With `start_backend=0` the launcher no longer stops a backend it finds running: whatever answers on the auth and
  lobby ports is used as is (a backend run by hand, or natively on Linux next to Proton).

- 3.19: `cx_rcon`, `cx_devmap`, `cx_god` / `cx_noclip` / `cx_ufo` and `cx_endgame`; with no `rcon_address` set they
  talk to the server last joined through `cx_match` or the browser.
- Elevators (`bg_elevators` 0 off / 1 normal / 2 easy, iw4x's): set on the server, predicted by the client.
- Raw mouse input (`cx_rawinput`, on by default): mouse look takes the mouse's own counts, without Windows' pointer
  acceleration.
- 3.19: a gamestate that sends a string for a slot the client keeps as a net-const no longer ends the join
  (`XBOXLIVE_CANTJOINSESSION`); the client keeps the server's string (`cx_csaccept 0` for the old check).
- In-game console: completions show each dvar's type (colour-coded), value (enums by name), what it accepts (`0 / 1`,
  a range, the enum's options, text, `r g b a`) and its default when changed; `dvar <name>` prints the same.
  Commands show their arguments (`cx_name [new name]`, `cx_stats [0|1] | level N ...`) and what they do.
- The version banner names the game as the exe does: `codoMP 3.19.26.22 build 1649370` (the exe's export-table name, the installed
  release from `TCLS\mmog_data.xml`, the version resource's build; the release is left out when it cannot be found).
- Crash recovery now drops to the menu with this engine's drop code (2); with 1 the game treated it as fatal.
- The 3.19 backend runs the server-list master again (UDP 20810), so the browser lists servers.
- The server-list master can face the internet: a heartbeat is checked with a `getinfo` challenge before the server
  is listed (a forged one lists nothing; a forged flatline no longer removes a live server), each IP is rate
  limited and capped at 32 servers, oversize or malformed packets are dropped, and `getservers` filters by
  protocol, game name and full/empty like Quake 3.
- 3.19: the server browser (F6) and `cx_match` / `cx_room` / `cx_start`; joining goes through a room and the
  backend's StartGame push, as on QA.
- 3.19: joining from the server browser no longer fails with `181 *a ... 1136 1224` on a server that has composed
  guns. The frontend now loads `common_gametype_mp`, so the client numbers its weapons as in a match started from a
  room (`lobby_gametype_zone=0` turns it off).
- 3.19 Discord presence: the match timer starts when the match does (connection state 10). It used to start at state
  9, the last loading step, and once in the match the presence showed the time since the menus instead; state 9
  now shows "Loading" too.
- HUD info dvars, drawn like the version banner and right-aligned in a chosen corner (`r1_hudInfoCorner`,
  `r1_hudInfoScale`): `r1_drawFps` 0-3 (frame rate, frame time, slowest frame), `r1_drawNet` 0-4 (ping, jitter,
  packet loss, packets/s, KB/s, server and map), `r1_drawSpeed` 0-2 (speedometer with peak) and `r1_drawCamera` 0-3
  (camera position, angles, fov, view axis, viewport, player state). Saved in `r1-mod.ini`; `cx_drawfps` /
  `cx_drawping` set the first two, `cx_camera` copies the camera to the clipboard, `cx_hudinfo` lists them. Both
  builds.
- Third person: `cx_thirdperson 1`, with `range` / `angle`; in a match only while the server allows cheats.
- Any command on a key: `cx_bind <key> <command>` (`cx_bind f5 say !help`), `cx_unbind`, `cx_binds`; saved in
  `r1-mod_binds.txt`, fires in a match outside menus, chat and the console.
- 3.19: chat in a match goes straight to the game server as `say` / `say_team` instead of through the lobby room
  (no relay delay, no room flood limit); `cx_chat 0` goes back to the room.
- `build.bat deploy` copies the build into the game folder (`game_dir_319`), with backups; refuses while the game runs.
- The version in the bottom-left corner (and the console title, launcher, F-key overlay and crash logs) is accurate
  again: it shows the git commit of the build instead of a date (`-dirty` with uncommitted changes), and the game
  part names the client and its build, e.g. `r1-mod 9cc9926 | 3.19.26.22 build 1649370`.
- 3.19 without administrator rights: `r1-iips.dll` (loaded by the launcher before `r1-mod.dll`, `iips_noadmin_319=1`)
  gives Tencent's IIPS file system session-local names instead of `Global\` ones and starts `IIPSHostApp.exe`
  unelevated, so there is no UAC prompt. It does nothing in an elevated run. Checked on the real client 2026-11-17.
- Crash minidumps and recovery (after h1-mod): a crash writes `minidumps\*.dmp` and `*.txt` next to the DLL, and a
  crash on the main thread drops back to the menu instead of closing the game (3 times a session at most).
  `cx_crashtest` tries it; `crash_dumps=0` / `crash_recovery=0` in `r1-mod.ini`. QA and 3.19.
- 3.19: without a score limit the score bars no longer run past the HUD; they scale to the leading team.
- Text colours: IW4x's whole set of colour codes, `^0`..`^K` (`^=` real yellow, `^>` dark purple, `^?` teal, `^A`..`^K`
  olive, blurple, pure red/green/blue, maroon, hot pink, mint, peach, pastel green, light red), now also on 3.19.
  `cx_textcolors iw4x` switches `^0`..`^7` to IW4x's `cg_newColors` palette (`iw4` for IW4's, `game` back);
  `cx_textcolors show` draws every code above the banner. `^<` stays the server colour (IW4x has pink there).
- Akimbo skins: `cx_loadout <1-5> <primary|secondary> <weapon> akimbo` puts a gun's akimbo part on a class
  (`cx_loadout akimbo` lists the 20 guns QA has one for: Desert Eagle and its Gold, Jade and T2 skins, M9, M93,
  .44 Magnum, Mini-Uzi skins, Ranger, TMP, USP skins, the sport pistols). With an r1-server that has QA akimbo
  both guns draw, fire on their own trigger, reload and swap as QA predicts them.
- `cx_loadout` also sets any weapon and attachments by name and shows the current operator's classes.
- Akimbo inspect: `cx_inspect` and the inspect key play the 3.19 clip of each hand
  (`viewmodel_deserteagle_akimbo_inspect_r` and `_l` ...) on the gun's two view models together.
- `cx_action <name>` runs a key action such as `weapnext`, which QA does not have as a console command.
- The crash log line (`EXCEPTION ... at ida ...`) is followed by the module the fault is in and the registers.

## 2026.11.11.3

- Message of the day: when a join starts (`cx_match`, the server browser) r1-mod asks the server for its name and
  `sv_motd`: the message replaces the loading screen's "did you know" line above the loading bar, and the name and
  message fill the first tip of its intel panel (F1), Plutonium / TeknoMW3 style. Colour codes show as colours;
  every other `^` sequence (which could embed an icon), control characters and a leading `@` are removed before the
  text reaches the UI. The message also goes to the console. Nothing the server sends is drawn by r1-mod itself.
- IW4x-style text colours: `^:` is a rainbow (one turn every 3 seconds) and `^;` is the server's colour
  (`sv_customTextColor`, read when a join starts). They work in player names, chat, the message of the day and the
  rest of the game's text; `^0`..`^9` are unchanged. A name cannot hold `;`, so r1-server turns a name's `^;` into
  `^<`, which r1-mod draws the same way.
- Fixed: the scoreboard and the rest of the Scaleform UI showed colour codes as characters (`^<pla^:yer`); they are
  removed from the text it draws.
- Fixed: with the stats overlay on, the lobby header showed level 1 while everything else showed 70. The overlay
  now applies as soon as the profile arrives, before the header reads the level.
- `cx_loc`: your own translation of the game's text. Put `r1_english.txt` (`KEY<TAB>text` lines, `\n` escapes, `#`
  comments) in the client mod's folder or next to `r1-mod.dll`, and each string the game loads takes its text,
  again whenever a map brings new strings. `cx_loc reload`, `cx_loc apply`, `cx_loc <KEY>` shows one string.
  r1-mod ships no game text and no translation.
- `tools\dev\run_native.ps1 -ServerCfg <file>` starts the server with a dedicated host's configuration (r1-server's
  `tools\server.cfg.example`) as `server.cfg`, run with `+exec`; the rcon password stays the script's. The server
  checkout can be set once as `server_dir` in `r1-mod.ini`, and the script says so when it finds none.
- Compatibility number: `docs\COMPATIBILITY.md` lists everything r1-mod expects from a server, and `r1_compat` (1 in
  this release) names that set. The client sends `r1_compat` and `r1_version` in its connect userinfo and reads the
  server's `r1_compat` from its info reply before a join: a server on another number, or one that declares none,
  gets a console line, and the browser marks it. `cx_compat` prints both.
- Removed `tools\data\make_quick_xanims.ps1`, which drove r1-server's exporter over your 1.1.1.13 zones;
  `iw4_quick_xanims.bin` comes from r1-server's tools. `NOTICE.md` lists the third-party code.
- Known issues: renaming a class in the loadout menu does not keep the new name; while spectating before choosing a
  class, the followed player's calling card shows only the rank emblem and title, without the name.

## 2026.11.11.2

- Fixed: 2026.11.11 dropped five console commands at start (`cx_swapstyle`, `cx_movement`, `cx_operator`,
  `cx_yawspeed`, `cx_pitchspeed`), because r1-mod's command table held 32 and it registers more. Without
  `cx_swapstyle`, `bg_weaponSwapStyle`, `bg_weaponAnimFix` and the IW4 quick clips were never set up. The table now
  holds 96.
- Weapon inspect: QA's inspect key (or `cx_inspect`) plays the held gun's inspect animation, with Modern Warfare
  Remastered's rules: only with the gun ready and not aimed, one at a time, ended by aiming or by any other gun
  action. QA ships no inspect animations for its guns, so the clips come from `r1_xanims_319.bin` (next to the DLL or
  in the client mod's folder): inspect animations from your own 3.19.26.22 install. r1-mod includes neither the
  clips nor a tool to make them; without the file the key does nothing. Client side only: other players do not see
  an inspect, and it has no sound yet.
- `tools\dev\vm_slots.py` lists the clips in the view-model animation slots of the running client;
  `tools\dev\find_weapon_anim.py` finds which animation of a weapon names a clip.

## 2026.11.11

Goes with r1-server 2026.11.11, which adds killcams, chat, host commands, IW4M-Admin support and the net code fixes
on the server side.

- Killcams: the client enters its killcam state (playercard, HUD, vision) from the state r1-server now sends, and the
  round-winning killcam plays in slow motion. Mid-match killcams start without a countdown.
- Net code audit (`docs\NETCODE_AUDIT.md`): what limited how smoothly and cheaply r1-server talks to QA clients, what
  was fixed and how to measure it on another host. `tools\dev\snap_cadence.py` measures snapshot arrival at the
  client, `tools\dev\sample_server.py` profiles the server, and `tools\dev\trace_delta.py` with
  `tools\dev\compare_delta.py` check delta snapshots against what the client really decoded.
- Client mods: `client_mod=<name>` in `r1-mod.ini` or `cx_clientmod <name>|off` puts `mods\<name>` first in the
  game's file search paths, so its loose files (images, models, sounds, UI movies) replace the game's. `cx_fspath`
  lists the search paths and `cx_fsfind <file>` says which one serves a file. A server can name its mod
  (`r1_clientMod`): the client loads it and rejoins.
- In-game chat reaches the server: in a match the chat box and message mode send `say` / `say_team` to the game
  server, which shows the line to everyone under the sender's name (`cx_chat`; `chat_to_server` in `r1-mod.ini`).
- Host commands over rcon: `cx_devmap <map> [gametype]`, `cx_god`, `cx_noclip`, `cx_ufo` and `cx_endgame`.
- `cx_frametime [reset]` reports frame times (average, median, 99th percentile, worst, hitches) for measuring a
  map's cost on the client.
- `cx_swapstyle reloads` lists the mixed staged-reload clips of the current map and what `bg_weaponAnimFix`
  replaces them with.
- Stats panel in the overlay (F7 or `cx_statspanel`): settings and a searchable list of every unlock flag with
  live and profile values and per-flag overrides.
- The stats overlay is non-destructive: it keeps every value it replaces and puts it back when a setting no longer
  asks for it or with `cx_stats 0`. New per-item overrides: any unlock flag by name (`cx_stats flag`), one weapon's
  XP (`cx_stats weapon`), any secure field by offset (`cx_stats raw`), plus `cx_stats show` and `cx_stats find`.
- `bg_weaponSwapStyle` (match variable, set by the server): 1 plays IW4's quick drop and raise clips, so a sniper
  goes away below the hip instead of over the shoulder when switching to a pistol. QA's zones lack those clips;
  `tools\data\make_quick_xanims.ps1` exports them from your 1.1.1.13 install into `iw4_quick_xanims.bin`, which the
  client builds at start.
- `bg_weaponAnimFix` (default 1): a staged reload keeps the clip family of its start, so a gripped M1014 no longer
  moves the hand between pump and grip mid-reload (QA ships a grip loop without a grip intro or outro).
- `tools\dev\map_check.ps1` loads every QA map on its own server beside a running one and writes
  `build\map_check.tsv`: load time, missing models and animations, unbuilt assets, errors, whether bots moved, CPU and
  memory. `run_native.ps1` gained `-Port`, `-HomeDir`, `-KeepOthers`, `-NoMaster`, `-LogName` and `-SvFps` for it.
- `docs\ROADMAP.md`: what is left for client mods, stats, swap style, attachment animations, server assets and maps.
- Join servers on other machines: before a join the backend asks the r1-server for its match key
  (`getmatchkey`) and puts it in the StartGame, so no key file has to be shared. `cx_match <ip>[:port] [port]
  [password]` takes the server's join password; `join_password` in `r1-mod.ini` covers the server browser.
- The backend's `--master-bind` lets a host run a server list for other machines; `--join-password` sets the
  default join password for room starts.
- `tools\data\make_all.ps1` makes every data table from your own running client, including the new
  `qa_cs_types.bin` (`dump_qa_cs_types.py`) and `qa_replicated_dvars.tsv` (`repldvars.py --tsv`).
- `run_native.ps1` runs `r1-server.exe` (the renamed server binary) with r1-server's `scripts\codol` over the base
  scripts, and no longer passes a key-file path.
- `build.bat` finds any Visual Studio 2022 with the C++ tools, not only the Build Tools. CI packages the Release
  build with the backend; a version tag makes a draft release.
- First step of a 3.19.26.22 port: `r1-mod.dll` recognises that client and starts its console there (`dvar`,
  `cmdlist`, engine commands, `<dvar> <value>`); every other component stays QA 3.3.3.3 only. The command and
  dvar addresses of both builds are behind one profile (`g_engine`), and `engine_map_319.h` holds the 3.19 map.
  Not run in a live 3.19 client yet. See "3.19.26.22: console only" in `docs\CLIENT.md`.
- `tools\dev\inject.py` takes the process to inject into as a second argument (name or pid).

## 2026.11.03

First release.

### Client
- `r1-mod.exe` starts the local backend and the QA 3.3.3.3 client and injects `r1-mod.dll`. `--skip-intro` and
  `--intro` choose whether the logo videos play.
- Offline profile: no first-run operator screen, classes and operators kept in `r1-mod_playerdata.bin` with
  automatic backups, every item unlocked, levels raised.
- In-game console with completion and history, and a server browser (F6).
- Joining: `cx_match`, `cx_room`, `cx_start`, `connect <ip>`. `cx_rcon` sends commands to the server.
- Settings the build lacks: `cx_fps`, `cx_yawspeed`, `cx_pitchspeed`, `cx_name`, `cx_operator`.
- iw4x's movement dvars in the client's prediction, such as `bg_bounces` and `bg_playerCollision`; `cx_movement`
  shows them. The server sends each client the values.
- GSC mods on the local server with `cx_mod`. The first mod is `mods\hns`, hide and seek ported from Kristóf
  Morva's Hide 'n Seek.
- Scaleform UI files can be replaced from `ui\` next to the DLL.

### Backend
- `backend\` is the local Demonware backend: auth, lobby, STUN, rooms, publisher files and a server list master.

### Tools
- `tools\data` generates the tables in `data\`, `tools\net` decodes and sends packets, and `tools\dev` holds the
  test loops, including `run_native.ps1`, which starts r1-server.
