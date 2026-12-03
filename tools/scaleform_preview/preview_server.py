"""Local Scaleform UI Prototype & Live-Reload Renderer Server for CoD Online 3.19.

Zero third-party dependencies (Python stdlib only). Serves an interactive
1920x1080 HTML5 Canvas workbench that:
  - Parses real codo.gfx / codoingame.gfx binary tags (DefineSprite,
    PlaceObject2/3, DefineEditText, DefineShape, DefineSubImage, SymbolClass)
  - Optionally decodes loose .iwi / .png UI atlases from --images-dir
  - Simulates interactive menus & themes (ui_theme=0..6) with live sliders
  - Watches AS3 patch scripts and runs build_ui.py [--deploy] on demand
"""
import argparse
import hashlib
import http.server
import json
import os
import subprocess
import sys
import threading
import urllib.parse

HERE = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
STATIC_DIR = os.path.join(HERE, "static")

if HERE not in sys.path:
    sys.path.insert(0, HERE)

import as3_sync
import gfx_parser
import iwi_decoder


DEFAULT_MOVIES = {
    "codo": [
        r"D:\CODOL_v3.19.26.22\ui_319\scaleform\default\codo.gfx",
        os.path.join(REPO_ROOT, "private", "ui319", "out", "scaleform", "default", "codo.gfx"),
        os.path.join(REPO_ROOT, "build", "atlas319_data", "rawfiles", "scaleform", "default", "codo.gfx"),
    ],
    "codoingame": [
        r"D:\CODOL_v3.19.26.22\ui_319\scaleform\default\codoingame.gfx",
        os.path.join(REPO_ROOT, "private", "ui319", "out", "scaleform", "default", "codoingame.gfx"),
        os.path.join(REPO_ROOT, "build", "atlas319_data", "rawfiles", "scaleform", "default", "codoingame.gfx"),
    ],
}

PATCHES_DIR = os.path.join(REPO_ROOT, "private", "ui319", "patches")
CODO_AS3_DIR = os.path.join(REPO_ROOT, "private", "ui319", "codo_as3")
BUILD_UI_PY = os.path.join(REPO_ROOT, "private", "ui319", "build_ui.py")


class PreviewState:
    def __init__(self, gfx_override=None, images_dirs=None):
        self.lock = threading.RLock()
        self.movies = {}
        self.movie_paths = {}
        self.images_dirs = [d for d in (images_dirs or []) if d and os.path.isdir(d)]
        self.png_cache = {}
        self.gfx_override = gfx_override
        self.reload_movies()

    def _pick_path(self, key):
        if key == "codo" and self.gfx_override and os.path.isfile(self.gfx_override):
            return self.gfx_override
        for p in DEFAULT_MOVIES.get(key, []):
            if os.path.isfile(p):
                return p
        return None

    def reload_movies(self):
        with self.lock:
            for key in ("codo", "codoingame"):
                p = self._pick_path(key)
                if p:
                    self.movie_paths[key] = p
                    try:
                        self.movies[key] = gfx_parser.parse_gfx_file(p)
                    except Exception as exc:
                        self.movies[key] = {"error": str(exc), "path": p}

    def watch_signature(self):
        h = hashlib.sha1()
        for key, p in sorted(self.movie_paths.items()):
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

    def resolve_sprite_tree(self, movie_key, cid, max_depth=6):
        with self.lock:
            scene = self.movies.get(movie_key)
            if not scene or "characters" not in scene:
                return None
            chars = scene["characters"]
            sub_images = scene["subImages"]
            ext_images = scene["externalImages"]

            def walk(char_id, depth):
                ch = chars.get(char_id)
                if ch is None:
                    if char_id in sub_images:
                        si = sub_images[char_id]
                        ei = ext_images.get(si["imageId"])
                        return {
                            "id": char_id,
                            "type": "subimage",
                            "rect": si["rect"],
                            "fileName": ei["fileName"] if ei else "",
                        }
                    return {"id": char_id, "type": "unknown"}
                t = ch.get("type")
                if t == "shape":
                    return {"id": char_id, "type": "shape", "bounds": ch["bounds"]}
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

    def load_image_png(self, file_name):
        base = os.path.basename(file_name)
        stem = os.path.splitext(base)[0]
        if base in self.png_cache:
            return self.png_cache[base]
        for d in self.images_dirs:
            for cand in (
                os.path.join(d, stem + ".png"),
                os.path.join(d, base),
                os.path.join(d, stem + ".iwi"),
            ):
                if os.path.isfile(cand):
                    with open(cand, "rb") as f:
                        raw = f.read()
                    if cand.lower().endswith(".png"):
                        self.png_cache[base] = raw
                        return raw
                    if cand.lower().endswith(".iwi"):
                        try:
                            png = iwi_decoder.decode_iwi_to_png(raw)
                            self.png_cache[base] = png
                            return png
                        except ValueError:
                            return None
        return None


