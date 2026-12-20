"""Automated unit and HTTP API tests for the CoDOL Scaleform UI Preview Workbench."""

from __future__ import annotations

import json
import os
import struct
import sys
import tempfile
import threading
import unittest
import urllib.error
import urllib.parse
import urllib.request
from http.server import ThreadingHTTPServer
from pathlib import Path

TOOL_DIR = Path(__file__).resolve().parent
if str(TOOL_DIR) not in sys.path:
    sys.path.insert(0, str(TOOL_DIR))

import gfx_parser
import gfx_patch
import iwi_decoder
import mcp_server
import preview_server
import tga_decoder
import theme_verify


def _make_iwi_argb8888(version: int, width: int, height: int) -> bytes:
    """Build a minimal valid IWi v8 or v27 ARGB8888 buffer (all mipmaps down to 1x1)."""
    if version == 8:
        header_size = 32
        header = struct.pack(
            "<3sBBBHHHBx4I",
            b"IWi",
            8,
            0x01,  # ARGB8888
            0,
            width,
            height,
            1,
            0,
            header_size,
            header_size,
            header_size,
            header_size,
        )
    elif version == 27:
        header_size = 64
        header = bytearray(header_size)
        header[0:3] = b"IWi"
        header[3] = 27
        header[4] = 0x01  # ARGB8888
        struct.pack_into("<HH", header, 8, width, height)
        struct.pack_into("<I", header, 24, header_size)
        header = bytes(header)
    else:
        raise ValueError(f"Unsupported test version {version}")

    # Mipmap chain from smallest (1x1) up to width x height; largest mip is at the end.
    mips = []
    w, h = width, height
    while True:
        mips.append((w, h))
        if w == 1 and h == 1:
            break
        w = max(1, w // 2)
        h = max(1, h // 2)

    body = bytearray()
    for mw, mh in reversed(mips):
        # BGRA pixel (B=0x22, G=0x88, R=0xEE, A=0xFF)
        body.extend(bytes([0x22, 0x88, 0xEE, 0xFF]) * (mw * mh))
    return header + bytes(body)


def _make_iwi_dxt1(width: int, height: int) -> bytes:
    """Build a minimal valid IWi v8 DXT1 buffer."""
    header_size = 32
    header = struct.pack(
        "<3sBBBHHHBx4I",
        b"IWi",
        8,
        0x0B,  # DXT1
        0,
        width,
        height,
        1,
        0,
        header_size,
        header_size,
        header_size,
        header_size,
    )
    mips = []
    w, h = width, height
    while True:
        mips.append((w, h))
        if w == 1 and h == 1:
            break
        w = max(1, w // 2)
        h = max(1, h // 2)

    # Single 4x4 DXT1 block: c0=0xF800 (red), c1=0x001F (blue), bits=0 (all c0)
    block = struct.pack("<HHI", 0xF800, 0x001F, 0x00000000)
    body = bytearray()
    for mw, mh in reversed(mips):
        bw = max(1, (mw + 3) // 4)
        bh = max(1, (mh + 3) // 4)
        body.extend(block * (bw * bh))
    return header + bytes(body)


def _make_iwi_dxt5(width: int, height: int) -> bytes:
    """Build a minimal valid IWi v8 DXT5 buffer."""
    header_size = 32
    header = struct.pack(
        "<3sBBBHHHBx4I",
        b"IWi",
        8,
        0x0D,  # DXT5
        0,
        width,
        height,
        1,
        0,
        header_size,
        header_size,
        header_size,
        header_size,
    )
    mips = []
    w, h = width, height
    while True:
        mips.append((w, h))
        if w == 1 and h == 1:
            break
        w = max(1, w // 2)
        h = max(1, h // 2)

    # Alpha block (a0=255, a1=0, 6 bytes idx=0) + color block (green)
    block = bytes([0xFF, 0x00, 0, 0, 0, 0, 0, 0]) + struct.pack("<HHI", 0x07E0, 0x0000, 0)
    body = bytearray()
    for mw, mh in reversed(mips):
        bw = max(1, (mw + 3) // 4)
        bh = max(1, (mh + 3) // 4)
        body.extend(block * (bw * bh))
    return header + bytes(body)


class TestIwiDecoder(unittest.TestCase):
    def _assert_valid_png(self, data: bytes, expected_w: int, expected_h: int) -> None:
        self.assertIsNotNone(data)
        self.assertTrue(data.startswith(b"\x89PNG\r\n\x1a\n"))
        # IHDR chunk: length(4) + 'IHDR'(4) + width(4) + height(4)
        w, h = struct.unpack(">II", data[16:24])
        self.assertEqual((w, h), (expected_w, expected_h))

    def test_argb8888_v8_and_v27(self) -> None:
        for ver in (8, 27):
            png = iwi_decoder.decode_iwi_to_png(_make_iwi_argb8888(ver, 8, 4))
            self._assert_valid_png(png, 8, 4)

    def test_dxt1_and_dxt5(self) -> None:
        png1 = iwi_decoder.decode_iwi_to_png(_make_iwi_dxt1(8, 8))
        self._assert_valid_png(png1, 8, 8)
        png5 = iwi_decoder.decode_iwi_to_png(_make_iwi_dxt5(8, 8))
        self._assert_valid_png(png5, 8, 8)


class TestGfxParser(unittest.TestCase):
    CODO_GFX = Path(r"D:\CODOL_v3.19.26.22\ui_319\scaleform\default\codo.gfx")
    INGAME_GFX = Path(r"D:\CODOL_v3.19.26.22\ui_319\scaleform\default\codoingame.gfx")

    def test_parse_codo_gfx(self) -> None:
        if not self.CODO_GFX.is_file():
            self.skipTest(f"Game asset not present: {self.CODO_GFX}")
        movie = gfx_parser.parse_gfx_file(str(self.CODO_GFX))
        self.assertEqual(movie["stage"]["width"], 1920.0)
        self.assertEqual(movie["stage"]["height"], 1080.0)
        self.assertGreater(len(movie["symbols"]), 1000)
        self.assertIn("codo.shared.weaponStatsGraph", movie["symbols"])
        self.assertIn("codo.shared.matchselect.matchSelectCustomizePanel", movie["symbols"])

    def test_edit_text_font_class_alignment(self) -> None:
        if not self.CODO_GFX.is_file():
            self.skipTest(f"Game asset not present: {self.CODO_GFX}")
        movie = gfx_parser.parse_gfx_file(str(self.CODO_GFX))
        fields = [
            ch for ch in movie["characters"].values()
            if ch.get("type") == "text" and ch.get("htmlText")
        ]
        self.assertTrue(fields, "no text fields with initial HTML")
        self.assertTrue(any(ch.get("text") for ch in fields), "initial text was not decoded")
        sample = next(ch for ch in fields if ch.get("fontClass"))
        self.assertGreater(sample["fontSize"], 0)
        self.assertTrue(sample["textRuns"], "HTML text did not produce runs")
        self.assertEqual(sample["color"][0], "#")

    def test_parse_codoingame_gfx(self) -> None:
        if not self.INGAME_GFX.is_file():
            self.skipTest(f"Game asset not present: {self.INGAME_GFX}")
        movie = gfx_parser.parse_gfx_file(str(self.INGAME_GFX))
        self.assertGreater(movie["stage"]["width"], 0)
        self.assertGreater(len(movie["characters"]), 10)


class TestPreviewHttpServer(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        codo = Path(r"D:\CODOL_v3.19.26.22\ui_319\scaleform\default\codo.gfx")
        cls.state = preview_server.PreviewState(
            gfx_override=str(codo) if codo.is_file() else None,
            images_dirs=[],
        )
        handler = preview_server.make_handler(cls.state)
        cls.httpd = ThreadingHTTPServer(("127.0.0.1", 0), handler)
        cls.port = cls.httpd.server_address[1]
        cls.thread = threading.Thread(target=cls.httpd.serve_forever, daemon=True)
        cls.thread.start()

    @classmethod
    def tearDownClass(cls) -> None:
        cls.httpd.shutdown()
        cls.httpd.server_close()

    def _get(self, path: str) -> tuple[int, str, bytes]:
        url = f"http://127.0.0.1:{self.port}{path}"
        with urllib.request.urlopen(url, timeout=10) as resp:
            return resp.status, resp.headers.get("Content-Type", ""), resp.read()

    def _post(self, path: str, body: bytes = b"{}") -> tuple[int, bytes]:
        url = f"http://127.0.0.1:{self.port}{path}"
        req = urllib.request.Request(url, data=body, method="POST")
        with urllib.request.urlopen(req, timeout=10) as resp:
            return resp.status, resp.read()

    def test_static_assets(self) -> None:
        for path, ctype in [
            ("/", "text/html"),
            ("/app.js", "application/javascript"),
            ("/style.css", "text/css"),
        ]:
            status, ct, data = self._get(path)
            self.assertEqual(status, 200)
            self.assertIn(ctype, ct)
            self.assertGreater(len(data), 100)

    def test_api_info_and_watch(self) -> None:
        status, _, data = self._get("/api/info")
        self.assertEqual(status, 200)
        info = json.loads(data)
        self.assertIn("movies", info)
        self.assertIn("watchSig", info)

        status, _, data = self._get("/api/watch")
        self.assertEqual(status, 200)
        watch = json.loads(data)
        self.assertIn("watchSig", watch)

        status, _, data = self._get("/api/theme-state")
        self.assertEqual(status, 200)
        ts = json.loads(data)
        self.assertIn("palette", ts)
        self.assertIn("layout", ts)
        self.assertIn("typography", ts)
        self.assertIn("content", ts)
        if ts.get("synced"):
            self.assertEqual(ts["layout"]["headerH"], 68)
            self.assertGreaterEqual(len(ts["content"]["bladeRows"]), 4)

    def test_api_symbols_and_sprite(self) -> None:
        if "codo" not in self.state.movies:
            self.skipTest("codo.gfx not loaded")
        status, _, data = self._get("/api/symbols?movie=codo&q=matchselect")
        self.assertEqual(status, 200)
        payload = json.loads(data)
        self.assertGreater(payload["total"], 0)

        status, _, data = self._get("/api/sprite?movie=codo&symbol=codo.shared.weaponStatsGraph")
        self.assertEqual(status, 200)
        sprite = json.loads(data)
        self.assertEqual(sprite["symbol"], "codo.shared.weaponStatsGraph")
        self.assertIn("tree", sprite)
        self.assertGreater(len(sprite["tree"].get("children", [])), 0)

    def test_api_assets_scan(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            Path(tmp, "unit_atlas.png").write_bytes(b"\x89PNG\r\n\x1a\n")
            status, data = self._post("/api/assets/scan", json.dumps({"dirs": [tmp]}).encode())
            self.assertEqual(status, 200)
            payload = json.loads(data)
            self.assertEqual(payload["imageCount"], 1)
            self.assertEqual(payload["imagesDirs"], [os.path.abspath(tmp)])
        status, data = self._post("/api/assets/scan", b'{"dirs": []}')
        self.assertEqual(status, 200)
        self.assertEqual(json.loads(data)["imageCount"], 0)

    def test_api_layouts_roundtrip_and_containment(self) -> None:
        name = "unit_test_hud_layout"
        layout = {
            "name": name,
            "movie": "codoingame",
            "variant": 0,
            "symbol": "hudSpy",
            "overrides": {"0.584": {"dx": 8, "dy": -4, "alpha": 0.9}},
            "atlas": {"external": {"589826": "codoingame_swap.tga"},
                      "subImages": {"44": [1, 2, 3, 4]}},
            "camera": {"zoom": 1.0, "panX": 0, "panY": 0},
        }
        try:
            status, data = self._post("/api/layouts",
                                      json.dumps({"name": name, "layout": layout}).encode())
            self.assertEqual(status, 200)
            saved = json.loads(data)
            self.assertTrue(saved["ok"])
            self.assertTrue(saved["path"].endswith(name + ".json"))

            status, _, data = self._get("/api/layouts")
            self.assertEqual(status, 200)
            self.assertIn(name, json.loads(data)["layouts"])

            status, _, data = self._get(f"/api/layouts/{name}")
            self.assertEqual(status, 200)
            loaded = json.loads(data)
            self.assertEqual(loaded["symbol"], layout["symbol"])
            self.assertEqual(loaded["atlas"], layout["atlas"])
            self.assertEqual(loaded["overrides"], layout["overrides"])
            self.assertEqual(loaded["camera"], layout["camera"])

            try:
                self._post("/api/layouts",
                           json.dumps({"name": "../escape", "layout": layout}).encode())
                self.fail("invalid layout name was accepted")
            except urllib.error.HTTPError as exc:
                self.assertEqual(exc.code, 400)
                exc.close()
        finally:
            try:
                req = urllib.request.Request(
                    f"http://127.0.0.1:{self.port}/api/layouts/{name}", method="DELETE")
                urllib.request.urlopen(req, timeout=10).read()
            except Exception:
                pass

        status = 0
        try:
            self._get(f"/api/layouts/{name}")
        except urllib.error.HTTPError as exc:
            status = exc.code
            exc.close()
        self.assertEqual(status, 404)

    def test_api_reload(self) -> None:
        status, data = self._post("/api/reload")
        self.assertEqual(status, 200)
        payload = json.loads(data)
        self.assertTrue(payload.get("ok"))

    def test_api_scene_renders_menu_view(self) -> None:
        if "codo" not in self.state.movies:
            self.skipTest("codo.gfx not loaded")
        status, _, data = self._get("/api/scene?movie=codo&symbol=gameLobbyView&depth=10")
        self.assertEqual(status, 200)
        scene = json.loads(data)
        self.assertGreater(scene["nodeCount"], 100)
        self.assertGreater(len(scene["root"]["frames"]), 0)
        nodes = scene["nodes"].values()
        self.assertTrue(any(n["type"] == "shape" and n.get("paths") for n in nodes))
        self.assertTrue(any(n["type"] == "text" for n in nodes))
        self.assertIn("subImages", scene)
        self.assertIn("fonts", scene)
        self.assertTrue(any(n.get("textRuns") for n in nodes if n["type"] == "text"))

    def test_api_scene_mask_and_scale9_metadata(self) -> None:
        if "codo" not in self.state.movies:
            self.skipTest("codo.gfx not loaded")
        status, _, data = self._get("/api/scene?movie=codo&symbol=persistentView&depth=12")
        self.assertEqual(status, 200)
        scene = json.loads(data)
        sprites = [n for n in scene["nodes"].values() if n["type"] == "sprite"]
        self.assertTrue(any(pl.get("clip") for n in sprites for fr in n.get("frames", []) for pl in fr))
        status, _, data = self._get("/api/scene?movie=codo&symbol=fsg.matchresults.fsgMatchResultTeamPanel&depth=12")
        scene = json.loads(data)
        grids = [n for n in scene["nodes"].values() if n.get("scalingGrid")]
        self.assertTrue(grids)
        for node in grids:
            self.assertTrue(node.get("localBounds"))

    def test_api_scene_document_class(self) -> None:
        if "codo" not in self.state.movies:
            self.skipTest("codo.gfx not loaded")
        status, _, data = self._get("/api/scene?movie=codo&symbol=MenuMain")
        self.assertEqual(status, 200)
        scene = json.loads(data)
        self.assertTrue(scene["documentClass"])
        self.assertEqual(scene["nodeCount"], 0)

    def test_api_scene_variants_and_metadata(self) -> None:
        if "codo" not in self.state.movies:
            self.skipTest("codo.gfx not loaded")
        status, _, data = self._get("/api/info")
        info = json.loads(data)
        self.assertGreaterEqual(len(info["movies"]["codo"]["variants"]), 1)
        self.assertIn("label", info["movies"]["codo"]["variants"][0])

        status, _, data = self._get("/api/atlases?movie=codo")
        atlas = json.loads(data)
        self.assertGreater(atlas["total"], 0)
        self.assertIn("found", atlas)

        status, _, data = self._get("/api/bindings?movie=codo&q=hud")
        bindings = json.loads(data)
        self.assertIn("bindings", bindings)


    def _post_json(self, path: str, obj: dict) -> tuple[int, dict]:
        url = f"http://127.0.0.1:{self.port}{path}"
        req = urllib.request.Request(
            url, data=json.dumps(obj).encode("utf-8"), method="POST",
            headers={"Content-Type": "application/json"},
        )
        with urllib.request.urlopen(req, timeout=10) as resp:
            return resp.status, json.loads(resp.read())

    def test_api_sessions_and_graph(self) -> None:
        if "codo" not in self.state.movies or "codoingame" not in self.state.movies:
            self.skipTest("movies not loaded")
        status, _, data = self._get("/api/sessions")
        self.assertEqual(status, 200)
        info = json.loads(data)
        self.assertEqual(info["errors"], [])
        names = [s["name"] for s in info["sessions"]]
        self.assertIn("frontend_room_options", names)
        self.assertIn("in_game_pause", names)
        for row in info["sessions"]:
            self.assertGreaterEqual(row["nodes"], 2)
            status, _, data = self._get("/api/session?name=" + urllib.parse.quote(row["name"]))
            self.assertEqual(status, 200)
            defn = json.loads(data)
            self.assertIn(defn["start"], defn["nodes"])
            # every node's symbol must render a non-empty scene
            for node in defn["nodes"].values():
                status, _, data = self._get(
                    "/api/scene?movie=" + urllib.parse.quote(defn["movie"])
                    + "&symbol=" + urllib.parse.quote(node["symbol"]))
                self.assertEqual(status, 200)
                scene = json.loads(data)
                self.assertGreater(scene["nodeCount"], 0, node["symbol"])

    def _scene_paths(self, movie: str, symbol: str) -> set[str]:
        status, _, data = self._get(
            "/api/scene?movie=" + urllib.parse.quote(movie)
            + "&symbol=" + urllib.parse.quote(symbol) + "&depth=12")
        self.assertEqual(status, 200)
        scene = json.loads(data)
        paths = set()

        def walk(frame_obj: dict, prefix: str, depth: int) -> None:
            for pl in (frame_obj.get("frames") or [[]])[0]:
                path = f"{prefix}.{pl['d']}" if prefix else str(pl["d"])
                paths.add(path)
                child = scene["nodes"].get(str(pl["c"]))
                if child and child.get("type") == "sprite" and depth < 12:
                    walk(child, path, depth + 1)

        walk(scene["root"], "", 0)
        return paths

    def test_session_path_hotspots_exist(self) -> None:
        _, _, data = self._get("/api/sessions")
        for row in json.loads(data)["sessions"]:
            _, _, raw = self._get("/api/session?name=" + urllib.parse.quote(row["name"]))
            defn = json.loads(raw)
            cache = {}
            for node in defn["nodes"].values():
                key = (defn["movie"], node["symbol"])
                if key not in cache:
                    cache[key] = self._scene_paths(*key)
                for hotspot in node.get("hotspots") or []:
                    self.assertIn(hotspot["path"], cache[key],
                                  f"{row['name']}/{hotspot['id']}")
                for binding in node.get("textBindings") or []:
                    self.assertIn(binding["path"], cache[key],
                                  f"{row['name']}/{binding['path']}")

    def test_session_pause_walkthrough(self) -> None:
        if "codoingame" not in self.state.movies:
            self.skipTest("codoingame.gfx not loaded")
        _, started = self._post_json("/api/session/start", {"name": "in_game_pause"})
        sid = started["id"]
        snap = started["snapshot"]
        self.assertEqual(snap["movie"], "codoingame")
        self.assertEqual(snap["symbol"], "fsg.pausemenu.fsgPauseMenuView")
        ids = [w["id"] for w in snap["widgets"]]
        self.assertEqual(ids, ["resume", "options", "video", "leave_game", "back_to_lobby"])
        hotspots = {h["id"] for h in snap["hotspots"]}
        self.assertEqual(hotspots, {"slider_sensitivity_x", "slider_sensitivity_y",
                                    "slider_brightness", "record"})
        self.assertEqual(snap["textOverrides"]["0.284.1.14.1"], "10")

        _, res = self._post_json("/api/session/step", {"id": sid, "hotspot": "slider_sensitivity_x"})
        self.assertEqual(res["snapshot"]["state"]["mouseSensitivityX"], 12)
        self.assertEqual(res["snapshot"]["textOverrides"]["0.284.1.14.1"], "12")

        _, res = self._post_json("/api/session/step", {"id": sid, "hotspot": "record"})
        self.assertTrue(res["snapshot"]["state"]["recording"])
        self.assertEqual(res["snapshot"]["transcript"][-1]["event"], "gamemoments_record")

        _, res = self._post_json("/api/session/step", {"id": sid, "hotspot": "options"})
        snap = res["snapshot"]
        self.assertEqual(snap["node"], "pause_options")
        self.assertEqual(snap["symbol"], "fsg.pausemenu.fsgInGameOption")
        self.assertEqual({h["id"] for h in snap["hotspots"]},
                         {"opt_sensitivity_x", "opt_sensitivity_y", "opt_brightness"})

        _, res = self._post_json("/api/session/step", {"id": sid, "hotspot": "opt_sensitivity_x"})
        self.assertEqual(res["snapshot"]["state"]["mouseSensitivityX"], 14)
        self.assertEqual(res["snapshot"]["textOverrides"]["0.1.14.1"], "14")
        _, res = self._post_json("/api/session/back", {"id": sid})
        self.assertEqual(res["snapshot"]["node"], "pause")

        _, res = self._post_json("/api/session/step", {"id": sid, "hotspot": "video"})
        snap = res["snapshot"]
        self.assertEqual(snap["node"], "pause_video")
        self.assertIn("video_brightness", {w["id"]: w for w in snap["widgets"]})
        _, res = self._post_json("/api/session/step", {"id": sid, "hotspot": "video_tab_advanced"})
        self.assertIn("video_advanced_note", {w["id"]: w for w in res["snapshot"]["widgets"]})
        self._post_json("/api/session/step", {"id": sid, "hotspot": "video_back"})

        _, res = self._post_json("/api/session/step", {"id": sid, "hotspot": "leave_game"})
        self.assertEqual(res["snapshot"]["node"], "quit_confirm")
        _, res = self._post_json("/api/session/step", {"id": sid, "hotspot": "quit_no"})
        self.assertEqual(res["snapshot"]["node"], "pause")

        _, res = self._post_json("/api/session/step", {"id": sid, "hotspot": "back_to_lobby"})
        self.assertEqual(res["snapshot"]["node"], "lobby_confirm")
        _, res = self._post_json("/api/session/step", {"id": sid, "hotspot": "lobby_yes"})
        snap = res["snapshot"]
        self.assertTrue(snap["done"])
        self.assertTrue(snap["state"]["leftGame"])
        self.assertEqual(snap["widgets"], [])
        self.assertEqual(snap["hotspots"], [])
        self.assertEqual(snap["transcript"][-1]["event"], "back_to_lobby")
        self._post_json("/api/session/end", {"id": sid})

    def test_session_walkthrough_commits_options(self) -> None:
        if "codo" not in self.state.movies:
            self.skipTest("codo.gfx not loaded")
        status, started = self._post_json(
            "/api/session/start", {"name": "frontend_room_options", "state": {"isHost": True}})
        self.assertEqual(status, 200)
        sid = started["id"]
        snap = started["snapshot"]
        self.assertEqual(snap["node"], "lobby")
        self.assertEqual([w["id"] for w in snap["widgets"]], ["open_room_options"])

        _, res = self._post_json("/api/session/step", {"id": sid, "hotspot": "open_room_options"})
        snap = res["snapshot"]
        self.assertEqual(snap["node"], "room_options")
        rows = {w["id"]: w for w in snap["widgets"]}
        self.assertEqual(rows["row_max_player"]["value"], 12)
        self.assertTrue(rows["row_max_player"]["enabled"])

        _, res = self._post_json("/api/session/step", {"id": sid, "hotspot": "row_max_player"})
        self.assertEqual(res["snapshot"]["state"]["options"]["maxPlayer"], 18)

        _, res = self._post_json("/api/session/step", {"id": sid, "hotspot": "tab_weapon_bans"})
        snap = res["snapshot"]
        self.assertEqual(snap["state"]["tab"], "weapon")
        ids = {w["id"] for w in snap["widgets"]}
        self.assertIn("weapon_ban_00", ids)
        self.assertNotIn("row_max_player", ids)

        _, res = self._post_json("/api/session/step", {"id": sid, "hotspot": "weapon_ban_all"})
        self.assertEqual(len(res["snapshot"]["state"]["weaponBans"]), 12)

        _, res = self._post_json("/api/session/step", {"id": sid, "hotspot": "close"})
        snap = res["snapshot"]
        self.assertEqual(snap["node"], "lobby")
        self.assertEqual(snap["state"]["commits"], 1)
        event = snap["transcript"][-1]
        self.assertEqual(event["event"], "change_room_options")
        self.assertEqual(event["data"]["options"]["maxPlayer"], 18)
        self.assertEqual(len(event["data"]["weaponBans"]), 12)

        status, ended = self._post_json("/api/session/end", {"id": sid})
        self.assertEqual(status, 200)
        self.assertTrue(ended["ok"])

    def test_api_themes(self) -> None:
        status, _, data = self._get("/api/themes")
        self.assertEqual(status, 200)
        names = [row["name"] for row in json.loads(data)["themes"]]
        self.assertIn("mw2019", names)
        status, _, data = self._get("/api/theme?name=mw2019")
        theme = json.loads(data)
        self.assertEqual(theme["values"]["bladeX"], 86)
        self.assertEqual(theme["values"]["rowH"], 72)
        self.assertEqual(theme["values"]["rowGap"], 14)
        with self.assertRaises(urllib.error.HTTPError) as ctx:
            self._get("/api/theme?name=../outside")
        self.assertEqual(ctx.exception.code, 404)
        ctx.exception.close()

    def test_mcp_measure_live(self) -> None:
        if "codoingame" not in self.state.movies:
            self.skipTest("codoingame.gfx not loaded")
        srv = mcp_server.Server(f"http://127.0.0.1:{self.port}")
        base = srv.call_tool("measure", {
            "movie": "codoingame", "symbol": "fsg.pausemenu.fsgPauseMenuView"})
        path = "0.284.1"
        self.assertIn(path, base["rects"])
        moved = srv.call_tool("measure", {
            "movie": "codoingame", "symbol": "fsg.pausemenu.fsgPauseMenuView",
            "overrides": {path: {"dx": 10, "dy": -5}},
        })
        before, after = base["rects"][path]["rect"], moved["rects"][path]["rect"]
        matrix = base["rects"][path]["matrix"]
        expect_x = matrix[0] * 10 + matrix[2] * -5
        expect_y = matrix[1] * 10 + matrix[3] * -5
        self.assertAlmostEqual(after[0] - before[0], expect_x, places=2)
        self.assertAlmostEqual(after[1] - before[1], expect_y, places=2)

    def test_session_guest_rows_are_disabled(self) -> None:
        if "codo" not in self.state.movies:
            self.skipTest("codo.gfx not loaded")
        _, started = self._post_json(
            "/api/session/start", {"name": "frontend_room_options", "state": {"isHost": False}})
        sid = started["id"]
        _, res = self._post_json("/api/session/step", {"id": sid, "hotspot": "open_room_options"})
        rows = {w["id"]: w for w in res["snapshot"]["widgets"]}
        self.assertFalse(rows["row_max_player"]["enabled"])
        self.assertEqual(rows["row_max_player"]["reason"], "host only")
        with self.assertRaises(urllib.error.HTTPError) as ctx:
            self._post_json("/api/session/step", {"id": sid, "hotspot": "row_max_player"})
        self.assertEqual(ctx.exception.code, 409)
        ctx.exception.close()
        self._post_json("/api/session/end", {"id": sid})


class TestMeasure(unittest.TestCase):
    SCENE = {
        "movie": "codo", "variant": 0, "symbol": "test",
        "root": {"frames": [[{"d": 0, "c": 1, "n": "box", "m": [1, 0, 0, 1, 10, 20]}]], "labels": {}},
        "nodes": {
            "1": {"id": 1, "type": "shape", "bounds": [0, 0, 100, 50]},
        },
    }

    def test_override_shift_scale_and_hide(self) -> None:
        base = mcp_server.measure_scene(self.SCENE)
        self.assertEqual(base["rects"]["0"]["rect"], [10, 20, 110, 70])
        moved = mcp_server.measure_scene(self.SCENE, {"0": {"dx": 5, "dy": -5, "scale": 2}})
        self.assertEqual(moved["rects"]["0"]["rect"], [15, 15, 215, 115])
        hidden = mcp_server.measure_scene(self.SCENE, {"0": {"hidden": True}})
        self.assertEqual(hidden["rects"], {})

    def test_path_filter_and_matrix_toggle(self) -> None:
        filtered = mcp_server.measure_scene(self.SCENE, paths=["0"], include_matrices=False)
        self.assertIn("0", filtered["rects"])
        self.assertNotIn("matrix", filtered["rects"]["0"])
        self.assertEqual(mcp_server.measure_scene(self.SCENE, paths=["9*"])["rects"], {})

    def test_child_paths_follow_parent_matrix(self) -> None:
        scene = {
            "root": {"frames": [[{"d": 0, "c": 1, "m": [1, 0, 0, 1, 100, 0]}]]},
            "nodes": {
                "1": {"id": 1, "type": "sprite", "localBounds": [0, 0, 50, 50],
                      "frames": [[{"d": 5, "c": 2, "m": [1, 0, 0, 1, 10, 0]}]]},
                "2": {"id": 2, "type": "shape", "bounds": [0, 0, 10, 10]},
            },
        }
        rects = mcp_server.measure_scene(scene)["rects"]
        self.assertEqual(rects["0.5"]["rect"], [110, 0, 120, 10])


class _FakeClient:
    def __init__(self, scene):
        self.scene = scene

    def get(self, path, params=None):
        return self.scene if path == "/api/scene" else {}

    def post(self, path, body=None):
        return {"ok": True}

    def delete(self, path):
        return {"ok": True}


class TestMCPProtocol(unittest.TestCase):
    def setUp(self) -> None:
        self.srv = mcp_server.Server("http://test", client=_FakeClient(TestMeasure.SCENE))

    def test_initialize_and_tools(self) -> None:
        init = self.srv.handle({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {}})
        self.assertEqual(init["result"]["protocolVersion"], mcp_server.PROTOCOL_VERSION)
        tools = self.srv.handle({"jsonrpc": "2.0", "id": 2, "method": "tools/list"})["result"]["tools"]
        names = {tool["name"] for tool in tools}
        self.assertIn("measure", names)
        self.assertIn("screenshot", names)
        self.assertIn("save_layout", names)

    def test_tools_call_measure_and_error(self) -> None:
        response = self.srv.handle({
            "jsonrpc": "2.0", "id": 3, "method": "tools/call",
            "params": {"name": "measure", "arguments": {"movie": "codo", "symbol": "test"}},
        })
        payload = json.loads(response["result"]["content"][0]["text"])
        self.assertEqual(payload["rects"]["0"]["rect"], [10, 20, 110, 70])
        bad = self.srv.handle({
            "jsonrpc": "2.0", "id": 4, "method": "tools/call",
            "params": {"name": "no_such_tool"},
        })
        self.assertTrue(bad["result"]["isError"])
        self.assertIsNone(self.srv.handle({"jsonrpc": "2.0", "method": "notifications/initialized"}))


class TestTgaDecoder(unittest.TestCase):
    @staticmethod
    def _make_tga(width: int, height: int, rle: bool = False) -> bytes:
        header = (
            bytes([0, 0, 10 if rle else 2])
            + struct.pack("<HHB", 0, 0, 0)
            + struct.pack("<HHHH", 0, 0, width, height)
            + bytes([32, 0x20])
        )
        rows = []
        for y in range(height):
            row = bytearray()
            for x in range(width):
                row.extend((x * 40 % 256, y * 40 % 256, 200, 255))  # BGRA
            rows.append(bytes(row))
        body = b"".join(rows)
        if rle:
            body = b"".join(
                bytes([0x80]) + rows[y][x * 4 : x * 4 + 4]
                for y in range(height) for x in range(width)
            )
        return header + body

    def test_decode_uncompressed_and_rle(self) -> None:
        for rle in (False, True):
            png = tga_decoder.decode_tga_to_png(self._make_tga(4, 3, rle))
            self.assertTrue(png.startswith(b"\x89PNG\r\n\x1a\n"))
            w, h = struct.unpack(">II", png[16:24])
            self.assertEqual((w, h), (4, 3))


class TestEmbeddedFonts(unittest.TestCase):
    CODO_GFX = Path(r"D:\CODOL_v3.19.26.22\ui_319\scaleform\default\codo.gfx")

    def test_font_glyphs_and_layout(self) -> None:
        if not self.CODO_GFX.is_file():
            self.skipTest(f"Game asset not present: {self.CODO_GFX}")
        movie = gfx_parser.parse_gfx_file(str(self.CODO_GFX))
        self.assertGreaterEqual(len(movie["fonts"]), 1)
        font = next(iter(movie["fonts"].values()))
        self.assertEqual(font["name"], "Arial")
        self.assertGreater(font["ascent"], font["descent"])
        self.assertGreater(font["emUnits"], 1024)
        glyph = font["glyphs"].get("65")
        self.assertIsNotNone(glyph)
        self.assertGreater(glyph["advance"], 0)
        self.assertGreater(len(glyph["paths"]), 0)
        self.assertTrue(glyph["paths"][0]["cmds"])

    def test_html_text_runs(self) -> None:
        if not self.CODO_GFX.is_file():
            self.skipTest(f"Game asset not present: {self.CODO_GFX}")
        movie = gfx_parser.parse_gfx_file(str(self.CODO_GFX))
        text = movie["characters"][4523]
        self.assertEqual(text["fontId"], 4496)
        self.assertEqual(text["text"], "AGE")
        runs = text["textRuns"][0]["runs"]
        self.assertEqual(runs[0]["text"], "AGE")
        self.assertEqual(runs[0]["size"], 20.0)
        self.assertEqual(runs[0]["color"].lower(), "#ffffff")

    def test_markup_parser_defaults_and_overrides(self) -> None:
        paras = gfx_parser.parse_text_markup(
            '<p align="center"><font size="17" color="#fefefe" letterSpacing="0.50">文本</font></p>',
            16, "#000000", "$font_3", "left",
        )
        self.assertEqual(paras[0]["align"], "center")
        run = paras[0]["runs"][0]
        self.assertEqual(run["text"], "文本")
        self.assertEqual(run["size"], 17.0)
        self.assertEqual(run["color"], "#fefefe")
        self.assertEqual(run["spacing"], 0.5)


class TestGfxPatch(unittest.TestCase):
    CODO_GFX = Path(r"D:\CODOL_v3.19.26.22\ui_319\scaleform\default\codo.gfx")
    INGAME_GFX = Path(r"D:\CODOL_v3.19.26.22\ui_319\scaleform\default\codoingame.gfx")

    def test_matrix_roundtrip(self) -> None:
        for matrix in ([1, 0, 0, 1, 0, 0], [1.5, 0, 0, 0.75, 10, -20], [0.999, 0.2, -0.2, 1.001, 0, 0]):
            encoded = gfx_patch.encode_matrix(matrix)
            decoded = gfx_parser.BitReader(encoded, 0).read_matrix()
            for a, b in zip(matrix, decoded):
                self.assertAlmostEqual(a, b, places=3)

    def test_noop_rebuild_is_byte_identical(self) -> None:
        if not self.INGAME_GFX.is_file():
            self.skipTest(f"Game asset not present: {self.INGAME_GFX}")
        with tempfile.TemporaryDirectory() as tmp:
            out = os.path.join(tmp, "noop.gfx")
            gfx_patch.patch_gfx(str(self.INGAME_GFX), out, "hudSpy", {}, force=True)
            self.assertEqual(Path(out).read_bytes(), self.INGAME_GFX.read_bytes())

    def test_noop_rebuild_codo_is_byte_identical(self) -> None:
        if not self.CODO_GFX.is_file():
            self.skipTest(f"Game asset not present: {self.CODO_GFX}")
        with tempfile.TemporaryDirectory() as tmp:
            out = os.path.join(tmp, "noop_codo.gfx")
            gfx_patch.patch_gfx(str(self.CODO_GFX), out, "gameLobbyView", {}, force=True)
            self.assertEqual(Path(out).read_bytes(), self.CODO_GFX.read_bytes())

    def test_override_bakes_matrix(self) -> None:
        if not self.INGAME_GFX.is_file():
            self.skipTest(f"Game asset not present: {self.INGAME_GFX}")
        movie = gfx_parser.parse_gfx_file(str(self.INGAME_GFX))
        cid = movie["symbols"]["hudSpy"]
        placement = next(p for p in movie["characters"][cid]["frames"][0]
                         if p.get("charId") is not None and p.get("hasMatrix"))
        depth = placement["depth"]
        original = placement["matrix"]
        with tempfile.TemporaryDirectory() as tmp:
            out = os.path.join(tmp, "moved.gfx")
            report = gfx_patch.patch_gfx(
                str(self.INGAME_GFX), out, "hudSpy",
                {f"0.{depth}": {"dx": 10, "dy": -5, "scale": 1}},
                movie_data=movie, force=True,
            )
            self.assertEqual(report["patchedPlacements"], 1)
            patched = gfx_parser.parse_gfx_file(out)
            patched_cid = patched["symbols"]["hudSpy"]
            new_placement = next(p for p in patched["characters"][patched_cid]["frames"][0]
                                 if p.get("depth") == depth)
            self.assertAlmostEqual(new_placement["matrix"][4],
                                   original[4] + original[0] * 10 + original[2] * -5, places=2)
            self.assertEqual(len(patched["symbols"]), len(movie["symbols"]))


class TestGfxPatchExtras(unittest.TestCase):
    INGAME_GFX = Path(r"D:\CODOL_v3.19.26.22\ui_319\scaleform\default\codoingame.gfx")

    @classmethod
    def setUpClass(cls):
        if not cls.INGAME_GFX.is_file():
            raise unittest.SkipTest(f"Game asset not present: {cls.INGAME_GFX}")
        cls.movie = gfx_parser.parse_gfx_file(str(cls.INGAME_GFX))
        cls.chars = cls.movie["characters"]

    def _placement_target(self):
        for name, cid in self.movie["symbols"].items():
            ch = self.chars.get(cid)
            if not ch or ch.get("type") != "sprite":
                continue
            for pl in ch["frames"][0]:
                if pl.get("charId") is not None and pl.get("hasMatrix"):
                    return name, cid, pl
        self.fail("no placement target")

    def test_alpha_cxform(self) -> None:
        name, cid, pl = self._placement_target()
        with tempfile.TemporaryDirectory() as tmp:
            out = os.path.join(tmp, "a.gfx")
            gfx_patch.patch_gfx(str(self.INGAME_GFX), out, name,
                                {f"0.{pl['depth']}": {"alpha": 0.5}},
                                movie_data=self.movie, force=True)
            patched = gfx_parser.parse_gfx_file(out)
            ch = patched["characters"][patched["symbols"][name]]
            new = next(p for p in ch["frames"][0] if p["depth"] == pl["depth"])
            self.assertIsNotNone(new.get("cxform"))
            self.assertAlmostEqual(new["cxform"][3], 0.5, places=2)

    def test_text_override(self) -> None:
        target = None
        for name, cid in self.movie["symbols"].items():
            ch = self.chars.get(cid)
            if not ch or ch.get("type") != "sprite":
                continue
            for pl in ch["frames"][0]:
                child = self.chars.get(pl.get("charId"))
                if child and child.get("type") == "text" and child.get("htmlText"):
                    target = (name, pl, child)
                    break
            if target:
                break
        if not target:
            self.skipTest("no direct text placement")
        name, pl, text = target
        with tempfile.TemporaryDirectory() as tmp:
            out = os.path.join(tmp, "t.gfx")
            gfx_patch.patch_gfx(str(self.INGAME_GFX), out, name,
                                {f"0.{pl['depth']}": {"text": "R1XO TEST"}},
                                movie_data=self.movie, force=True)
            patched = gfx_parser.parse_gfx_file(out)
            self.assertEqual(patched["characters"][text["id"]]["text"], "R1XO TEST")

    def test_remove_placement(self) -> None:
        name, cid, pl = self._placement_target()
        with tempfile.TemporaryDirectory() as tmp:
            out = os.path.join(tmp, "r.gfx")
            report = gfx_patch.patch_gfx(str(self.INGAME_GFX), out, name,
                                         {f"0.{pl['depth']}": {"hidden": True}},
                                         movie_data=self.movie, force=True)
            self.assertEqual(report["removedPlacements"], 1)
            patched = gfx_parser.parse_gfx_file(out)
            ch = patched["characters"][patched["symbols"][name]]
            self.assertFalse(any(p["depth"] == pl["depth"] for p in ch["frames"][0]))

    def test_duplicate_inserts_placement(self) -> None:
        name, cid, pl = self._placement_target()
        ch = self.chars[cid]
        max_depth = max(p.get("depth", 0) for fr in ch["frames"] for p in fr)
        with tempfile.TemporaryDirectory() as tmp:
            out = os.path.join(tmp, "dup.gfx")
            report = gfx_patch.patch_gfx(
                str(self.INGAME_GFX), out, name,
                {f"0.{pl['depth']}": {"duplicate": {"dx": 10, "dy": 20, "scale": 1.5, "alpha": 0.8}}},
                movie_data=self.movie, force=True,
            )
            self.assertEqual(report["insertedPlacements"], 1)
            patched = gfx_parser.parse_gfx_file(out)
            ch2 = patched["characters"][patched["symbols"][name]]
            inserted = [p for p in ch2["frames"][0] if p["depth"] > max_depth]
            self.assertEqual(len(inserted), 1)
            self.assertEqual(inserted[0]["charId"], pl["charId"])
            self.assertAlmostEqual(inserted[0]["matrix"][0], pl["matrix"][0] * 1.5, places=3)
            self.assertAlmostEqual(inserted[0]["matrix"][4], pl["matrix"][4] + 10, places=2)
            self.assertAlmostEqual(inserted[0]["cxform"][3], 0.8, places=2)

    def test_atlas_remap(self) -> None:
        ext_id = next(iter(self.movie["externalImages"]))
        sub_id = next(iter(self.movie["subImages"]))
        with tempfile.TemporaryDirectory() as tmp:
            out = os.path.join(tmp, "atlas.gfx")
            gfx_patch.patch_gfx(str(self.INGAME_GFX), out, "hudSpy", {},
                                movie_data=self.movie, force=True,
                                atlas={"external": {str(ext_id): "swap.tga"},
                                       "subImages": {str(sub_id): [1, 2, 3, 4]}})
            patched = gfx_parser.parse_gfx_file(out)
            self.assertEqual(patched["externalImages"][ext_id]["fileName"], "swap.tga")
            self.assertEqual(patched["subImages"][sub_id]["rect"], [1, 2, 3, 4])


class TestShapeGeometry(unittest.TestCase):
    CODO_GFX = Path(r"D:\CODOL_v3.19.26.22\ui_319\scaleform\default\codo.gfx")

    def test_geometry_matches_header_bounds(self) -> None:
        if not self.CODO_GFX.is_file():
            self.skipTest(f"Game asset not present: {self.CODO_GFX}")
        movie = gfx_parser.parse_gfx_file(str(self.CODO_GFX))
        shapes = [c for c in movie["characters"].values()
                  if c.get("type") == "shape" and c.get("geometryBounds")]
        self.assertGreater(len(shapes), 2000)
        good = 0
        for ch in shapes:
            b = ch["bounds"]
            g = ch["geometryBounds"]
            delta = max(abs(b[0] - g[0]), abs(b[1] - g[1]), abs(b[2] - g[2]), abs(b[3] - g[3]))
            good += 1 if delta <= 5 else 0
        self.assertGreater(good / len(shapes), 0.9)

    def test_sprite_timelines_present(self) -> None:
        if not self.CODO_GFX.is_file():
            self.skipTest(f"Game asset not present: {self.CODO_GFX}")
        movie = gfx_parser.parse_gfx_file(str(self.CODO_GFX))
        animated = [c for c in movie["characters"].values()
                    if c.get("type") == "sprite" and len(c.get("frames", [])) > 1]
        self.assertGreater(len(animated), 100)
        self.assertTrue(all("frames" in c and c["frames"] for c in animated[:20]))


class TestThemeVerify(unittest.TestCase):
    """cx_uitree live capture vs extracted AS3 theme state (theme_verify.py)."""

    @staticmethod
    def _text_node(text, bounds, visible=True, alpha=1.0):
        return {
            "address": 1, "index": 0, "path": "0.1", "status": "observed", "kind": "text_field",
            "name": None, "name_status": "not_applicable",
            "text": text, "text_status": "observed",
            "visible": visible, "effective_visible": visible,
            "alpha": alpha, "alpha_offset": 0.0,
            "effective_alpha": alpha, "effective_alpha_offset": 0.0,
            "render_candidate": bool(visible and alpha > 0),
            "local_matrix_2d": [1, 0, 0, 0, 0, 1, 0, 0],
            "stage_matrix_2d": [1, 0, 0, 0, 0, 1, 0, 0],
            "text_bounds_local_twips": [0, 0, 1, 1],
            "text_bounds_stage_twips": [v * 20 for v in bounds],
            "text_bounds_as3_global_pixels": list(bounds),
            "text_bounds_native_event_pixels": None, "text_bounds_client_pixels": None,
            "child_count": None, "children": [], "children_complete": True,
        }

    @staticmethod
    def _state():
        return {
            "synced": True,
            "layout": {"headerH": 68, "footerH": 50, "bladeX": 86, "bladeY": 129, "bladeW": 480,
                       "rowH": 72, "rowGap": 14, "pillW": 140, "pillH": 38,
                       "sbX": 80, "sbY": 220, "sbW": 1540, "sbH": 690},
            "content": {
                "navTabs": ["HOME", "PLAY", "BARRACKS", "ARMORY"],
                "footerText": "[F6] SERVER BROWSER  [ESC] BACK",
                "eyebrowText": "CALL OF DUTY: ONLINE  //  R1XO",
                "titleText": "MULTIPLAYER",
                "bladeRows": [
                    {"label": "SERVER BROWSER", "sub": "Community & LAN Dedicated Servers", "featured": True},
                    {"label": "CUSTOM GAME", "sub": "Private Match, Bots & Map Select", "featured": False},
                ],
                "pills": [],
            },
        }

    def _home_nodes(self):
        st = self._state()
        nodes = [self._text_node(t, [100 + i * 100, 20, 160 + i * 100, 44])
                 for i, t in enumerate(st["content"]["navTabs"])]
        nodes.append(self._text_node(st["content"]["footerText"], [24, 1042, 1424, 1070]))
        nodes.append(self._text_node(st["content"]["eyebrowText"], [86, 129, 374, 151]))
        nodes.append(self._text_node(st["content"]["titleText"], [86, 149, 374, 189]))
        for i, row in enumerate(st["content"]["bladeRows"]):
            y = 129 + 86 + i * 86
            nodes.append(self._text_node(row["label"], [106, y + 10, 358, y + 36]))
            nodes.append(self._text_node(row["sub"], [106, y + 36, 358, y + 56]))
        return st, nodes

    @staticmethod
    def _tree(nodes, dvar=6, complete=True, issues=None, scope="full_display_tree"):
        root = {
            "address": 10, "index": 0, "path": "0", "status": "observed", "kind": "container",
            "name": None, "name_status": "not_applicable", "text": None, "text_status": "not_applicable",
            "visible": True, "effective_visible": True, "alpha": 1.0, "alpha_offset": 0.0,
            "effective_alpha": 1.0, "effective_alpha_offset": 0.0, "render_candidate": True,
            "text_bounds_as3_global_pixels": None, "child_count": len(nodes), "children": nodes,
            "children_complete": True,
        }
        return {
            "schema": 1, "tool": "r1xo-ui-inspect", "build": 1649370,
            "image_gate": {"ok": True, "pe_header": True, "probes_verified": 17, "probes_total": 17},
            "root": root,
            "state": {"connstate": 0, "dvars": [{"name": "ui_theme", "registered": True, "value": dvar}]},
            "viewport_mapping": {
                "status": "observed", "stage_twips_to_event_pixels": [1, 0, 0, 0, 0, 1, 0, 0],
                "buffer_size": [1920, 1080], "observed_client_size": [1920, 1080],
                "client_size_verified": True,
            },
            "complete": complete, "structure_complete": complete, "text_complete": complete,
            "truncated": False, "capture_scope": scope,
            "visible_structure_complete": complete, "visible_text_complete": complete,
            "hidden_subtrees_not_sampled": 0, "issues": issues or [],
        }

    @staticmethod
    def _failed(report):
        return {check["name"] for check in report["checks"] if not check["ok"]}

    def test_valid_home_theme_passes(self) -> None:
        st, nodes = self._home_nodes()
        report = theme_verify.verify_tree(self._tree(nodes), st)
        self.assertTrue(report["ok"], report["failed"])
        self.assertIn("home_blade_row_stride", {c["name"] for c in report["checks"]})

    def test_missing_blade_row_text_fails(self) -> None:
        st, nodes = self._home_nodes()
        nodes = [n for n in nodes if n["text"] != "CUSTOM GAME"]
        report = theme_verify.verify_tree(self._tree(nodes), st)
        self.assertIn("home_texts", self._failed(report))
        self.assertIn("home_blade_rows", self._failed(report))

    def test_hidden_footer_fails(self) -> None:
        st, nodes = self._home_nodes()
        for n in nodes:
            if n["text"] == st["content"]["footerText"]:
                n.update(visible=False, effective_visible=False, render_candidate=False)
        report = theme_verify.verify_tree(self._tree(nodes), st)
        self.assertIn("footer_text", self._failed(report))
        self.assertIn("footer_bounds", self._failed(report))

    def test_row_stride_and_blade_bounds_fail(self) -> None:
        st, nodes = self._home_nodes()
        for n in nodes:
            if n["text"] in ("CUSTOM GAME", "Private Match, Bots & Map Select"):
                b = n["text_bounds_as3_global_pixels"]
                n["text_bounds_as3_global_pixels"] = [b[0], b[1] + 20, b[2], b[3] + 20]
        report = theme_verify.verify_tree(self._tree(nodes), st)
        self.assertIn("home_blade_row_stride", self._failed(report))

        st, nodes = self._home_nodes()
        for n in nodes:
            if n["text"] == "SERVER BROWSER":
                n["text_bounds_as3_global_pixels"] = [700, 225, 950, 251]
        report = theme_verify.verify_tree(self._tree(nodes), st)
        self.assertIn("home_blade_rows", self._failed(report))

    def test_theme_dvar_and_incomplete_tree_fail(self) -> None:
        st, nodes = self._home_nodes()
        report = theme_verify.verify_tree(self._tree(nodes, dvar=0), st)
        self.assertIn("theme_dvar", self._failed(report))

        issue = {"address": 123, "field": "text", "reason": "read_failed"}
        report = theme_verify.verify_tree(self._tree(nodes, complete=False, issues=[issue]), st)
        self.assertIn("completeness", self._failed(report))
        report = theme_verify.verify_tree(self._tree(nodes), st, require_complete=False)
        self.assertNotIn("completeness", self._failed(report))

    def test_viewport_client_size_mismatch_fails(self) -> None:
        st, nodes = self._home_nodes()
        tree = self._tree(nodes)
        tree["viewport_mapping"]["observed_client_size"] = [1280, 720]
        tree["viewport_mapping"]["client_size_verified"] = False
        report = theme_verify.verify_tree(tree, st)
        self.assertIn("viewport", self._failed(report))

    def test_matchselect_pills_geometry(self) -> None:
        st = self._state()
        st["content"]["pills"] = [{"x": 600, "label": "SERVERS"}, {"x": 748, "label": "CUSTOM"}]
        st["content"]["titleText"] = ""
        nodes = [self._text_node(t, [100 + i * 100, 20, 160 + i * 100, 44])
                 for i, t in enumerate(st["content"]["navTabs"])]
        nodes.append(self._text_node(st["content"]["footerText"], [24, 1042, 1424, 1070]))
        nodes.append(self._text_node("SERVERS", [606, 240, 734, 262]))
        nodes.append(self._text_node("CUSTOM", [754, 240, 882, 262]))
        report = theme_verify.verify_tree(self._tree(nodes), st, screen="matchselect")
        self.assertTrue(report["ok"], report["failed"])
        nodes[-1]["text_bounds_as3_global_pixels"] = [1000, 240, 1128, 262]
        report = theme_verify.verify_tree(self._tree(nodes), st, screen="matchselect")
        self.assertIn("matchselect_pills", self._failed(report))


if __name__ == "__main__":
    unittest.main()
