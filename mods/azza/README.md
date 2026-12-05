# azza: trickshot lobby menu

A GSC mod for trickshot ("azza") lobbies: an in-game menu for bots, saving and loading positions, explosive
bullets, binds for canswaps and other weapon tricks, slow motion, the killcam, lobby movement settings and things to
stand on. It replaces no game type and works in any mode. The ideas come from the IW4x menus of the MW2 era (the
"nuisance" menu in particular); the code is new, written for CoDOL's engine and r1-server.

## Loading it

```
cx_mod azza
```

azza builds on r1dbg (`mods\r1dbg\README.md`): its `mod.ini` says `requires=r1dbg` and `init=maps/mp/gametypes/_azza`,
so `cx_mod azza` runs both, azza in front, and the server starts r1dbg (through r1dbg's own `_r1_main.gsc`) and then
azza. Every r1dbg command keeps working, and azza adds its own to r1dbg's bus (group `azza`). The server prints
`azza: ready on <map> ...` when the scripts started. `cx_mod off` unloads it and resets the client dvars it set
(`client_off.cfg`).

On a server that has script mods (`codol_scriptMods`, both `codoMP_319` and r1-server from 2026-11-21) the mod layers
over `overlay319` and the rest, so `cx_mod azza` works on a 3.19 server too. A server binary from before that has one
overlay slot: azza needs the newer build (`cx_mod` says so).

## The menu

| Button | |
|---|---|
| ADS + `[{+actionslot 2}]` | open |
| `[{+actionslot 1}]` / `[{+actionslot 2}]` | move |
| `[{+usereload}]` | select: a page opens, an action runs, a toggle flips, a value steps forward |
| `[{+actionslot 3}]` / `[{+actionslot 4}]` | step a value back / forward |
| `[{+melee}]` | back; on the main page, close |

A green square is a toggle that is on, grey is off, pink is a page. Numbers on the right are values.

Who gets it: `azza_access all` (default) gives everyone the menu; `azza_access admins` only the admins. Admins are
the first human on the server and every name in `azza_admins` (space separated, colour codes ignored). The pages
Bots, Players, Lobby, Killcam, Spawnables and Game are for admins only.

### Pages

| Page | |
|---|---|
| Self | god mode, infinite ammo, refill, UFO (hold `[{+frag}]` to fly where you look, `[{+smoke}]` to fly back), third person, field of view, prone at game end, print position, suicide |
| Teleport | save / load position, crouch save/load binds (crouch + `[{+actionslot 3}]` saves, crouch + `[{+actionslot 2}]` loads), spawn at the saved position, to crosshair, up 500 / 2000 |
| Explosive bullets | range (0 off ... 100000 anywhere you aim), delay, any weapon (default: snipers only), mid-air only, hitmarker only |
| Binds | which actionslot (1-4, 0 off) runs canswap, instaswap, nac, empty clip, one bullet, remove a bullet, refill, bolt movement |
| Weapons | Intervention, MSR, AS50, WA2000, M21 EBR, RSASS, a random one of them, throwing knife; take or drop the held weapon |
| Bolt movement | add a point where you stand, clear, run (you ride through the points), seconds for the whole run |
| Bots | add an enemy / a friendly / 5 enemies, all to your crosshair, look at me, save their spots (they come back there on every spawn), back to spots, clear spots, freeze, move (bot AI), stance (0 stand, 1 crouch, 2 prone), kick all |
| Players | every player; for one: bring to crosshair, go to them, freeze / unfreeze, spawn them here, normal spawns, kill, kick |
| Lobby | time scale, soft land (no fall damage), gravity, speed, jump height, knockback, pickup radius, throwback radius |
| Killcam | length (0 = the game's own), time after death, final kill slow motion (0.25 is the game's own, 1 = none) |
| Spawnables | a platform of crates under you, a crate at the crosshair, clear crates, a bounce where you stand, clear bounces |
| Game | pause the timer, +1 / -1 minute, fast restart, restart the map |

### How the main features work

- **Explosive bullets**: when you fire, the line of the shot is checked against every enemy, and the nearest one
  within the range of that line takes the shot through the game's own damage callback: your kill, your weapon, a
  normal killcam. Range is distance from the line, so a far shot still lands when the bot is near where you aimed.
- **Bots** are test clients marked as CoDOL combat bots (so they get a bot class), with the native bot AI switched
  off on every spawn: they stand where you put them. "Move (bot AI)" turns the AI back on. This applies to every bot
  on the server, the `scr_codol_bots` training bots too.
- **Binds** sit on the actionslots because the client sends the server only its fixed action table (r1-server
  `codol_script_notify.c`): a bind to a made-up command such as `+canswap` never reaches the server, as it did on
  IW4x. For keyboard binds use the r1dbg bus (below).
- **Lobby values** are server dvars (`azza_timescale`, `azza_softland`, `g_gravity`, `g_speed`, `jump_height`,
  `g_knockback`, `player_useRadius`, `player_throwback*Radius`, `azza_kctime`, `azza_kcpost`, `azza_fkcscale`), so
  they survive a map change and the menu shows what the server runs. Slow motion is put back on every map load.
- **Final killcam**: with `azza_fkcscale` other than 0.25, azza marks the stock effect as running before it starts
  (`level.doingFinalKillcamFx`) and plays the same timeline with its own scale.
- **Crates** copy the care package's collision (`level.airDropCrateCollision`); a map without a care package
  cannot have them. **Bounces** turn a falling player's vertical speed around (x1.15) within 50 units of the spot.
- A player's settings live in `self.pers`, the lobby's bot and timer state in `game[]`: both survive round restarts.

## Commands (r1dbg bus)

```
cx_rcon set r1dbg help azza
cx_rcon set r1dbg abot enemy 3
cx_rcon set r1dbg @bots savepos
```

| Command | |
|---|---|
| `canswap`, `instaswap`, `nac`, `emptyclip`, `onebullet` | the weapon tricks on the target |
| `savepos`, `loadpos` | azza's save / load position |
| `eb <range>` | explosive bullets range (0 off) |
| `boltgo` | run the target's bolt movement points |
| `abot <enemy\|friendly\|axis\|allies\|auto> [n]` | add bots (enemy / friendly are relative to the first human) |
| `abotkick`, `abottp`, `abotfreeze [0\|1]` | kick every bot, every bot to the first human's crosshair, freeze them |
| `slowmo <scale>`, `softland [0\|1]` | lobby time scale, no fall damage |

Keyboard binds on your own server (r1-mod's `rcon_password` must match the server's):

```
bind F "cx_rcon set r1dbg @me canswap"
bind G "cx_rcon set r1dbg @me loadpos"
```

`@me` is the first human; with more people on, use part of your name (`@<name>`).

## Limits

- Only what the client's zones hold can be given or spawned: the sniper list is QA's.
- r1-mod's client resets the engine time scale outside 0.05..4, so the menu stops at 0.1.
- Menu labels are fixed strings: every distinct hud string takes one of 512 configstrings until the next map.
- After a fast restart the server can keep the last round's bots as "spectator dead" leftovers; kicking those
  (Kick all bots) makes the stock spawn and award scripts print runtime errors (seen on `codoMP_319`, 2026-11-18).
  Restart the map instead.
- Not yet tried with a client: the menu itself, the weapon tricks on a human, EB kills, UFO, bolt movement, crates,
  bounces and the final killcam. A headless server compiled and started it and ran the bot, position, slow motion
  and soft land commands without script errors.
- The Xbox-style parts of the old IW4x menus (menu files, XP bar, playercards, prestige editing) have no CoDOL
  equivalent and are left out, as are fake lag and the console config exploits.

## Files

| File | |
|---|---|
| `mod.ini` | `init` and `requires` for `cx_mod` |
| `maps\mp\gametypes\_azza.gsc` | input, access, the menu engine and its hud |
| `maps\mp\gametypes\_azza_menu.gsc` | the pages |
| `maps\mp\gametypes\_azza_self.gsc` | self, teleport, binds, weapon tricks, UFO, bolt movement, explosive bullets |
| `maps\mp\gametypes\_azza_bots.gsc` | bots and the players page |
| `maps\mp\gametypes\_azza_lobby.gsc` | lobby dvars, slow motion, killcam, timer, restarts, crates, bounces |
| `maps\mp\gametypes\_azza_util.gsc` | state and message helpers |
| `client_off.cfg` | client dvars put back by `cx_mod off` |
