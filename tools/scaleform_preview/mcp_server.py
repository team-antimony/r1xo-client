"""MCP stdio server for the Scaleform previewer.

Exposes the previewer's HTTP API as agent tools: inspect symbols/scenes, apply
layout overrides, measure the resulting world rects, bake a .gfx, and capture a
headless screenshot for visual verification.

    python tools/scaleform_preview/mcp_server.py --base-url http://127.0.0.1:8765

The transport is newline-delimited JSON-RPC 2.0 on stdio. Logs go to stderr.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.parse
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

from gfx_patch import apply_override  # noqa: E402  (same math the baker applies)

PROTOCOL_VERSION = "2024-11-05"
SERVER_NAME = "scaleform-preview"
SERVER_VERSION = "0.1.0"

BROWSER_CANDIDATES = [
    os.environ.get("R1_CHROME", ""),
    r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe",
    r"C:\Program Files\Microsoft\Edge\Application\msedge.exe",
    r"C:\Program Files\Google\Chrome\Application\chrome.exe",
    r"C:\Program Files (x86)\Google\Chrome\Application\chrome.exe",
    os.path.join(os.environ.get("LOCALAPPDATA", ""), r"Google\Chrome\Application\chrome.exe"),
]


class PreviewError(Exception):
    """A tool-level failure with a message safe to return to the model."""


class PreviewClient:
    def __init__(self, base_url: str, timeout: float = 30.0):
        self.base_url = base_url.rstrip("/")
        self.timeout = timeout

    def request(self, method: str, path: str, body=None):
        data = None
        headers = {"Accept": "application/json"}
        if body is not None:
            data = json.dumps(body).encode("utf-8")
            headers["Content-Type"] = "application/json"
        req = urllib.request.Request(self.base_url + path, data=data, method=method, headers=headers)
        try:
            with urllib.request.urlopen(req, timeout=self.timeout) as resp:
                raw = resp.read()
                return json.loads(raw) if raw else {}
        except urllib.error.HTTPError as exc:
            try:
                detail = json.loads(exc.read() or b"{}")
            except Exception:
                detail = {}
            raise PreviewError(detail.get("error") or f"HTTP {exc.code} for {path}") from None
        except urllib.error.URLError as exc:
            raise PreviewError(f"previewer unreachable at {self.base_url}: {exc.reason}") from None

    def get(self, path: str, params=None):
        if params:
            query = urllib.parse.urlencode({k: v for k, v in params.items() if v is not None})
            if query:
                path += ("&" if "?" in path else "?") + query
        return self.request("GET", path)

    def post(self, path: str, body=None):
        return self.request("POST", path, body or {})

    def delete(self, path: str):
        return self.request("DELETE", path)


def _mat_mul(a, b):
    return [
        a[0] * b[0] + a[2] * b[1],
        a[1] * b[0] + a[3] * b[1],
        a[0] * b[2] + a[2] * b[3],
        a[1] * b[2] + a[3] * b[3],
        a[0] * b[4] + a[2] * b[5] + a[4],
        a[1] * b[4] + a[3] * b[5] + a[5],
    ]


def _transform_bounds(m, bounds):
    if not bounds:
        return None
    xs, ys = [], []
    for x, y in ((bounds[0], bounds[1]), (bounds[2], bounds[1]),
                 (bounds[2], bounds[3]), (bounds[0], bounds[3])):
        xs.append(m[0] * x + m[2] * y + m[4])
        ys.append(m[1] * x + m[3] * y + m[5])
    return [min(xs), min(ys), max(xs), max(ys)]


def _node_bounds(node):
    if not node:
        return None
    kind = node.get("type")
    if kind in ("shape", "text", "morph"):
        return node.get("bounds")
    if kind == "sprite":
        return node.get("localBounds")
    return None


def _round(values, digits=2):
    return [round(v, digits) for v in values]


def measure_scene(scene, overrides=None, frame=0, paths=None, include_matrices=True):
    """World rects for every placement, with the same overrides the baker uses.

    Coordinates are symbol-local (stage units), including the root placement.
    `frame` selects the same frame index for every sprite timeline. `paths`
    filters output (exact path or a trailing `*` prefix); traversal continues
    through filtered nodes so descendants still resolve.
    """
    overrides = overrides or {}
    nodes = scene.get("nodes") or {}
    rects = {}
    frame = max(1, int(frame or 0)) - 1
    patterns = [str(p) for p in (paths or [])]

    def keep(path):
        if not patterns:
            return True
        for pattern in patterns:
            if pattern.endswith("*"):
                if path.startswith(pattern[:-1]):
                    return True
            elif path == pattern:
                return True
        return False

    def record(path, node, placement, matrix):
        if not keep(path):
            return
        rect = _transform_bounds(matrix, _node_bounds(node))
        if not rect:
            return
        row = {
            "id": node.get("id"),
            "type": node.get("type"),
            "name": placement.get("n") or "",
            "rect": _round(rect),
        }
        if include_matrices:
            row["matrix"] = _round(matrix, 4)
        rects[path] = row

    def walk(frame_obj, prefix, parent_m, stack):
        frames = frame_obj.get("frames") or [[]]
        index = min(frame, len(frames) - 1) if frames else 0
        for placement in frames[index] if frames else []:
            cid = placement.get("c")
            node = nodes.get(str(cid))
            if cid is None or not node:
                continue
            path = f"{prefix}.{placement['d']}" if prefix else str(placement["d"])
            override = overrides.get(path) or {}
            if override.get("hidden"):
                continue
            matrix = _mat_mul(parent_m, placement.get("m") or [1, 0, 0, 1, 0, 0])
            matrix = apply_override(matrix, override)
            record(path, node, placement, matrix)
            duplicate = override.get("duplicate")
            if duplicate:
                dup_m = apply_override(matrix, duplicate)
                record(path + ".dup", node,
                       {"n": (placement.get("n") or "") + ".dup"}, dup_m)
                if node.get("type") == "sprite" and cid not in stack:
                    walk(node, path + ".dup", dup_m, stack | {cid})
            if node.get("type") == "sprite" and cid not in stack:
                walk(node, path, matrix, stack | {cid})

    walk(scene.get("root") or {}, "", [1, 0, 0, 1, 0, 0], set())
    boxes = [row["rect"] for row in rects.values()]
    content = None
    if boxes:
        content = [
            round(min(b[0] for b in boxes), 2),
            round(min(b[1] for b in boxes), 2),
            round(max(b[2] for b in boxes), 2),
            round(max(b[3] for b in boxes), 2),
        ]
    return {
        "movie": scene.get("movie"),
        "variant": scene.get("variant"),
        "symbol": scene.get("symbol"),
        "frame": frame + 1,
        "count": len(rects),
        "total": len(scene.get("nodes") or {}),
        "rects": rects,
        "contentBounds": content,
        "note": "symbol-local units; sprite children use frame 1 unless frame is raised",
    }


def find_browser():
    for candidate in BROWSER_CANDIDATES:
        if candidate and os.path.isfile(candidate):
            return candidate
    return None


def _tool(name, description, properties=None, required=None):
    return {
        "name": name,
        "description": description,
        "inputSchema": {
            "type": "object",
            "properties": properties or {},
            "required": required or [],
            "additionalProperties": False,
        },
    }


_MOVIE = {"type": "string", "description": "Movie key: codo or codoingame"}
_SYMBOL = {"type": "string", "description": "Exported Scaleform symbol name"}
_VARIANT = {"type": "integer", "description": "Variant index (0 = retail)"}
_OVERRIDES = {
    "type": "object",
    "description": "Editor overrides keyed by display-list path (e.g. '0.16'): {dx, dy, scale, alpha, hidden, duplicate, text}",
    "additionalProperties": {"type": "object"},
}


class Server:
    def __init__(self, base_url: str, timeout: float = 30.0, client=None):
        self.client = client or PreviewClient(base_url, timeout)
        self.tools = self._build_tools()

    # -- tools ---------------------------------------------------------------
    def _build_tools(self):
        return [
            _tool("preview_info", "Loaded movies, variants, atlas count and watch signature.", {}, []),
            _tool("list_symbols", "Exported symbols for a movie, with optional substring filter.",
                  {"movie": _MOVIE, "variant": _VARIANT,
                   "q": {"type": "string", "description": "Case-insensitive substring filter"}},
                  ["movie"]),
            _tool("get_scene", "Scene summary for a symbol; optionally include every node.",
                  {"movie": _MOVIE, "symbol": _SYMBOL, "variant": _VARIANT,
                   "depth": {"type": "integer", "description": "Max character depth (default 10)"},
                   "include_nodes": {"type": "boolean", "description": "Include the full node table"}},
                  ["movie", "symbol"]),
            _tool("measure",
                  "World rects for every placement after applying overrides, for position assertions.",
                  {"movie": _MOVIE, "symbol": _SYMBOL, "variant": _VARIANT,
                   "depth": {"type": "integer"},
                   "frame": {"type": "integer", "description": "1-based frame index (default 1)"},
                   "paths": {"type": "array", "items": {"type": "string"},
                             "description": "Only these display-list paths; '0.284.*' matches the subtree"},
                   "include_matrices": {"type": "boolean", "description": "Include matrices (default true)"},
                   "overrides": _OVERRIDES},
                  ["movie", "symbol"]),
            _tool("list_layouts", "Saved layout project names.", {}, []),
            _tool("get_layout", "Read one saved layout project.",
                  {"name": {"type": "string"}}, ["name"]),
            _tool("save_layout", "Save a layout project (movie, symbol, overrides, atlas, camera).",
                  {"name": {"type": "string"}, "movie": _MOVIE, "variant": _VARIANT,
                   "symbol": _SYMBOL, "overrides": _OVERRIDES,
                   "atlas": {"type": "object"}, "camera": {"type": "object"}},
                  ["name", "movie", "symbol"]),
            _tool("delete_layout", "Delete a saved layout project.",
                  {"name": {"type": "string"}}, ["name"]),
            _tool("bake", "Bake overrides into a modified .gfx (dry run by default).",
                  {"movie": _MOVIE, "symbol": _SYMBOL, "variant": _VARIANT,
                   "overrides": _OVERRIDES, "atlas": {"type": "object"},
                   "out": {"type": "string", "description": "Output path under private/ui319 or <repo>/work"},
                   "dry_run": {"type": "boolean"}},
                  ["movie", "symbol"]),
            _tool("screenshot",
                  "Capture the workbench headlessly (Edge/Chrome) for a saved layout, a base symbol, or a mock theme screen.",
                  {"layout": {"type": "string", "description": "Saved layout name (preferred for scenes)"},
                   "movie": _MOVIE, "symbol": _SYMBOL, "variant": _VARIANT,
                   "screen": {"type": "string", "description": "Mock screen: home, servers, custom, armory, options, tooltip"},
                   "theme": {"type": "object",
                             "description": "Inline cfg overrides for mock screens (bladeX/Y/W, rowH, rowGap, palette, fonts)"},
                   "theme_name": {"type": "string",
                                  "description": "Theme preset name under themes/, e.g. mw2019"},
                   "path": {"type": "string", "description": "Output PNG path (default work/preview-<ts>.png)"},
                   "width": {"type": "integer"}, "height": {"type": "integer"},
                   "wait_ms": {"type": "integer", "description": "Headless virtual time budget"},
                   "browser": {"type": "string", "description": "Explicit browser executable"}},
                  []),
            _tool("theme_state", "Read the live patched-AS3 palette/layout/typography state.", {}, []),
            _tool("list_themes", "Saved theme presets under tools/scaleform_preview/themes.", {}, []),
            _tool("get_theme", "Read one theme preset.",
                  {"name": {"type": "string"}}, ["name"]),
            _tool("apply_theme", "Write palette/layout/typography state back to the patched AS3 sources.",
                  {"state": {"type": "object", "description": "accent/panel/header/... keys as /api/apply-theme accepts"}},
                  ["state"]),
            _tool("build", "Run the private build_ui.py toolchain, optionally deploying.",
                  {"deploy": {"type": "boolean"}}, []),
            _tool("list_sessions", "Menu simulation graphs available in the workbench.", {}, []),
            _tool("start_session", "Start a simulation instance.",
                  {"name": {"type": "string"}, "state": {"type": "object"}}, ["name"]),
            _tool("step_session", "Click a simulation hotspot/widget by id.",
                  {"id": {"type": "string"}, "hotspot": {"type": "string"}}, ["id", "hotspot"]),
            _tool("session_back", "Pop the simulation node stack.",
                  {"id": {"type": "string"}}, ["id"]),
            _tool("session_reset", "Reset a simulation instance.",
                  {"id": {"type": "string"}, "state": {"type": "object"}}, ["id"]),
            _tool("session_state", "Set one simulation state key.",
                  {"id": {"type": "string"}, "key": {"type": "string"}, "value": {}}, ["id", "key", "value"]),
            _tool("end_session", "Release a simulation instance.", {"id": {"type": "string"}}, ["id"]),
        ]

    # -- tool implementations ------------------------------------------------
    def call_tool(self, name: str, args: dict):
        tools = {tool["name"] for tool in self.tools}
        if name not in tools:
            raise PreviewError(f"unknown tool: {name}")
        handler = getattr(self, "_tool_" + name, None)
        if handler is None:
            raise PreviewError(f"tool not implemented: {name}")
        return handler(args or {})

    def _scene(self, args):
        params = {
            "movie": args.get("movie") or "codo",
            "variant": args.get("variant", 0),
            "symbol": args.get("symbol"),
            "depth": args.get("depth", 10),
        }
        return self.client.get("/api/scene", params)

    def _tool_preview_info(self, args):
        return self.client.get("/api/info")

    def _tool_list_symbols(self, args):
        return self.client.get("/api/symbols", {
            "movie": args.get("movie") or "codo",
            "variant": args.get("variant", 0),
            "q": args.get("q", ""),
        })

    def _tool_get_scene(self, args):
        scene = self._scene(args)
        if not args.get("include_nodes"):
            scene.pop("nodes", None)
            scene.pop("fonts", None)
            scene.pop("images", None)
            scene.pop("subImages", None)
        return scene

    def _tool_measure(self, args):
        scene = self._scene(args)
        if "error" in scene:
            raise PreviewError(scene["error"])
        return measure_scene(
            scene, args.get("overrides") or {}, args.get("frame", 1),
            paths=args.get("paths"), include_matrices=args.get("include_matrices", True),
        )

    def _tool_list_layouts(self, args):
        return self.client.get("/api/layouts")

    def _tool_get_layout(self, args):
        return self.client.get("/api/layouts/" + urllib.parse.quote(args["name"]))

    def _tool_save_layout(self, args):
        layout = {
            "name": args["name"],
            "movie": args.get("movie") or "codo",
            "variant": args.get("variant", 0),
            "symbol": args["symbol"],
            "overrides": args.get("overrides") or {},
            "atlas": args.get("atlas") or {"external": {}, "subImages": {}},
            "camera": args.get("camera") or {"zoom": 1, "panX": 0, "panY": 0},
        }
        return self.client.post("/api/layouts", {"name": args["name"], "layout": layout})

    def _tool_delete_layout(self, args):
        return self.client.delete("/api/layouts/" + urllib.parse.quote(args["name"]))

    def _tool_bake(self, args):
        return self.client.post("/api/bake", {
            "movie": args.get("movie") or "codo",
            "variant": args.get("variant", 0),
            "symbol": args["symbol"],
            "overrides": args.get("overrides") or {},
            "atlas": args.get("atlas") or {},
            "out": args.get("out"),
            "dryRun": bool(args.get("dry_run", True)),
        })

    def _tool_screenshot(self, args):
        layout = args.get("layout")
        movie = args.get("movie")
        symbol = args.get("symbol")
        screen = args.get("screen")
        if not layout and not symbol and not screen:
            raise PreviewError("screenshot needs a layout name, a symbol, or a mock screen")
        query = {}
        if layout:
            query["layout"] = layout
        elif screen and screen != "scene":
            query["screen"] = screen
        else:
            query["movie"] = movie or "codo"
            query["symbol"] = symbol
            if args.get("variant") is not None:
                query["variant"] = args["variant"]
        if args.get("theme_name"):
            query["theme"] = args["theme_name"]
        elif args.get("theme"):
            query["theme"] = json.dumps(args["theme"], separators=(",", ":"))
        width = int(args.get("width") or 1600)
        height = int(args.get("height") or 1000)
        wait_ms = int(args.get("wait_ms") or 8000)
        out = os.path.abspath(args.get("path") or os.path.join(
            os.getcwd(), "work", f"preview-{int(time.time())}.png"))
        os.makedirs(os.path.dirname(out), exist_ok=True)
        browser = args.get("browser") or find_browser()
        if not browser:
            raise PreviewError("no Chrome/Edge found; pass browser= or set R1_CHROME")
        url = self.client.base_url + "/?" + urllib.parse.urlencode(query)
        profile = tempfile.mkdtemp(prefix="sfprev-")
        cmd = [
            browser,
            "--headless=new",
            "--disable-gpu",
            "--hide-scrollbars",
            "--no-first-run",
            "--no-default-browser-check",
            f"--user-data-dir={profile}",
            f"--window-size={width},{height}",
            f"--virtual-time-budget={wait_ms}",
            f"--screenshot={out}",
            url,
        ]
        if os.environ.get("R1_CHROME_NO_SANDBOX"):
            cmd.insert(1, "--no-sandbox")
        try:
            proc = subprocess.run(cmd, capture_output=True, text=True, timeout=max(30, wait_ms // 1000 + 30))
        finally:
            shutil.rmtree(profile, ignore_errors=True)
        if not os.path.isfile(out) or os.path.getsize(out) == 0:
            tail = (proc.stderr or proc.stdout or "")[-800:]
            raise PreviewError(f"browser produced no screenshot: {tail}")
        with open(out, "rb") as f:
            digest = hashlib.sha256(f.read()).hexdigest()
        return {
            "path": out,
            "bytes": os.path.getsize(out),
            "sha256": digest,
            "browser": os.path.basename(browser),
            "url": url,
        }

    def _tool_theme_state(self, args):
        return self.client.get("/api/theme-state")

    def _tool_list_themes(self, args):
        return self.client.get("/api/themes")

    def _tool_get_theme(self, args):
        return self.client.get("/api/theme", {"name": args["name"]})

    def _tool_apply_theme(self, args):
        return self.client.post("/api/apply-theme", args.get("state") or {})

    def _tool_build(self, args):
        return self.client.post("/api/build", {"deploy": bool(args.get("deploy", True))})

    def _tool_list_sessions(self, args):
        return self.client.get("/api/sessions")

    def _tool_start_session(self, args):
        return self.client.post("/api/session/start", {
            "name": args["name"], "state": args.get("state") or {},
        })

    def _tool_step_session(self, args):
        return self.client.post("/api/session/step", {
            "id": args["id"], "hotspot": args["hotspot"],
        })

    def _tool_session_back(self, args):
        return self.client.post("/api/session/back", {"id": args["id"]})

    def _tool_session_reset(self, args):
        return self.client.post("/api/session/reset", {
            "id": args["id"], "state": args.get("state") or {},
        })

    def _tool_session_state(self, args):
        return self.client.post("/api/session/state", {
            "id": args["id"], "key": args["key"], "value": args.get("value"),
        })

    def _tool_end_session(self, args):
        return self.client.post("/api/session/end", {"id": args["id"]})

    # -- JSON-RPC ------------------------------------------------------------
    def handle(self, message):
        if not isinstance(message, dict):
            return _error(None, -32700, "parse error")
        method = message.get("method")
        msg_id = message.get("id")
        params = message.get("params") or {}
        if method is None:
            return None
        if not method.startswith("notifications/"):
            if method == "initialize":
                return _result(msg_id, {
                    "protocolVersion": params.get("protocolVersion") or PROTOCOL_VERSION,
                    "capabilities": {"tools": {"listChanged": False}},
                    "serverInfo": {"name": SERVER_NAME, "version": SERVER_VERSION},
                    "instructions": "Scaleform previewer: measure layouts, bake .gfx, screenshot, drive menu sessions.",
                })
            if method == "ping":
                return _result(msg_id, {})
            if method == "tools/list":
                return _result(msg_id, {"tools": self.tools})
            if method == "resources/list":
                return _result(msg_id, {"resources": []})
            if method == "prompts/list":
                return _result(msg_id, {"prompts": []})
            if method == "tools/call":
                name = params.get("name")
                try:
                    result = self.call_tool(name, params.get("arguments") or {})
                except PreviewError as exc:
                    return _result(msg_id, _tool_error(str(exc)))
                except Exception as exc:  # keep the server alive on tool bugs
                    return _result(msg_id, _tool_error(f"{type(exc).__name__}: {exc}"))
                return _result(msg_id, {
                    "content": [{"type": "text", "text": json.dumps(result, indent=2)}],
                    "structuredContent": result,
                })
            return _error(msg_id, -32601, f"method not found: {method}")
        return None


def _result(msg_id, result):
    return {"jsonrpc": "2.0", "id": msg_id, "result": result}


def _error(msg_id, code, message):
    return {"jsonrpc": "2.0", "id": msg_id, "error": {"code": code, "message": message}}


def _tool_error(text):
    return {"content": [{"type": "text", "text": text}], "isError": True}


def main():
    ap = argparse.ArgumentParser(description="MCP server for the Scaleform previewer")
    ap.add_argument("--base-url", default="http://127.0.0.1:8765")
    ap.add_argument("--timeout", type=float, default=30.0)
    args = ap.parse_args()
    server = Server(args.base_url, args.timeout)
    for line in sys.stdin:
        line = line.strip()
        if not line:
            continue
        try:
            message = json.loads(line)
        except ValueError:
            sys.stdout.write(json.dumps(_error(None, -32700, "parse error")) + "\n")
            sys.stdout.flush()
            continue
        response = server.handle(message)
        if response is not None:
            sys.stdout.write(json.dumps(response, separators=(",", ":")) + "\n")
            sys.stdout.flush()


if __name__ == "__main__":
    main()
