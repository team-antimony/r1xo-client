# r1xo

<img src="branding/r1xo/r1xo-logo.png" alt="r1xo" width="150" align="right">

A client mod and launcher for **Call of Duty: Online 3.19.26.22** (retail, build `1649370`). It replaces the
shut-down Tencent services with a local backend so the game boots, logs in, keeps its menus, unlocks, chat and
stats, and plays on private or LAN servers.

> [!IMPORTANT]
> r1xo ships **no game files**. You need your own clean copy of the Call of Duty: Online 3.19.26.22 client; this
> repository contains no executables, zones, fastfiles or extracted assets, and does not tell you where to get
> them. r1xo is not affiliated with, authorized, or endorsed by Activision or Tencent.
>
> The 3.3.3.3 QA client once supported by this project is **legacy**: `r1xo.dll` still detects an unpacked QA
> install when injected manually, but the launcher, backend flows and supported feature set target 3.19.26.22.

**Status: 1.0.0, public testing branch.** Versions are SemVer 2.0.0 (`1.0.0`, pre-releases `1.0.0-dev.<build>`);
see [CHANGELOG.md](CHANGELOG.md).
The lobby, rooms and match start, store, daily challenges, friends, chat, unlocks, stats and FastDL work. The
menu buttons that still have no backend (supply drops, crafting, theater, esports) are hidden by default
(`ui_hide_unsupported=1`).

## How it works

```
r1xo.exe      launcher      prepares the game folder, starts the backend, launches the client
r1xo.dll      client mod    runs inside the game: console, UI, room/join flow, FastDL, 3.19 tools
r1-iips.dll   helper        runs 3.19 without administrator rights (IIPS needs no elevation)
r1-version.dll  proxy       installed as <game>\version.dll; loads r1-iips.dll + r1xo.dll in-process
backend/      local services HTTPS auth, lobby, store, rewards, friends, matchmaking, publisher files, master
```

The packed retail `codoMP_client_shipRetail.exe` statically imports `codoMP_client_shipRetailBase.dll` ->
`libcef.dll` -> `VERSION.dll`, and `VERSION.dll` is not a KnownDLL. The launcher therefore installs `r1-version.dll`
as `<game>\version.dll` (and `<game>\IIPS\version.dll`), so Windows loads it **before** the packer's entry point.
It forwards all 16 `version.dll` exports to the system module and, only for the game and `IIPSHostApp.exe`
(`R1MOD_HOME` + `R1MOD_TARGET_EXE`), loads `r1-iips.dll` and then `r1xo.dll`. `TerSafe.dll` stays stock on disk;
`r1xo.dll` arms its runtime bypass in memory. No process is opened, no foreign memory written, no remote thread
created, and no `CREATE_SUSPENDED` hold is used.

## Features

- **Launcher** (`r1xo.exe`): settings window with profiles when started from Explorer, Steam or Proton (plain
  Win32, Wine-friendly), command line otherwise (`--help`, `--profile`, `--set`, `--skip-intro`, ...). The default
  theme follows the r1xo site (matte charcoal, electric blue, the wordmark); the optional anon skin puts the
  profile's character beside the controls. The main view sets the launch resolution, window mode and refresh rate.
  On launch it
  prepares `dwauth.ini` / `stun.ini` / `iips.ini` / `buildconfig.ini` / `cacert.pem` in the game folder (originals kept as `.orig`),
  starts the local backend, installs the `version.dll` proxy and starts the client.
