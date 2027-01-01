# r1xo

<img src="branding/r1xo/r1xo-logo.png" alt="r1xo" width="150" align="right">

Custom client for **Call of Duty: Online** (`3.19.26.22`, build `1649370`). It launches your retail game, patches it at runtime, and replaces the shut-down Tencent services with a local backend — so menus, unlocks, chat, stats, and private or LAN servers all work.

> [!IMPORTANT]
> **No game files included.** Supply your own clean retail Call of Duty: Online installation. This repository contains no executables, zones, fastfiles, or extracted assets, and does not link to them. r1xo is not affiliated with, authorized by, or endorsed by Activision or Tencent.

> [!NOTE]
> **Pre-release software:** r1xo is under active development (SemVer `0.x.y`). Lobby, rooms, matches, store, daily challenges, friends, chat, unlocks, stats, and FastDL work today. Menus without a backend (supply drops, crafting, theater, esports) are hidden by default (`ui_hide_unsupported=1`). See [CHANGELOG.md](CHANGELOG.md), [GitHub Releases](https://github.com/team-antimony/r1xo-client/releases), and the [online docs](https://r1xo.imaginary.network/docs).

## Quick start (players)

1. **Download the launcher:** Grab `r1xo.exe` from [r1xo.imaginary.network/download](https://r1xo.imaginary.network/download) (or [r1xo-launcher Releases](https://github.com/team-antimony/r1xo-launcher/releases)).
2. **Install the client:** Open `r1xo.exe`, go to **Releases**, and install **r1xo Client** (plus **r1xo Dedicated Server** if you want local Custom Games).
3. **Pick your game folder:** On the **Play** tab, select your clean retail **Game Directory** (`Browse…` + `Re-check`).
4. **Launch and play:** Click **PLAY CLIENT**, then press `F6` for the Server Browser or `` ` `` for the console (`cx_match <ip> [port] [password]`).

Need step-by-step screenshots or Linux/Proton notes? See the [Client Quick-Start Guide](https://r1xo.imaginary.network/docs/install).

## How the pieces fit

| Component | Role |
|---|---|
| `r1xo.exe` ([r1xo-launcher](https://github.com/team-antimony/r1xo-launcher)) | Native Rust WebView launcher. Manages staging, updates, retail PE verification, and backend startup. |
| `r1-version.dll` | In-process proxy that loads the mod DLLs before the game starts. |
| `r1-iips.dll` | Administrator-free IIPS shim. |
| `r1xo.dll` | Runtime patches for console, ImGui overlays, chat, input, FastDL, and lobby/match fixes. |
| `backend/` | Local Demonware replacement (auth, lobby, store, friends, master). |

For the full startup sequence, see [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## Key features

- **Cross-platform launcher:** Native WebView UI (`r1xo-launcher`) for Windows (`x86_64`/`x86`), Linux (`x86_64`/`aarch64`), and macOS (`aarch64`) with zero background console window, independent Launcher/Client/Server updates, and custom TOML theme packs (`themes/*.toml`).
- **In-game console & overlays:** Drop-down console (`` ` ``) with Tab completion and history, plus ImGui overlays for the **Server Browser (`F6`)**, **Stats Panel (`F7`)**, and **DevGui (`F8`)**.
- **Join or host anywhere:** Browse servers from the master, direct-connect with `cx_match <ip> [port] [password]`, run admin commands via `cx_rcon`, or spin up on-demand Custom Games (`game_server=auto` with `codoMP_319`).
- **Offline profile & progression:** Skips first-run onboarding, unlocks items and levels, and displays level, prestige, COD points, and coins in the stats overlay.
- **Chat & color codes:** Sends `say` / `say_team` directly to the game server and supports IW4x-style color codes in names and chat.
- **HTTP(S) FastDL:** Automatically downloads missing maps and mods advertised via `r1_fastdl`, verifying SHA-256 hashes from `manifest.json`.
- **Input, social & diagnostics:** Raw mouse input, native Xbox/DualSense/DualShock 4 controllers, Discord Rich Presence, optional 64-bit Steamworks friends/presence/P2P adapter, telemetry (`cx_snap`, `cx_wlog`, `cx_predlog`), and cheats-gated movement visuals.
- **Server-side GSC mods:** Manage server script mods via `cx_mod r1dbg` / `cx_mod add <name>` (release builds ship `mods/r1dbg`).
- **Optional CEF disable:** Set `client_disable_cef=1` in `r1xo.ini` to skip the retail embedded Chromium browser for a leaner process.

Every command, dvar, and hook is documented in [docs/CLIENT.md](docs/CLIENT.md).

## Requirements

- **Players:** Clean retail **Call of Duty: Online** (`3.19.26.22`, build `1649370`) on Windows (or Linux via Steam Proton, Lutris, or Wine).
- **Developers:** Visual Studio 2022 (or Build Tools) with C++ x86 tools (`vcvars32.bat`), plus Python 3 and [uv](https://github.com/astral-sh/uv) for backend tests.

## Configuration & staging

`r1xo.ini` (`[r1xo]`, `schema=1`) and `launcher.json` live in your OS staging folder:

- **Windows:** `C:\ProgramData\r1xo` (falls back to `%LOCALAPPDATA%\r1xo` if read-only)
- **Linux:** `/var/lib/r1xo` or `~/.local/share/r1xo`
- **macOS:** `/Library/Application Support/r1xo` or `~/Library/Application Support/r1xo`

Override paths or behavior with launcher flags (`--staging-dir`, `--game-dir`, `--master`, `--manifest-url`, `--no-auto-update`, `--wine`). Full key reference: [docs/CLIENT.md](docs/CLIENT.md).

## Dedicated servers

The dedicated server lives in [r1xo-server](https://github.com/team-antimony/r1xo-server) (`AGPL-3.0-or-later`, `codoMP_319.exe`). Join via the Server Browser (`F6`), `cx_match`, or by hosting a Custom Game room. See [docs/CLIENT.md](docs/CLIENT.md) for hosting and RCON details.

## Documentation

| Document | What it covers |
|---|---|
| [docs/CLIENT.md](docs/CLIENT.md) | Commands, dvars, hooks, and engine behavior |
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | Component boundaries and startup order |
| [docs/COMPATIBILITY.md](docs/COMPATIBILITY.md) | Client/server protocol contract (`r1_compat`) |
| [docs/STEAM.md](docs/STEAM.md) | Optional 64-bit Steamworks adapter (friends, presence, lobbies, P2P) |
| [CHANGELOG.md](CHANGELOG.md) | User-visible changes by release |

## Build from source

> [!TIP]
> Looking to build the native Rust launcher? It lives in [team-antimony/r1xo-launcher](https://github.com/team-antimony/r1xo-launcher#building).

### 1. Build the 32-bit client mod DLLs

```bat
build.bat                 REM Release -> build\bin\Win32\Release\ (r1xo.dll, r1-iips.dll, r1-version.dll)
build.bat debug           REM Debug   -> build\bin\Win32\Debug\
generate.bat              REM Generate build\r1-mod.sln for Visual Studio
```

Other handy targets: `build.bat dll dev1_` (renamed DLL for side-by-side testing) and `build.bat deploy [folder]` (Release build + copy into a game folder).

### 2. Generate local TLS certificates (only if running without a staged `pki319`)

```bat
cd backend
uv run --with cryptography python make_ca.py
mkdir ..\build\pki319\pki
copy pki\*.pem ..\build\pki319\pki\
```

### 3. Run tests & checks

```bat
cd backend
uv run --with cryptography python -m unittest discover -s tests -v
```

CI (`.github/workflows/build.yml`) builds Release and Debug, runs backend unit tests, verifies `tools/check_compat.py`, and packages releases with `SHA256SUMS.txt` on `vX.Y.Z` tags.

## Credits

- [iw4x](https://github.com/iw4x/iw4x-client) — engine research, movement dvars, and controller design
- [CoD4x](https://github.com/callofduty4x/CoD4x_Server) — dedicated server lineage
- [Dear ImGui](https://github.com/ocornut/imgui) — console, server browser, and overlays
- [JPEXS FFDec](https://github.com/jindrapetrik/jpexs-decompiler) — Scaleform frontend research

## License

Licensed under `GPL-3.0` ([LICENSE](LICENSE)). Dear ImGui is MIT ([deps/imgui/LICENSE.txt](deps/imgui/LICENSE.txt)); Premake is BSD-3-Clause ([tools/premake-license.txt](tools/premake-license.txt)). See [NOTICE.md](NOTICE.md) for all third-party notices. Call of Duty: Online and its assets belong to Activision and Tencent; this repository contains none of them.
