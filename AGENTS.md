# AGENTS.md — `r1xo-client`

Client-side guide for `r1xo-client` (32-bit Windows client mod, launcher, and local Demonware backend for **Call of Duty: Online 3.19.26.22**). Read [../../AGENTS.md](../../AGENTS.md) first for charter (§1), deliberate code & protected 3.19 baselines (§2), git workflow (§6), and [../../docs/SERVER-VERIFICATION.md](../../docs/SERVER-VERIFICATION.md) for verification gates (`sh ../../tools/verify.sh --client-only`). This file covers client-specific conventions only.

## 1. Target Platform, ABI & Binary Patching

- **32-bit x86 Windows (`Win32`)**: MSVC toolchain, static CRT, MBCS character set. Prefer C for hooks/patches/Win32; use C++ selectively (e.g. Dear ImGui / D3D9 overlay).
- **Release compiler invariants (do not revert)**: keep `premake5.lua` Release `linktimeoptimization "On"`, `rtti "Off"`, `buildoptions { "/Gw" }`, non-StaticLib `/OPT:REF /OPT:ICF`, `imgui` `exceptionhandling "Off"` + `floatingpoint "Fast"`, and PNG-compressed `.ico` assets. Keep `/fp:precise` on gameplay/prediction hooks, and avoid adding SEH `__try` inside inner per-frame/per-entity loops (x86 `__try` inhibits LTCG inlining).
- **Multi-build awareness**: CoDOL builds (QA vs retail 3.19) differ in addresses, struct sizes, and offsets. Parameterize build-specific addresses behind runtime build detection.
- **Safe hooking**: Rebase IDA (`0x400000`) VAs against the loaded module base; verify expected bytes/call targets before patching (abort and log on mismatch); restore `VirtualProtect` and call `FlushInstructionCache`.
- **Document low-level assumptions**: Next to any engine address, offset, bitfield, or XOR'd table, note the target build, symbol name, calling convention, and byte offset.
- **Thread affinity & hot paths**: Engine API, dvar/command registration, and gameplay state belong on mainthread; D3D9/overlay on render thread. Never block on disk I/O or sync log flushes per frame/shot/packet.

## 2. Component Design & Client–Server Contract

- **Self-contained components**: Isolate features with explicit registration, init, per-frame update, and shutdown/reset hooks. Reset server-overridden state/dvars cleanly on disconnect.
- **Conservative defaults & naming**: Keep stock gameplay as default unless enabled by the user or server. Reuse IW/IW4x dvar names (`bg_*`, `cg_*`, `player_*`, `sv_*`) for backports; use a consistent project prefix for custom commands/dvars.
- **Wine / Proton friendliness**: Keep utility UIs lightweight (plain Win32/GDI) with no UAC elevation requirements.
- **Server weapon contract**: Default `r1xo-server` runs 3.19 `PM_Weapon` (`bg_weaponDispatch 0`) and emits `codol_319NativeWeapons\1` in serverinfo, which `checksum.c` uses to turn `cx_weappredict` off. Serverinfo is sent once per gamestate; do not add client workarounds for mid-match `bg_weaponDispatch` flips.
- **Legacy overlays**: `bg_legacyTimings`, `bg_legacyAnims`, `bg_legacyDoubleTap` write the same 3.19 definition offsets in server and client (`legacy_anims.c`); keep both in lockstep.
- **Cheat gating**: Visual/mechanical aids (collision x-ray, strafe HUD, path trails, third-person) must stay gated behind `game_cheats_allowed()` (`sv_cheats 1`).

## 3. Code Style, Verification & Git Specifics

- **Formatting**: UTF-8, `LF` for C/C++/headers/scripts/docs, `CRLF` for `.ps1`/`.cmd`/`.bat`. 4 spaces for C/C++ (120-char soft limit); tabs for Lua build scripts.
- **Verification**: Run `sh ../../tools/verify.sh --client-only --client-dir "$PWD"` (runs `tools/check_compat.py` + full `backend/tests` including `test_baseline_319.py`) and `build.bat` for C/C++ changes.
- **Git**: Cut task branches from `dev/r1xo-client` per [../../AGENTS.md](../../AGENTS.md) §6. `tools/check_commit_style.py` runs via `commit-msg` hook and CI—never bypass. Never push `dev/*`, `wip/*`, or `release/*` to the public `r1xo` mirror.
- **Website (`site/`)**: Lives in `src/r1xo-hub/site/` — see `../r1xo-hub/AGENTS.md`.
