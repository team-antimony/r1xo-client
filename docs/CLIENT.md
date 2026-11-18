# r1-mod client reference

What the launcher and the DLL do, every console command, and how each part attaches to the QA 3.3.3.3 client. Building is in the top-level README.

## Launcher

`r1-mod.exe` does everything needed to reach the lobby, configured by `r1-mod.ini` (written with defaults on
first run: `name`, `game_dir`, `game_exe`, `auto_start`, `skip_intro`, `extra_args`, `backend_dir`, `backend_cmd`,
`start_backend`):

1. Points the game folder's `dwauth.ini` / `stun.ini` at 127.0.0.1 if they are not already (original kept as `.orig`).
2. Starts the local Demonware backend (`backend\`, `local_auth.server --player <name>`, output in
   `backend.log`) unless 127.0.0.1:443 already answers, and waits for ports 443 and 3074.
3. Starts the client with `-q 0 -src=tgp -game_id 29 -zone_id 83886082` (without `-q`, WinMain exits with
   `WIN_NO_TCLS`) and `+set dw_username <name>`. With `skip_intro=1` (default 0) or `r1-mod.exe --skip-intro` the
   game also gets `R1MOD_SKIP_INTRO=1` in its environment; `--intro` plays the videos even with `skip_intro=1`.
   `--no-wait` returns once the DLL is injected instead of waiting for the game to exit.
4. Injects `r1-mod.dll` before the game's code runs: the entry point is held on `jmp $` while the loader
   finishes, `LoadLibraryA` runs in a remote thread, then the entry bytes are restored. DllMain installs the
   loopback redirects that the old frida launcher used to apply with frida (the hard-wired Tencent STUN probe
   116.130.x.x through the WS2_32 `connect` import, and the STUN host table at the `sub_B166D0` call 0xB16B8B).
5. **Start-up logo videos:** with `R1MOD_SKIP_INTRO=1`, DllMain turns the `jnz` that picks `autocinematic
   PUB_logo` / `CODO_logo` into a `jmp` to `autocinematic none` (Com_Init 0x59CE3F, renderer start-up 0x4655D2).
   The engine's own switches, dvars 2452 and 2628, read 0 after registration even when set on the command line.
6. **Onboarding and playerdata, in order.** The onboarding screen's Continue button starts a matchmaking search the
   local backend cannot answer, which is the "Server is busy" error, and the screen writes a fresh profile's
   default classes. The engine decides on it in `sub_6B9ED0`, which calls `IsOnboardComplete` (0x5C36F0) once
   Demonware is live and the profile is fetched; that call (0x6BA054) is hooked from DllMain. On the first call
   r1-mod applies `r1-mod_playerdata.bin`, sets the profile's `onboard_complete` notification flag through the
   engine's setter (`sub_5952E0`) if it is missing, and lets the check run, so the lobby opens with the saved
   profile and the operator screen never appears. The playerdata thread loads and saves nothing before that
   point. If the call is never reached, the older path takes over (dvar 3233 + `switchtomainmenu`, then the file
   is applied again). Before this, the file was applied on a timer (2 s after Demonware came up), and when the
   engine checked first, the operator screen opened and its default classes could be saved over the file.

### Window, command line and profiles

Started with no options from Explorer, a shortcut, Steam or Proton (it has no console to share), `r1-mod.exe` opens
a settings window: profile, client (QA / 3.19), player name, game folders and exes, extra arguments, 3.19 match
server, backend folder, and the intro / backend / auto-start / 3.19-without-admin switches, with a log of the launch
and a Launch button. Everything else in `r1-mod.ini` (the DLL's settings) is one click away in "Edit r1-mod.ini";
the window rereads the file when it changes outside it. "Close this window once the game starts"
(`[launcher] close_on_launch=1`) launches without waiting for the game. The window is plain Win32 (user32,
comctl32, comdlg32, shell32), so Wine and Proton draw it like Windows does.

Started from a terminal, or with any option, it launches from the command line as before; `--gui` / `--cli` force
either way:

| Option | |
| --- | --- |
| `--profile <name>` | make `<name>` the active profile; a new name starts as a copy of the active one |
| `--list-profiles` | list the profiles, `*` marks the active one |
| `--set <key>=<value>` | change an `[r1-mod]` setting in the active profile (repeatable, saved) |
| `--no-launch` | apply `--profile` / `--set` and exit |
| `--qa` / `--319` | which client, this launch (default `build=`) |
| `--skip-intro` / `--intro` | skip or play the logo videos, this launch (default `skip_intro=`) |
| `--no-wait` | return once the DLL is injected |
| `--help` | the list above |

**Profiles:** `r1-mod.ini` is always the active profile, because r1-mod.dll reads it and `cx_` commands save into it.
Each profile is also kept whole in `profiles\<name>.ini`; switching saves `r1-mod.ini` to the active profile's file
and copies the chosen one over it, and `[launcher] profile=` names the active one (`default` on an install from
before profiles). Nothing is switched while a client is running. In the window, the profile box is also the name
input: pick a profile to switch, or type a name and press New (a copy of the active one) or Rename.

**Linux / Proton:** run `r1-mod.exe` as the game's executable in the Wine prefix (a Steam non-Steam game with
Proton, Lutris, or `wine r1-mod.exe`). The log names the Wine version. The backend can run inside the prefix
(Windows `uv` and Python there) or natively on Linux: set `start_backend=0`, start
`python -m local_auth.server ...` from `backend/` yourself, and the launcher uses whatever answers on the auth and
lobby ports instead of stopping it (QA's auth port is 443, so a native backend needs the right to bind it, e.g.
`sudo setcap cap_net_bind_service=+ep` on its python or `net.ipv4.ip_unprivileged_port_start=443`).

**Player name:** without a Demonware account name, `dw_username` stays `unknown_user` and `sub_6CA5B0` replaces it
with the first 9 characters of the Windows user name + "Client" (GetUserNameA, `sub_643770`), hence "aClient".
The `name` dvar defaults to `dw_username`. The launcher sets `dw_username`; the DLL also applies `name` from
`r1-mod.ini` through `cx_name` if it differs. `dw_username` keeps 15 characters, `name` 31.

**Key bindings:** the lobby's "检测到有重要操作命令未绑定按键" (an important command has no key) came from
`+reload`: the engine's defaults bind `r` to IW4's combined `+usereload`, but CoDOL splits use (`+activate`, `e`)
from reload, and its settings list (41 commands at `dword_CE1E50`, mirrored to playerdata `keyBindings`) only has
`+reload`. Before the lobby opens, the DLL binds `r` to `+reload` when `+reload` has no key and `r` is free or still
`+usereload` (`apply_default_binds`, bind table `dword_1A2762C`). It runs every launch, so it does not depend on the
engine writing the binding back to playerdata or its encrypted `players\config_mp.cfg`.

`tools\dev\launch.py` (frida) and `tools\dev\inject.py [dll]` still work for late injection; the STUN redirect is then too late
and only the frida hooks cover it.

## Console

A console window opens in the game process. Commands can also be appended to `r1-mod_in.txt`
(next to the DLL; only lines appended while the game runs are executed); output goes to the window and `r1-mod.log`.

| Command | What it does |
|---|---|
| `dvar <name>` | print a dvar's value, type, what it accepts and its default (via `Dvar_FindVar`): `com_maxfps = 250  (int; accepts 0 .. 1000; default 85)` |
| `cmdlist [filter]` | list registered engine commands |
| `help` | usage |
| anything else | sent to the game command buffer (`Cbuf_AddText`) |

Registered inside the game (usable from game scripts and the engine console path):

| Command | What it does |
|---|---|
| `r1mod` | module base and rebase delta |
| `cx_dvar <name>` | print a dvar |
| `connect <ip>[:port]` | direct connect over UDP; registers the game dvars 8 s later (see `cx_gdvars`) |
| `cx_net` | direct-connect packet counters |
| `cx_trace <text>` / `off` / `*` | log `Com_sprintf` results containing the text |
| `cx_gdvars` | run G_RegisterDvars (0x4E2AC0) so `g_gametype` and friends exist in a remote match |
| `cx_name [new name]` | show or set the player name (dvar `name`, userinfo `name`, 31 bytes max) |
| `cx_version [0\|1]` | show or hide the on-screen banner |
| `cx_menu` | skip the first-run operator screen by hand with dvar 3233 (normally not needed: see Launcher, step 6) |
| `cx_playerdata [reset\|list\|restore [n]]` | re-apply the saved playerdata (classes, tutorial flags); `reset` drops the saved file and reloads the seed. Every launch backs the file up to `playerdata_backups\` first (newest 20 kept); `list` shows them (1 = newest), `restore n` puts one back after backing up the current file. Class and character ints in the buffer are stored as `key ^ rotr(value, 8)` with a key the game picks every launch (stats object +37156, flag +37160); the file keeps that key and flag after the buffer (12-byte `R1PK` trailer) and r1-mod puts them back on load. Files saved without it decode to garbage item ids, which crashed the class item lookup or reset every class |
| `cx_unlock [0\|1]` | mark every item owned (default on; create `r1-mod_nounlock.txt` to start with it off) |
| `cx_operator [name [1-12]]` | without arguments, list your 12 characters and all 27 operators. With a name (`cx_operator ghost`, `cx_operator cha_soap 3`), put that operator on a character, by default the current one. QA has only 12 character slots and the menu adds an owned operator only to a free one, so with all 12 taken the other operators never appear. The server dresses each player from `data\qa_operators.tsv` (`tools\data\gen_qa_operators.py`) |
| `cx_stats [0\|1]` / `cx_stats level N prestige N xp N flags N weaponxp N` | secure stats overlay, non-destructive: player level (default 70), prestige, XP within the rank, unlock-flag level for every gate flag (maps, modes, challenges, per-weapon attachment/camo tiers), weapon XP for items owned through `cx_unlock` (default max). `0` puts the profile's own values back. Saved to `r1-mod_stats.txt`; `r1-mod_nostats.txt` starts it off. See "Stats overlay" |
| `cx_stats flag <name\|index> <v>` / `weapon <name\|id> <xp>` / `raw <offset> <1\|2\|4> <v>` | one override: any unlock flag (state flags too), one weapon's XP, any field of the secure buffer by byte offset; `clear` as the value removes it, `clearall` removes all |
| `cx_stats show [flag X \| raw O B]` / `cx_stats find <text>` | settings and overrides, or a live value with the profile's own value; `find` lists the unlock flags whose name contains the text, with values |
| `cx_clientmod [<name>\|off]` | client mod: list the mods, or load or unload `<mods_dir>\<name>` on top of the game's files (saved as `client_mod` in `r1-mod.ini`). See "Client mods" |
| `cx_fspath` / `cx_fsfind <file>` | the file system's search paths, first wins; open a file the way the game does and say which path serves it |
| `cx_statspanel` (F7) | stats panel: overlay on/off, level, prestige, XP, gate-flag level, weapon XP, and a searchable list of every unlock flag with its live value, the profile's value and an override to set or clear (each change is a `cx_stats` line). `stats_key` in `r1-mod.ini` |
| `cx_swapstyle reloads` | for the current map's view models: each staged-reload stage whose clip family differs from the start clip's, and the clip `bg_weaponAnimFix` puts in (reads only) |
| `cx_swapstyle` | weapon swap style (`bg_weaponSwapStyle`) and reload clip fix (`bg_weaponAnimFix`), both set by the server, and the clips they replaced. See "Weapon swap style" and "Reload clip families" |
| `cx_match [ip[:port] [port] [password]]` | join a server through the real bdDTLS path without the lobby menu: runs `room.create`, then writes `startgame.trigger` in the backend folder (`backend_dir`, default the repository's `backend\`) so the local backend pushes StartGame (default 127.0.0.1 28960) |
| `cx_room` | only the `room.create` half of `cx_match`: no start timer runs (r1-mod keeps `dw_autoStartGame` off), so classes can be edited under Inventory for as long as needed. The console room has no screen of its own |
| `cx_start [ip [port]]` | only the start half: StartGame is pushed at once, with no countdown. See "Rooms and starting a match" |
| `cx_browser` | open or close the in-game server browser (see below) |
| `cx_fps [n\|off]` | show or set the frame rate cap: dvar `1848` (IW4 `com_maxfps`, default 85, 0 = no cap). The game limits it to 100; r1-mod raises the range to 1000, keeps the value if something resets it and saves it as `max_fps` in `r1-mod.ini`. `off` hands it back to the game. While connecting (connection state neither 0 nor 10) the game's limiter (0x59D840) still holds 30 |
| `cx_chat`, `cx_chat test <text>` | in a match the chat box and the message mode send `say` / `say_team` to the game server instead of the lobby's chat channel (which is each player's own local backend). `cx_chat` says whether that is on and how many lines went; `test` sends a line through the same function. `chat_to_server=0` in `r1-mod.ini` leaves the game's own behaviour |
| `cx_devmap <map> [gametype]` | host: load a map with cheats on through the server's `devmap` (sets the game type first when given). Needs the server's rcon password in `r1-mod.ini`, like `cx_rcon` |
| `cx_god`, `cx_noclip`, `cx_ufo` `[slot]` | host: toggle god mode, noclip or ufo for a player, yourself by default (r1-server's `god`/`noclip`/`ufo <slot>`, no cheats needed; on 3.19 your slot is found in the server's `status` by your `r1-mod.ini` name). Both builds |
| `cx_endgame` | host: end the match now (r1-server's `endgame`) |
| `cx_frametime [reset]` | drawn-frame times over the last 4096 frames (or since `reset`): average and frame rate, median, 99th percentile, worst, and frames over twice the median (hitches), with the connection state (10 = in a match). Timed once per frame where the overlay draws, so it covers the whole frame |
| `cx_yawspeed [n\|off]` / `cx_pitchspeed [n\|off]` | show or set how fast `+left`/`+right` and `+lookup`/`+lookdown` turn the view, in degrees per second: dvars `965` and `966` (IW4 `cl_yawspeed`, `cl_pitchspeed`, default 140; `+speed` multiplies them by dvar `967`, 1.5). r1-mod keeps the value and saves it as `yaw_speed` / `pitch_speed` in `r1-mod.ini`; `off` hands it back to the game |
| `cx_rcon <command>` | send a command to the game server over rcon and print its reply, e.g. `cx_rcon map mp_seatown`, `cx_rcon status`. The QA client has no rcon of its own. Server and password come from `rcon_address` (unset: the server last joined through `cx_match` or the browser, else `127.0.0.1:28960`) and `rcon_password` (default `r1modlocal`, as `tools\dev\run_native.ps1` sets) in `r1-mod.ini` |
| `cx_mod [<name>\|off]` | load a GSC mod on the local server (`cx_mod hns`: hide and seek), go back to its own scripts (`off`), or with no argument list the mods and show which one runs. Over rcon, then `map_restart`. See "GSC mods" |
| `cx_movement` | show the movement dvars the server sent (`bg_bounces` and the rest; see "Movement dvars") |
| `cx_inspect` / `state` / `stop` | play the held gun's inspect animation (QA's inspect key does the same), with Modern Warfare Remastered's rules: gun ready, not aimed, one at a time. An akimbo gun plays both hands' clips (`viewmodel_<gun>_akimbo_inspect_r` / `_l`) on its two view models. `state` prints the weapon state, ADS fraction and whether an inspect plays; `stop` ends it. The clips come from `r1_xanims_319.bin` next to the DLL or in the client mod's folder, which r1-mod does not include |
| `cx_loadout` / `<1-5> <primary\|secondary> <weapon> [attachment ...]` / `akimbo` | show the current operator's five classes, or set one weapon of a class and its attachments by name (`cx_loadout 5 secondary degold_mp akimbo`; `_mp` may be left out; a short attachment name is tried with the gun's name after it, `red_pst` -> `red_pstdegold`). `akimbo` lists the guns QA has an akimbo part for. The class caches are reloaded, so the menu and the next match use it; change classes in the lobby, the server reads them when you join. Akimbo needs an r1-server with QA akimbo |
| `cx_action <name\|index>` | run one key action (QA's bind actions are not console commands): `weapnext`, `weapprev`, `weapalt`, `toggleads` ... A `+` action needs a real key; bind one instead |
| `cx_loc` / `reload` / `apply` / `<KEY>` | your own translation of the game's text from `r1_english.txt` (`KEY<TAB>text`, `\n` escapes, `#` comments) in the client mod's folder or next to the DLL: how many strings it holds and how many are in use, read the file again, apply it again, or show one string. Applied at start and whenever the connection state changes. r1-mod ships no game text |
| `cx_textcolors [game\|iw4x\|iw4]` / `server <r g b>` / `show [0\|1]` | IW4x's colour codes in all of the game's text, on both builds: `^0`..`^9` as before, `^:` rainbow, `^;` the server's colour (`^<` too, see COMPATIBILITY.md), and IW4x's extra colours `^=` real yellow, `^>` dark purple, `^?` teal, `^A` olive, `^B` blurple, `^C`/`^D`/`^E` pure red/green/blue, `^F` maroon, `^G` hot pink, `^H` mint, `^I` peach, `^J` pastel green, `^K` light red; on 3.19 also its own `^a` gold. The argument picks the palette of `^0`..`^7`: the build's own (default), IW4x's `cg_newColors` one or IW4's, saved as `text_colors` in `r1-mod.ini`. `server r g b` (0..1) sets the `^;` colour by hand (it is otherwise read from the server's getinfo when a join starts, QA only); `show` draws a line of every code above the banner |
| `cx_crashtest` | crash the main thread on purpose, to try the crash handler. Every crash nothing else handles writes `minidumps
1-mod-<qa\|319>-<date>-<time>-<ms>.dmp` and a `.txt` (version, build, exception, IDA address, module) next to the DLL; a crash on the main thread after the first frame is turned into `Com_Error(ERR_DROP)`, which puts the game back in the menu (at most 3 times a session, a minute apart, as h1-mod does). Other crashes go to the game's own handling as before. `crash_dumps=0` / `crash_recovery=0` in `r1-mod.ini` turn either off. Both builds |
| `cx_drawfps [0-3]` / `cx_drawping [0-4]` | set `r1_drawFps` / `r1_drawNet` (see "HUD info" below) and print the current frame rate or ping. Both builds |
| `cx_camera` | print the camera (origin, angles, horizontal and vertical fov, viewport) and copy `x y z pitch yaw roll fov` to the clipboard. In a match only. Both builds |
| `cx_hudinfo` | every HUD info dvar with its value and `r1-mod.ini` key, and the packet counts since start |
| `cx_thirdperson [0\|1]` / `range <n>` / `angle <n>` | third-person camera (`cg_thirdPerson`, `cg_thirdPersonRange`, `cg_thirdPersonAngle`). The dvars are cheat-protected, so in a match it is only on while the server's `sv_cheats` is 1 (e.g. after `cx_devmap`), and goes off by itself when cheats do. Saved as `third_person*`. Both builds |
| `cx_bind <key> <command ...>` / `cx_unbind <key>` / `cx_binds` | any command on a key (`cx_bind f5 say !help`, `cx_bind mouse4 cx_thirdperson 1`), saved in `r1-mod_binds.txt`. Separate from the game's own bindings (a fixed list of actions saved in playerdata). Fires only when the game has no input catcher set (in a match, not in menus, chat or the console); the game does not also see a bound key; a `+command` runs `-command` on release. Keys: a-z, 0-9, f1-f12, kp_*, mouse3-5, mwheelup/down, ins/del/home/end/pgup/pgdn, arrows, punctuation. Both builds |
| `cx_rawinput [0|1]` | raw mouse input (IW4x's `m_rawinput`, default on, `raw_input` in `r1-mod.ini`): the game's mouse move gets the mouse's own counts from `WM_INPUT` instead of cursor deltas, so Windows' pointer speed and acceleration no longer apply. Hooked at the call to CL_MouseEvent (QA 0x63DEE2 -> 0x45EE80, 3.19 0x77ADF2 -> 0x5B1490); menus, the cursor and the overlay are unchanged. Absolute devices (tablets, remote desktop) keep the game's own deltas. Both builds |
| `cx_csaccept [0|1]` | 3.19: when the server sends a full configstring for a slot this client holds as a net-const, keep the server's string and go on (1, default, `cs_accept_netconst`) instead of ending the join with `XBOXLIVE_CANTJOINSESSION` (0). The client rebuilds its net-const table per gamestate from what it has loaded, so the slots differ with map and mode. The game may still answer such a slot from its own table |
| `cx_compat` | this client's compatibility number (`r1_compat`, sent in the connect userinfo with `r1_version`) and the last server's, from its info reply before a join. See [COMPATIBILITY.md](COMPATIBILITY.md) |
| `cx_cs [0\|1]` | configstring checksum check ignored (1, default) or enforced (0); prints the client's computed value. The value depends on the mode the client loaded, so a private server cannot know it in advance |

Automatic on load: onboarding skip (disable with `r1-mod_noskip.txt`), playerdata seed/persistence (`r1-mod_playerdata.bin`, seeded from `data\qa_playerdata.bin`),
unlock-all, secure stats overlay.

The banner (`r1-mod <version> | codoMP 3.3.3.3 build 983545 | <name>`; on 3.19 `codoMP 3.19.26.22 build 1649370`)
is drawn bottom-left every frame in every connection
state by a call-site hook at 0x47010F (the per-frame 2D pass) that queues text with R_AddCmdDrawText (0xAA61A0).

The game part is read at run time (`engine_build_label`, game.c): the name is the module name in the exe's export table up to its first `_`
(every client build names itself `codoMP_client_shipRetail.exe` there, renamed or not; no debug data is read), the release number is `<Version>` in `TCLS\mmog_data.xml` next to the exe (the exe does not hold it; left
out when missing) and the build is the last part of the version resource's ProductVersion.

**Dvar protection:** the console `set` path passes source 1/2 to `Dvar_SetValueCore` (0x632150), which refuses
dvars whose flags include 0x2800 (`name` is 0x2000). Engine-side sets use source 0, so r1-mod calls the
function directly for protected dvars.

## Rooms and starting a match

The room host runs `sub_6E7260` every frame. With every member Ready (and at least the mode's minimum player
count) it starts at once (`sub_6E4A20`: a FIND_SERVERS query the local backend leaves empty, then
`dwRoomMessageStartGame`); with some members Ready it broadcasts `StartCountingDown(dw_startGameCountingDown)`
(60 s, `sub_6E4CD0`) and starts when that runs out; when a Ready is withdrawn during the countdown it broadcasts
`StartCountingDown(-1)` (`sub_6E4D30`). `dw_lockLobbyCountingDown` (5 s) locks the room before the start. The local
backend turns the countdown into a StartGame push when it ends and drops it on -1 (`schedule_start` in `backend\local_auth`;
before 2026-11-03 a -1 read as "start now"). Alone in a Team Deathmatch room (4–12 players) Ready never starts the
match, so `cx_start` is the way to start a solo room.

Class edits are written straight into playerdata (everything is owned, so `WL_EquipWeapon` is not a preview) and
reach the server with the stats the client sends when it connects.

**Class caches.** The engine also keeps the classes in two caches (character classes at 0x2E16E54, filled from
playerdata by `sub_593700`; weapon classes at 0x2E88F1C, by `sub_593B20`) and writes them back over playerdata with
`sub_6D90C0`: on connect (`CL_ConnectToHost`; `CL_CheckForResend` and the profile upload `sub_6D8560`, both through
the profile sanitizer `sub_6D8A70`), on gamestate and on some server commands. The caches are filled before r1-mod
applies `r1-mod_playerdata.bin`, so until 2026-11-03 they held the engine's default classes (M4 / Vector / L86 with
M9), and the first StartGame wrote those over every class; r1-mod then saved that over the file. Found with a hardware
write breakpoint on class 0's primary. r1-mod now reloads both caches right after applying the file, on the game
thread (the onboarding check hook); loads from other threads (`cx_playerdata`, "engine blanked it") ask `sub_5E2630`
for its state 9, which runs the same two functions and is what the engine uses after a disconnect.

