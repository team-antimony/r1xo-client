# r1dbg: test tools for r1-mod development

A GSC mod for checking ports and assets in a running match: weapons and skins one by one, view models, player
bodies, heads and attachments, world models on a dummy you can walk around, and animations and emotes on dummies.
It replaces no game type: it works in whatever mode the server runs.

## Loading it

```
cx_mod r1dbg
```

`cx_mod` puts the mod folder into the server's script mods (`codol_scriptMods`) and restarts the map (see
`docs\CLIENT.md`, "GSC mods"); `cx_mod off` goes back and resets the client dvars the mod set (`client_off.cfg`). The server prints
`r1dbg: ready on <map> ...` to its console when the scripts started.

How it starts: r1-server runs `maps/mp/gametypes/_r1_main::init()` after every game type's start-up and reads its own
`scripts/r1` copy last, so the mod's `_r1_main.gsc` is the one that runs. It starts what r1-server's copy starts (the
trophy system and the `endgame` command) and then r1dbg. That needs an r1-server that ships `scripts/r1`
(`_r1_main`, `_r1_trophy`, `_r1_admin`); a server without them fails to compile the mod.

## Sending commands

Commands go through the server dvar `r1dbg` (polled 20 times a second), from the r1-mod console:

```
cx_rcon set r1dbg give ak47_mp
cx_rcon set r1dbg @bots give m4a1_mp
cx_rcon set r1dbg spawn me | wait 1 | spin 45
```

A line is `[@target] <command> [arguments]`. `|` separates commands that run one after another; `wait <seconds>`
pauses between them. Output goes to every human player's message window (and so to r1-mod's in-game console), to the
server console and log (`r1dbg: ...`), and to the dvar `r1dbg_out` (`cx_rcon r1dbg_out`).

Targets: `me` (the first human; on a server with only bots, the first player), `all`, `bots`, `humans`, an entity
number, or part of a player's name. Without `@` the default is `r1dbg_target` (`target <spec>` changes it).

Keys make a sweep comfortable:

```
bind F9 "cx_rcon set r1dbg next"
bind F10 "cx_rcon set r1dbg prev"
bind F11 "cx_rcon set r1dbg info"
```

`help` lists the groups, `help <group>` a group's commands, `help <command>` one command.

## Commands

**core**

| Command | |
|---|---|
| `help [group\|command]` | groups, a group's commands, one command |
| `target [spec]` | default target |
| `players` | entity number, name, bot or human, team, alive |
| `info` | held weapon (base and attachments of a composed one), ammo, view model, body, position |
| `pos` | origin and yaw, printed as a `tp` line |
| `tp <x> <y> <z> [yaw]` / `tp <player>` | move there / behind another player |
| `save [name]` / `load [name]` | remember a spot and go back to it (compare guns at one spot) |
| `bring [distance]` | line the targets up in front of you, facing you: `@bots bring` |
| `freeze [0\|1]`, `god [0\|1]` | freeze controls; full health (both survive a respawn) |
| `hide` / `show` | the player model |
| `third [0\|1]` | third person (client dvar `camera_thirdPerson`) |
| `fov <scale>` | field of view scale (client dvar `582`, cg_fovScale) |
| `cdvar <name> <value>` | any client dvar on the target |
| `dvar <name> [value]` | show or set a server dvar |
| `bots <n>` | keep n training bots (`scr_codol_bots`; the map needs bot waypoints) |

**measure** (devmap / `sv_cheats 1` only, like god, noclip and ufo)

Fly with `ufo` or `noclip` and read the numbers. All three are ordinary r1dbg commands, so rcon tools such as
IW4MAdmin can send them (`set r1dbg @<player> measure 1`).

| Command | |
|---|---|
| `measure [0\|1]` | readout on the right: eye x/y/z, yaw, pitch, the point you aim at and its distance, the ground under you and your height above it, distances to marks A and B (straight, flat, vertical), and the menucam numbers |
| `mark <a\|b> [here]` / `mark clear` | put mark A or B where you aim (`here`: where you stand) |
| `menucam [0\|1\|all]` | the 3.19 menu backdrop from your point of view: your eye is the lobby camera, and dummies dressed like you stand where the lobby characters would (`1` your own character, `all` the line-up of 9); they follow your view |
| `menucam pin` | prints `cx_menuscene_pos x y z yaw` for r1-mod's `menu_scene` (run it in r1-mod's console on the 3.19 client, then `cx_menuscene_save`) |

menucam readout: `menu_dist` eye to your character's feet, `menu_floor` the floor height the menu will use (the
ground under your character), `cam_drop` how far the menu camera sits below your eye (it is 31.7 above the floor in
the viewer map), `uneven` how far the ground under the line-up strays from that floor (characters sink or float).
Binds that make it quick:

```
bind F9 "cx_rcon set r1dbg menucam pin"
bind F10 "cx_rcon set r1dbg mark a"
bind F11 "cx_rcon set r1dbg mark b"
```

**weapons**

| Command | |
|---|---|
| `give <weapon> [nosw]` | give, fill and raise (nosw: do not raise); given again after a respawn |
| `take [weapon\|all]` | the held weapon, one by name, or all |
| `weapons` | everything the target holds, held one marked |
| `switch <weapon>` | raise a weapon the target holds |
| `ammo [clip [stock]]` | fill every weapon, or set the held one's ammo |
| `infammo [0\|1]` | keep the held weapon full |
| `drop` | drop the held weapon: its world model on the ground |
| `class <1-8>` | the two weapons of the target's own profile class, as a match gives them (composed attachments, 3.19 skins, akimbo) |
| `weapinfo [weapon]` | class, type, ammo, fire and reload time, world model |

