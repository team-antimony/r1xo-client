"""Local Scaleform UI Prototype & Live-Reload Renderer Server for CoD Online 3.19.

Zero third-party dependencies (Python stdlib only). Serves an interactive
1920x1080 HTML5 Canvas workbench that:
  - Parses real codo.gfx / codoingame.gfx binary tags (DefineSprite timelines,
    PlaceObject2/3, masks, DefineEditText, DefineShape paths, DefineSubImage,
    SymbolClass)
  - Resolves retail / modified .gfx variants and loose .iwi / .png / .tga atlases
  - Serves a renderable scene graph for real menu/HUD symbols
  - Simulates interactive menus & themes (ui_theme=0..6) with live sliders
  - Watches AS3 patch scripts and runs build_ui.py [--deploy] on demand
"""
import argparse
import copy
import hashlib
import http.server
import json
import os
import re
import subprocess
import sys
import threading
import urllib.parse

HERE = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
STATIC_DIR = os.path.join(HERE, "static")
SESSIONS_DIR = os.path.join(HERE, "sessions")
THEMES_DIR = os.path.join(HERE, "themes")
_THEME_NAME_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$")

if HERE not in sys.path:
    sys.path.insert(0, HERE)

import as3_sync
import gfx_parser
import gfx_patch
import iwi_decoder
import tga_decoder


# The patched AS3 sources and the .gfx builder are game-derived material and
# stay outside this repository. Point R1_PRIVATE_UI319 at the private ui319
# folder (env, or a private/ui319 folder inside the checkout); the preview's
# read-only .gfx inspection works without it.
GAME_DIR = os.environ.get("R1_GAME_DIR", r"D:\CODOL_v3.19.26.22")
PRIVATE_UI319 = os.environ.get("R1_PRIVATE_UI319") or os.path.join(REPO_ROOT, "private", "ui319")
PATCHES_DIR = os.path.join(PRIVATE_UI319, "patches")
CODO_AS3_DIR = os.path.join(PRIVATE_UI319, "codo_as3")
BUILD_UI_PY = os.path.join(PRIVATE_UI319, "build_ui.py")

DEFAULT_MOVIES = {
    "codo": [
        os.path.join(GAME_DIR, "ui_319", "scaleform", "default", "codo.gfx"),
        os.path.join(PRIVATE_UI319, "out", "scaleform", "default", "codo.gfx"),
        os.path.join(REPO_ROOT, "build", "atlas319_data", "rawfiles", "scaleform", "default", "codo.gfx"),
    ],
    "codoingame": [
        os.path.join(GAME_DIR, "ui_319", "scaleform", "default", "codoingame.gfx"),
        os.path.join(PRIVATE_UI319, "out", "scaleform", "default", "codoingame.gfx"),
        os.path.join(REPO_ROOT, "build", "atlas319_data", "rawfiles", "scaleform", "default", "codoingame.gfx"),
    ],
}


_LAYOUT_NAME_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._ -]{0,63}$")


def layout_dir():
    base = PRIVATE_UI319 if os.path.isdir(PRIVATE_UI319) else os.path.join(REPO_ROOT, "work")
    path = os.path.join(base, "hud_layouts")
    os.makedirs(path, exist_ok=True)
    return path


def _layout_path(name):
    if not _LAYOUT_NAME_RE.match(name or ""):
        return None
    return os.path.join(layout_dir(), name + ".json")


def _variant_label(path):
    low = path.replace("\\", "/").lower()
    if GAME_DIR.replace("\\", "/").lower() in low:
        return "retail"
    if PRIVATE_UI319.replace("\\", "/").lower() in low:
        return "modified"
    return "build"


def _placement(p):
    return {
        "d": p.get("depth", 0),
        "c": p.get("charId"),
        "m": p.get("matrix") or [1, 0, 0, 1, 0, 0],
        "cx": p.get("cxform"),
        "n": p.get("name", ""),
        "clip": p.get("clipDepth") or None,
        "ratio": p.get("ratio"),
        "vis": p.get("visible"),
        "blend": p.get("blendMode"),
    }


def _mat_mul(a, b):
    return [
        a[0] * b[0] + a[2] * b[1],
        a[1] * b[0] + a[3] * b[1],
        a[0] * b[2] + a[2] * b[3],
        a[1] * b[2] + a[3] * b[3],
        a[0] * b[4] + a[2] * b[5] + a[4],
        a[1] * b[4] + a[3] * b[5] + a[5],
    ]


def _transform_bounds(m, b):
    if not b:
        return None
    xs = []
    ys = []
    for x, y in ((b[0], b[1]), (b[2], b[1]), (b[2], b[3]), (b[0], b[3])):
        xs.append(m[0] * x + m[2] * y + m[4])
        ys.append(m[1] * x + m[3] * y + m[5])
    return [min(xs), min(ys), max(xs), max(ys)]


def _node_bounds(node):
    if not node:
        return None
    if node.get("type") == "subimage":
        r = node.get("rect") or [0, 0, 1, 1]
        return [0, 0, max(1, r[2] - r[0]), max(1, r[3] - r[1])]
    return node.get("bounds")


def _external_image(external_images, image_id):
    """GFx sub-images store only the low 16 bits of the external image id."""
    if image_id is None:
        return None
    hit = external_images.get(image_id)
    if hit:
        return hit
    for cid, info in external_images.items():
        if (cid & 0xFFFF) == image_id:
            return info
    return None


def _external_image_entry(external_images, image_id):
    """Return (full 32-bit id, info) for a GFx sub-image low-word id."""
    if image_id is None:
        return None, None
    hit = external_images.get(image_id)
    if hit:
        return image_id, hit
    for cid, info in external_images.items():
        if (cid & 0xFFFF) == image_id:
            return cid, info
    return None, None


def _atlas_refs_for_fills(fills, sub_images, external_images):
    refs = []
    seen = set()
    for fill in fills or []:
        if fill.get("kind") != "bitmap":
            continue
        sub_id = fill.get("imageId")
        si = sub_images.get(sub_id)
        image_id = si["imageId"] if si else sub_id
        ext_id, info = _external_image_entry(external_images, image_id)
        key = (sub_id, ext_id)
        if key in seen:
            continue
        seen.add(key)
        refs.append({
            "subImageId": sub_id if si else None,
            "externalId": ext_id,
            "fileName": info.get("fileName", "") if info else "",
            "rect": si["rect"] if si else None,
        })
    return refs


def _frames_of(char):
    frames = char.get("frames")
    if frames is None:
        frames = [char.get("children", [])]
    return [[_placement(p) for p in frame] for frame in frames]