- **Console** (`` ` ``) with completion and history, and an ImGui overlay: version line, stats panel (F7), server
  browser (F6).
- **Join and host**: server browser lists servers from a master; `cx_match <ip> [port] [password]` joins any
  compatible server; `cx_rcon` for admin commands. Custom game rooms start a `codoMP_319` on the room's map and
  mode (`game_server=auto`, stopped when empty) or use a dedicated server you run; Zombies rooms use
  `game_zm_server`.
- **Offline profile**: first-run onboarding is skipped, items and levels are unlocked, the stats overlay shows
  level, prestige, unlocks, COD points and coins.
- **Chat and text**: the in-match message line sends `say` / `say_team` to the server instead of the dead room
  service; IW4x-style colour codes in names, chat and messages.
- **FastDL**: servers can advertise `r1_fastdl`, and the client downloads missing maps/mods over HTTP(S) before
  joining, verifying SHA-256 from `manifest.json`.
- **3.19 tools**: snapshot/prediction telemetry (`cx_snap`, `cx_wlog`, `cx_predlog`), configstring tools
  (`cx_cs`, `cx_ncs319`), menu scene and gametype-zone replacements, Discord rich presence, controller support
  with DualSense/DualShock USB/Bluetooth, and cheats-gated debug views (strafe HUD, collision, path trail, DevGui).
- **GSC mods** on the dedicated server (`cx_mod r1dbg`, `cx_mod add azza`); release builds ship `mods/r1dbg`.
- **CEF off** (`client_disable_cef=1` in `r1xo.ini`): skips the client's embedded Chromium for a leaner process.

Every command, dvar and hook is documented in [docs/CLIENT.md](docs/CLIENT.md); how the parts fit is in
[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## Requirements

- Your own **clean Call of Duty: Online 3.19.26.22** install (the retail `codoMP_client_shipRetail.exe`).
- Windows for the client (Linux via Steam Proton, Lutris or Wine works for the launcher and game).
- Python 3 with [uv](https://github.com/astral-sh/uv) for the local backend.
- Visual Studio 2022 or its Build Tools with the C++ x86 tools, to build from source.

## Quick start

1. **Build** (or use a release archive):

   ```
   build.bat                 Release -> build\bin\Win32\Release\ (r1xo.exe, r1xo.dll, r1-iips.dll, r1-version.dll)
   build.bat debug           Debug   -> build\bin\Win32\Debug\
   generate.bat              only write build\r1-mod.sln for Visual Studio
   ```

2. **Create the local certificate** the backend's HTTPS auth uses:

   ```
   cd backend
   uv run --with cryptography python make_ca.py
   mkdir ..\build\pki319\pki
   copy pki\*.pem ..\build\pki319\pki\
   ```

   `build\pki319\pki\server.pem` is what the launcher's default `backend_cmd` expects. (Point
   `backend_cmd` at another certificate with `--certificate <path>`; the launcher finds `ca.pem` next to it and
   appends it to the game's `cacert.pem` on first launch.)

3. **First run**: start `build\bin\Win32\Release\r1xo.exe`. It writes `r1xo.ini` next to the exe and stops.
   Set `game_dir` to your clean 3.19 install folder and run it again.

   ```
   [r1xo]
   player_name=YourName
   game_dir=C:\Games\codol
   ```

The launcher starts the backend itself (`backend\`, ports 8443 / 3075 / 3074 / 8000, profile database
`build\profiles319.sqlite3`) and waits for it before launching the game. Publisher files for 3.19 are produced on
demand; `cd backend && python make_publisher319.py` writes them to `backend\publisher\319\` if you prefer them on
disk.

## Configuration

`r1xo.ini` lives next to `r1xo.exe` and is always the active profile (also kept as `profiles\<name>.ini`).
The defaults written on first run document each key; the ones that change behaviour most:

| Key | |
| --- | --- |
| `game_dir` / `game_exe` | the 3.19 install and its executable (default `codoMP_client_shipRetail.exe`) |
| `backend_dir` / `backend_cmd` / `backend_start` | where the backend is and how it is started; `0` = start it yourself |
| `game_server` | `auto` = start a `codoMP_319` per room; `ip:port` = your dedicated server; `none` = no game server |
| `game_custom_port` / `game_custom_idle` | on-demand server port and idle shutdown (seconds) |
| `game_zm_server` | `ip:port` of a server set up for Zombies rooms |
| `net_master` | server-list master (default `master.imaginary.network:20810`) |
| `game_skip_intro`, `game_args`, `text_english`, `ui_theme`, `ui_hide_unsupported` | launch flags and menu/UI options |
| `video_resolution` / `video_window_mode` / `video_refresh` | launch-time video: `WxH`, `fullscreen`/`borderless`/`windowed`, and Hz (empty = the game's own settings) |

The same `[r1xo]` section (schema 1) holds the mod's own settings (`client_max_fps`, `chat_to_server`, `client_disable_cef`, `input_gamepad`, ...), written
by the `cx_` commands and by the launcher's "Edit r1xo.ini" button.

## Servers

The dedicated server is **r1xo-server**, a separate repository (AGPL-3.0). Its binary is `codoMP_319.exe`; it is
not included here and is not public yet. A server needs your own game files plus this repository's `data\` folder
(generated from your own client, see [data/README.md](data/README.md)).

- **Join**: server browser (F6), `cx_match <ip> [port] [password]`, or `cx_rcon` for admin commands. Servers you
  host locally are found through the backend's master (`net_master=` in `r1xo.ini`).
- **Host a list**: start the backend with `--master-bind 0.0.0.0` (it is loopback-only by default) and point the
  servers' `net_master` at it. The master only lists a server after it answers a challenge from the same address.
- **Want a room instead**: leave `game_server=auto`, create a room in game and press Ready; the backend starts
  `codoMP_319` on the room's map and mode, and removes it when idle.

## Layout

```
src/client/            r1xo.dll
  main.c               DllMain and start-up order
  component/           one file per feature (console, overlay.cpp, match, fastdl, cef, scaleform, ...)
  game/                engine addresses and calls (QA and 3.19)
  utils/               call-site patching, fault-tolerant memory reads
src/launcher/          r1xo.exe (window, profiles, INI, game preparation, backend start)
src/versionproxy/      r1-version.dll (VERSION.dll proxy that loads the mod DLLs)
src/iips/              r1-iips.dll (runs 3.19 without administrator rights)
src/common/            branding macros, version, compatibility number
deps/imgui/            Dear ImGui 1.92.7 (MIT) with the DX9 and Win32 backends
backend/               local Demonware services (auth, lobby, store, rewards, friends, matchmaking, master)
backend/deploy/        example systemd unit, Caddyfile and smoke test for a public master
mods/                  GSC mods served to the dedicated server (r1dbg ships with release builds)
data/                  game-derived tables and seeds; not in git (data/README.md)
branding/r1xo/         icons, banners and the asset generator
assets/launcher/       launcher skins (loose BMPs shipped beside r1xo.exe)
site/                  static project website (GitHub Pages)
tools/data/            generators for data\ (most read a running client with Frida)
tools/net/             packet and snapshot decoders, rcon, UDP listener
tools/dev/             test loops, injectors, capture helpers
tools/scaleform_preview/  GFX/IWI viewer for loose Scaleform files
docs/                  client reference (CLIENT.md) and architecture (ARCHITECTURE.md)
```

Engine addresses are IDA addresses (base `0x400000`) rebased at runtime; 3.19 and QA addresses have separate
tables (`engine_map_319.h`, `engine_map.h`).

## Development

- **Build**: `build.bat` (Release), `build.bat debug`, `build.bat dll dev1_` (only the DLL, renamed, for testing
  while another copy is loaded), `build.bat deploy [folder]` (Release + copy into a game folder).
- **Tests**: `cd backend && uv run --with cryptography python -m unittest discover -s tests -v`.
- **CI**: `.github/workflows/build.yml` builds Release and Debug, runs the backend tests, checks the compatibility
  number (`tools/check_compat.py`) and packages the release; a `v*` tag opens a draft release.
- **Hooks and commands**: [docs/CLIENT.md](docs/CLIENT.md) is the reference; new engine offsets go in the address
  tables with a comment naming the observation.

## Credits

- [iw4x](https://github.com/iw4x/iw4x-client) — research, movement dvars and the controller design
- [CoD4x](https://github.com/callofduty4x/CoD4x_Server) — the dedicated server lineage
- Ember Forge — third-party 3.19 platform observed for protocol behaviour (no code included)
- [Dear ImGui](https://github.com/ocornut/imgui) — console, server browser, overlays
- [JPEXS FFDec](https://github.com/jindrapetrik/jpexs-decompiler) — Scaleform frontend research

## License

GPL-3.0, see [LICENSE](LICENSE). Dear ImGui is MIT ([deps/imgui/LICENSE.txt](deps/imgui/LICENSE.txt)); premake is
BSD-3-Clause ([tools/premake-license.txt](tools/premake-license.txt)). Third-party code and its licensing are listed
in [NOTICE.md](NOTICE.md). Call of Duty Online and its assets belong to Activision and Tencent; this repository
contains none of them.
