# codol_prodiigy_v1: snipers-only mod (CoDOL edition)

A GSC mod by ProDiiGy's idea of a sniper lobby, rewritten for CoDOL's engine and r1-server. It replaces no game type
and works in any mode. It grew out of the old `_rank.gsc` "+10" sniper mod of the IW4 era (loadout replaced on every
spawn, infinite ammo, lasers toggle); the code is new, and the admin-by-player-name check is gone.

## Loading it

```
cx_mod codol_prodiigy_v1
```

It builds on r1dbg (`mods\r1dbg\README.md`): `mod.ini` says `requires=r1dbg` and `init=maps/mp/gametypes/_prodiigy`,
so `cx_mod` runs r1dbg and then this mod. The server prints `codol_prodiigy_v1: ready on <map> ...` when the scripts started. `cx_mod off` unloads it and
resets the client dvars it set (`client_off.cfg`).

On a server with script mods (`codol_scriptMods`: `codoMP_319` and r1-server from 2026-11-21) `cx_mod` layers it over
`overlay319` too; a server binary from before that cannot start it (`cx_mod` says so).

The next version goes into a new folder (`codol_prodiigy_v2`, ...) and `level.prodiigyVersion` in `_prodiigy.gsc`.

## What it does

- **Loadout**: every spawn the stock loadout is replaced by two snipers, the one you picked and the next on the list,
  full ammo; the reserve is refilled after every shot (`prodiigy_infammo`). Optional perks (`prodiigy_perks`).
- **Kill types**: distance in metres, `LONGSHOT` (from `prodiigy_longshot` m), `NO SCOPE`, `QUICK SCOPE` (shot within
  0.45 s of raising the sights), `HEADSHOT`. You see the tags and the distance; kills from `prodiigy_announce` m
  and every 5th kill of a streak are told to everybody.
- **Stats** (kills, deaths, headshots, streak, best streak, longest shot) per player; they survive round restarts.
  A block on the left of the screen shows kills, streak, longest and headshots.

## Controls

The client sends the server only its fixed action table, so everything sits on the actionslots.

| Button | |
|---|---|
| `[{+actionslot 1}]` | next sniper (applies at once) |
| `[{+actionslot 2}]` | stats block on / off |
| `[{+actionslot 3}]` | lasers on / off (client dvar `laserForceOn`) |
| `[{+actionslot 4}]` | print my stats |

## Server dvars (all optional)

| Dvar | Default | |
|---|---|---|
| `prodiigy_snipers` | `cheytac_mp msr_mp as50_mp wa2000_mp m21ebr_mp rsrt3_mp` | weapon names, space separated |
| `prodiigy_perks` | empty | perk names given every spawn (none are given by default: the CoDOL names are not checked) |
| `prodiigy_infammo` | 1 | refill the reserve after every shot |
| `prodiigy_longshot` | 60 | metres from which a kill is a LONGSHOT |
| `prodiigy_announce` | 100 | metres from which everybody is told (0 = never) |
| `prodiigy_log` | 0 | 1 prints every scored kill to the server console |

## Limits

- Kills from a bullet only (rifle, pistol, headshot): throwing knives, grenades and melee are not counted.
- Care packages and other pick-ups can still hand out non-sniper guns.
- HUD labels are fixed strings (4 of the 512 configstrings); the numbers use `setValue`.
- Checked on a headless `codoMP_319` (2026-11-19, mp_nuked): it compiles, logs the ready line and gives every bot the
  two snipers. Not checked yet: the kill callback with a real kill, the HUD, the actionslots, lasers, the 3.19 client.

## Files

| File | |
|---|---|
| `mod.ini` | `init` and `requires` for `cx_mod` |
| `maps\mp\gametypes\_prodiigy.gsc` | the mod |
| `client_off.cfg` | client dvars put back by `cx_mod off` |