def _char_local_bounds(chars, sub_images, char_id, cache, stack):
    """Union of a character's first-frame geometry in its own local space."""
    if char_id in cache:
        return cache[char_id]
    if char_id in stack:
        return None
    ch = chars.get(char_id)
    if ch is None:
        si = sub_images.get(char_id)
        if si:
            b = [0, 0, max(1, si["rect"][2] - si["rect"][0]),
                 max(1, si["rect"][3] - si["rect"][1])]
        else:
            b = None
        cache[char_id] = b
        return b
    kind = ch.get("type")
    if kind in ("shape", "text", "morph"):
        b = ch.get("bounds")
    elif kind == "sprite":
        frames = ch.get("frames") or [ch.get("children", [])]
        acc = []
        for pl in (frames[0] if frames else []):
            child = pl.get("charId")
            if child is None:
                continue
            cb = _char_local_bounds(chars, sub_images, child, cache, stack | {char_id})
            if cb:
                acc.append(_transform_bounds(pl.get("matrix") or [1, 0, 0, 1, 0, 0], cb))
        b = [min(x[0] for x in acc), min(x[1] for x in acc),
             max(x[2] for x in acc), max(x[3] for x in acc)] if acc else None
    else:
        b = None
    cache[char_id] = b
    return b


class PreviewState:
    def __init__(self, gfx_override=None, images_dirs=None):
        self.lock = threading.RLock()
        self.movies = {}
        self.movie_paths = {}
        self.variants = {}
        self.scene_cache = {}
        self.image_index = {}
        self.image_cache = {}
        env_dirs = [d for d in os.environ.get("R1_UI_IMAGES", "").split(os.pathsep) if d]
        self.images_dirs = [d for d in ((images_dirs or []) + env_dirs) if d and os.path.isdir(d)]
        self.gfx_override = gfx_override
        self.sessions = {}
        self.session_errors = []
        self.session_instances = {}
        self.session_seq = 0
        self._scan_images()
        self.reload_movies()

    # -- discovery ---------------------------------------------------------
    def _pick_paths(self, key):
        paths = []
        if key == "codo" and self.gfx_override and os.path.isfile(self.gfx_override):
            paths.append(os.path.abspath(self.gfx_override))
        for p in DEFAULT_MOVIES.get(key, []):
            if os.path.isfile(p) and os.path.abspath(p) not in paths:
                paths.append(os.path.abspath(p))
        return paths

    def set_images_dirs(self, dirs):
        valid = []
        for d in dirs or []:
            d = os.path.abspath(os.path.expanduser(str(d)))
            if os.path.isdir(d) and d not in valid:
                valid.append(d)
        with self.lock:
            self.images_dirs = valid
            self.image_cache = {}
        self._scan_images()
        return self.images_dirs

    def _scan_images(self):
        index = {}
        for d in self.images_dirs:
            for root, _dirs, files in os.walk(d):
                for fn in files:
                    stem, ext = os.path.splitext(fn)
                    if ext.lower() in (".iwi", ".png", ".tga"):
                        index.setdefault(stem.lower(), os.path.join(root, fn))
        with self.lock:
            self.image_index = index
            self.image_cache = {}

    def reload_movies(self):
        with self.lock:
            self.variants = {}
            self.movies = {}
            self.movie_paths = {}
            self.scene_cache = {}
            for key in ("codo", "codoingame"):
                paths = self._pick_paths(key)
                self.variants[key] = paths
                if not paths:
                    continue
                self.movie_paths[key] = paths[0]
                self.movies[key] = self._parse_file(paths[0])
        self._load_sessions()
        self._scan_images()

    def _load_sessions(self):
        sessions, errors = load_sessions(self.movies)
        with self.lock:
            self.sessions = sessions
            self.session_errors = errors

    @staticmethod
    def _parse_file(path):
        try:
            return gfx_parser.parse_gfx_file(path)
        except Exception as exc:  # keep the workbench usable on a damaged build
            return {"error": str(exc), "path": path}

    def get_scene(self, movie, variant=0):
        with self.lock:
            paths = self.variants.get(movie) or []
            if not paths:
                raise KeyError(f"movie not loaded: {movie}")
            try:
                idx = int(variant or 0)
            except (TypeError, ValueError):
                idx = 0
            if idx < 0 or idx >= len(paths):
                raise KeyError(f"variant out of range: {idx}")
            path = paths[idx]
            if movie == "codo" and idx == 0 and movie in self.movies:
                return self.movies[movie], path
            cached = self.scene_cache.get(path)
            if cached is not None:
                return cached, path
        scene = self._parse_file(path)
        with self.lock:
            self.scene_cache[path] = scene
        return scene, path

    def watch_signature(self):
        h = hashlib.sha1()
        with self.lock:
            paths = [(f"{k}:{i}", p) for k, ps in self.variants.items() for i, p in enumerate(ps)]
        for key, p in sorted(paths):
            try:
                st = os.stat(p)
                h.update(f"{key}:{st.st_mtime_ns}:{st.st_size};".encode("utf-8"))
            except OSError:
                pass
        if os.path.isdir(PATCHES_DIR):
            for root, _dirs, files in os.walk(PATCHES_DIR):
                for fn in sorted(files):
                    if fn.endswith(".as"):
                        fp = os.path.join(root, fn)
                        try:
                            st = os.stat(fp)
                            h.update(f"{fn}:{st.st_mtime_ns}:{st.st_size};".encode("utf-8"))
                        except OSError:
                            pass
        return h.hexdigest()[:16]

    # -- scene graph -------------------------------------------------------
    def build_scene(self, movie, variant=0, symbol=None, cid=None, max_depth=10, budget=8000):
        scene, path = self.get_scene(movie, variant)
        if "characters" not in scene:
            raise ValueError(scene.get("error") or "movie has no characters")
        chars = scene["characters"]
        subs = scene["subImages"]
        ext = scene["externalImages"]
        symbols = scene["symbols"]
        stage = dict(scene.get("stage") or {})
        stage.setdefault("backgroundColor", [0, 0, 0])

        if cid is None and symbol:
            if symbol in ("root", "$root"):
                cid = 0
            else:
                cid = symbols.get(symbol)
                if cid is None and str(symbol).isdigit():
                    cid = int(symbol)
        document_class = cid == 0 or (symbol in ("root", "$root") if symbol else False)
        if cid is None and not document_class:
            raise KeyError(f"symbol not found: {symbol}")

        nodes = {}
        counter = {"count": 0, "truncated": False}
        local_bounds_cache = {}

        def add_char(char_id, depth, stack):
            if char_id in nodes:
                return
            if counter["count"] >= budget:
                counter["truncated"] = True
                return
            counter["count"] += 1
            ch = chars.get(char_id)
            if ch is None:
                if char_id in subs:
                    si = subs[char_id]
                    ext_id, image_info = _external_image_entry(ext, si["imageId"])
                    image = image_info or {}
                    nodes[char_id] = {
                        "id": char_id,
                        "type": "subimage",
                        "rect": si["rect"],
                        "imageId": si["imageId"],
                        "externalId": ext_id,
                        "image": {
                            "fileName": image.get("fileName", ""),
                            "exportName": image.get("exportName", ""),
                            "width": image.get("width", 0),
                            "height": image.get("height", 0),
                            "format": image.get("format", 0),
                        },
                    }
                else:
                    nodes[char_id] = {"type": "unknown", "id": char_id}
                return
            kind = ch.get("type")
            if kind == "shape":
                nodes[char_id] = {
                    "id": char_id,
                    "type": "shape",
                    "bounds": ch.get("bounds"),
                    "fills": ch.get("fills") or [],
                    "lines": ch.get("lines") or [],
                    "paths": ch.get("paths") or [],
                    "winding": bool(ch.get("winding")),
                    "atlasRefs": _atlas_refs_for_fills(ch.get("fills"), subs, ext),
                }
            elif kind == "text":
                nodes[char_id] = {
                    "id": char_id,
                    "type": "text",
                    "bounds": ch.get("bounds"),
                    "fontSize": ch.get("fontSize", 16),
                    "color": ch.get("color", "#F2F4F7"),
                    "colorAlpha": ch.get("colorAlpha", 255),
                    "align": ch.get("align", "left"),
                    "varName": ch.get("varName", ""),
                    "text": ch.get("text", ""),
                    "htmlText": ch.get("htmlText", ""),
                    "textRuns": ch.get("textRuns") or [],
                    "fontId": ch.get("fontId"),
                    "fontClass": ch.get("fontClass", ""),
                    "leftMargin": ch.get("leftMargin", 0),
                    "rightMargin": ch.get("rightMargin", 0),
                    "indent": ch.get("indent", 0),
                    "leading": ch.get("leading", 0),
                    "wordWrap": ch.get("wordWrap"),
                    "multiline": ch.get("multiline"),
                    "autoSize": ch.get("autoSize"),
                    "html": ch.get("html"),
                    "readOnly": ch.get("readOnly"),
                }
            elif kind == "sprite":
                frames = _frames_of(ch)
                nodes[char_id] = {
                    "id": char_id,
                    "type": "sprite",
                    "frameCount": max(ch.get("frameCount", 1), len(frames)),
                    "labels": ch.get("frameLabels") or {},
                    "frames": frames,
                    "scalingGrid": ch.get("scalingGrid"),
                    "localBounds": _char_local_bounds(chars, subs, char_id, local_bounds_cache, set()),
                }
                if depth < max_depth:
                    seen = set()
                    for frame in frames:
                        for pl in frame:
                            child = pl.get("c")
                            if child is not None and child not in seen:
                                seen.add(child)
                                add_char(child, depth + 1, stack | {char_id})
            elif kind == "morph":
                nodes[char_id] = {
                    "id": char_id,
                    "type": "morph",
                    "bounds": ch.get("bounds"),
                    "endBounds": ch.get("endBounds"),
                }
            else:
                nodes[char_id] = {"id": char_id, "type": str(kind)}

        if document_class:
            root_frames = [[_placement(p) for p in frame] for frame in (scene.get("rootFrames") or [[]])]
            labels = scene.get("rootFrameLabels") or {}
        else:
            root_frames = [[{"d": 0, "c": cid, "m": [1, 0, 0, 1, 0, 0], "cx": None,
                             "n": symbol or "", "clip": None, "ratio": None, "vis": None, "blend": None}]]
            labels = {}
            add_char(cid, 0, set())

        root_obj = {"type": "root", "frames": root_frames, "labels": labels}
        bounds_acc = []

        def walk_bounds(frame_obj, matrix, depth, stack):
            if depth > 16:
                return
            frames = frame_obj.get("frames") or []
            for pl in (frames[0] if frames else []):
                node = nodes.get(pl.get("c"))
                if not node or pl.get("vis") == 0:
                    continue
                m = _mat_mul(matrix, pl.get("m") or [1, 0, 0, 1, 0, 0])
                b = _transform_bounds(m, _node_bounds(node))
                if b:
                    bounds_acc.append(b)
                if node.get("type") == "sprite" and node.get("id") not in stack:
                    walk_bounds(node, m, depth + 1, stack | {node.get("id")})

        walk_bounds(root_obj, [1, 0, 0, 1, 0, 0], 0, set())
        content_bounds = None
        if bounds_acc:
            content_bounds = [
                round(min(b[0] for b in bounds_acc), 1),
                round(min(b[1] for b in bounds_acc), 1),
                round(max(b[2] for b in bounds_acc), 1),
                round(max(b[3] for b in bounds_acc), 1),
            ]

        return {
            "movie": movie,
            "variant": int(variant or 0),
            "path": path,
            "symbol": symbol,
            "cid": cid,
            "documentClass": bool(document_class),
            "stage": stage,
            "root": {"type": "root", "frames": root_frames, "labels": labels},
            "contentBounds": content_bounds,
            "nodes": nodes,
            "nodeCount": counter["count"],
            "maxDepth": max_depth,
            "truncated": counter["truncated"],
            "images": {str(k): v for k, v in ext.items()},
            "subImages": {str(k): v for k, v in subs.items()},
            "fonts": {str(k): v for k, v in (scene.get("fonts") or {}).items()},
        }

    def resolve_sprite_tree(self, movie, cid, max_depth=6, variant=0):
        """Legacy first-frame inspector tree (kept for /api/sprite clients)."""
        with self.lock:
            try:
                scene, _path = self.get_scene(movie, variant)
            except KeyError:
                return None
            if "characters" not in scene:
                return None
            chars = scene["characters"]
            sub_images = scene["subImages"]
            ext_images = scene["externalImages"]

            def walk(char_id, depth):
                ch = chars.get(char_id)
                if ch is None:
                    if char_id in sub_images:
                        si = sub_images[char_id]
                        ei = _external_image(ext_images, si["imageId"])
                        return {
                            "id": char_id,
                            "type": "subimage",
                            "rect": si["rect"],
                            "fileName": ei["fileName"] if ei else "",
                        }
                    return {"id": char_id, "type": "unknown"}
                t = ch.get("type")
                if t == "shape":
                    return {"id": char_id, "type": "shape", "bounds": ch["bounds"],
                            "paths": ch.get("paths", [])}
                if t == "text":
                    return dict(ch)
                if t == "sprite":
                    out_kids = []
                    if depth < max_depth:
                        for po in ch.get("children", []):
                            child_cid = po.get("charId")
                            if child_cid is None:
                                continue
                            out_kids.append({
                                "depth": po["depth"],
                                "name": po.get("name", ""),
                                "matrix": po.get("matrix", [1, 0, 0, 1, 0, 0]),
                                "cxform": po.get("cxform"),
                                "clipDepth": po.get("clipDepth", 0),
                                "node": walk(child_cid, depth + 1),
                            })
                    return {
                        "id": char_id,
                        "type": "sprite",
                        "frameCount": ch.get("frameCount", 1),
                        "children": out_kids,
                    }
                return {"id": char_id, "type": str(t)}

            return walk(cid, 0)

    # -- atlases -----------------------------------------------------------
    def _resolve_image_path(self, file_name):
        if not file_name:
            return None
        base = os.path.basename(file_name)
        stem = os.path.splitext(base)[0].lower()
        with self.lock:
            return self.image_index.get(stem)

    def load_image_png(self, file_name):
        path = self._resolve_image_path(file_name)
        if not path:
            return None
        try:
            st = os.stat(path)
        except OSError:
            return None
        key = (path, st.st_mtime_ns, st.st_size)
        with self.lock:
            cached = self.image_cache.get(key)
        if cached is not None:
            return cached
        with open(path, "rb") as f:
            raw = f.read()
        ext = os.path.splitext(path)[1].lower()
        try:
            if ext == ".png":
                png = raw
            elif ext == ".iwi":
                png = iwi_decoder.decode_iwi_to_png(raw)
            elif ext == ".tga":
                png = tga_decoder.decode_tga_to_png(raw)
            else:
                return None
        except ValueError:
            return None
        with self.lock:
            self.image_cache[key] = png
        return png

    def atlas_report(self, movie, variant=0):
        scene, path = self.get_scene(movie, variant)
        ext = scene.get("externalImages") or {}
        rows = []
        found = 0
        with self.lock:
            index = dict(self.image_index)
        for img in sorted(ext.values(), key=lambda x: x.get("fileName", "")):
            stem = os.path.splitext(os.path.basename(img.get("fileName", "")))[0].lower()
            ok = stem in index
            found += 1 if ok else 0
            rows.append({
                "fileName": img.get("fileName", ""),
                "exportName": img.get("exportName", ""),
                "width": img.get("width", 0),
                "height": img.get("height", 0),
                "found": ok,
            })
        return {"movie": movie, "path": path, "total": len(rows), "found": found, "images": rows}

    def bindings(self, movie, variant=0, query=""):
        """Every DefineEditText field, with varName and initial text.

        CoDOL builds most labels from AS3, so varName is usually empty; the
        inventory still exposes the field ids and authored text for editing.
        """
        scene, _path = self.get_scene(movie, variant)
        q = (query or "").lower()
        out = []
        named = 0
        for ch in (scene.get("characters") or {}).values():
            if ch.get("type") != "text":
                continue
            var = ch.get("varName") or ""
            text = ch.get("text") or ""
            if var:
                named += 1
            if q and q not in var.lower() and q not in text.lower() and q not in str(ch.get("id")):
                continue
            out.append({
                "id": ch.get("id"),
                "varName": var,
                "text": text,
                "htmlText": ch.get("htmlText", ""),
                "fontSize": ch.get("fontSize"),
            })
        out.sort(key=lambda x: (x["varName"] or "", x["id"]))
        return {"movie": movie, "total": len(out), "varNameCount": named,
                "bindings": out[:2000]}


