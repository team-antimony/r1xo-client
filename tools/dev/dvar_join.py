"""Join the IDA dvar tables of 3.19.26.22 and QA 3.3.3.3 (tools/dev/ida_dvar_table.py) into tools/data/dvars319.tsv.

One row per dvar 3.19 registers (numbered or named); a dvar registered at several sites lists its first site and the
number of sites. qa: same (type and values as in QA), changed, new (not in QA).

Names: dvars 3.19 registers under a real name have source "3.19"; numbered ones take KNOWN below (checked in the
code, source "code"), else tools/data/dvar_names_iw4.tsv (tools/dev/dvar_name_match.py, source "iw4:<confidence>",
with IW4's description). Extend KNOWN as names are confirmed."""
import collections
import csv
import os
import sys

KNOWN = {
    "965": "cl_yawspeed",
    "966": "cl_pitchspeed",
    "967": "cl_anglespeedkey",
    "1848": "com_maxfps",
    "1867": "timescale",
}

here = os.path.dirname(os.path.abspath(__file__))
data = os.path.join(here, "..", "data")


def load(name):
    rows = {}
    with open(os.path.join(data, name), encoding="utf-8") as f:
        for r in csv.DictReader(f, delimiter="\t"):
            if r["name"] and not r["name"].startswith("0x"):
                rows.setdefault(r["name"], []).append(r)
    return rows


def iw4_names():
    path = os.path.join(data, "dvar_names_iw4.tsv")
    if not os.path.exists(path):
        return {}
    with open(path, encoding="utf-8") as f:
        return {r["dvar"]: r for r in csv.DictReader(f, delimiter="\t")}


def first_pointer(rs):
    return next((r["pointer"] for r in rs if r["pointer"]), "")


def main():
    new, qa = load("dvars319_raw.tsv"), load("dvarsqa_raw.tsv")
    matched = iw4_names()
    key = lambda k: (0, int(k), "") if k.isdigit() else (1, 0, k.lower())
    out = os.path.join(data, "dvars319.tsv")
    counts = collections.Counter()
    named = collections.Counter()
    with open(out, "w", encoding="utf-8", newline="\n") as f:
        f.write("dvar\tname\tname_source\ttype\tvalue/min/max/flags\tpointer_319\tsite_319\tsites\tqa\tpointer_qa\t"
                "qa_type\tqa_values\tdescription\n")
        for k in sorted(new, key=key):
            n, q = new[k][0], qa.get(k, [None])[0]
            if q is None:
                state = "new"
            elif (q["type"], q["value/min/max/flags"]) == (n["type"], n["value/min/max/flags"]):
                state = "same"
            else:
                state = "changed"
            counts[state] += 1
            if not k.isdigit():
                name, source, desc = k, "3.19", ""
            elif k in KNOWN:
                name, source, desc = KNOWN[k], "code", matched.get(k, {}).get("description", "")
            elif k in matched:
                name, source, desc = matched[k]["name"], "iw4:" + matched[k]["confidence"], matched[k]["description"]
            else:
                name, source, desc = "", "", ""
            named[source.split(":")[0] or "none"] += 1
            f.write("\t".join([
                k, name, source, n["type"], n["value/min/max/flags"], first_pointer(new[k]), n["site"],
                str(len(new[k])), state, first_pointer(qa.get(k, [])) if q else "",
                q["type"] if q and state == "changed" else "", q["value/min/max/flags"] if q and state == "changed" else "",
                desc.replace("\t", " "),
            ]) + "\n")
    print("%d dvars -> %s (%s)" % (len(new), out, dict(counts)))
    print("in QA only: %d" % sum(1 for k in qa if k not in new))
    print("names by source: %s" % dict(named))


if __name__ == "__main__":
    sys.exit(main())
