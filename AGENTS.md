# AGENTS.md

## What This Project Is

This codebase is a custom PC client modification, launcher, and supporting service ecosystem for **Call of Duty: Online** (an IW-engine derivative targeting 32-bit Windows). It follows the lineage and design philosophy of community Call of Duty clients such as **IW4x**, **Plutonium**, and **H1-mod**.

Its core goals are to extend Call of Duty: Online and its underlying engine for long-term preservation, custom play, and modding:

- **Dedicated Server & Private Play**: Enable private, LAN, and community-hosted dedicated servers independent of discontinued official online services—covering local Demonware/lobby emulation, match handoff, server browsing, RCON, and client–server protocol compatibility.
- **Extended GameScript (GSC) Modding**: Expand custom gametype, script, and asset modding capabilities beyond stock client and server limits while keeping mod loading predictable and script-author friendly.
- **Engine Mechanic Backports**: Restore and backport beloved Call of Duty / IW-engine mechanics (such as IW4x-style movement dvars, legacy weapon timings and animations, raw mouse input, controller support, and demo/theater tooling).
- **Quality-of-Life Improvements**: Modernize the PC experience with an in-game console, server browser, persistent offline profiles and loadouts, HUD/FPS/network diagnostics, custom binds, localization support, crash reporting/recovery, and clean non-elevated execution.

---

## Development Conventions

### 1. Target Platform, Language & ABI Discipline

- **32-bit x86 Windows (`Win32`)**: The game executable is a 32-bit x86 Windows binary compiled with MSVC. Client/launcher binaries target `Win32` with the MSVC toolchain, static CRT, and MBCS character set.
- **C-First, Minimal C++**: Favor straightforward, portable C for hooks, patches, networking, and Win32 integration. Use C++ selectively where dependencies warrant it (such as Dear ImGui / Direct3D 9 overlay code).
- **Calling Conventions**: Be explicit with x86 calling conventions (`__cdecl`, `__stdcall`, `__fastcall`, `__thiscall`). Many IW-engine functions are link-time optimized into non-standard register-passing (`usercall`) signatures; wrap these in small, carefully documented inline-assembly or naked-function stubs that preserve callee-saved registers (`ebx`, `esi`, `edi`, `ebp`) and stack alignment.
- **Dynamic Rebasing**: Treat disassembly addresses (IDA base `0x400000`) as virtual addresses, never as fixed runtime pointers. Always rebase addresses against the loaded game module base at runtime.
- **Multi-Build Awareness**: Call of Duty: Online client builds (such as QA and retail builds) differ in function addresses, struct sizes, and field offsets. Parameterize build-specific addresses and offsets behind runtime build detection rather than assuming a single executable layout.

### 2. Binary Patching, Hooking & Runtime Safety

- **Verify Before Patching**: Always validate expected original bytes or call targets at a hook/patch site before modifying executable memory. If a signature or target does not match, abort that patch cleanly and log the mismatch rather than corrupting code.
- **Memory & Cache Hygiene**: Restore original page protections after `VirtualProtect` writes and call `FlushInstructionCache` after every code modification.
- **Thread Affinity**: Respect the engine's threading model. Engine API calls, dvar/command registration, and gameplay state mutations belong on the game's main thread; Direct3D 9 and overlay rendering belong on the render thread. Queue work from background/console/network threads onto the appropriate frame hook instead of calling engine functions cross-thread.
- **Hot-Path Performance**: Never perform blocking disk I/O, synchronous log flushes, or slow console/Win32 operations on per-frame, per-shot, or per-packet paths. Buffer or offload logging and configuration saves asynchronously, flushing synchronously only on fatal error or crash paths.
- **Document Every Low-Level Assumption**: When referencing engine addresses, struct offsets, bitfields, or encrypted/XOR'd engine tables, document the target build, symbol/function name, calling convention, and byte offset directly alongside the code. Never guess engine struct layouts or enum values when they can be verified against disassembly or exported game data.

### 3. Component Design & Feature Architecture

- **Self-Contained Components**: Organize features as isolated, single-purpose components with clear lifecycle hooks (registration, initialization, per-frame update, and shutdown/reset) rather than scattering ad-hoc patches across global initialization code.
- **Clean State Transitions**: Any client state or dvar overridden by a server or match (such as movement rules, cheats state, or custom server settings) must reset cleanly when disconnecting or returning to the lobby.
- **Conservative Defaults**: Keep stock/vanilla gameplay behavior as the default for optional mechanic backports and visual tweaks unless explicitly enabled by the user or dictated by the connected server.
- **Consistent Naming**:
  - Use established IW/IW4x names when backporting standard engine dvars (e.g., `bg_*`, `cg_*`, `player_*`, `sv_*`).
  - Use a consistent project prefix for custom client commands and dvars so they remain discoverable and do not collide with stock engine symbols.
- **Wine / Proton Friendliness**: Keep launcher and utility UIs lightweight (plain Win32/GDI) and avoid unnecessary OS-specific dependencies or UAC elevation requirements.

### 4. Dedicated Server Parity & Gameplay Integrity