_SESSION_ACTION_TYPES = {
    "goto", "back", "exit", "set", "toggle", "cycle", "toggleItem",
    "banAll", "unbanAll", "commit",
}
_SESSION_WIDGET_KINDS = {"button", "tab", "row", "cell", "label"}


def _state_get(state, key):
    cur = state
    for part in str(key).split("."):
        if isinstance(cur, dict) and part in cur:
            cur = cur[part]
        elif isinstance(cur, list) and part.lstrip("-").isdigit():
            i = int(part)
            if not -len(cur) <= i < len(cur):
                return None
            cur = cur[i]
        else:
            return None
    return cur


def _state_set(state, key, value):
    parts = str(key).split(".")
    cur = state
    for part in parts[:-1]:
        nxt = cur.get(part)
        if not isinstance(nxt, dict):
            nxt = {}
            cur[part] = nxt
        cur = nxt
    cur[parts[-1]] = value


def _session_cond(cond, state):
    """Evaluate a declarative condition against session state.

    A condition is ``{"key": "tab", "eq": "match"}`` (also ne/in/contains/
    truthy) or a combinator ``{"all": [...]}``, ``{"any": [...]}``,
    ``{"not": {...}}``. Missing conditions are true.
    """
    if cond in (None, {}):
        return True
    if not isinstance(cond, dict):
        return bool(cond)
    if "all" in cond:
        return all(_session_cond(c, state) for c in cond["all"])
    if "any" in cond:
        return any(_session_cond(c, state) for c in cond["any"])
    if "not" in cond:
        return not _session_cond(cond["not"], state)
    val = _state_get(state, cond.get("key"))
    if "eq" in cond:
        return val == cond["eq"]
    if "ne" in cond:
        return val != cond["ne"]
    if "in" in cond:
        return val in cond["in"]
    if "contains" in cond:
        return isinstance(val, (list, tuple)) and cond["contains"] in val
    if "truthy" in cond:
        return bool(val) == bool(cond["truthy"])
    return bool(val)


