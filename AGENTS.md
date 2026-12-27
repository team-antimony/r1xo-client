# AGENTS.md — `r1xo-client`

Client-side guide for `r1xo-client` (custom PC client mod, launcher, and local backend for **Call of Duty: Online**, 32-bit Windows). Read the workspace guide first ([`../../AGENTS.md`](../../AGENTS.md)) and commit/changelog rules ([`../../CONTRIBUTING.md`](../../CONTRIBUTING.md)); this file covers client-specific conventions only.

## 1. Target Platform, ABI & Binary Patching

- **32-bit x86 Windows (`Win32`)**: MSVC toolchain, static CRT, MBCS character set. Prefer C for hooks/patches/Win32; use C++ selectively (e.g. Dear ImGui / D3D9 overlay).
- **Multi-build awareness**: CoDOL builds (QA vs retail 3.19) differ in addresses, struct sizes, and offsets. Parameterize build-specific addresses behind runtime build detection.
- **Safe hooking**: Rebase IDA (`0x400000`) VAs against the loaded module base; verify expected bytes/call targets before patching (abort and log on mismatch); restore `VirtualProtect` and call `FlushInstructionCache`.
- **Document low-level assumptions**: Next to any engine address, offset, bitfield, or XOR'd table, note the target build, symbol name, calling convention, and byte offset.
- **Thread affinity & hot paths**: Engine API, dvar/command registration, and gameplay state belong on mainthread; D3D9/overlay on render thread. Never block on disk I/O or sync log flushes per frame/shot/packet.

## 2. Component Design & Client–Server Contract

- **Self-contained components**: Isolate features with explicit registration, init, per-frame update, and shutdown/reset hooks. Reset server-overridden state/dvars cleanly on disconnect.
- **Conservative defaults & naming**: Keep stock gameplay as default unless enabled by the user or server. Reuse IW/IW4x dvar names (`bg_*`, `cg_*`, `player_*`, `sv_*`) for backports; use a consistent project prefix for custom commands/dvars.
- **Wine / Proton friendliness**: Keep utility UIs lightweight (plain Win32/GDI) with no UAC elevation requirements.
- **Server weapon contract**: Default `r1xo-server` runs 3.19 `PM_Weapon` (`bg_weaponDispatch 0`) and emits `codol_319NativeWeapons\1` in serverinfo, which `checksum.c` uses to turn `cx_weappredict` off. Serverinfo is sent once per gamestate; do not add client workarounds for mid-match `bg_weaponDispatch` flips.
- **TDM kill-limit contract (protected baseline, `r1xo-client#1`)**: `backend/local_auth/matchmaking319.py` passes `set scr_war_scorelimit <n>` directly for `war` (matching `r1xo-server`'s 1 pt/kill TDM baseline). Keep this unmodified without explicit §2 approval.
- **Legacy overlays**: `bg_legacyTimings`, `bg_legacyAnims`, `bg_legacyDoubleTap` write the same 3.19 definition offsets in server and client (`legacy_anims.c`); keep both in lockstep.
- **Cheat gating**: Visual/mechanical aids (collision x-ray, strafe HUD, path trails, third-person) must stay gated behind `game_cheats_allowed()` (`sv_cheats 1`).

## 3. Code Style & Git Specifics

- **Formatting**: UTF-8, `LF` for C/C++/headers/scripts/docs, `CRLF` for `.ps1`/`.cmd`/`.bat`. 4 spaces for C/C++ (120-char soft limit); tabs for Lua build scripts.
- **Git**: Cut task branches from `dev/r1xo-client` per [`../../AGENTS.md`](../../AGENTS.md) §6. `tools/check_commit_style.py` runs via `commit-msg` hook and CI—never bypass. Never push `dev/*`, `wip/*`, or `release/*` to the public `r1xo` mirror.
- **Website (`site/`)**: Moved to `src/r1xo-hub/site/` — see `../r1xo-hub/AGENTS.md`.
