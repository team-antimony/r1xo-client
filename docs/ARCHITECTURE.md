# r1xo architecture

How the parts fit, for someone extending r1xo. For the command and hook reference see
[CLIENT.md](CLIENT.md); for build and run see the [README](../README.md).

## The parts

```
r1xo.exe  (r1xo-launcher)  ProgramData staging, release updates, PE retail check, backend/game launch
r1xo.dll  (runtime patch)  patches the retail client: console, UI, rooms, joining
backend/  (local Demonware) auth, lobby, store, rewards, friends, matchmaking, publisher files, server list master
r1xo-server (separate repo) the native dedicated server a match runs on (codoMP_319.exe)
```

The retail client normally talks to Tencent's Demonware services. Those are gone, so `backend/` stands in for them
on loopback: the launcher points the game's Demonware endpoints at `127.0.0.1`, the backend answers auth and the
lobby, and a match is played on a `codoMP_319` from r1xo-server, on this PC or another one. r1xo ships none of the
game's own files — you supply a clean 3.19.26.22 install (see the README).

## Start-up and join, at a glance

1. `r1xo.exe` ([team-antimony/r1xo-launcher](https://github.com/team-antimony/r1xo-launcher), native Rust + `tao`/`wry` WebView) checks the latest tagged GitHub Releases (with Cloudflare R2 fallback)
   for independent Launcher, Client, and Server updates, stages payloads under `C:\ProgramData\r1xo` (or OS
   equivalent), verifies your retail `3.19.26.22` (`1649370`) executable (rejecting unpacked binaries), starts the
   backend, installs the `version.dll` proxy (which loads `r1-iips.dll` + `r1xo.dll` in-process before the packer's
   entry point runs) and launches the retail client.
2. `r1xo.dll` applies the offline profile (playerdata, unlock, stats overlay), skips onboarding, and draws the
   console and server browser.
3. `cx_match` / `cx_room` / `cx_start` drive the lobby's own StartGame path. The backend starts (or reuses) a
   `codoMP_319` on the room's map and mode, or uses the dedicated server from `game_server_319`; a local server
   reads the backend's security key from `backend\state\securitykey.bin`, a remote one answers `getmatchkey`
   (`backend/local_auth/matchkey.py`). The client then opens its bdDTLS association to that server
   (`127.0.0.1:28960` by default) and the match is ordinary gameplay.

## Research as code

The engine was reverse-engineered; those findings live in the source, not in side notes:

- **`src/client/game/engine_map.h`** — the general engine API (commands, dvars, errors, assets, onboarding) as
  named `EA_*` address constants with a one-line comment each. Reference for anyone extending the mod.
- **`src/client/game/game.h`** — the shared engine access the mod actually calls (`VA_*` constants + helpers),
  plus the rebasing macro `A()`. Every address is an IDA address (base `0x400000`) rebased at runtime, because
  the image relocates.
- **Convention:** an address only one component uses is named in that component (e.g. the dvar-register macros in
  `component/movement.c`); genuinely shared API lives in `game.h`; the broader reference catalog is `engine_map.h`.

## Components

`src/client/component/` is one file per feature — console, overlay (Dear ImGui), server browser, movement dvars,
playerdata, unlock, stats overlay, onboarding, loose Scaleform UI, direct connect, match/room/start, fps, turn
speed, name, rcon, and the start-up plumbing. `src/client/utils/` holds call-site patching (`hook.c`) and
fault-tolerant memory reads (`memory.c`). `src/launcher/` is the exe; `src/common/version.h` the version.

## Tools and data

`tools/data` generates the tables in `data/` (most read a running client with Frida), `tools/net` decodes and
sends packets, `tools/dev` holds the test loops (including `run_native.ps1`, which starts a `codoMP_319`).

## What is game-derived and stays out

Nothing from the game is in the repo: no executables, fastfiles, zones, Scaleform movies or decompiled AS3, and no
game-derived tables — `data/` is regenerated from your own running client (see `data/README.md`). Unpacking the game
and anything that reads a key from, or patches, the game binary are left to the user and are not covered here.