def _session_rect_ok(rect):
    return (
        isinstance(rect, list) and len(rect) == 4
        and all(isinstance(v, (int, float)) for v in rect)
        and all(0 <= v <= 1 for v in rect)
        and rect[2] > 0 and rect[3] > 0
        and rect[0] + rect[2] <= 1.001 and rect[1] + rect[3] <= 1.001
    )


def validate_session(defn, movies):
    """Return a list of structural errors for one session definition."""
    errors = []
    if not isinstance(defn, dict):
        return ["session definition must be an object"]
    name = defn.get("name")
    if not isinstance(name, str) or not name:
        errors.append("name is required")
    movie = defn.get("movie")
    scene = movies.get(movie) or {}
    if "symbols" not in scene:
        errors.append(f"movie not loaded: {movie}")
    symbols = scene.get("symbols") or {}
    nodes = defn.get("nodes")
    if not isinstance(nodes, dict) or not nodes:
        return errors + ["nodes object is required"]
    start = defn.get("start")
    if start not in nodes:
        errors.append(f"start node missing: {start}")
    if not isinstance(defn.get("state", {}), dict):
        errors.append("state must be an object")
    for node_id, node in nodes.items():
        where = f"node {node_id}"
        if not isinstance(node, dict):
            errors.append(f"{where}: must be an object")
            continue
        sym = node.get("symbol")
        if not isinstance(sym, str) or not sym:
            errors.append(f"{where}: symbol is required")
        elif "symbols" in scene and sym not in symbols and sym not in ("root", "$root"):
            errors.append(f"{where}: symbol not exported by {movie}: {sym}")
        widgets = node.get("widgets") or []
        hotspots = node.get("hotspots") or []
        if not isinstance(widgets, list) or not isinstance(hotspots, list):
            errors.append(f"{where}: widgets/hotspots must be arrays")
            continue
        bindings = node.get("textBindings") or []
        if not isinstance(bindings, list):
            errors.append(f"{where}: textBindings must be an array")
        else:
            for b in bindings:
                if not isinstance(b, dict) or not isinstance(b.get("path"), str) \
                        or not isinstance(b.get("valueKey"), str):
                    errors.append(f"{where}: textBindings entries need path and valueKey")
        seen = set()
        for w in widgets:
            if not isinstance(w, dict):
                errors.append(f"{where}: widget must be an object")
                continue
            wid = w.get("id")
            if not isinstance(wid, str) or not wid:
                errors.append(f"{where}: widget id is required")
            elif wid in seen:
                errors.append(f"{where}: duplicate hotspot id {wid}")
            seen.add(wid)
            if w.get("kind") not in _SESSION_WIDGET_KINDS:
                errors.append(f"{where}/{wid}: unknown kind {w.get('kind')}")
            if not _session_rect_ok(w.get("rect")):
                errors.append(f"{where}/{wid}: rect must be normalized [x,y,w,h] in 0..1")
            if not isinstance(w.get("label"), str):
                errors.append(f"{where}/{wid}: label is required")
            actions = w.get("actions") or []
            if not isinstance(actions, list):
                errors.append(f"{where}/{wid}: actions must be an array")
                continue
            if not actions and w.get("kind") != "label":
                errors.append(f"{where}/{wid}: actions array is required")
                continue
            for action in actions:
                errors.extend(_validate_action(action, nodes, f"{where}/{wid}"))
        for h in hotspots:
            if not isinstance(h, dict):
                errors.append(f"{where}: hotspot must be an object")
                continue
            hid = h.get("id")
            if not isinstance(hid, str) or not hid:
                errors.append(f"{where}: hotspot id is required")
            elif hid in seen:
                errors.append(f"{where}: duplicate hotspot id {hid}")
            seen.add(hid)
            if not isinstance(h.get("path"), str) or not h.get("path"):
                errors.append(f"{where}/{hid}: path hotspot needs a node path")
            if not isinstance(h.get("label"), str):
                errors.append(f"{where}/{hid}: label is required")
            if not isinstance(h.get("actions", []), list) or not h.get("actions"):
                errors.append(f"{where}/{hid}: actions array is required")
                continue
            for action in h["actions"]:
                errors.extend(_validate_action(action, nodes, f"{where}/{hid}"))
    return errors