**Rooms made with Create Room in the menu** preload the room's mode and map. The client's configstring type table
(`g_csTypes`) then differs from the one the native server encodes with (`codol_qaTypesPath`), and
`CL_ParseConfigStrings` stops with `XBOXLIVE_CANTJOINSESSION` ("Unable to join game session") when the server sends
a full string at an index the client has typed. Seen 2026-11-02 with a Crash room against a Seatown server. Rooms
from `cx_room` / `cx_match` load nothing beforehand and join fine. Not solved yet: the server would need the type
table of the room's mode and map.

**loadoutVersion:** the engine's profile validation (`sub_6985E0`, run by `sub_5E2630` when the lobby is ready)
treats a profile whose `loadoutVersion` is below dvar `3294` (3) as an old class layout and, once onboarding is
complete, puts the default classes in every slot (`sub_698030`), then sets the version to 3. The seed and every saved
file had 0 and the profile now has `onboard_complete`, so a validation pass after the file is applied would reset all
classes. Not the cause of the resets above (the trace never saw it run), but r1-mod raises `loadoutVersion` (int at
+13318) whenever it applies the file.

## GSC mods

GSC runs only on the native server (`r1-server`), which compiles each script from the first source root that
has it (`codol_script_source.c`): `codol_scriptNativeOverlay`, then `codol_scriptOverlay`, then `codol_scriptPath`
(`tools\dev\run_native.ps1` sets all three to the collated 1.1.1.13 set, `...\home\codol_rawfiles`). The dvars are
read on every script load, and a full `map_restart` reloads the level (`SV_LoadLevel`), so pointing the native overlay
at another folder and restarting changes the scripts without touching the server binary.

