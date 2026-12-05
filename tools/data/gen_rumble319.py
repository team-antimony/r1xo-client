"""Make data/319/rumble319.tsv: the 3.19 rumble effects and which effect each weapon id uses.

Reads an Atlas --exportdata folder (rawfiles/rumble/*) and data/319/weapon_times319.tsv (id, name) and weapons.csv
(weapClass). Usage:
    python tools/data/gen_rumble319.py ATLAS_DUMP_DIR [OUT_TSV]
Rows:  fx <name> <duration s> <low curve> <high curve>     curve = "t,a;t,a;..." (t, a in 0..1)
       w  <weapon id> <fx name>
Weapon -> effect is by weapClass (IW4 enum: 0 rifle, 1 sniper, 2 mg, 3 smg, 4 spread, 5 pistol); other classes get none.
"""
import csv, os, sys

CLASS_FX = {"0": "assault_fire", "1": "sniper_fire", "2": "heavygun_fire", "3": "smg_fire",
            "4": "shotgun_fire", "5": "pistol_fire"}
EXTRA_FX = ["damage_heavy", "grenade_rumble"]  # damage_light has only its two .rmb files (no definition): added below


def curve(path):
    lines = open(path, encoding="ascii").read().split()
    assert lines[0] == "RUMBLEGRAPHFILE", path
    n = int(lines[1])
    pts = [(float(lines[2 + 2 * i]), float(lines[3 + 2 * i])) for i in range(n)]
    return ";".join("%g,%g" % p for p in pts)


def main():
    dump = sys.argv[1]
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))  # tools (data is root..data)
    out = sys.argv[2] if len(sys.argv) > 2 else os.path.normpath(os.path.join(root, "..", "data", "319", "rumble319.tsv"))
    rdir = os.path.join(dump, "rawfiles", "rumble")
    res = ["# 3.19 rumble: effects from the game's own rumble rawfiles (Atlas --exportdata), weapon id -> effect by class.",
           "# local data, made by tools/data/gen_rumble319.py; r1-mod reads it from next to the DLL as r1-mod_rumble319.tsv"]
    for fx in sorted(set(CLASS_FX.values()) | set(EXTRA_FX)):
        info = open(os.path.join(rdir, fx), encoding="ascii").read().strip().split("\\")
        kv = dict(zip(info[1::2], info[2::2]))
        res.append("fx\t%s\t%s\t%s\t%s" % (fx, kv["duration"], curve(os.path.join(rdir, kv["lowRumbleFile"])),
                                          curve(os.path.join(rdir, kv["highRumbleFile"]))))
    res.append("fx	damage_light	0.3	%s	%s" % (curve(os.path.join(rdir, "damage_light_l.rmb")), curve(os.path.join(rdir, "damage_light_h.rmb"))))
    cls = {r["name"]: r["weapClass"] for r in csv.DictReader(open(os.path.join(dump, "weapons.csv"), encoding="utf-8"))}
    times = os.path.normpath(os.path.join(root, "..", "data", "319", "weapon_times319.tsv"))
    n = 0
    for line in open(times, encoding="utf-8"):
        if line.startswith("#") or line.startswith("id\t"):
            continue
        wid, name = line.split("\t")[:2]
        fx = CLASS_FX.get(cls.get(name, ""))
        if fx:
            res.append("w\t%s\t%s" % (wid, fx))
            n += 1
    open(out, "w", encoding="ascii", newline="\n").write("\n".join(res) + "\n")
    print("wrote", out, n, "weapons")


main()
