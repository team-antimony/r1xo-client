"""Name 3.19's numbered dvars from IW4 (build 159), which registers the same engine dvars under their real names.

Inputs (tools/dev/ida_dvar_table.py): tools/data/dvars319_raw.tsv, dvarsiw4_raw.tsv. Each 3.19 registering function
is aligned with the IW4 function whose sequence of dvar signatures (type, default, min, max) matches it best;
aligned pairs carry the IW4 name over. Confidence:
  exact      same type and values, inside a function pair with at least MIN_ANCHORS such matches
  position   same type, values differ, between two exact matches of the same pair (a changed default)
  range      in a gap of different length: same type and min/max, in order (int/float/vec only)
  pair       same type and values, same function pair, but out of order (not bools)
A confidence ending in -weak: the function pairing rests on fewer than 3 exact matches.
A confidence ending in -dup: 3.19 also registers a dvar under that real name, so treat the match as doubtful.
Writes tools/data/dvar_names_iw4.tsv (dvar, name, confidence, iw4 values, description)."""
import collections
import csv
import difflib
import os

MIN_ANCHORS = 2
here = os.path.dirname(os.path.abspath(__file__))
data = os.path.join(here, "..", "data")


def load(name):
    funcs = collections.defaultdict(list)
    with open(os.path.join(data, name), encoding="utf-8") as f:
        for r in csv.DictReader(f, delimiter="\t"):
            if not r["name"] or r["name"].startswith("0x"):
                continue
            a = r["value/min/max/flags"].split(" ")
            a = a[:-1]  # flags differ between games
            if r["type"] == "enum":
                a = a[1:]  # the value list's address
            r["sig"] = (r["type"],) + tuple(a)
            funcs[r["func"]].append(r)
    for rs in funcs.values():
        rs.sort(key=lambda r: int(r["site"], 16))
    return funcs


def sig_weight(sig):
    """how much a signature says: a bare bool 0/1 says little, a float with a range says a lot"""
    typ, vals = sig[0], [v for v in sig[1:] if v]
    if typ == "bool":
        return 0.3
    return 1.0 + 0.5 * len(set(vals))


def range_key(r):
    """type and the last two values (min, max) of int/float/vec dvars; other types never match"""
    a = r["sig"][1:]
    if r["type"] in ("int", "float", "vec2", "vec3", "vec4") and len(a) >= 3:
        return (r["type"],) + tuple(a[-2:])
    return (r["type"], r["name"])  # unique, never matches


def main():
    n19, iw4 = load("dvars319_raw.tsv"), load("dvarsiw4_raw.tsv")
    index = collections.defaultdict(set)  # signature -> IW4 functions having it
    for g, rs in iw4.items():
        for r in rs:
            index[r["sig"]].add(g)
    names = {}
    used = set()
    pairs = []
    for f, rs in sorted(n19.items()):
        cand = collections.Counter()
        for r in rs:
            for g in sorted(index.get(r["sig"], ())):
                cand[g] += sig_weight(r["sig"])
        for g, _ in sorted(cand.items(), key=lambda kv: (-kv[1], kv[0]))[:3]:
            sm = difflib.SequenceMatcher(None, [r["sig"] for r in rs], [r["sig"] for r in iw4[g]], autojunk=False)
            score = sum(sig_weight(rs[a + i]["sig"]) for a, b, n in sm.get_matching_blocks() for i in range(n))
            pairs.append((score, f, g, sm))
    pairs.sort(key=lambda p: (-p[0], p[1], p[2]))
    done = set()
    pending = []
    anchors_of = {}
    for score, f, g, sm in pairs:
        if f in done:
            continue
        rs, gs = n19[f], iw4[g]
        blocks = [b for b in sm.get_matching_blocks() if b[2]]
        anchors = sum(n for _, _, n in blocks)
        if anchors < MIN_ANCHORS:
            continue
        done.add(f)
        anchors_of[(f, g)] = anchors
        for a, b, n in blocks:
            for i in range(n):
                r, s = rs[a + i], gs[b + i]
                if r["name"].isdigit() and s["name"] not in used:
                    names.setdefault(r["name"], (s, "exact", f, g))
                    used.add(s["name"])
        pending.append((f, g, blocks))
    # second round, once every exact name is taken: the gaps between matched blocks
    for f, g, blocks in pending:
        rs, gs = n19[f], iw4[g]
        prev = (0, 0)
        for a, b, n in blocks + [(len(rs), len(gs), 0)]:
            ra, rb = rs[prev[0]:a], gs[prev[1]:b]
            if ra and rb:
                if len(ra) == len(rb) and prev != (0, 0):
                    # same length: same type in the same place (a changed default)
                    for r, s in zip(ra, rb):
                        if r["type"] == s["type"] and r["name"].isdigit() and s["name"] not in used:
                            names.setdefault(r["name"], (s, "position", f, g))
                            used.add(s["name"])
                else:
                    # CoDOL inserted or dropped dvars here: align on type and range (min, max), not bools
                    sm = difflib.SequenceMatcher(None, [range_key(r) for r in ra], [range_key(s) for s in rb],
                                                 autojunk=False)
                    for x, y, k in sm.get_matching_blocks():
                        for i in range(k):
                            r, s = ra[x + i], rb[y + i]
                            if r["type"] in ("bool", "string") or not r["name"].isdigit() or s["name"] in used:
                                continue
                            names.setdefault(r["name"], (s, "range", f, g))
                            used.add(s["name"])
            prev = (a + n, b + n)
    # reordered inside a matched pair: same signature, in order of appearance (not bare bools)
    for f, g, blocks in pending:
        free = [x for x in iw4[g] if x["name"] not in used]
        for r in n19[f]:
            if not r["name"].isdigit() or r["name"] in names or r["type"] == "bool":
                continue
            s = next((x for x in free if x["sig"] == r["sig"] and x["name"] not in used), None)
            if s:
                names[r["name"]] = (s, "pair", f, g)
                used.add(s["name"])
    real = {r["name"] for rs in n19.values() for r in rs if not r["name"].isdigit()}
    out = os.path.join(data, "dvar_names_iw4.tsv")
    with open(out, "w", encoding="utf-8", newline="\n") as fo:
        fo.write("dvar\tname\tconfidence\tiw4_values\tfunc_319\tfunc_iw4\tdescription\n")
        for k in sorted(names, key=int):
            s, conf, f, g = names[k]
            if anchors_of[(f, g)] < 3:
                conf += "-weak"  # the function pairing rests on fewer than 3 exact matches
            if s["name"] in real:
                conf += "-dup"  # 3.19 also registers a dvar with this real name: likely a different one
            fo.write("\t".join([k, s["name"], conf, s["value/min/max/flags"], f, g,
                                s["desc"].replace("\t", " ")]) + "\n")
    c = collections.Counter(v[1] for v in names.values())
    total = sum(1 for rs in n19.values() for r in rs if r["name"].isdigit())
    print("%d of %d numbered 3.19 dvar sites named -> %s (%s)" % (len(names), total, out, dict(c)))


if __name__ == "__main__":
    main()
