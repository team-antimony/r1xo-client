"""Automated unit and HTTP API tests for the CoDOL Scaleform UI Preview Workbench."""

from __future__ import annotations

import json
import os
import struct
import sys
import threading
import unittest
import urllib.request
from http.server import ThreadingHTTPServer
from pathlib import Path

TOOL_DIR = Path(__file__).resolve().parent
if str(TOOL_DIR) not in sys.path:
    sys.path.insert(0, str(TOOL_DIR))

import gfx_parser
import iwi_decoder
import preview_server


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

    def test_api_reload(self) -> None:
        status, data = self._post("/api/reload")
        self.assertEqual(status, 200)
        payload = json.loads(data)
        self.assertTrue(payload.get("ok"))


if __name__ == "__main__":
    unittest.main()
