# r1xo

<img src="branding/r1xo/r1xo-logo.png" alt="r1xo" width="150" align="right">

r1xo is a custom client for **Call of Duty: Online** (targeting the final retail release, `3.19.26.22`, build `1649370`). It launches the retail
client, patches it at runtime, and replaces the shut-down Tencent services with a local backend so the game boots,
logs in, keeps its menus, unlocks, chat and stats, and plays on private or LAN servers.

> [!IMPORTANT]
> r1xo ships **no game files**. You supply your own clean retail Call of Duty: Online installation; this
> repository contains no executables, zones, fastfiles or extracted assets, and does not tell you where to get
> them. r1xo is not affiliated with, authorized, or endorsed by Activision or Tencent.

**Pre-release status:** `r1xo` is unfinished pre-release software under active development. Releases follow unified
SemVer `0.x.y`; see [CHANGELOG.md](CHANGELOG.md), [GitHub Releases](https://github.com/team-antimony/r1xo-client/releases),
and the [online documentation](https://r1xo.imaginary.network/docs). The lobby, rooms and match start, store, daily
challenges, friends, chat, unlocks, stats and FastDL work; menu entries that have no backend (supply drops, crafting,
theater, esports) are hidden by default (`ui_hide_unsupported=1`).

## How it works

`r1xo.exe` ([r1xo-launcher](https://github.com/team-antimony/r1xo-launcher), separate native Rust + `tao`/`wry` WebView repository) manages staging in `C:\ProgramData\r1xo` (or OS equivalent),
fetches independent **Launcher**, **Client**, and **Server** updates, verifies your retail
executable, prepares the game folder, and starts the backend; `r1xo.dll` patches the retail client at
runtime; `r1-iips.dll` provides administrator-free IIPS support; `r1-version.dll` loads the mod DLLs in-process;
and `backend/` provides the local Demonware services and master. See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## Features

- **Launcher** ([r1xo-launcher](https://github.com/team-antimony/r1xo-launcher)): cross-platform native WebView launcher (Windows `x86_64`/`x86`, Linux
  `x86_64`/`aarch64`, macOS `aarch64`) with zero background console window in GUI mode. Download it from
  [r1xo.imaginary.network/download](https://r1xo.imaginary.network/download) or
  [team-antimony/r1xo-launcher](https://github.com/team-antimony/r1xo-launcher/releases). On the **Play**
  screen, pick your clean retail **Game Directory** (`Browse…` + `Re-check`). **Releases** checks the release
  channel (`release` / `beta`) on startup for independent **Launcher**, **Client**, and **Server** updates.
  **Settings** exposes gameplay/network, Steam/Discord integrations, player toggles (`ui_theme`,
  `ui_hide_unsupported`, `client_disable_cef`, `input_raw`, `input_gamepad`), and TOML theme packs (`themes/*.toml`).
  Staging/backend paths are controlled via CLI flags and environment variables (`--staging-dir`/`R1XO_STAGING_DIR`,
  `--game-dir`/`R1XO_GAME_DIR`, `--master`/`R1XO_MASTER`, `--manifest-url`/`R1XO_MANIFEST_URL`, `--no-auto-update`,
  `--wine`/`R1XO_WINE`).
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
- **Diagnostics & social**: snapshot/prediction telemetry (`cx_snap`, `cx_wlog`, `cx_predlog`), configstring tools
  (`cx_cs`, `cx_ncs319`), menu scene and gametype-zone replacements, Discord rich presence, optional Steamworks
  friends/presence adapter, controller support with DualSense/DualShock USB/Bluetooth, and cheats-gated debug views
  (strafe HUD, collision, path trail, DevGui).
- **GSC mods** on the dedicated server (`cx_mod r1dbg`, `cx_mod add <name>`); release builds ship `mods/r1dbg`.
- **CEF off** (`client_disable_cef=1` in `r1xo.ini`): skips the retail client's embedded Chromium for a leaner process.

Every command, dvar and hook is documented in [docs/CLIENT.md](docs/CLIENT.md); how the parts fit is in
[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## Requirements

- Your own clean retail **Call of Duty: Online** (`3.19.26.22`, build `1649370`) installation.
- Windows for the client (Linux via Steam Proton, Lutris or Wine works for the launcher and game).
- For building from source: Visual Studio 2022 (or Build Tools) C++ x86 tools, and Python 3 with
  [uv](https://github.com/astral-sh/uv) for backend tests. (The native Rust launcher lives in
  [team-antimony/r1xo-launcher](https://github.com/team-antimony/r1xo-launcher).)

## Quick start

1. **Download or build**:
   - **Players**: download the launcher from [r1xo.imaginary.network/download](https://r1xo.imaginary.network/download),
     run `r1xo.exe`, install **r1xo Client** in the **Releases** tab, and select your **Game Directory** on the
     **Play** tab. See the [Client Quick-Start Guide](https://r1xo.imaginary.network/install). Standalone
     `r1xo-client-*.zip` payloads (without `r1xo.exe`) are also published on
     [team-antimony/r1xo-client](https://github.com/team-antimony/r1xo-client/releases); dedicated server archives
     are distributed via the website and launcher.
   - **Developers**:

   ```
   build.bat                                # 32-bit mod DLLs -> build\bin\Win32\Release\ (r1xo.dll, r1-iips.dll, r1-version.dll)
   build.bat debug                          # Debug mod DLLs -> build\bin\Win32\Debug\
   ```

   To build the native WebView launcher from source, see [team-antimony/r1xo-launcher](https://github.com/team-antimony/r1xo-launcher#building).

2. **Create the local certificate** (only when building from source without a staged `pki319`):

   ```
   cd backend
   uv run --with cryptography python make_ca.py
   mkdir ..\build\pki319\pki
   copy pki\*.pem ..\build\pki319\pki\
   ```

## Configuration

`r1xo.ini` (`[r1xo]`, `schema=1`) and `launcher.json` live in the OS staging directory (`C:\ProgramData\r1xo` on
Windows, with `%LOCALAPPDATA%\r1xo` fallback if ProgramData is non-writable; `/var/lib/r1xo` or `~/.local/share/r1xo`
on Linux; `/Library/Application Support/r1xo` or `~/Library/Application Support/r1xo` on macOS). The full reference
is in [docs/CLIENT.md](docs/CLIENT.md).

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
| [docs/STEAM.md](docs/STEAM.md) | optional 64-bit Steamworks adapter (friends, presence, lobby invites) |
| [CHANGELOG.md](CHANGELOG.md) | user-visible changes by release |

## Building

### Launcher (`r1xo-launcher`)

The cross-platform Rust WebView launcher lives in its own public repository:
[team-antimony/r1xo-launcher](https://github.com/team-antimony/r1xo-launcher#building).

### Client Mod DLLs (`r1xo.dll`, `r1-iips.dll`, `r1-version.dll`)

- **Prerequisites**: Visual Studio 2022 or Build Tools with C++ x86 (`vcvars32.bat`) and Python 3 + `uv` for backend tests.

```bat
build.bat                 REM Release -> build\bin\Win32\Release\
build.bat debug           REM Debug   -> build\bin\Win32\Debug\
generate.bat              REM Write build\r1-mod.sln for Visual Studio
```

## Development

- **Build**: `build.bat` (Release), `build.bat debug`, `build.bat dll dev1_` (only the DLL, renamed, for testing
  while another copy is loaded), `build.bat deploy [folder]` (Release + copy into a game folder).
- **Tests**: `cd backend && uv run --with cryptography python -m unittest discover -s tests -v`.
- **CI**: `.github/workflows/build.yml` builds Release and Debug, runs the backend tests, checks the compatibility
  number (`tools/check_compat.py`) and packages the release; a `vX.Y.Z` tag publishes a GitHub Release with `SHA256SUMS.txt`.
- **Hooks and commands**: [docs/CLIENT.md](docs/CLIENT.md) is the reference; new engine offsets go in the address
  tables with a comment naming the observation.

## Credits

- [iw4x](https://github.com/iw4x/iw4x-client) — research, movement dvars and the controller design
- [CoD4x](https://github.com/callofduty4x/CoD4x_Server) — the dedicated server lineage
- [Dear ImGui](https://github.com/ocornut/imgui) — console, server browser, overlays
- [JPEXS FFDec](https://github.com/jindrapetrik/jpexs-decompiler) — Scaleform frontend research

## License

GPL-3.0, see [LICENSE](LICENSE). Dear ImGui is MIT ([deps/imgui/LICENSE.txt](deps/imgui/LICENSE.txt)); premake is
BSD-3-Clause ([tools/premake-license.txt](tools/premake-license.txt)). Third-party code and its licensing are listed
in [NOTICE.md](NOTICE.md). Call of Duty Online and its assets belong to Activision and Tencent; this repository
contains none of them.