Names are the server's weapon names. A gun only the 3.19 bridge defines on the client is not a server weapon: the
server plays it as its QA stand-in and only a class carries the skin, so put it in a class in the lobby
(`cx_loadout 1 primary honeybadger_mp`), join, and use `class 1`.

**lists** (sweeps)

| Command | |
|---|---|
| `wlist <names...>` | the weapon list; `next` gives the next one to the target and takes the previous list weapon |
| `mlist <names...>` | the model list; `next` sets the next one on the selected dummy (attachments removed) |
| `alist <names...>` | the animation list; `next` plays the next one on the selected dummy |
| `<x>list file <name>` / `addfile <name>` | words of `<fs_homepath>\r1dbg\<name>.txt` (spaces, commas or lines; `#` comments) |
| `<x>list add <names...>` / `show` / `clear` | append / print / empty |
| `use <w\|m\|a>` | which list `next` and the rest step through (loading a list also selects it) |
| `next [n]`, `prev [n]`, `goto <n\|name>`, `again` | step; `goto 1` starts again |
| `auto <seconds>` / `stop` | step by itself through the rest of the list |
| `where` | list in use, position, current item |

Each step also sets `r1dbg_item` and `r1dbg_itemIndex`, readable over rcon by test scripts. Script files can only
read inside the server's home folder (`fs_homepath`; `tools\dev\run_native.ps1` uses `<backend>\state\sh1x_home`),
so list files go in `<fs_homepath>\r1dbg\`.

**models**

| Command | |
|---|---|
| `body <model>` | the target's body |
| `head <model>` | replaces the attached model(s) whose name contains `head` |
| `attach <model> [tag]` / `detach <model\|all> [tag]` | attachments (no tag: the root) |
| `parts` | body, every attachment with its tag, view model |
| `char` | dress the target again from its profile character (undoes the above) |
| `copy <player>` | take another player's body and attachments |
| `vm [model]` | show or set the view model |
| `models` | the models and animations r1dbg precached at map start |

**dummies** (script models where you look, facing you; the newest is selected)

| Command | |
|---|---|
| `spawn [model\|me\|@<player>]` | a model, or a copy of a player with the held gun's world model in its right hand |
| `dlist`, `dsel <n>` | list, select |
| `dmodel <model>` | the selected dummy's model (attachments stay) |
| `dattach`, `ddetach`, `dparts` | as for players |
| `dweapon [weapon\|none]` | a weapon's world model on `tag_weapon_right` (default: your held weapon) |
| `spin [deg/s]` | turntable (default 45; 0 stops); `dturn <yaw> [pitch] [roll]` sets the angles |
| `dscale <scale>` | draw larger or smaller (0.01..100) |
| `dmove [here]`, `dface` | to where you look (or stand); face you |
| `dtag <tag>` | a tag's position, angles and offset from the origin |
| `dclear [n\|all]` | delete |

**anims**

| Command | |
|---|---|
| `danim <anim>` / `dstop` | play an animation on the selected dummy / stop it |
| `emote <anim> [seconds]` | you play it: you are hidden, frozen and put in third person while a copy of you plays it where you stand (default 5 s) |

**hud**

| Command | |
|---|---|
| `hud [0\|1]` | a readout on the left: clip, stock, list item and size, x y z, yaw, pitch, dummies. Numbers only: every distinct hud string takes a configstring until the next map, which a sweep would run out of; names go to the message window |

## Precache

After the map has started the server sets only models precached at its start. A model already in use (a player's
body or attachment, a dummy, a map prop) always works; for any other, name it before the map loads and restart:

```
cx_rcon set r1dbg_models "wea_some_body other_model"
cx_rcon map_restart
```

or list the names in `<fs_homepath>\r1dbg\precache_models.txt`. `!model` skips the check (the server then stops the
command with a script error if the model really was not precached). Weapons: `r1dbg_weapons` /
`precache_weapons.txt` (precached the same way, in case the server wants it). Animations: `r1dbg_anims` /
`precache_anims.txt`; with neither, r1dbg registers the 27 end-of-match emote clips QA's `common_mp` holds
(`post_game_<1st|2nd|3rd>_<rifle|knife|riot>_<emote_in|emote_out|idle>`); `r1dbg_anims none` registers nothing.

## Limits

- The client draws only what its zones hold; a model or clip it lacks draws as nothing or a default.
- Script models play an animation only when the server finds it in a declared animtree; otherwise the server says
  so once in its console ("CoDOL animated model: ... prop left static") and the dummy keeps its pose.
- QA's menu emotes (`emo_*`, `emote_*` in `common_marketplace_lite`) are item records, not clips the match zones
  hold; the emote clips reachable in a match are the end-of-match ones above.
- Inspect animations are client-side: use the client's `cx_inspect` (or the inspect key) on a gun the mod gave you.
- Mods layer on a server with script mods (`cx_mod add azza`); `azza` and r1dbg run together. On an older server binary
  `cx_mod` has the one native-overlay slot, so only one mod at a time.

## Files

| File | |
|---|---|
| `maps\mp\gametypes\_r1_main.gsc` | r1-server's start script with r1dbg added |
| `maps\mp\gametypes\_r1dbg.gsc` | command bus, targets, core commands, lists |
| `maps\mp\gametypes\_r1dbg_weapons.gsc` | weapons, classes, weapon list steps |
| `maps\mp\gametypes\_r1dbg_models.gsc` | player models, view models, dummies, animations, emotes, precache |
| `maps\mp\gametypes\_r1dbg_hud.gsc` | the readout |
| `maps\mp\gametypes\_r1dbg_util.gsc` | output, target lookup, files, small helpers |
| `client_off.cfg` | client dvars put back by `cx_mod off` |
