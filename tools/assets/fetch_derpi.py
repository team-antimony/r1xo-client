#!/usr/bin/env python3
"""Fetch pony vectors from the Derpibooru API for the r1-mod launcher theme.

Type is checked three times before anything is kept:
  1. the API's `format` / `mime_type` (svg or png only, nothing else is requested),
  2. a HEAD request: Content-Type and Content-Length must agree with the API,
  3. after download: SVG must parse as XML with an <svg> root and contain no <script>, event handlers or
     external references (an SVG is code); PNG must start with the PNG signature.

Every query is forced to `safe` so explicit/questionable art is never requested.
Output goes under build/launcher_assets (git-ignored) with manifest.json: id, artist, tags, source page,
so credit can be given where the artist asked for it. Sketches need credit; modified vectors much less so.

usage: python tools/assets/fetch_derpi.py [--max 40] [--png-fallback] [--out DIR] [--dry-run]
"""
import argparse, json, os, re, sys, time, urllib.parse, urllib.request
import xml.etree.ElementTree as ET

API = "https://derpibooru.org/api/v1/json/search/images"
UA = "r1-mod-launcher-assets/0.1 (personal launcher theme; low volume)"
PNG_SIG = b"\x89PNG\r\n\x1a\n"

# the user's searches; `safe` and the format are appended below
QUERIES = {
    "tsp": "artist:the smiling pony, vector, g4, -oc*",
    "edy": "artist:edy_january, vector",
    "anon": "oc:filly anon, vector",
}
DELAY = 1.2  # seconds between requests


def get(url, method="GET"):
    req = urllib.request.Request(url, method=method, headers={"User-Agent": UA})
    return urllib.request.urlopen(req, timeout=30)


def search(q, page):
    qs = urllib.parse.urlencode({"q": q, "per_page": 50, "page": page, "sort_by": "score", "sort_dir": "desc"})
    with get(f"{API}?{qs}") as r:
        return json.load(r)


def original_url(img):
    """view_url of an SVG is a PNG render; the real file is the same path with .svg."""
    full = img["representations"]["full"]  # .../img/view/Y/M/D/<id>.png
    return re.sub(r"\.\w+$", "." + img["format"], full)


def svg_ok(data):
    try:
        root = ET.fromstring(data)
    except ET.ParseError:
        return False
    if not root.tag.endswith("}svg") and root.tag != "svg":
        return False
    low = data.lower()
    if b"<script" in low or re.search(rb"\son[a-z]+\s*=", low) or b"<foreignobject" in low:
        return False
    # external references: allow only fragment (#id) and embedded data: URIs
    for m in re.finditer(rb'(?:xlink:)?href\s*=\s*["\']([^"\']*)["\']', low):
        ref = m.group(1)
        if not (ref.startswith(b"#") or ref.startswith(b"data:image/")):
            return False
    return b"<!entity" not in low


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--max", type=int, default=40, help="images per query")
    ap.add_argument("--png-fallback", action="store_true",
                    help="queries with no SVG original (edy_january) also keep PNGs")
    ap.add_argument("--out", default=os.path.join(os.path.dirname(__file__), "..", "..", "build", "launcher_assets"))
    ap.add_argument("--dry-run", action="store_true")
    ap.add_argument("--only", help="run just this query key (tsp, edy, anon)")
    a = ap.parse_args()
    out = os.path.abspath(a.out)
    os.makedirs(out, exist_ok=True)
    mpath = os.path.join(out, "manifest.json")
    manifest = json.load(open(mpath)) if os.path.exists(mpath) else {}

    for key, base in QUERIES.items():
        if a.only and key != a.only:
            continue
        # SVG originals first; PNG only when asked (the user stockpiles PNGs reluctantly)
        modes = [("svg", f"{base}, safe, original_format:svg")]
        if a.png_fallback:
            modes.append(("png", f"{base}, safe, original_format:png"))
        for fmt, q in modes:
            got, page = 0, 1
            while got < a.max:
                data = search(q, page)
                time.sleep(DELAY)
                imgs = data.get("images", [])
                if not imgs:
                    break
                print(f"[{key}/{fmt}] page {page}: {len(imgs)} of {data['total']} total")
                for img in imgs:
                    if got >= a.max:
                        break
                    iid = str(img["id"])
                    if iid in manifest or img.get("hidden_from_users") or img.get("duplicate_of"):
                        continue
                    if img["format"] != fmt or img["mime_type"] not in ("image/svg+xml", "image/png"):
                        print(f"  skip {iid}: {img['format']} {img['mime_type']}")
                        continue
                    url = original_url(img)
                    try:
                        with get(url, "HEAD") as h:
                            ct = h.headers.get("Content-Type", "").split(";")[0]
                            ln = int(h.headers.get("Content-Length", "-1"))
                    except Exception as e:
                        print(f"  skip {iid}: HEAD failed {e}")
                        continue
                    time.sleep(DELAY / 2)
                    if ct != img["mime_type"] or (ln != img["size"]):
                        print(f"  skip {iid}: HEAD says {ct} {ln}, API says {img['mime_type']} {img['size']}")
                        continue
                    if a.dry_run:
                        print(f"  would fetch {iid} {fmt} {ln} B {url}")
                        got += 1
                        continue
                    with get(url) as r:
                        body = r.read()
                    time.sleep(DELAY / 2)
                    ok = svg_ok(body) if fmt == "svg" else body.startswith(PNG_SIG)
                    if not ok:
                        print(f"  reject {iid}: failed content check")
                        continue
                    sub = os.path.join(out, key, fmt)
                    os.makedirs(sub, exist_ok=True)
                    fn = os.path.join(sub, f"{iid}.{fmt}")
                    with open(fn, "wb") as f:
                        f.write(body)
                    artists = [t[7:] for t in img["tags"] if t.startswith("artist:")]
                    manifest[iid] = {"file": os.path.relpath(fn, out).replace("\\", "/"), "query": key,
                                     "format": fmt, "artists": artists, "tags": img["tags"],
                                     "width": img["width"], "height": img["height"],
                                     "page": f"https://derpibooru.org/images/{iid}",
                                     "source": img.get("source_url") or ""}
                    got += 1
                    print(f"  ok {iid} {fmt} {len(body)} B")
                page += 1
            print(f"[{key}/{fmt}] kept {got}")
    if not a.dry_run:
        with open(mpath, "w") as f:
            json.dump(manifest, f, indent=1)
        print(f"manifest: {mpath} ({len(manifest)} entries)")


if __name__ == "__main__":
    sys.exit(main())