def _validate_action(action, nodes, where):
    if not isinstance(action, dict):
        return [f"{where}: action must be an object"]
    kind = action.get("type")
    if kind not in _SESSION_ACTION_TYPES:
        return [f"{where}: unknown action {kind}"]
    errs = []
    if kind == "goto":
        target = action.get("node")
        if target not in nodes:
            errs.append(f"{where}: goto target missing: {target}")
    elif kind in ("set", "toggle", "cycle", "toggleItem", "banAll", "unbanAll"):
        if not isinstance(action.get("key"), str) or not action.get("key"):
            errs.append(f"{where}: {kind} needs a state key")
        if kind == "set" and "value" not in action:
            errs.append(f"{where}: set needs a value")
        if kind == "cycle" and not isinstance(action.get("values"), list):
            errs.append(f"{where}: cycle needs a values array")
        if kind == "toggleItem" and not isinstance(action.get("item"), str):
            errs.append(f"{where}: toggleItem needs an item")
        if kind == "banAll" and not isinstance(action.get("items"), list):
            errs.append(f"{where}: banAll needs an items array")
    elif kind == "commit":
        if not isinstance(action.get("event"), str) or not action.get("event"):
            errs.append(f"{where}: commit needs an event name")
        if not isinstance(action.get("from"), list) or not action.get("from"):
            errs.append(f"{where}: commit needs a from array")
    return errs


def load_sessions(movies):
    """Load every sessions/*.json; return (definitions, errors)."""
    defs, errors = {}, []
    if not os.path.isdir(SESSIONS_DIR):
        return defs, errors
    for fn in sorted(os.listdir(SESSIONS_DIR)):
        if not fn.endswith(".json"):
            continue
        path = os.path.join(SESSIONS_DIR, fn)
        try:
            with open(path, encoding="utf-8") as f:
                defn = json.load(f)
        except (OSError, ValueError) as exc:
            errors.append(f"{fn}: {exc}")
            continue
        errs = validate_session(defn, movies)
        if errs:
            errors.extend(f"{fn}: {e}" for e in errs)
            continue
        defs[defn["name"]] = defn
    return defs, errors


class SessionInstance:
    """Small declarative state machine for one interactive walkthrough."""

    def __init__(self, defn):
        self.defn = defn
        self.state = copy.deepcopy(defn.get("state") or {})
        self.stack = [defn["start"]]
        self.transcript = []
        self.history = []
        self.steps = 0
        self.done = False

    @property
    def node_id(self):
        return self.stack[-1]

    def node(self):
        return self.defn["nodes"][self.node_id]

    def entries(self):
        node = self.node()
        return list(node.get("widgets") or []) + list(node.get("hotspots") or [])

    def find(self, hotspot_id):
        for entry in self.entries():
            if entry.get("id") == hotspot_id:
                return entry
        return None

    def step(self, hotspot_id):
        entry = self.find(hotspot_id)
        if entry is None:
            raise KeyError(f"hotspot not found: {hotspot_id}")
        if not _session_cond(entry.get("when"), self.state):
            raise ValueError(f"hotspot hidden: {hotspot_id}")
        if not _session_cond(entry.get("enabledWhen"), self.state):
            raise ValueError("hotspot disabled: " + (entry.get("disabledReason") or hotspot_id))
        before = self.node_id
        for action in entry.get("actions") or []:
            self._apply(action, hotspot_id)
        self.steps += 1
        self.history.append({"node": before, "hotspot": hotspot_id, "to": self.node_id})
        if len(self.history) > 200:
            self.history = self.history[-200:]
        return self.snapshot()

    def _apply(self, action, hotspot_id):
        kind = action.get("type")
        key = action.get("key")
        if kind == "goto":
            target = action["node"]
            if target not in self.defn["nodes"]:
                raise ValueError(f"goto target missing: {target}")
            self.stack.append(target)
            return
        if kind == "back":
            if len(self.stack) > 1:
                self.stack.pop()
            else:
                self.done = True
            return
        if kind == "exit":
            self.done = True
            return
        if kind == "set":
            _state_set(self.state, key, copy.deepcopy(action.get("value")))
            return
        if kind == "toggle":
            _state_set(self.state, key, not bool(_state_get(self.state, key)))
            return
        if kind == "cycle":
            values = action.get("values") or []
            cur = _state_get(self.state, key)
            try:
                idx = values.index(cur)
                nxt = values[(idx + 1) % len(values)]
            except ValueError:
                nxt = values[0] if values else cur
            _state_set(self.state, key, nxt)
            return
        if kind == "toggleItem":
            cur = _state_get(self.state, key)
            if not isinstance(cur, list):
                cur = []
                _state_set(self.state, key, cur)
            item = action["item"]
            if item in cur:
                cur.remove(item)
            else:
                cur.append(item)
            return
        if kind == "banAll":
            _state_set(self.state, key, list(dict.fromkeys(action.get("items") or [])))
            return
        if kind == "unbanAll":
            _state_set(self.state, key, [])
            return
        if kind == "commit":
            payload = {k: copy.deepcopy(_state_get(self.state, k)) for k in action.get("from") or []}
            event = action["event"]
            self.transcript.append({"event": event, "node": self.node_id, "hotspot": hotspot_id, "data": payload})
            if len(self.transcript) > 100:
                self.transcript = self.transcript[-100:]
            _state_set(self.state, "commits", int(_state_get(self.state, "commits") or 0) + 1)
            return
        raise ValueError(f"unknown action: {kind}")

    def snapshot(self):
        node = self.node()
        widgets = []
        for w in node.get("widgets") or []:
            if not _session_cond(w.get("when"), self.state):
                continue
            item = {
                "id": w["id"],
                "kind": w.get("kind", "button"),
                "rect": list(w["rect"]),
                "label": w.get("label", ""),
                "source": "widget",
                "enabled": _session_cond(w.get("enabledWhen"), self.state),
                "active": _session_cond(w.get("activeWhen"), self.state),
            }
            if not item["enabled"]:
                item["reason"] = w.get("disabledReason") or ""
            if w.get("valueKey"):
                item["value"] = _state_get(self.state, w["valueKey"])
            if w.get("countKey"):
                val = _state_get(self.state, w["countKey"])
                item["count"] = len(val) if isinstance(val, (list, tuple)) else 0
            widgets.append(item)
        hotspots = []
        for h in node.get("hotspots") or []:
            if not _session_cond(h.get("when"), self.state):
                continue
            hotspots.append({
                "id": h["id"],
                "path": h["path"],
                "label": h.get("label", ""),
                "source": "node",
                "enabled": _session_cond(h.get("enabledWhen"), self.state),
            })
        if self.done:
            widgets = []
            hotspots = []
        text_overrides = {}
        for binding in node.get("textBindings") or []:
            value = _state_get(self.state, binding["valueKey"])
            if value is not None:
                text_overrides[binding["path"]] = str(value)
        return {
            "session": self.defn.get("name"),
            "title": self.defn.get("title"),
            "movie": self.defn.get("movie"),
            "node": self.node_id,
            "nodeTitle": node.get("title", self.node_id),
            "symbol": node.get("symbol"),
            "overlay": node.get("overlay", "none"),
            "hint": node.get("hint", ""),
            "stack": list(self.stack),
            "state": copy.deepcopy(self.state),
            "widgets": widgets,
            "hotspots": hotspots,
            "textOverrides": text_overrides,
            "transcript": list(self.transcript),
            "done": self.done,
            "steps": self.steps,
        }


