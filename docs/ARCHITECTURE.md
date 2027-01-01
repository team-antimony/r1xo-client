# r1xo Architecture

A quick map of how r1xo's parts fit together, written for contributors extending the client.

- **Commands, dvars & hooks:** [docs/CLIENT.md](CLIENT.md)
- **Building & running:** [README.md](../README.md)

## System overview

The retail client expects Tencent's shut-down Demonware services. r1xo replaces them on `127.0.0.1` so the game boots cleanly and plays matches on `codoMP_319.exe` (local or remote).

| Component | Repo / Path | Responsibility |
|---|---|---|
| `r1xo.exe` | [r1xo-launcher](https://github.com/team-antimony/r1xo-launcher) | ProgramData staging, release updates, retail PE check, backend & game launch |
| `r1xo.dll` | `src/client/` | Runtime patches: console, ImGui overlays, rooms, joining, input, FastDL |
| `backend/` | `backend/local_auth/` | Local Demonware services (auth, lobby, store, rewards, friends, matchmaking, master) |
| `r1xo-server` | [r1xo-server](https://github.com/team-antimony/r1xo-server) | Native 3.19 dedicated server (`codoMP_319.exe`) |

## Startup & join flow

1. **Stage & verify (`r1xo.exe`):** Checks GitHub Releases (with Cloudflare R2 fallback) for independent Launcher, Client, and Server updates, stages payloads under `C:\ProgramData\r1xo` (or OS equivalent), and verifies your retail `3.19.26.22` (`1649370`) binary (rejecting unpacked executables).
2. **Launch & inject (`r1-version.dll`):** Starts the local backend, installs `version.dll` (which loads `r1-iips.dll` and `r1xo.dll` in-process before the packer's entry point), and launches the retail client.
3. **Patch runtime (`r1xo.dll`):** Applies offline profile data (playerdata, unlocks, stats overlay), skips onboarding, and initializes the console and server browser.
4. **Match handoff (`backend/` + `codoMP_319`):** `cx_match`, `cx_room`, and `cx_start` trigger the lobby's `StartGame` flow.
   - **Local server:** Reads the backend's security key from `backend\state\securitykey.bin`.
   - **Remote server:** Answers `getmatchkey` (`backend/local_auth/matchkey.py`).
   - The client then opens its `bdDTLS` session (`127.0.0.1:28960` by default) and plays normally.

## Codebase layout

- **Reverse-engineered addresses (kept as code, not side notes):**
  - `src/client/game/engine_map.h` — Broad engine API catalog (`EA_*` constants with one-line comments).
  - `src/client/game/game.h` — Shared engine calls (`VA_*` constants + helpers) and the runtime rebasing macro `A()` (IDA base `0x400000`).
  - **Rule of thumb:** Single-component addresses stay in that component; shared engine APIs live in `game.h`; reference-only addresses live in `engine_map.h`.
- **Feature components (`src/client/component/`):** One file per feature (console, ImGui overlay, server browser, movement dvars, playerdata, unlocks, stats, onboarding, Scaleform UI, direct connect, rooms, FPS, input, RCON, startup plumbing).
- **Low-level utilities (`src/client/utils/`):** Call-site patching (`hook.c`) and fault-tolerant memory reads (`memory.c`).
- **Versioning (`src/common/version.h`):** Single source for client version strings.
- **Dev tools (`tools/`):**
  - `tools/data/` — Generates tables in `data/` (mostly from a running client via Frida).
  - `tools/net/` — Packet decoders and test senders.
  - `tools/dev/` — Local dev loops (including `run_native.ps1` for `codoMP_319`).

## What stays out of this repo

No retail or game-derived files belong here: no executables, fastfiles, zones, Scaleform movies, decompiled AS3, or game-derived tables (`data/` is regenerated from your own running client — see [data/README.md](../data/README.md)). Binary unpacking and key extraction are left to the user and are out of scope.
