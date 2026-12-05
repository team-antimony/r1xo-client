# r1xo

<img src="branding/r1xo/r1xo-logo.png" alt="r1xo" width="150" align="right">

r1xo is a custom client for **Call of Duty: Online 3.19.26.22** (retail, build `1649370`). It launches the retail
client, patches the retail client at runtime, and replaces the shut-down Tencent services with a local backend so the game boots,
logs in, keeps its menus, unlocks, chat and stats, and plays on private or LAN servers.

> [!IMPORTANT]
> r1xo ships **no game files**. You need your own clean copy of the Call of Duty: Online 3.19.26.22 client; this
> repository contains no executables, zones, fastfiles or extracted assets, and does not tell you where to get
> them. r1xo is not affiliated with, authorized, or endorsed by Activision or Tencent.

**Status: 0.1.0 (beta 1).** Versions are SemVer 2.0.0 (`0.1.0`, pre-releases `0.1.0-dev.<build>`);
see [CHANGELOG.md](CHANGELOG.md).
The lobby, rooms and match start, store, daily challenges, friends, chat, unlocks, stats and FastDL work. The
menu buttons that still have no backend (supply drops, crafting, theater, esports) are hidden by default
(`ui_hide_unsupported=1`).

## How it works

`r1xo.exe` prepares the retail client and starts the backend; `r1xo.dll` patches the retail client at runtime;
`r1-iips.dll` provides administrator-free IIPS support; `r1-version.dll` loads the mod DLLs in-process; and
`backend/` provides the local Demonware services and master. See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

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
- **FastDL**: servers can advertise `r1_fastdl`, and r1xo downloads missing maps/mods over HTTP(S) before
  joining, verifying SHA-256 from `manifest.json`.
- **3.19 tools**: snapshot/prediction telemetry (`cx_snap`, `cx_wlog`, `cx_predlog`), configstring tools
  (`cx_cs`, `cx_ncs319`), menu scene and gametype-zone replacements, Discord rich presence, controller support
  with DualSense/DualShock USB/Bluetooth, and cheats-gated debug views (strafe HUD, collision, path trail, DevGui).
- **GSC mods** on the dedicated server (`cx_mod r1dbg`, `cx_mod add azza`); release builds ship `mods/r1dbg`.
- **CEF off** (`client_disable_cef=1` in `r1xo.ini`): skips the retail client's embedded Chromium for a leaner process.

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

The launcher starts the backend and waits for it before launching the retail client. Certificate, publisher and
backend details are in [docs/CLIENT.md](docs/CLIENT.md).

## Configuration

`r1xo.ini` beside `r1xo.exe` is the active profile. The launcher writes defaults and documents every key; the
full reference is in [docs/CLIENT.md](docs/CLIENT.md).

## Servers

The dedicated server is [r1xo-server](https://github.com/team-antimony/r1xo-server), a separate AGPL-3.0
repository (`codoMP_319.exe`). Join through the server browser (F6), `cx_match <ip> [port] [password]`, or host a
room and press Ready. See [docs/CLIENT.md](docs/CLIENT.md) for hosting and rcon.

## Documentation

| Document | Contents |
|---|---|
| [docs/CLIENT.md](docs/CLIENT.md) | commands, dvars, hooks and engine behaviour |
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | how the components fit and start-up order |
| [docs/COMPATIBILITY.md](docs/COMPATIBILITY.md) | client/server compatibility and the `r1_compat` number |
| [CHANGELOG.md](CHANGELOG.md) | user-visible changes by release |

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