def make_handler(state):
    class Handler(http.server.BaseHTTPRequestHandler):
        def log_message(self, fmt, *args):
            pass

        def _send_json(self, obj, code=200):
            body = json.dumps(obj).encode("utf-8")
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

            if path == "/api/info":
                info = {}
                with state.lock:
                    for k, sc in state.movies.items():
                        info[k] = {
                            "path": sc.get("path", ""),
                            "stage": sc.get("stage"),
                            "counts": sc.get("counts"),
                            "error": sc.get("error"),
                        }
                return self._send_json({
                    "movies": info,
                    "watchSig": state.watch_signature(),
                    "hasBuildScript": os.path.isfile(BUILD_UI_PY),
                    "imagesDirs": state.images_dirs,
                })

            if path == "/api/watch":
                return self._send_json({"watchSig": state.watch_signature()})

            if path == "/api/theme-state":
                return self._send_json(as3_sync.extract_live_theme_state(PATCHES_DIR, CODO_AS3_DIR))

            if path == "/api/symbols":
                movie = qs.get("movie", ["codo"])[0]
                q = qs.get("q", [""])[0].lower()
                with state.lock:
                    sc = state.movies.get(movie)
                    if not sc or "symbols" not in sc:
                        return self._send_json({"symbols": []})
                    chars = sc["characters"]
                    out = []
                    for name, cid in sorted(sc["symbols"].items()):
                        if q and q not in name.lower():
                            continue
                        ch = chars.get(cid)
                        kids = len(ch.get("children", [])) if ch and ch.get("type") == "sprite" else 0
                        out.append({"name": name, "cid": cid, "type": ch.get("type", "?") if ch else "?", "children": kids})
                return self._send_json({"movie": movie, "total": len(out), "symbols": out[:400]})

            if path == "/api/sprite":
                movie = qs.get("movie", ["codo"])[0]
                sym = qs.get("symbol", [""])[0]
                cid_str = qs.get("cid", [""])[0]
                with state.lock:
                    sc = state.movies.get(movie)
                    if not sc or "symbols" not in sc:
                        return self._send_json({"error": "movie not loaded"}, 404)
                    cid = int(cid_str) if cid_str.isdigit() else sc["symbols"].get(sym)
                if cid is None:
                    return self._send_json({"error": f"symbol not found: {sym}"}, 404)
                tree = state.resolve_sprite_tree(movie, cid)
                return self._send_json({"movie": movie, "symbol": sym, "cid": cid, "tree": tree})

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

            self.send_error(404)

    return Handler


def main():
    ap = argparse.ArgumentParser(description="Scaleform UI Prototype & Live-Reload Renderer")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=8765)
    ap.add_argument("--gfx", default=None, help="Explicit path to codo.gfx")
    ap.add_argument("--images-dir", action="append", default=[], help="Directory containing .iwi/.png UI atlases")
    args = ap.parse_args()

    state = PreviewState(gfx_override=args.gfx, images_dirs=args.images_dir)
    srv = http.server.ThreadingHTTPServer((args.host, args.port), make_handler(state))
    print(f"Scaleform UI Previewer listening on http://{args.host}:{args.port}")
    for k, sc in state.movies.items():
        c = sc.get("counts") or {}
        print(f"  [{k}] {sc.get('path')} -> {c.get('symbols', 0)} symbols, {c.get('subImages', 0)} sub-images")
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        srv.server_close()


if __name__ == "__main__":
    main()
