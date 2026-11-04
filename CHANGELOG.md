# Changelog

Versions are release dates: `YYYY.MM.DD`, tagged `vYYYY.MM.DD` (a second release that day adds `.2`, `.3`, ...).
Between releases `src/common/version.h` holds the last release's date with `-dev`.

## 2026.11.03

First release.

### Client
- `r1-mod.exe` starts the local backend and the QA 3.3.3.3 client and injects `r1-mod.dll`. `--skip-intro` and
  `--intro` choose whether the logo videos play.
- Offline profile: no first-run operator screen, classes and operators kept in `r1-mod_playerdata.bin` with
  automatic backups, every item unlocked, levels raised.
- In-game console with completion and history, and a server browser (F6).
- Joining: `cx_match`, `cx_room`, `cx_start`, `connect <ip>`. `cx_rcon` sends commands to the server.
- Settings the build lacks: `cx_fps`, `cx_yawspeed`, `cx_pitchspeed`, `cx_name`, `cx_operator`.
- iw4x's movement dvars in the client's prediction, such as `bg_bounces` and `bg_playerCollision`; `cx_movement`
  shows them. The server sends each client the values.
- GSC mods on the local server with `cx_mod`. The first mod is `mods\hns`, hide and seek ported from Kristóf
  Morva's Hide 'n Seek.
- Scaleform UI files can be replaced from `ui\` next to the DLL.

### Backend
- `backend\` is the local Demonware backend: auth, lobby, STUN, rooms, publisher files and a server list master.

### Tools
- `tools\game\make_loosefs_exe.py` makes the loose-file client exe.
- `tools\data` generates the tables in `data\`, `tools\net` decodes and sends packets, and `tools\dev` holds the
  test loops, including `run_native.ps1`, which starts codol-qa-server.
