# Notice — r1xo Client

## Pre-release software disclaimer

`r1xo-client` is unfinished pre-release software under active development. It is provided "as is", without warranty of
any kind. Gameplay parity, menu features, network protocol compatibility (`r1_compat`), local profile storage, and
configuration options may be incomplete, unstable, or change without notice between releases. Use at your own risk.

## Non-affiliation and scope

`r1xo` is an independent community preservation and interoperability project for *Call of Duty: Online* (`3.19.26.22`,
build `1649370`). It is not affiliated with, authorized, sponsored, or endorsed by Activision Publishing, Inc., Tencent
Holdings Ltd., Raven Software, or any of their affiliates. All *Call of Duty* trademarks and game copyrights belong to
their respective owners.

This software distributes no retail game executables, fastfiles (`.ff`), IIPS archives (`.ifs`), cryptographic keys, or
extracted retail game assets, and it includes no tools to circumvent copy protection. Running `r1xo-client` requires
your own local installation of *Call of Duty: Online* `3.19.26.22`.

## What this package contains

- **Client runtime libraries (`client/r1xo.dll`, `client/r1-iips.dll`, `client/r1-version.dll`):** in-process runtime
  compatibility patches, console/overlay UI, FastDL client, and administrator-free IIPS archive loading.
- **Scaleform UI binary deltas (`client/ui_319/`):** BPS1 binary delta patches (`*.gfx.bps`) applied in memory at
  runtime against the user's own local UI files. No retail `.gfx` movies are distributed.
- **Official English localization (`client/r1xo-english.txt`):** English string table included in release packages
  (kept out of the source repository). Optional user-supplied overrides or community language packs may be placed at
  `client/custom_localization.txt` (never shipped by `r1xo`).
- **Local platform service (`backend/local_auth/`):** clean-room local service stand-in reconstructed from protocol
  observation; TLS certificates and local keys are generated on the user's machine at first run.
- **Embedded Python runtime (`python/`, release packages only):** portable CPython 3.14 runtime and `cryptography`
  wheel used exclusively to run `backend/local_auth`.

## License

`r1xo-client` is licensed under the GNU General Public License v3.0 (`GPL-3.0`). See `LICENSE` for the full text, and
https://github.com/team-antimony/r1xo-client for the source code.

## Third-party components

| Component | Role / Location | License & Copyright |
|---|---|---|
| **Dear ImGui** 1.92.7 (with Win32 & DirectX 9 backends) | Compiled into `r1xo.dll` (`deps/imgui/` in source) | MIT — Copyright (c) 2014–2025 Omar Cornut |
| **IW4x (`iw4x-client`)** | `PlayerMovement` dvar semantics (`movement.c`) and `Gamepad` input design reimplemented in C (`gamepad.c`) | GPL-3.0 — https://github.com/iw4x/iw4x-client |
| **CPython** 3.14 | Bundled in release archives under `python/` | PSF-2.0 — Copyright (c) 2001–2026 Python Software Foundation (full license in `python/LICENSE.txt`) |
| **pyca/cryptography** & **OpenSSL** | Bundled in release archives under `python/Lib/site-packages/` | Apache-2.0 / BSD-3-Clause (cryptography); Apache-2.0 — Copyright (c) 1998–2026 The OpenSSL Project (full licenses in `python/Lib/site-packages/*.dist-info/`) |

Source-only build tools in the git repository (`tools/premake5.exe`, BSD-3-Clause, bundling Lua 5.3 under MIT; see
`tools/premake-license.txt` in the source tree) are used solely to generate project files during compilation and are not
distributed in release packages.
