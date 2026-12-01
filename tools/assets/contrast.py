#!/usr/bin/env python3
"""WCAG contrast check of the launcher palettes, read straight from src/launcher/gui.c.

Text pairs must reach 4.5:1, edges / focus rings / switch tracks 3:1. Run: python tools/assets/contrast.py
(exit status = number of failing pairs). The plain theme is listed for reference only (its blue-grey colours come
from the game's own menus), the two skins are enforced."""
import os, re, sys

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = open(os.path.join(HERE, "..", "..", "src", "launcher", "gui.c"), encoding="utf-8").read()
FIELDS = """bg_top bg_bottom border panel panel_line stripe field field_line field_hot focus select select_line check text
caption dim faint log_text primary_top primary_bottom primary_hot_top primary_hot_bottom primary_down_top
primary_down_bottom primary_off_top primary_off_bottom primary_frame grey_top grey_bottom grey_hot_top grey_hot_bottom
grey_line close_hot title_hot check_text grey_edge grey_hot_edge primary_edge primary_hot_edge primary_off_edge
primary_text check_mark""".split()


def palette(name):
    m = re.search(r"struct palette " + name + r" = PAL\((.*?)\);", SRC, re.S)
    vals = [int(v, 16) for v in re.findall(r"H\(0x([0-9a-fA-F]{6})\)", m.group(1))]
    assert len(vals) == len(FIELDS), (name, len(vals), len(FIELDS))
    return dict(zip(FIELDS, vals))


def lum(h):
    c = [((h >> s) & 255) / 255 for s in (16, 8, 0)]
    c = [x / 12.92 if x <= 0.03928 else ((x + 0.055) / 1.055) ** 2.4 for x in c]
    return 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2]


def cr(a, b):
    la, lb = sorted((lum(a), lum(b)), reverse=True)
    return (la + 0.05) / (lb + 0.05)


# (foreground, background, needed ratio)
PAIRS = [
    ("text", "panel", 4.5), ("caption", "panel", 4.5), ("dim", "panel", 4.5), ("faint", "panel", 4.5),
    ("stripe", "panel", 4.5), ("log_text", "field", 4.5), ("text", "field", 4.5), ("text", "select", 4.5),
    ("check_mark", "check", 4.5), ("primary_text", "primary_top", 4.5), ("primary_text", "primary_bottom", 4.5),
    ("primary_text", "primary_hot_top", 4.5), ("primary_text", "primary_hot_bottom", 4.5),
    ("primary_text", "primary_down_top", 4.5), ("primary_text", "primary_down_bottom", 4.5),
    ("dim", "primary_off_top", 4.5), ("text", "grey_top", 4.5), ("text", "grey_bottom", 4.5),
    ("text", "grey_hot_top", 4.5), ("text", "grey_hot_bottom", 4.5), ("text", "close_hot", 4.5),
    ("text", "title_hot", 4.5), ("faint", "bg_top", 4.5), ("text", "bg_top", 4.5), ("text", "bg_bottom", 4.5),
    ("field_line", "panel", 3), ("field_hot", "panel", 3), ("focus", "panel", 3), ("select_line", "select", 3),
    ("check", "panel", 3), ("border", "bg_top", 3), ("primary_frame", "panel", 3), ("grey_line", "panel", 3),
    ("check_mark", "check", 3),
]

bad = 0
for name, enforced in (("PAL_ANON", True), ("PAL_NIGHT", True), ("PAL_PLAIN", False)):
    p = palette(name)
    print(name + ("" if enforced else " (reference only)"))
    for a, b, need in PAIRS:
        r = cr(p[a], p[b])
        ok = r >= need
        if enforced and not ok:
            bad += 1
        if not ok or "-v" in sys.argv:
            print(f"  {'ok ' if ok else 'LOW'} {a}/{b} {r:.2f} (need {need})")
    print()
print("failing pairs:", bad)
raise SystemExit(bad)
