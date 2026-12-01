#!/usr/bin/env python3
"""Render the chosen anon filly art (fetch_derpi.py output plus images you supply) into the launcher's optional skin.

The launcher has no SVG or PNG decoder on purpose (nothing for Wine/Proton to get wrong): it reads plain 32-bit
BMPs with alpha. Everything is rendered/scaled here, once, with ImageMagick.
usage: python tools/assets/build_skin.py   -> assets/launcher/anon/ and night/*.bmp + CREDITS.md
user images live in build/launcher_assets/user/ (not tracked)."""
import json, os, subprocess
root = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
src = os.path.join(root, "build", "launcher_assets")
dst = os.path.join(root, "assets", "launcher", "anon")
man = json.load(open(os.path.join(src, "manifest.json")))
# (output name, derpibooru id or None, user file, max size px). char_* = shown beside the panel, avatar = title bar
PICK = [
    ("char_sit", None, "user/sitting.png", 420),
    ("char_bust", "3198014", None, 420),
    ("char_point", "3782362", None, 420),
    ("char_shrug", "3792470", None, 420),
    ("char_stand", "2840011", None, 420),
    ("avatar", None, "user/braids.png", 96),
]
os.makedirs(dst, exist_ok=True)
credits = ["# Skin art", "", "Anon filly art, resized to small BMPs. Derpibooru images are safe-filtered.", ""]
for name, iid, user, size in PICK:
    if iid:
        m = man[iid]
        f = os.path.join(src, m["file"])
        who = ", ".join(m["artists"]) or "unknown artist"
        credits.append(f"- {name}: {who} - {m['page']}")
    else:
        f = os.path.join(src, user)
        credits.append(f"- {name}: supplied by the project owner")
    out = os.path.join(dst, name + ".bmp")
    subprocess.run(["magick", "-background", "none", "-density", "192", f + ("[0]" if f.endswith(".png") else ""),
                    "-trim", "+repage", "-resize", f"{size}x{size}", "-define", "bmp:format=bmp4", "BMP:" + out],
                   check=True)
    print(name, os.path.getsize(out))
open(os.path.join(dst, "CREDITS.md"), "w").write("\n".join(credits) + "\n")

# the "night" skin: one backdrop picture, the hooded anon art by isaac_pony cropped so the figure sits in the left
# column (scale 0.75), shown with a dark palette. Credited in the launcher window and here at the artist's request.
night = os.path.join(root, "assets", "launcher", "night")
os.makedirs(night, exist_ok=True)
out = os.path.join(night, "backdrop.bmp")
subprocess.run(["magick", os.path.join(src, "user", "hood.webp"), "-crop", "1230x1287+770+0", "+repage",
                "-resize", "75%", "-alpha", "set", "-define", "bmp:format=bmp4", "BMP:" + out], check=True)
print("night/backdrop", os.path.getsize(out))
open(os.path.join(night, "CREDITS.md"), "w").write("""# Skin art

- backdrop.bmp: hooded anon pony art by isaac_pony, used with credit as the artist asks
  (https://x.com/isaac_pony/status/1271992321484210184). Contact the project to have it removed.
""")