- **Prediction vs. Authority**: In the IW engine, the dedicated server is authoritative over movement (`pmove`) and weapon logic (`PM_Weapon`), while the client predicts locally. Any movement or weapon mechanic backport must align client prediction with server behavior to prevent rubber-banding, desync, or animation/spread mismatch.
- **Server weapon contract (2026-12)**: The default `r1xo-server` now runs 3.19's own `PM_Weapon` (`bg_weaponDispatch 0`). The serverinfo key `codol_319NativeWeapons\1` still marks that contract and `checksum.c` still turns `cx_weappredict` off from it. Serverinfo is written once per gamestate, so a server that flips `bg_weaponDispatch` mid-match leaves this client on the old prediction model until the map reloads — expect animation/state mismatches in that window, and do not add client-side workarounds for it.
- **Legacy overlays**: `bg_legacyTimings`, `bg_legacyAnims`, `bg_legacyDoubleTap` are the admin-facing MW2 switches; the server writes the same 3.19 definition offsets the client's `legacy_anims.c` writes. Keep the two implementations in lockstep when either changes.
- **Explicit Compatibility Contracts**: Keep client–server protocol extensions, custom info keys, and wire fields explicitly typed (fixed-width integers, explicit endianness/serialization) and versioned so mismatches fail cleanly with clear diagnostics.
- **Fair Play & Cheat Gating**: Visual or mechanical aids that grant an unfair advantage in live play (such as collision x-ray, movement/strafe HUDs, path trails, or third-person toggles) must only activate when the server permits cheats (`sv_cheats`).

### 5. GameScript (GSC) Modding Conventions

- **Engine Dialect Constraints**: Write GSC strictly for the IW-engine / CoD Online compiler. Notably, **there is no ternary (`?:`) operator**—using one causes a compile error that halts map load. Use explicit local variables and `if`/`else` statements instead.
- **Safe Verification**: Always compile-check GSC scripts on an isolated or headless test server before deploying to live servers.
- **Graceful Degradation**: Guard optional engine builtins, custom tables, and map-specific entities so mods fail softly or fall back cleanly across maps and gametypes.

### 6. Code Style & Formatting

- **Encoding & Line Endings**: UTF-8 everywhere. Use `LF` for source, headers, scripts, and documentation; use `CRLF` for Windows batch and PowerShell scripts. Always trim trailing whitespace and include a final newline.
- **Indentation & Width**: 4 spaces for C/C++ with a 120-character soft line limit; tabs for Lua build scripts.
- **Clarity Over Cleverness**: Prefer readable, direct implementations with brief "why" comments explaining engine quirks, timing constraints, or protocol requirements. Avoid dead code and unnecessary abstractions.
- **Clean Builds**: Keep compiler warnings resolved and verify builds (and any relevant unit/protocol tests) after changes. Avoid staging or overwriting binaries currently locked by a running game process.

### 7. Testing & Operational Hygiene

- **Non-Intrusive Testing**: Run automated client or server tests off-screen or headlessly whenever possible. Avoid stealing window focus, moving the user's mouse, or triggering unexpected UAC prompts.
- **Protect Live Environments**: Never restart live/production servers or active user game sessions without explicit confirmation. Keep heavy debug tracing (such as per-event or per-shot server logging) disabled outside targeted debugging so it never degrades tick timing.

### 8. Legal, Licensing & Repository Hygiene

- **No Game Assets or Protection Circumvention**: Never commit copyrighted game files, game binaries, extracted asset/table dumps, encryption/AES keys, or tools that decrypt, unpack, or circumvent game protection. Game-derived metadata must be generated locally by the user from their own copy and kept untracked.
- **License Compliance**: Respect the project's GPL-3.0 license and all third-party licenses. Attribute ported mechanics or third-party code accurately. Treat unlicensed third-party repositories strictly as read-only reference for ideas—never copy unlicensed source code.
- **Public vs. Local Boundaries**: Never commit local credentials, private research notes, machine-specific paths, or build artifacts.

### 9. Commits, Changelogs & Documentation

- **Follow the shared guide**: [`../../CONTRIBUTING.md`](../../CONTRIBUTING.md) defines the commit subject/body format, `CHANGELOG.md` sections, and which document an explanation belongs in (player, server host, modder, developer).
- **Branch, stage and tag discipline**: [`../../AGENTS.md`](../../AGENTS.md) §6 is authoritative. Work on one `feat|fix|refactor|docs|test|chore/<slug>` branch cut from `dev/r1xo-client`; never commit to `main`, never `git add -A`/`-u` (the worktree carries unrelated changes), never rewrite pushed history, and revert with `git revert <sha>`. Releases come from `release/<version>` with annotated `vX.Y.Z` tags; client and server carry the same tag, and a beta is a release-title label, not a tag suffix or GitHub pre-release. `-dev.N`/`-ptb.N` builds stay untagged.
- **Message checks**: `tools/check_commit_style.py` runs from the installed `commit-msg` hook and in CI. Fix the message or changelog when it blocks; never `--no-verify` / `no_verify=True`.
- **Audience split**: user-visible behaviour gets a `CHANGELOG.md` bullet; addresses, RVAs and root-cause reasoning go in the commit body or `docs/ARCHITECTURE.md`, never the site or README.

### 10. Web UI, Spacing & CSS Standards (`site/`)

- **CSS-First, Minimal JS**: Prefer native HTML and pure CSS over JavaScript for drawers, tabs, accordions, focus states, and scroll reveals (`<details>`, checkbox/radio toggles, `@supports (animation-timeline: view())`). Reserve JS strictly for genuinely dynamic behavior (live fetches, search/filtering, clipboard, auth/Turnstile).
- **Concise Spacing Rhythm**: Use the 4 px / `0.25rem` spacing token scale (`--space-1`..`--space-6` in `tokens.css`). Do not stack global `li + li` margins onto Grid/Flex `gap` containers; keep block spacing consistent with `:last-child` resets and symmetric `<pre><code>` padding (`display: block` on `pre code`).
- **CSS Standards & Accessibility**: Enforce zero undefined `var(--*)` custom properties, no deprecated properties (`clip-path: inset(50%)` instead of `clip: rect()`), `-webkit-backdrop-filter` parity alongside `backdrop-filter`, visible `:focus-visible` outlines on all interactive controls (including `<label>` toggles and inputs), and `prefers-reduced-motion` support.