A mod is a folder under `[r1-mod] mods_dir` (default `<dll dir>\mods`; the build copies the repository's `mods\`
there) with the same layout as the script set, holding only the files it replaces. `cx_mod <name>`:

1. reads the server's `codol_scriptNativeOverlay`; when it is not a mod folder, saves it as `mod_base_overlay` in
   `r1-mod.ini` (what `cx_mod off` goes back to; without it, `off` falls back to the server's `codol_scriptOverlay`),
2. sends the lines of `mods\<name>\mod.cfg` if there is one (server commands, `//` comments),
3. sets `codol_scriptNativeOverlay "<mods_dir>\<name>"`, checks the server kept it, and sends `map_restart`.

The server prints compile and runtime errors to its `qconsole.log`. Limits: the client has no `fs_game` and no mod
fastfile, so a mod can only use assets the QA zones already hold (models, materials, sounds, weapons, localized
strings), and IW4 script menus exist only in-game (class select); hud elems, `iPrintLn` and buttons are what a mod
has for UI. Every distinct string given to a hud elem's `setText` takes a configstring until the next map, so
countdowns belong in `setTimer`/`setValue`. A path with a space may be split by rcon (`cx_mod` warns).

| Mod | |
|---|---|
| `hns` | Hide and seek (prop hunt), replaces Team Deathmatch: `mods\hns\README.md`. Port of the round of iCore's CoD4 Hide 'n Seek (github.com/KristofMorva/hns, MIT); hiders become props of the current map, seekers wait blinded, then hunt |
| `r1dbg` | Test tools for development, in any mode: give weapons and step through weapon, model and animation lists, profile classes, view models, bodies/heads/attachments, dummies (copies of a player, world models, turntable), animations and emotes on dummies, a numeric readout. Commands through `cx_rcon set r1dbg <command>`: `mods\r1dbg\README.md` |

## Client mods

A client mod is a folder under `mods_dir` (default `<dll dir>\mods`, the same folders `cx_mod` uses for GSC) that
holds files laid out like the game's `main\` folder: `images\*.iwi`, `models\...`, `sound\...`, and `ui\...` for
Scaleform movies. `client_mod=<name>` in `r1-mod.ini` loads it at start; `cx_clientmod <name>` / `off` switches in the
lobby. One `mods\<name>` can carry a GSC mod for the server and the client files together.

How it attaches: the QA build kept IW4's file system. Its search-path builder (`sub_627D30`) is called from
`FS_InitFilesystem` (0x62815F) and `FS_Restart` (0x62821A); both calls are hooked, and after the engine's paths
r1-mod adds the mod folder through the engine's own `sub_627430` (ecx = folder, one stack argument = base path), so it
is searched first. Every file read walks those paths (`sub_626230`) and the loose-file exe opens them with `fopen`, so
a file in the mod replaces the game's. `cx_clientmod` in the lobby runs `FS_Restart` (`sub_628210`) on the game
thread and then `vid_restart`; `vid_restart` alone does not rebuild the paths (it restarts the file system only while
0x1A2A578 > 0). IW4's own `fs_game` (dvar `1006`) is not used, because the engine also keeps the player's config in
that folder. UI files are looked for in `mods\<name>\ui\` before `<dll dir>\ui\`.

Limits: assets inside the fastfiles (rawfiles, string tables, weapon definitions, `.cfg` files run by `exec`, which
reads rawfiles only) do not go through the file system, and QA has no `mod.ff`.

**On 3.19.26.22** (`client_mod=`, `cx_clientmod`, `cx_fspath`, `cx_fsfind`; `r1_clientMod` is QA-only). 3.19 kept
the same file system at other addresses: the path builder `sub_4F65E0` is called from FS_InitFilesystem (0x4F6A12)
and FS_Restart (`sub_4F6A90`, 0x4F6AB4), and the mod folder is added through `sub_4F5C90` (ecx = folder, push flag 0,
push base). Adding the folder is not enough there. With `enable_iips=1` the read mode 0xE56FE0 is 1, and the open
loop (`sub_4F4A90`) hands every search path's full path to IIPS. IIPS strips `fs_basepath` and looks the rest up in
its `.ifs` archives as an encrypted `LooseFileStream`, so a folder outside the install is never found (and a plain
file would not decode). Both readers take the mode as an argument: the exists check `sub_66AA20` (esi = path, push
mode) and the open `sub_66A8B0` (ecx = mode, edi = path). r1-mod hooks their calls in the open loop (0x4F4B4B,
0x4F4C17) and passes mode 0 (`stat`, `fopen` -> `StdFileStream`) for paths inside the mod folder; every other file
still comes from IIPS. Directory listings are unchanged, so a file only the mod has is opened by name but not
listed. On 3.19 `cx_fsfind` only checks the directories on disk (3.19's FS_FOpenFileRead is not mapped).

**Zones from a mod (3.19).** `mods\<name>\zone\<zone>.ff` replaces the game's zone of that name, or adds one the
game does not have (a map, say). Zones do not go through the search paths: DB_LoadXFile (`sub_49ED40`) formats
`<zone>.ff` and opens it with `sub_776F00` (disk, `CreateFileA` overlapped + no buffering) or `sub_776FA0` (IIPS,
`client_shipRetail\<language>\`), by the global read mode. Both return the handle in eax and in dl whether it is an
IIPS handle; the zone reader (`sub_484760`) uses IIPS or `ReadFileEx` by that byte for each zone. r1-mod hooks both
open calls (0x49ED94, 0x49EDA3): when the loaded client mod has the zone, it is opened as a file (dl = 0) whatever
the mode is, and `r1-mod.log` says `zone <zone>.ff from <path>`. The three calls of `sub_4A0410` ("is this zone
installed", 0x58F535, 0x59B091, 0x5BFC56) also see the mod's zones. The loader takes a mod zone like any other:
`IWff0100`, version 461, through its signature/encryption check (`sub_483B40`); unsigned `IWffu100` zones are
refused, so for now a mod zone has to be a retail-format zone. The loading bar's size sum (`sub_484C10`) is
unchanged. `cx_fspath` counts the zones served from the mod.

**A server's mod.** r1-server sends `r1_clientMod` with the movement dvars. When it names a mod other than the loaded
one while the client is in a match and `mods_dir` has that folder, r1-mod disconnects, loads it in the lobby (not saved
to `r1-mod.ini`) and rejoins the same server; without the folder it says so once and plays on. Back in the lobby the
dvar is cleared. On the server, `reset r1_clientMod` clears it (over rcon an empty `set` loses its quotes). Verified 2026-11-10: with `set r1_clientMod r1test` on the server, joining loaded `mods\r1test` and
rejoined by itself, and the mod's file was served from it.

Verified 2026-11-10 in a running client: a mod-only `images\r1test_only.iwi` and an overriding `images\$black.iwi`
were opened by the game's own `FS_FOpenFileRead` from the mod (search path 0) while `$white.iwi` still came from
`main`; `cx_clientmod off` and back rebuilt the paths both ways in the lobby without a restart.

## Stats overlay

The secure playerdata (`mp/playersecuredata.def`) holds rank, prestige and the unlock flags; the local backend serves
none, so r1-mod writes the values it is asked for into the buffer (offsets in `component/stats.c`). Every value it
replaces keeps the value that was there (when the engine or backend changes a value behind the overlay, that becomes
the profile's value), and each pass every 2 s writes what the settings want and puts back every value no setting wants
any more: lowering a setting, removing an override or `cx_stats 0` restores the profile's own values. The overlay's
values reach the server with the stats the client sends on connect; neither r1-mod nor the backend stores them.
Weapon XP is not written to the buffer: the item-info stub answers it per weapon (`weapon <name> <xp>`, else
`weaponxp`). Verified 2026-11-10: off restored rank 0, `uf_ak47_mp_rank` 0 and a raw field; `weapon ak47_mp 5000`
gave 5000 through the game's own item info (`sub_695BC0`) while other weapons kept the blanket value.

## Weapon swap style

`bg_weaponSwapStyle` is a match variable: the server sends it like the movement dvars, and it returns to 0 in the
lobby. 0 is QA. 1 asks for IW4's quick drop and raise: a switch from a primary to a pistol is a quick drop, and IW4
played separate `_quick` clips there (the gun goes away below the hip), where every QA weapon definition puts its
regular putaway (the over-the-shoulder flip).

How it attaches: `sub_556760` (plays view-model clip slot N, scaled to the weapon's time for that slot) is detoured
at its entry; for slots 22 (quick raise) and 23 (quick drop) it points the view model's anim set at
`<clip>_quick` when the asset table holds a loaded clip of that name with frames and bones. The timing stays the
weapon's, so prediction and server agree.

**Where the clips come from.** QA's zones do not contain the IW4 quick clips: the names exist in the client only as
placeholders (0 frames, no bones), and an early build that played them exploded the arms. The 1.1.1.13 zones have
them, and they animate the same bones as QA's own clips (QA's `viewmodel_cheytac_putaway` is 1.1.1.13's 35-frame clip
with the sleeve bones stripped). r1-server's `codol_xanim_export` exports them from your 1.1.1.13 install
into `iw4_quick_xanims.bin` (R1XA: each clip's serialized zone bytes plus its bone and
notify names as text). At start the client rebuilds each clip as an `XAnimParts`: arrays copied to aligned memory,
names turned into its own script strings with `SL_GetStringOfSize` (0x5F73A0, as the zone loader `sub_485710` does);
a clip with a back-referenced array or a delta part is refused. The bundle is looked for in the client mod folder,
then next to the DLL; without it style 1 changes nothing.

Verified 2026-11-10 on Seatown: 42 clips built; with style 1 the Intervention's quick drop to the M9 played
`viewmodel_cheytac_putaway_quick` (the gun goes below the hip) and looked right in game; no errors. Pistols have no quick
pullout in either build, so the pistol's own raise follows.

## Reload clip families

`bg_weaponAnimFix` (default 1; a server can send 0 for stock QA): a part can swap a gun's clips for its own set (the
vertical grip: `viewmodel_m1014_grip_*`), and QA ships some sets incomplete. The gripped M1014 has `grip_reload_loop`
but no grip intro or outro, so a reload went base intro (hand on the pump), grip loop (hand on the grip), base outro.
With the fix a staged reload keeps the family of its start clip: when the reload, reload-empty or the two other stage
slots (9-12) name another family than the start clip (slot 13, else the end clip 14), the same stage of the start's
family is used if loaded (`viewmodel_m1014_reload_loop` for the grip loop). Timing is unchanged. `cx_swapstyle` lists
what it replaced. Slot numbers come from the clip timing table (`dword_CDD6E0`: 9 `iReloadTime`, 11
`iReloadEmptyTime`, 13 `iReloadStartTime`, 14 `iReloadEndTime`).

## Movement dvars

iw4x's movement dvars, with iw4x's names, values and defaults. The server decides movement (the native server runs
its own C1 pmove) and the client predicts it, so each rule exists twice: in the server's pmove
(`r1-server\src\codol\player\codol_movement_dvars.c`) and in the QA client's prediction
(`src\client\component\movement.c`). The server sends each client its values (`s <name> "<value>"`) when the client
joins and whenever one changes; set them on the server (`cx_rcon set bg_bounces 1`). Back in the lobby the client
returns to the defaults. `cx_movement` prints what the client has. The server sends them to every active client from
its per-frame client loop (`SV_SendClientMessages`), spawned or not; until 2026-11-10 it sent them only from
`ClientEndFrame`'s playing path, so a player on the class screen or spectating got nothing until it spawned, which is
why the swap style once looked broken after a rejoin.

| Dvar | Default | Effect | Client site (IDA) |
|---|---|---|---|
| `bg_bounces` | 0 | 1: a jump step may land on a non-walkable slope (the IW3 bounce IW4 removed); 2: also keep the jump state where `Jump_ApplySlowdown` would clear it, for double bounces | `PM_StepSlideMove` 0x4219D8; `Jump_ApplySlowdown` 0x40E5E3 |
| `bg_bouncesAllAngles` | 0 | 1: `PM_ProjectVelocity` always projects; 2: with `bg_bounces`, steep surfaces (normal z < 0.3) are taken too | 0x415C94; 0x4219D8 |
| `bg_disableLandingSlowdown` | 0 | landing keeps the velocity | `PM_CrashLand` call 0x418731 |
| `bg_bunnyHopAuto` | 0 | holding jump jumps again on landing | `Jump_Check` 0x40EB0D |
| `bg_playerCollision` | 1 | 0: players move through each other (shots still hit) | `CG_ClipMoveToEntity` call 0x458EDE |
| `bg_playerEjection` | 1 | overlapping players are pushed apart at `g_playerCollisionEjectSpeed` (25); server only | — |
| `bg_climbAnything` | 0 | every surface is a ladder | `PM_CheckLadderMove` traces 0x41C39B, 0x41C44B |
| `bg_elevators` | 0 | iw4x's elevators: 1 normal (IW4: a spot found to leave a solid is taken even when the trace down from it starts solid), 2 easy (also a spot that is itself solid; on the server stance changes also ignore headroom); 0 is QA's own behaviour | `PM_CorrectAllSolid` 0x418240 (3.19 0x416AE0) |
| `player_duckedSpeedScale` | 0.65 | crouch speed scale | `PM_CmdScaleForStance` 0x416960 constants |
| `player_proneSpeedScale` | 0.15 | prone speed scale | same |
| `cg_noclip_scaler` | 3 | noclip speed scale | move scales 0x416670, 0x416820, 0x416AA0 |
| `cg_ufo_scaler` | 6 | ufo speed scale | same |
| `bg_rocketJump`, `bg_rocketJumpScale` | 0, 64 | rockets push the shooter back along the shot (not exclusive launchers such as killstreaks); server only | — |

How the client attaches: the constants (3.0, 6.0, 0.65, 0.15) are operands that now read the dvar's value at +0x0C,
the `fmul m64` ones turned into `fmul m32` (same length); the tests are short jumps to stubs that check the dvar and
continue at the original branch targets; `PM_CrashLand`, the two ladder traces and the entity clip are call-site hooks.
Each site is checked against its expected bytes; the log line `r1-mod: movement dvars registered, 20 pmove sites
patched` says all matched. The dvars are registered and the sites patched on the game thread (`cx_movement install`,
queued once at start), because `Dvar_Register*` keeps state in the caller's thread-local storage.

Verified 2026-11-03 against the native server: all 20 sites patch, rcon `set`s reach the client within a frame or two
(`cx_movement`), and spawning, dying and respawning on the patched pmove log no errors or prediction corrections. The
movement itself (bounces, auto hop, collision, ejection) was not exercised yet; it needs a player at the right spots.

On 3.19.26.22 (2026-11-17) the same dvars, `cx_movement`, `cx_yawspeed` and `cx_pitchspeed` work too: each QA pmove
function was matched to its 3.19 copy in IDA (most are 95-100 % the same instruction sequence) and the sites carried
over; the log line there says `24 pmove sites patched` (no weapon change-back site, the server runs 3.19's own
weapon code). Turn speeds are the same dvars `965`/`966` (pointers 0x3330D5C / 0x7575098). Addresses and the
playerState shifts are in the header of `src/client/component/movement.c`. Not yet tried in a match.

Not ported: `bg_disableBarrierClips` (the QA client's contents bits for player clip are not mapped yet),
`bg_ladderFixedInput`, `bg_sprintIgnoreRepress`, omnimovement and dive.

Before this, the native server's `StuckInClient` was empty (no ejection at all) and every player-fired rocket pushed
the shooter back by 64 (the CoD4 kick). With the defaults, ejection is now on and the rocket push off, as in iw4x and
stock QA.

## HUD info

Text for players and mod developers, drawn like the version banner (the dev font, white, half scale, values coloured
with `^2` / `^3` / `^1`) and stacked in one corner. Real dvars on both builds, so `r1_drawCamera 1` works in the
console, a config or a bind; changes are saved in `r1-mod.ini` (key in brackets).

| dvar | values |
|---|---|
| `r1_drawFps` (`draw_fps`) | 0 off, 1 frame rate, 2 + frame time, 3 + the slowest frame of the last second |
| `r1_drawNet` (`draw_ping`) | in a match: 0 off, 1 ping, 2 + jitter and packet loss (last 5 s), 3 + packets per second in and out, 4 + KB/s in and out and the server address, map and game type |
| `r1_drawSpeed` (`draw_speed`) | in a match: 0 off, 1 horizontal speed in units/s, 2 + vertical speed and the peak of the last 2 s |
| `r1_drawCamera` (`draw_camera`) | in a match: 0 off, 1 camera origin, angles (pitch yaw roll) and fov (horizontal x vertical), 2 + forward vector, viewport and `cg_fov` / `cg_fovScale`, 3 + the predicted player state (origin, view angles, velocity, view height) |
| `r1_hudInfoCorner` (`hud_corner`) | 0 top right (right-aligned), 1 top left, 2 bottom right, 3 bottom left (above the banner) |
| `r1_hudInfoScale` (`hud_scale`) | text scale 0.2 to 2, 0.5 = the banner's |

Where the values come from:

- Ping is the value the snapshot parser stores (3.19 client state +0x3B9C, QA +0x3544; client state = pointer
  0x76638F4 / 0x1A2E838 xor 0x6891D1C7). Jitter is the smoothed change between ping samples 50 ms apart.
- Packets are counted in the game's packet send and receive functions (the ones direct connect hooks), so Demonware
  and direct peers both count. Loss is the gaps in the server's netchan sequence numbers; a jump of 1000 or more is
  a resync, and when resyncs are common the figure reads `n/a`.
- The camera is the refdef inside cg (QA cg+0xAE4E4, 3.19 cg+0xB7E7C): viewport, tanHalfFov, view origin and axis.
  The angles come from the axis, so they follow whatever the game renders (killcam, spectating, third person); the
  player state's own angles are on `r1_drawCamera 3`.

The game's own `cg_drawFPS` (the frame-time graph) is a separate dvar and unchanged.

## Loose UI files

The frontend is one Scaleform movie, `scaleform/default/codo.gfx`, a rawfile in `ui_mp.ff`. Every file the UI opens
goes through the game's `FileOpener` (vtable 0xC7C4C8, slot 1 = 0x6B94A0). DllMain replaces that slot: when
`ui\<path>` exists next to `r1-mod.dll` (for the frontend `ui\scaleform\default\codo.gfx`), it is served in a
Scaleform `MemoryFile` the same way the original serves the rawfile; otherwise the original runs. Each file is read
once per session and logged (`r1-mod: UI file ... loaded from ...`).

## In-game console and server browser

The QA build compiled IW4's drop-down console out (CL_InitRenderer 0x467E20 still loads the `console`
material and `fonts/consoleFont`, but nothing draws them) and has no server browser. r1-mod draws both
with Dear ImGui 1.92.7 (`deps\imgui`, MIT) in `src\client\component\overlay.cpp`.

| Key | Panel |
|---|---|
| `` ` `` / `~` | console; Shift+`` ` `` makes it taller, Esc closes. Tab completes commands and dvars (matches are listed under the console: name, type in its own colour, value, and what the dvar accepts: `0 / 1`, a range, an enum's options, text or `r g b a`; the default follows when the value differs); for a command, its argument forms and what it does, from this file's command tables (`tools/gen_command_usage.py` writes `command_usage.h`; run it after changing a command row), Up/Down walk the history (kept in `r1-mod_history.txt`), PageUp/PageDown scroll, `clear` or Ctrl+L empties it. The frame rate shows next to the version |
| F6 (or `cx_browser`) | server browser: Refresh (F5), sort by column, hide empty/full, search; double-click, Enter or Join connects through `cx_match`. Ping is coloured, password servers are marked |

Text and spacing scale up on screens taller than 1080 pixels.

The console shows r1-mod output and the game message windows (chat, obituaries, server prints: the 7
callers of 0x45B070 are hooked; the QA build has no Com_Printf). Lines run through the same line
runner as the external console. A game message repeated back to back is shown once and then counted
("(repeated N more times)" when another line arrives); every 500 repeats `r1-mod.log` gets the call site, message
window and a stack. That found the announcer flood of 2026-11-03: on mp_rust_long "我们上吧" (subtitle of
`UK_1mc_boost`) ~950 times a second. Window 3 is sound subtitles: QA prints an alias' subtitle each time the sound
starts (sub_444430, from the sound update `sub_70C660`), and it restarts an entity's loop sound every frame (cgame
frame 0x529114: `if (ent->loopSound /* +0x17C */) sub_5019B0`). The native server sent loop sounds as C1 sound
slots, which named the announcer line in QA's table; it now translates them (`r1-server\src\sv_snapshot.c`).

The browser asks the master in `[r1-mod] master=` (default `127.0.0.1:20810`, the backend's
`local_auth.master`) for `getservers`, then each listed server for `getinfo`, and shows host name, map,
mode, humans/slots (+bots) and ping. The native server heartbeats to that master when started with
`+set sv_master1 127.0.0.1:20810` (`tools\dev\run_native.ps1` does; r1-server's `server.ini` has `master`). Joining
uses the lobby's StartGame path: the backend first asks the server for its match key (`getmatchkey`, with
`join_password` from `r1-mod.ini`) and puts it in the StartGame, so any reachable r1-server can be joined. A server on
this PC that does not answer gets the older local key file instead.

`r1-mod.ini` keys: `console_key` and `browser_key` (Windows virtual-key codes, defaults 0xC0 and 0x75),
`master`.

How it attaches:
- **Drawing:** on the render thread, inside the last scene of each frame: the call to 0xAD3DA0 right before the
  EndScene of the end-of-frame function 0xA986B0 (site 0xA98795) is hooked, and the panels are drawn on the back
  buffer of `dx.device` (0x103208C). The device object is not touched: swapping its vtable crashed the renderer
  (0xA945F8), and the game presents through neither Present nor PresentEx of the device.
- **Input:** the game window (0x3749AAC) is subclassed. While a panel is open, keyboard and mouse messages
  go to ImGui (key and button releases also reach the game, so nothing stays held) and keyCatchers
  (0x1A2E7E4) bit 0, IW4's KEYCATCH_CONSOLE, is set: IN_MouseMove (0x45EE80) then frees the cursor
  instead of re-centring it.

## Direct connect

`connect <ip>[:port]` (default port 28969) swaps the Demonware transport for one UDP socket for that peer.
Verified 2026-10-29 against `tools\net\udp_listen.py`: the client sends `getchallenge 0 "<id>"` every
3 s, and replies from the listener reach the engine (`cx_net` shows sent/received counters).

Hooks (call sites patched, each checks the original target first):

| Site | Replaces | Behavior for the direct peer |
|---|---|---|
| 0x46BA49 | `DW_XNADDR_ToNetadr` | fills netadr {4, ip, port, handle 0x7FFFFFFF} |
| 0x46BA6A, 0x640CC0, 0x6D6337, 0x6D63F7 | `DW_NetadrToString` (0x6D6A40) | name "direct" |
| 0x465C55, 0x685D80, 0x685E11, 0x6E75A8 | `DW_PeerState` (0x6D61D0) | reports connected (2) |
| 0x6429C0 | `DW_SendPacket` | `sendto` |
| 0x598915, 0x598AE5 | `DW_RecvPacket` | non-blocking `recvfrom` first |

The handle must be out of range for both signed (`< 157`) and unsigned (`<= 0x9C`) table checks;
`0xFFFFFFFF` crashed in `DW_NetadrToString`.

Test loop: `tools\net\udp_listen.py 28969 udp_listen.log [--reply]` answers or logs what the client sends.

## 3.19.26.22

`r1-mod.dll` also recognises the 3.19.26.22 retail client (file version 1649370). There it starts the console,
the in-game console, the version banner and the parts of r1-mod listed below; the rest of this file is QA's:

- the console window and `r1-mod_in.txt` take lines; `dvar <name>`, `cmdlist [filter]`, `cx_dvar`, `r1mod`;
- any other line goes to the game's command buffer, so engine commands run and `<dvar> <value>` sets a dvar
  (the engine's own `Dvar_Command`);
- the in-game console (`` ` ``, Shift+`` ` `` taller, Tab completes, the same ImGui panel as on QA) with r1-mod's
  output; `cx_version [0|1]` (the banner at the bottom left: r1-mod's version and the game's build, read from the
  exe's own version resource) and `cx_shot <file.bmp>`. The server browser (F6, `cx_browser`) runs here too and joins through `cx_match`: `room.leave`, `room.create`
  (both are engine commands in 3.19 as in QA), then the backend's StartGame push from `startgame.trigger`. A server on
  this PC needs no `getmatchkey` (the backend writes `backend\state\securitykey.bin`, which the server reads through
  `codol_securityKeyPath`); a remote one needs an r1-server that answers it. 3.19's room pool is not mapped, so the
  QA free-slot wait is skipped. The
  game's own message windows (chat, obituaries) are not in it;
- the stats overlay and the F7 stats panel (`cx_stats`, `cx_statspanel`): level, prestige and unlock flags as on
  QA (the secure-field offsets are found at run time through the engine's own setter, 0x50F120), plus COD points
  and coins (`cx_stats cp N coins N`, the wallet table 0xC8E4078); `cx_unlock` (sub_5E3550, QA's sub_695A10);
- `cx_chat [0|1]`: in a match the chat box sends `say` / `say_team` to the game server (1, default, `chat_to_server`)
  instead of the Demonware room the lobby backend relays from (0, the game's own: room flood limit and relay delay).
  One branch in the message mode's Enter handler 0x5B57E0: the jz at 0x5B58C0 after the room's "channel up" check
  becomes a jmp, so the game's own server path runs;
- the IW4x text colour codes and `cx_textcolors` (same codes as on QA, plus 3.19's own `^a`; the code checks are at
  0xBDE0F0 / 0xBDE820 (glyph loops), 0xBE9080 / 0xBE91D0 / 0xBE93B0 (width) and 0x7748B0 (stripper), ColorIndex 0x7741B0
  and the colour function 0xBDD850 are replaced);
- the player name: `name=` in r1-mod.ini goes into dw_username and the name dvar (`cx_name`), and `cx_notutorial`
  turns the lobby's onboarding help overlays off (dvar 3402);
- the first-run onboarding skipped (`UiCppOnboarding`'s step machine finds onboard_complete and
  onboard_character_selected set);
- NULL guards on `_atof`, `_atol`/`_atoi`, `_strstr` and `_strncpy`: the client reads its publisher config
  (configs_s.info, encrypted, which the local backend serves empty) without null checks and ended itself; and
  `Com_Error`, `Sys_Error` and CRT invalid-parameter (`__invoke_watson`) calls are logged with their arguments;
- `connect <ip>[:port]` (direct UDP, the QA hook set at 3.19's addresses) and `cx_cs` (the configstring checksum
  check skipped; 3.19's value is 4290080126). When the client first builds its net-const configstring tables it
  writes `r1-mod_ncs319.tsv` and `r1-mod_cstypes319.bin` next to the DLL (`cx_ncs319`), for r1-server.

The frame hooks are the QA ones at the same places in 3.19's code (`render.c`, rows in `engine_map_319.h`):

| | QA 3.3.3.3 | 3.19.26.22 |
|---|---|---|
| end of the 2D pass, main thread: banner, window subclass, key catcher | 0x47010F -> 0xAA7300 | 0x47550C -> 0xBEC880 |
| right before the frame's EndScene, render thread: ImGui, `cx_shot` | 0xA98795 -> 0xAD3DA0 | 0xBE08D5 -> 0xC1AE70 |
| `dx.device` | 0x103208C | 0x11C0E8C |
| main window / keyCatchers / connState | 0x3749AAC / 0x1A2E7E4 / 0x1A2E7EC | 0x81AA758 / 0x76446A8 / 0x76446B0 |
| R_AddCmdDrawText / small dev font / ScreenPlacement | 0xAA61A0 / 0x1A1AD98 / 0x1A32500 | 0xBEB720 / 0x1C1F6C8 / 0x1C2B1A0 |

Each call site is checked (an `E8` to the expected function) before it is patched; a different exe gets no hook
and a line in the log. 3.19 creates its device with `Direct3DCreate9Ex` when d3d9.dll has it, which ImGui's DX9
backend handles as a plain device.

Everything else in this file (server browser, `cx_match`, playerdata, intro skip, UI files, movement dvars,
weapon animations, the kept settings) is QA 3.3.3.3 only: those components hold QA addresses and are not started.

How it attaches (`src\client\game\game.c`, addresses in `engine_map_319.h`):

- `engine_detect` tells the builds apart by code: QA by the first bytes of `Cbuf_AddText`, 3.19 by `Cmd_Argv`
  (0x443F60), whose bytes hold the addresses of the command level and argc table. The exe has no relocations.
- 3.19 has no `Cbuf_AddText` function (it is inlined at about 49 sites), so r1-mod appends to `cmd_text[0]`
  (0x76595A4: `{data, maxsize, cmdsize}`) itself, under the engine's lock (0x81A55A0).
- One command list (0x33303B0) instead of QA's two; the executor moves the command it runs to the front, so
  r1-mod checks that its nodes stayed in after linking them.
- Dvars are laid out as in QA where the console reads them: name +0, type +8, value +0xC, hash chain +0x48.

### Launching 3.19 with r1-mod.exe

`r1-mod.exe` can start the 3.19 client itself (set `build=319` in `r1-mod.ini`, or pass `--319`). The retail
`codoMP_client_shipRetail.exe` is LZ4-packed and guarded by Tencent's protection module, so the launcher does
not run it directly; it runs the **statically unpacked image** (`cod319_1649370_unpacked.exe`, sha256
`55f067ac...`, base 0x400000, no relocations). r1-mod.ini keys:

- `game_dir_319` - the real 3.19 install folder; it becomes the client's working directory, so
  `codoMP_client_shipRetailBase.dll`, the zones, `cacert.pem`, bink/cef/D3DX etc. resolve from there.
- `game_exe_319` - the unpacked image (default `cod319_1649370_unpacked.exe`): an absolute path, or a filename
  looked up inside `game_dir_319` (drop the unpacked exe into the install, or point at it wherever it lives).
- `extra_args_319` - appended after `-q`.

What the launcher does for 3.19 (`main.c`, `patch_mem_319`): spawn the unpacked image `CREATE_SUSPENDED` with
cwd = `game_dir_319` and args `-q`, apply two in-memory patches that skip the protection module, then inject
`r1-mod.dll` with the existing entry-point-hold method and resume. The two patches (preimages verified before
writing; refuses on mismatch) let the unpacked/modified image boot without TerSafe/ACE killing it:

| VA | before | after | effect |
|---|---|---|---|
| 0x642752 | `push offset "TerSafe.dll"` | `jmp 0x642785` | skip `LoadLibrary("TerSafe.dll")`/`CreateObj`; the protection object at 0x82E1584 stays null |
| 0x64278E | `jz 0x64285A` | `jmp 0x6427D7` (+nop) | skip both the null-object error branch and the virtual call on the (null) object |

The launcher also starts the local backend for 3.19 (`backend_cmd_319`, empty = the default: auth 8443, lobby 3075,
address discovery 3074, STUN 8000, the 3.19 certificate and profile database under `build\`; point `backend_dir`
at the repository's `backend` folder). The 3.19 folder's own `dwauth.ini` (127.0.0.1 3075 / 8443) and `stun.ini`
(127.0.0.1) are left as they are; `skip_intro` is QA-only.

### 3.19: login, lobby, and joining an r1-server

What the 3.19 client needs from the machine and the backend (all live-verified 2026-11-16):

- `iips.ini` in the 3.19 folder must say `enable_iips=1` (with 0 the client looks for loose files 3.19 does not ship
  and stops on a missing images/default.iwi).
- **Administrator rights are no longer needed** (live-verified 2026-11-17): the launcher loads `r1-iips.dll` before
  `r1-mod.dll` (`iips_noadmin_319=1`, the default; source `src/iips/main.c`). Only Tencent's IIPS wanted admin, not
  the game: `IIPS\iips.dll` asks for SeCreateGlobalPrivilege (a UAC-filtered token never has it), makes shared
  memory and mutexes named `Global\IIPSShareState_MMF_...`, `Global\ReadBitMapInfos_...` and so on, and starts
  `IIPS\IIPSHostApp.exe`, whose manifest says requireAdministrator. Without help a non-elevated client stops with
  "IIPS init error". In a non-elevated process `r1-iips.dll` patches the imports of every module from `IIPS\` so
  `Global\` names become `Local\` (both processes run in the user's session, so they still meet), reports the
  privilege as granted, and starts IIPSHostApp with CreateProcessW under `__COMPAT_LAYER=RunAsInvoker` (no UAC
  prompt), loading itself into it at its entry point. An elevated run is left exactly as before. Log:
  `r1-iips.log` in the game folder. Do not mix the two: an elevated IIPSHostApp left over from an admin run uses
  the `Global\` names, so close it before starting without admin.
- Auth is the HTTPS JSON `POST /auth/` on 8443 (TLS 1.0, old OpenSSL ciphers); the 3.19 folder's `cacert.pem` must
  trust the backend's certificate. The reply is QA's plaintext ticket.
- The lobby on 3075 opens with (200, 200, 210, 220) and accepts protocol 210 back; the QA service handlers answer
  everything it asks at login.
- After login the client probes **UDP 3074** for its address (a default built into it, not its lobby port); with no
  answer it logs "Address Fail" and about 20 s later ends with `@SF_UI_DW_LIVE_DISCONNECTED` ("lost connection to
  the lobby service"). The backend answers there with `--discovery-port 3074`.

Joining an r1-server goes the QA way: the player creates a room (开始游戏 Start Game -> 自定义 Custom -> 创建房间
Create Room), which creates the room's chat channel (lobby 11/13); a StartGame room push (`backend\startgame.trigger`
"ip port", or the room's own start) sends the client to the server, and the client opens a bdDTLS association with
the StartGame's security key. Differences from QA, and where they are handled:

| | QA 3.3.3.3 | 3.19.26.22 | handled in |
|---|---|---|---|
| StartGame host address (bdCommonAddr) | 6 slots, 37 bytes | 11 slots, 67 bytes (sub_B95C50 takes no other size: "1102 2 <n>") | backend `rooms.py`, by the lobby header |
| bdDTLS COOKIE_ECHO | 189 bytes | 219 bytes (the 67-byte address) | r1-server `codol_network.c` folds it |
| DATA records, stats upload | QA scheme | the same | - |
| gamestate configstrings | 13-bit index (7058), block-3 count 10 bits | 14-bit index (12761), 11 bits; every range moved | r1-server `codol_319Gamestate` |
| net-const checksum | 3852334052 | 4290080126 | `cx_cs` skips the check |

With all of the above a 3.19 client reaches the server's gamestate. The configstring numbering (QA -> 3.19) is in
r1-server's `codol_319_csmap.h`; snapshots and player state have not been compared yet.

The client can also be injected manually if it is already running unpacked (e.g. started by another launcher):
`uv run --with frida python tools\dev\inject.py <dll> <process name or pid>`.

State 2026-11-16: the frame hooks, the in-game console, login, the lobby, onboarding, stats, the wallet and the
join path up to the gamestate were seen working in a live 3.19 client.

State 2026-11-15: the detection and every address in `engine_map_319.h`, and the two launch patches above, were
checked against the unpacked 3.19 exe and the QA exe on disk. The launcher's 3.19 path builds and is
statically verified but has **not been run in a live 3.19 client yet** (pending: spawn the unpacked image, see
the console attach). First live boot is the next step.

### 3.19: a different 3D scene behind the menus (`menu_scene`)

The frontend's 3D backdrop is a real map, `mp_ui_viewer`. Its world is inside `ui_mp.ff` (3.19 has no viewer zone of
its own). The viewer (sub_616F60 -> sub_456510) loads `maps/mp/mp_ui_viewer.d3dbsp` as a local world, spawns its 60
`script_origin`s and puts the camera and characters on them by targetname, through `mp/cameraPosTable.csv` in
`code_post_gfx_mp` (team_lobby = `team_camera_urb` + `s1_place1..9`, weapon_loadout = `weapon_pos`/`weapon_camera`,
...). The engine also branches on the map name (`strstr(mapname, "ui_viewer")` in cgame set-up), so the name stays.

`menu_scene=<map>` in `r1-mod.ini` (`src\client\component\menu_scene.c`, installed from DllMain):

- appends `<map>` to the ui_mp zone list (call 0x4FCE4F in sub_4FCD50, same alloc flags as `ui_mp`), so it loads
  right after `ui_mp` and is freed with it. `gfx_map` (21), `com_map` (16), `glass_map` (17) and `fx_map` (20) are
  singletons (pool = one static struct, alloc handler table 0xE5C280 returns it, init/free are nullsubs), so the
  later zone overwrites them and the viewer's lookup of `mp_ui_viewer` renders the other map. `col_map_mp` (15) and
  `map_ents` (19) have pools of 2: the viewer keeps its own clipmap and entities.
- rewrites the viewer's entity string when CM_LoadMap (sub_662D90) fetches its clipmap (calls 0x662E10 / 0x662E47;
  MapEnts at clipMap +0x98). The origins fall into ~10 stations a thousand or more units apart. Each one is moved
  rigidly so its camera stands on one spot of the new map, facing the way the spot faces: `menu_scene_spot=<classname>
  <index>` (default `mp_tdm_spawn 0`) or `menu_scene_pos=<x> <y> <z> <yaw>`. `cx_menuscene [classname]` lists the
  map's spawns and intermission points.

Not verified live yet. Open questions: the match transition (both zones free the shared world singletons), pool
limits with a whole map's models next to ui_mp, and how the ui_viewer vision/cfg look on another map.

### 3.19: the gametype zone in the frontend (`lobby_gametype_zone`)

The same ui_mp zone list hook (0x4FCE4F) also appends `common_gametype_mp` with its `patch_` and `localized_` zones,
named the way the match loader's `sub_49E540` names them, and with ui_mp's alloc flags. This happens whether or not
`menu_scene` is set, and only when the zone is not already loaded (`sub_49F180`). `lobby_gametype_zone=0` in
`r1-mod.ini` turns it off.

Why: the client numbers weapons itself, in net-const order. 1135 come from `common_mp` and 88 more from
`common_gametype_mp`; a composed gun (`*a <id> ...`) takes the next index (`sub_42F3E0` -> `sub_42F1E0`, counter
0x827F738). A match started from a room preloads the gametype zone (`sub_49E600`), so composed guns start at 1224,
which is what codoMP_319 uses. A join from the server browser gets a StartGame pushed by the backend, and the client
preloads nothing: its gamestate held only the lobby's zones, the first composed gun got 1136, and the join ended with
`181 <name> <client index> <server slot>` (`sub_59B560`). With the zone loaded in the frontend, both paths count the
same.

No zone is loaded twice: the frontend start (`sub_4FE740`) frees flags 0x1E and the match loader frees flags 6
before loading, and `sub_49E540` skips a zone that is still loaded. The start-up log line `common_gametype_mp loaded
with the frontend (N loads so far)` reports it.

### 3.19: Discord rich presence (`discord=1`)

`src\client\component\discord.c` talks to the Discord desktop client over its local pipe
(`\\.\pipe\discord-ipc-0..9`). Each frame is an opcode, a length and JSON. The handshake
`{"v":1,"client_id":"<id>"}` is answered with READY, and after that `SET_ACTIVITY` frames set what friends see. No
Discord SDK is used.

- `r1-mod.ini`: `discord=1`, `discord_app_id=<Application ID>`, and `discord_image=<asset key>` (default `logo`).
- The Application ID comes from a Discord application at discord.com/developers/applications. Its name is what
  appears after "Playing". Images go under Rich Presence > Art Assets, named by the asset key.
- Shown in the menus: "In the menus". While loading or in a match: "`<mode>` on `<map>`", from `g_gametype`
  (`war` becomes Team Deathmatch, and so on) and `mapname` without the `mp_` prefix, with "Loading" until the match
  runs (connection state 10). Also shown: the time since the match or the menus began.
- It checks every 5 s and sends only on a change; Discord allows 5 updates per 20 s. It reconnects when Discord
  restarts and clears the status on `cx_discord 0`.
- A wrong ID is answered with `{"code":4000,"message":"Invalid Client ID"}`, which `cx_discord` shows.

### 3.19: Steam presence (`steam=1`, experimental)

With `steam=1` in `r1-mod.ini` (off by default) and Steam running, Steam friends see "Playing r1-mod"
(`steam_name=<text>` changes the name). `cx_steam 0|1` turns it off or on in game; `cx_steam` alone prints the state
and the games Steam counts as running. `r1-mod-steam.exe` must sit next to `r1-mod.dll`. Code:
`src\client\component\steam.c` and `src\steamwatch\main.c`.

How it works: no Steamworks SDK file is shipped. The client loads the running Steam's own `steamclient.dll`
(`HKCU\Software\Valve\Steam\ActiveProcess`, `SteamClientDll`) and talks to it through the private
`CLIENTENGINE_INTERFACE_VERSION005` interface, as IW4x once did. It adds a temporary non-Steam shortcut called
"r1-mod" for `r1-mod-steam.exe --steam-watch <game pid> <app id>` and asks Steam to launch it. Steam then tracks that
windowless watcher as the game being played. The watcher exits with the game or on `cx_steam 0`.

Findings in steamclient 11.22.14.96 (2026-11-09):

- IW4x's `IClientUser::SpawnProcess` no longer exists in the client IPC; none of the 259 `IClientUser` proxies has
  that name.
- `IClientUtils::SetAppIDForCurrentPipe(app, true)` (what `ConnectToGlobalUser` does with `SteamAppId`) registers a
  running game only for an owned Steam app: the steam.exe side masks the ID to 24 bits. A shortcut app gets 0 back.
- Engine slots: 0 `CreateSteamPipe`, 1 `BReleaseSteamPipe`, 3 `ConnectToGlobalUser`, 6 `ReleaseUser`,
  8 `GetIClientUser`, 14 `GetIClientUtils`, 58 `GetIClientShortcuts`. Proxy methods are found by name at run time:
  each proxy pushes its own `"IClientX", "Method"` strings. When two proxies sit back to back, the entry whose push is
  nearest its start wins.
- Shortcut paths go in unquoted, because Steam adds the quotes. A quoted exe makes the launch fail
  (`gameprocess_log.txt`: `Failed running GameID ...`).
- When Steam launches a shortcut, it can write `steam_appid.txt` (the shortcut's app ID, as a signed number) into the
  shortcut's start folder. Any process started later from that folder reads the file, and Steam refuses its
  `ConnectToGlobalUser` (it returns 0), because that app ID no longer exists. Restarting Steam does not help. So the
  start folder is `%LOCALAPPDATA%\r1-mod\steam`, never the game folder, and the watcher deletes the file on exit
  when it holds its own app ID.
- "Temporary" shortcuts stay in the library after the process that added them exits, so every start would add one
  more "r1-mod". Before adding its shortcut, `steam.c` looks up the watcher with `GetAppIDByExeName` and removes
  each match with `RemoveShortcut`. The lookup matches only the quoted path, the way Steam stores it, and returns
  one entry per call.
- An elevated 3.19 client (started as administrator) cannot see `HKCU\Software\Valve\Steam\ActiveProcess`. `steam.c` then finds `steam.exe`
  in the process list and takes Steam's install path from `HKLM\SOFTWARE\WOW6432Node\Valve\Steam`. Presence worked
  in game this way on 2026-11-17.
- Each launch gets a new app ID, and Steam makes `steamapps\shadercache\<app id>` with four empty subfolders. The
  watcher removes them on exit, but only the empty ones.
- Checked outside the game on 2026-11-17 (harness running `steam.c`). `cx_steam` shows "Steam counts 1 game
  running … `<- r1-mod`". `gameprocess_log.txt` shows "adding PID … as a tracked process" and a games-list update.
  `cx_steam 0`, then `1`, then exit each start or end the tracking. Not yet run inside the 3.19 client.

## Notes

- Commands need a node in both lists: `0x2E0111C` (walked by the executor `0x58D910`) and `0x2E01224`
  (`Cmd_FindCommand`). A node in only one list is found but never run, or run but not found.
- Commands sent while the client is busy (e.g. `vid_restart`) can be delayed or lost; wait a few seconds.
- Not done yet: answering the challenge (needs a QA-compatible game server), `disconnect`, Com_Error output
  mirroring, mod fastfiles (client mods replace loose files only: see "Client mods").