def read_theme(name):
    """Load one themes/<name>.json preset, or None."""
    if not _THEME_NAME_RE.match(name or ""):
        return None
    path = os.path.join(THEMES_DIR, name + ".json")
    if not os.path.isfile(path):
        return None
    try:
        with open(path, encoding="utf-8") as f:
            data = json.load(f)
    except (OSError, ValueError):
        return None
    if not isinstance(data.get("values"), dict):
        return None
    data.setdefault("name", name)
    return data


def list_themes():
    rows = []
    if not os.path.isdir(THEMES_DIR):
        return rows
    for fn in sorted(os.listdir(THEMES_DIR)):
        if not fn.endswith(".json"):
            continue
        name = fn[:-5]
        data = read_theme(name)
        if data:
            rows.append({
                "name": data.get("name", name),
                "title": data.get("title", ""),
                "keys": len(data.get("values") or {}),
                "notes": data.get("notes", ""),
            })
    return rows


def make_handler(state):
    class Handler(http.server.BaseHTTPRequestHandler):
        def log_message(self, fmt, *args):
            pass

        def _send_json(self, obj, code=200):
            body = json.dumps(obj, separators=(",", ":")).encode("utf-8")
            self.send_response(code)
            self.send_header("Content-Type", "application/json; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(body)

        def _send_file(self, path, ctype):
            if not os.path.isfile(path):
                self.send_error(404)
                return
            with open(path, "rb") as f:
                body = f.read()
            self.send_response(200)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(body)

        def _read_json(self, default=None):
            length = int(self.headers.get("Content-Length", "0"))
            if length <= 0:
                return default if default is not None else {}
            raw = self.rfile.read(length)
            try:
                return json.loads(raw.decode("utf-8"))
            except Exception:
                return default if default is not None else {}

        def do_GET(self):
            parsed = urllib.parse.urlparse(self.path)
            path = parsed.path
            qs = urllib.parse.parse_qs(parsed.query)

            if path in ("/", "/index.html"):
                return self._send_file(os.path.join(STATIC_DIR, "index.html"), "text/html; charset=utf-8")
            if path == "/app.js":
                return self._send_file(os.path.join(STATIC_DIR, "app.js"), "application/javascript; charset=utf-8")
            if path == "/style.css":
                return self._send_file(os.path.join(STATIC_DIR, "style.css"), "text/css; charset=utf-8")

            if path == "/api/sessions":
                with state.lock:
                    defs = [state.sessions[k] for k in sorted(state.sessions)]
                    errors = list(state.session_errors)
                return self._send_json({
                    "sessions": [
                        {
                            "name": d.get("name"),
                            "title": d.get("title"),
                            "movie": d.get("movie"),
                            "start": d.get("start"),
                            "nodes": len(d.get("nodes") or {}),
                            "description": d.get("description", ""),
                        }
                        for d in defs
                    ],
                    "errors": errors,
                })

            if path == "/api/session":
                name = qs.get("name", [""])[0]
                with state.lock:
                    defn = state.sessions.get(name)
                if not defn:
                    return self._send_json({"error": f"session not found: {name}", "known": sorted(state.sessions)}, 404)
                return self._send_json(defn)

            if path == "/api/info":
                info = {}
                with state.lock:
                    variants = {k: list(v) for k, v in state.variants.items()}
                    movies = dict(state.movies)
                for key in ("codo", "codoingame"):
                    paths = variants.get(key) or []
                    sc = movies.get(key) or {}
                    info[key] = {
                        "path": sc.get("path", paths[0] if paths else ""),
                        "stage": sc.get("stage"),
                        "counts": sc.get("counts"),
                        "error": sc.get("error"),
                        "variants": [
                            {"index": i, "path": p, "label": _variant_label(p)} for i, p in enumerate(paths)
                        ],
                    }
                return self._send_json({
                    "movies": info,
                    "watchSig": state.watch_signature(),
                    "hasBuildScript": os.path.isfile(BUILD_UI_PY),
                    "imagesDirs": state.images_dirs,
                    "imageCount": len(state.image_index),
                    "gameDir": GAME_DIR,
                })

            if path == "/api/watch":
                return self._send_json({"watchSig": state.watch_signature()})

            if path == "/api/theme-state":
                return self._send_json(as3_sync.extract_live_theme_state(PATCHES_DIR, CODO_AS3_DIR))

            if path == "/api/symbols":
                movie = qs.get("movie", ["codo"])[0]
                variant = qs.get("variant", ["0"])[0]
                q = qs.get("q", [""])[0].lower()
                try:
                    sc, _ = state.get_scene(movie, variant)
                except KeyError as exc:
                    return self._send_json({"symbols": [], "error": str(exc)}, 404)
                if "symbols" not in sc:
                    return self._send_json({"symbols": [], "error": sc.get("error")})
                chars = sc["characters"]
                out = []
                for name, cid in sorted(sc["symbols"].items()):
                    if q and q not in name.lower():
                        continue
                    ch = chars.get(cid)
                    kids = len(ch.get("children", [])) if ch and ch.get("type") == "sprite" else 0
                    frames = len(ch.get("frames", [])) if ch and ch.get("type") == "sprite" else 0
                    out.append({
                        "name": name,
                        "cid": cid,
                        "type": ch.get("type", "?") if ch else ("root" if cid == 0 else "?"),
                        "children": kids,
                        "frames": frames,
                    })
                return self._send_json({"movie": movie, "variant": variant, "total": len(out),
                                        "symbols": out[:600]})

            if path == "/api/themes":
                return self._send_json({"themes": list_themes()})

            if path == "/api/theme":
                name = qs.get("name", [""])[0]
                theme = read_theme(name)
                if not theme:
                    return self._send_json({"error": f"theme not found: {name}"}, 404)
                return self._send_json(theme)

            if path == "/api/layouts":
                names = []
                try:
                    for fn in sorted(os.listdir(layout_dir())):
                        if fn.endswith(".json"):
                            names.append(fn[:-5])
                except OSError:
                    pass
                return self._send_json({"layouts": names})

            if path.startswith("/api/layouts/"):
                name = urllib.parse.unquote(path[len("/api/layouts/"):])
                lp = _layout_path(name)
                if not lp or not os.path.isfile(lp):
                    return self._send_json({"error": "layout not found"}, 404)
                try:
                    with open(lp, encoding="utf-8") as f:
                        return self._send_json(json.load(f))
                except Exception as exc:
                    return self._send_json({"error": str(exc)}, 500)

            if path == "/api/assets":
                rows = []
                with state.lock:
                    index = dict(state.image_index)
                for stem, p in sorted(index.items()):
                    rows.append({
                        "name": stem,
                        "file": os.path.basename(p),
                        "path": p,
                        "kind": os.path.splitext(p)[1].lower().lstrip("."),
                    })
                return self._send_json({"total": len(rows), "assets": rows})

            if path == "/api/scene":
                movie = qs.get("movie", ["codo"])[0]
                variant = qs.get("variant", ["0"])[0]
                symbol = qs.get("symbol", [""])[0] or None
                cid_s = qs.get("cid", [""])[0]
                cid = int(cid_s) if cid_s.isdigit() else None
                try:
                    depth = max(1, min(24, int(qs.get("depth", ["10"])[0])))
                    budget = max(200, min(50000, int(qs.get("budget", ["8000"])[0])))
                except ValueError:
                    depth, budget = 10, 8000
                try:
                    scene = state.build_scene(movie, variant, symbol=symbol, cid=cid,
                                              max_depth=depth, budget=budget)
                except KeyError as exc:
                    return self._send_json({"error": str(exc)}, 404)
                except ValueError as exc:
                    return self._send_json({"error": str(exc)}, 422)
                return self._send_json(scene)

            if path == "/api/sprite":
                movie = qs.get("movie", ["codo"])[0]
                variant = qs.get("variant", ["0"])[0]
                sym = qs.get("symbol", [""])[0]
                cid_str = qs.get("cid", [""])[0]
                try:
                    sc, _ = state.get_scene(movie, variant)
                except KeyError as exc:
                    return self._send_json({"error": str(exc)}, 404)
                if "symbols" not in sc:
                    return self._send_json({"error": "movie not loaded"}, 404)
                cid = int(cid_str) if cid_str.isdigit() else sc["symbols"].get(sym)
                if cid is None:
                    return self._send_json({"error": f"symbol not found: {sym}"}, 404)
                tree = state.resolve_sprite_tree(movie, cid, variant=variant)
                return self._send_json({"movie": movie, "symbol": sym, "cid": cid, "tree": tree})

            if path == "/api/atlases":
                movie = qs.get("movie", ["codo"])[0]
                variant = qs.get("variant", ["0"])[0]
                try:
                    return self._send_json(state.atlas_report(movie, variant))
                except KeyError as exc:
                    return self._send_json({"error": str(exc)}, 404)

            if path == "/api/bindings":
                movie = qs.get("movie", ["codo"])[0]
                variant = qs.get("variant", ["0"])[0]
                q = qs.get("q", [""])[0]
                try:
                    return self._send_json(state.bindings(movie, variant, q))
                except KeyError as exc:
                    return self._send_json({"error": str(exc)}, 404)

            if path == "/api/image":
                name = qs.get("name", [""])[0]
                png = state.load_image_png(name) if name else None
                if not png:
                    self.send_error(404)
                    return
                self.send_response(200)
                self.send_header("Content-Type", "image/png")
                self.send_header("Content-Length", str(len(png)))
                self.end_headers()
                self.wfile.write(png)
                return

            self.send_error(404)

        def do_POST(self):
            parsed = urllib.parse.urlparse(self.path)
            if parsed.path == "/api/assets/scan":
                length = int(self.headers.get("Content-Length", "0"))
                raw = self.rfile.read(length) if length > 0 else b"{}"
                try:
                    req = json.loads(raw.decode("utf-8"))
                except Exception:
                    req = {}
                dirs = req.get("dirs") or []
                if isinstance(dirs, str):
                    dirs = [d for d in dirs.split(os.pathsep) if d]
                found = state.set_images_dirs(dirs)
                return self._send_json({"ok": True, "imagesDirs": found,
                                        "imageCount": len(state.image_index)})

            if parsed.path == "/api/reload":
                state.reload_movies()
                return self._send_json({"ok": True, "watchSig": state.watch_signature()})

            if parsed.path == "/api/apply-theme":
                length = int(self.headers.get("Content-Length", "0"))
                raw = self.rfile.read(length) if length > 0 else b"{}"
                try:
                    req = json.loads(raw.decode("utf-8"))
                except Exception:
                    req = {}
                res = as3_sync.apply_theme_state_to_as3(PATCHES_DIR, req)
                res["watchSig"] = state.watch_signature()
                res["themeState"] = as3_sync.extract_live_theme_state(PATCHES_DIR, CODO_AS3_DIR)
                return self._send_json(res)

            if parsed.path == "/api/build":
                length = int(self.headers.get("Content-Length", "0"))
                raw = self.rfile.read(length) if length > 0 else b"{}"
                try:
                    req = json.loads(raw.decode("utf-8"))
                except Exception:
                    req = {}
                deploy = bool(req.get("deploy", True))
                if not os.path.isfile(BUILD_UI_PY):
                    return self._send_json({"ok": False, "output": f"build_ui.py not found: {BUILD_UI_PY}"}, 404)
                cmd = [sys.executable, BUILD_UI_PY]
                if deploy:
                    cmd.append("--deploy")
                res = subprocess.run(cmd, capture_output=True, text=True)
                if res.returncode == 0:
                    state.reload_movies()
                return self._send_json({
                    "ok": res.returncode == 0,
                    "rc": res.returncode,
                    "output": (res.stdout or "") + (res.stderr or ""),
                    "watchSig": state.watch_signature(),
                })

            if parsed.path == "/api/layouts":
                length = int(self.headers.get("Content-Length", "0"))
                raw = self.rfile.read(length) if length > 0 else b"{}"
                try:
                    req = json.loads(raw.decode("utf-8"))
                except Exception:
                    return self._send_json({"ok": False, "error": "bad json"}, 400)
                name = req.get("name") or (req.get("layout") or {}).get("name")
                lp = _layout_path(name)
                if not lp:
                    return self._send_json({"ok": False, "error": "invalid layout name"}, 400)
                layout = req.get("layout")
                if not isinstance(layout, dict):
                    return self._send_json({"ok": False, "error": "layout object required"}, 400)
                layout = dict(layout)
                layout["name"] = name
                tmp = lp + ".tmp"
                try:
                    with open(tmp, "w", encoding="utf-8") as f:
                        json.dump(layout, f, indent=2)
                    os.replace(tmp, lp)
                except OSError as exc:
                    return self._send_json({"ok": False, "error": str(exc)}, 500)
                return self._send_json({"ok": True, "name": name, "path": lp})

            if parsed.path == "/api/bake":
                length = int(self.headers.get("Content-Length", "0"))
                raw = self.rfile.read(length) if length > 0 else b"{}"
                try:
                    req = json.loads(raw.decode("utf-8"))
                except Exception:
                    req = {}
                movie = req.get("movie", "codoingame")
                variant = req.get("variant", 0)
                symbol = req.get("symbol")
                overrides = req.get("overrides") or {}
                if not symbol:
                    return self._send_json({"ok": False, "error": "missing symbol"}, 400)
                try:
                    scene, src = state.get_scene(movie, variant)
                except KeyError as exc:
                    return self._send_json({"ok": False, "error": str(exc)}, 404)
                out = req.get("out")
                if out:
                    out = os.path.abspath(out)
                    work_root = os.path.join(REPO_ROOT, "work")
                    if not (out.startswith(os.path.abspath(PRIVATE_UI319) + os.sep)
                            or out.startswith(os.path.abspath(work_root) + os.sep)):
                        return self._send_json(
                            {"ok": False, "error": "out must be under private/ui319 or <repo>/work"}, 403)
                else:
                    out = os.path.join(REPO_ROOT, "work", "gfx_out", os.path.basename(src))
                dry_run = bool(req.get("dryRun"))
                try:
                    report = gfx_patch.patch_gfx(src, out, symbol, overrides,
                                                 movie_data=scene, force=True,
                                                 atlas=req.get("atlas"),
                                                 write=not dry_run)
                except Exception as exc:
                    return self._send_json({"ok": False, "error": str(exc)}, 422)
                rel = os.path.join("scaleform", "default", os.path.basename(src))
                report.update({
                    "ok": True,
                    "dryRun": dry_run,
                    "movie": movie,
                    "variant": variant,
                    "deployPaths": [
                        os.path.join("mods", "<client_mod>", "ui", rel),
                        os.path.join("<dll dir>", "ui_319", rel),
                    ],
                })
                return self._send_json(report)

            if parsed.path.startswith("/api/session/"):
                req = self._read_json()
                op = parsed.path[len("/api/session/"):]
                if op == "start":
                    name = req.get("name")
                    with state.lock:
                        defn = state.sessions.get(name)
                    if not defn:
                        return self._send_json(
                            {"ok": False, "error": f"session not found: {name}",
                             "known": sorted(state.sessions)}, 404)
                    inst = SessionInstance(defn)
                    overrides = req.get("state")
                    if isinstance(overrides, dict):
                        for k, v in overrides.items():
                            inst.state[k] = copy.deepcopy(v)
                    with state.lock:
                        state.session_seq += 1
                        sid = f"s{state.session_seq}"
                        state.session_instances[sid] = inst
                        while len(state.session_instances) > 64:
                            state.session_instances.pop(next(iter(state.session_instances)))
                    return self._send_json({"ok": True, "id": sid, "snapshot": inst.snapshot()})

                sid = req.get("id")
                with state.lock:
                    inst = state.session_instances.get(sid)
                if inst is None:
                    return self._send_json({"ok": False, "error": f"session instance not found: {sid}"}, 404)
                if op == "step":
                    try:
                        with state.lock:
                            snap = inst.step(req.get("hotspot"))
                    except KeyError as exc:
                        return self._send_json({"ok": False, "error": str(exc)}, 404)
                    except ValueError as exc:
                        return self._send_json({"ok": False, "error": str(exc)}, 409)
                    return self._send_json({"ok": True, "id": sid, "snapshot": snap})
                if op == "state":
                    key = req.get("key")
                    if not isinstance(key, str) or not key:
                        return self._send_json({"ok": False, "error": "state key required"}, 400)
                    with state.lock:
                        _state_set(inst.state, key, copy.deepcopy(req.get("value")))
                        snap = inst.snapshot()
                    return self._send_json({"ok": True, "id": sid, "snapshot": snap})
                if op == "back":
                    with state.lock:
                        if len(inst.stack) > 1:
                            inst.stack.pop()
                        else:
                            inst.done = True
                        snap = inst.snapshot()
                    return self._send_json({"ok": True, "id": sid, "snapshot": snap})
                if op == "reset":
                    fresh = SessionInstance(inst.defn)
                    overrides = req.get("state")
                    if isinstance(overrides, dict):
                        for k, v in overrides.items():
                            fresh.state[k] = copy.deepcopy(v)
                    with state.lock:
                        state.session_instances[sid] = fresh
                    return self._send_json({"ok": True, "id": sid, "snapshot": fresh.snapshot()})
                if op == "end":
                    with state.lock:
                        state.session_instances.pop(sid, None)
                    return self._send_json({"ok": True, "id": sid})
                return self._send_json({"ok": False, "error": f"unknown session op: {op}"}, 404)

            self.send_error(404)

        def do_DELETE(self):
            parsed = urllib.parse.urlparse(self.path)
            if parsed.path.startswith("/api/layouts/"):
                name = urllib.parse.unquote(parsed.path[len("/api/layouts/"):])
                lp = _layout_path(name)
                if not lp or not os.path.isfile(lp):
                    return self._send_json({"ok": False, "error": "layout not found"}, 404)
                try:
                    os.remove(lp)
                except OSError as exc:
                    return self._send_json({"ok": False, "error": str(exc)}, 500)
                return self._send_json({"ok": True, "name": name})
            self.send_error(404)

    return Handler


def main():
    ap = argparse.ArgumentParser(description="Scaleform UI Prototype & Live-Reload Renderer")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=8765)
    ap.add_argument("--gfx", default=None, help="Explicit path to codo.gfx (first variant)")
    ap.add_argument("--images-dir", action="append", default=[],
                    help="Directory containing .iwi/.png/.tga UI atlases")
    args = ap.parse_args()

    state = PreviewState(gfx_override=args.gfx, images_dirs=args.images_dir)
    srv = http.server.ThreadingHTTPServer((args.host, args.port), make_handler(state))
    print(f"Scaleform UI Previewer listening on http://{args.host}:{args.port}")
    for k, sc in state.movies.items():
        c = sc.get("counts") or {}
        print(f"  [{k}] {sc.get('path')} -> {c.get('symbols', 0)} symbols, "
              f"{c.get('subImages', 0)} sub-images, {c.get('shapesWithGeometry', 0)} vector shapes")
    for k, paths in state.variants.items():
        for i, p in enumerate(paths):
            print(f"    variant {k}#{i}: {_variant_label(p)} -> {p}")
    print(f"  atlases indexed: {len(state.image_index)} from {state.images_dirs or 'no --images-dir'}")
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        srv.server_close()


if __name__ == "__main__":
    main()
