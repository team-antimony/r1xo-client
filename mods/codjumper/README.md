# codjumper: CoDJumper (CoD4 jump mod) port

A port of the game-play half of the CoDJumper.com CoD4 mod, v3.12b (CoDJumper team, Drofder@CoDJumper.com), to
CoDOL's server scripts. The original ships as a CoD4 fastfile (`mod.ff`, script source inside) and an IWD of images
and weapon files; its script header says the code may be borrowed. This is a rewrite for the IW4-style script base
here, not a copy: same controls and dvar names where they still make sense. It replaces no game type: use `dm`.

## Loading it

```
cx_mod codjumper
```

It starts r1dbg as well (`mods\r1dbg\README.md`), as azza and prodiigy do: the build copies r1dbg's scripts into the
deployed `mods\codjumper` and this mod's `_r1_main.gsc` starts trophy, admin, r1dbg and codjumper. The server prints
`codjumper 3.12b port: ready on <map> ...`. On a 3.19 server (`codoMP_319`) put the deployed folder in the second
overlay slot: `codol_scriptOverlay <...>\mods\codjumper`, then `map_restart`. Suggested server settings for a jump
lobby: `g_gametype dm`, `scr_dm_timelimit 0`, `scr_dm_scorelimit 0`, `scr_player_forcerespawn 1`.

## Controls (as in the original)

| Input | |
|---|---|
| double-tap `[{+melee}]` | save position 1 (on the ground) |
| `[{+melee}]`, then `[{+attack}]` (tap / hold 1 s) | save position 2 / 3 |
| double-tap `[{+activate}]` | load position 1 |
| `[{+activate}]`, then `[{+attack}]` (tap / hold 1 s) | load position 2 / 3 |
| hold `[{+melee}]` 2 s | suicide |
| `[{+actionslot 4}]` | raise the RPG (the original bound it to the same slot) |

A load puts you at the saved spot with the saved view angles and, new here, zero velocity (CoD4's `setOrigin` did
that on its own).

## Physics

The rocket jump is the server's: `cj_rocketjump 1` (default) sets `bg_rocketJump 1`, which is CoD4's kickback of
`velocity -= forward * 64` when a player fires a rocket (`bg_rocketJumpScale`). The mod also puts `g_knockback` at
CoD4's 1000. With `cj_allowdamage 0` (default) damage is capped at 99 and fall damage is 0, so a rocket jump at your
feet does not kill. Other dvars for the CoD4 feel (`bg_bounces`, `bg_elevators`, `jump_height`, `g_gravity`,
`g_speed`) are the server's own; the movement dvars the client predicts are described in `src\client\component\movement.c`.

## Server dvars

| Dvar | Default | |
|---|---|---|
| `cj_allowdamage` | 0 | 0: damage capped at 99, no fall damage; 1: all damage; 2: only damage you do to yourself |
| `cj_showdamage` | 1 | print the damage you take from yourself and from falling |
| `cj_triggerkill` | 0 | 0: `trigger_hurt` damage is shown and ignored, as in the original; 1: it applies |
| `cj_disablerpg` | 0 | 1 takes the RPG away (`cj_<map>_disablerpg` per map) |
| `cj_enablenades` | 0 | 1 gives one frag, refilled a second after each throw |
| `cj_nosave` | 0 | 1 turns saving off (`cj_<map>_nosave` per map) |
| `cj_weapons` | `deserteagle_mp m9_mp usp_mp` | sidearm candidates, the first one the server has is used (the original used `beretta_mp`, which 3.19 does not have) |
| `cj_perks` | empty | perks given on every spawn |
| `cj_welcome` | see `_cj.gsc` | `<wait>::<message>::<wait>::<message>`, once per connection (`cj_<map>_welcome` per map) |
| `cj_msg_rotate_1` .. | empty | rotating server messages, `cj_msg_delay` seconds apart (45) |
| `cj_svr_msg` | | set to `text`, `s::text` or `b::text`: printed to everybody, the dvar clears itself |
| `cj_player_msg` | | `name::text` or `size::name::text`: to players whose name contains `name` |
| `punish` | | `kill::<clientnum>`, `freeze::<clientnum>[::<seconds>]` (0 toggles), `give::<clientnum>::<weapon>[::no]` |
| `cj_rocketjump` | 1 | sets `bg_rocketJump` |
| `cj_knockback` | 1000 | sets `g_knockback` (-1 leaves it) |
| `cj_bounces` | 1 | sets `bg_bounces` (1 on, 2 double; -1 leaves it); the server sends it to the client, which predicts it |
| `cj_bouncesAllAngles` | 1 | sets `bg_bouncesAllAngles` (1 all angles, 2 all surfaces; -1 leaves it); sent to the client like `bg_bounces` |

Map entities of CoDJumper maps work as in the original, all by `targetname`: `no_save_zone`, `auto_save_zone`
(`script_index` = slot, `target` = the spot to save), `auto_load_zone` (`script_index` = slot). Turrets are removed.

## Not ported

- Ranks, admin / VIP levels and GUID promotion, the vote system, the admin and graphics menus, the quick-command
  menu, language packs, the sponsor and custom logos, the rank icons and the player-list UI: all of these are CoD4
  menu files (`ui_mp\scriptmenus`) or depend on them, and this client's HUD does not read them. Every player is
  treated as the original's rank 0.
- The `flash` and `spec` punishments, the free-run weapon (`cj_freerun`, a modified `c4_mp`) and the modified weapon
  files: weapons come from the client's zones.
- The CoD4 gametype `cj`, with its stock `_globallogic` changes (unlimited lives, no score); run `dm`.
- Client dvars the original set at spawn (`aim_automelee_range`, the graphics toggles).

## Checked

Headless `codoMP_319` (2026-11-21, `mp_nuked`, dm, two bots): the scripts compile and log the ready line; every
spawn gives the first available sidearm and the RPG; `cj_svr_msg`, `cj_player_msg` and the `punish` commands
(`freeze`, `give`) run without script errors. The damage rules were run through the game's damage callback: a 150
self-splash leaves 1 health, fall damage and `trigger_hurt` leave 100, `cj_allowdamage 1` takes 30, 2 ignores another
player's shot. Save, move 100 units, load put a bot back within 1 unit of the spot with zero velocity. Not checked: the melee / use key combos and the actionslot with a client,
an actual rocket jump (the kickback is the server's `bg_rocketJump`, untried in play), `punish kill` (the bots here
have no model object, so the engine refuses to kill them), the map zones.

## Files

| File | |
|---|---|
| `maps\mp\gametypes\_r1_main.gsc` | r1-server's start script with r1dbg and codjumper added |
| `maps\mp\gametypes\_cj.gsc` | the mod |
| `client_off.cfg` | client dvars put back by `cx_mod off` |
