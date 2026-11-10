# Changelog

Versions are release dates: `YYYY.MM.DD`, tagged `vYYYY.MM.DD` (a second release that day adds `.2`, `.3`, ...).
Between releases `src/common/version.h` holds the last release's date with `-dev`.

## Unreleased

- Join servers on other machines: before a join the backend asks the r1-server for its match key
  (`getmatchkey`) and puts it in the StartGame, so no key file has to be shared. `cx_match <ip>[:port] [port]
  [password]` takes the server's join password; `join_password` in `r1-mod.ini` covers the server browser.
- The backend's `--master-bind` lets a host run a server list for other machines; `--join-password` sets the
  default join password for room starts.
- `tools\data\make_all.ps1` makes every data table from your own running client, including the new
  `qa_cs_types.bin` (`dump_qa_cs_types.py`) and `qa_replicated_dvars.tsv` (`repldvars.py --tsv`).
- `run_native.ps1` runs `r1-server.exe` (the renamed server binary) with r1-server's `scripts\codol` over the base
  scripts, and no longer passes a key-file path.
- `build.bat` finds any Visual Studio 2022 with the C++ tools, not only the Build Tools. CI packages the Release
  build with the backend; a version tag makes a draft release.
- First step of a 3.19.26.22 port: `r1-mod.dll` recognises that client and starts its console there (`dvar`,
  `cmdlist`, engine commands, `<dvar> <value>`); every other component stays QA 3.3.3.3 only. The command and
  dvar addresses of both builds are behind one profile (`g_engine`), and `engine_map_319.h` holds the 3.19 map.
  Not run in a live 3.19 client yet. See "3.19.26.22: console only" in `docs\CLIENT.md`.
- `tools\dev\inject.py` takes the process to inject into as a second argument (name or pid).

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
- `tools\data` generates the tables in `data\`, `tools\net` decodes and sends packets, and `tools\dev` holds the
  test loops, including `run_native.ps1`, which starts r1-server.
