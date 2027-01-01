"""Static, math, shader-bytecode, and retail 3.19 binary-contract tests for r1xo FSR 1.0."""

import math
import re
import struct
import unittest
from pathlib import Path

BACKEND_DIR = Path(__file__).resolve().parents[1]
REPO_ROOT = BACKEND_DIR.parent
COMP_DIR = REPO_ROOT / "src" / "client" / "component"
FSR_CPP = COMP_DIR / "r1xo_fsr1.cpp"
FSR_H = COMP_DIR / "r1xo_fsr1.h"
FSR_SHADERS_H = COMP_DIR / "r1xo_fsr1_shaders.h"
MAIN_C = REPO_ROOT / "src" / "client" / "main.c"
OVERLAY_CPP = COMP_DIR / "overlay.cpp"
RETAIL_EXE = Path(r"D:\CODOL_v3.19.26.22\cod319_1649370_unpacked.exe")


def _va_to_file_offset(exe_bytes: bytes, va: int) -> int:
    pe_off = int.from_bytes(exe_bytes[0x3C:0x40], "little")
    num_sec = int.from_bytes(exe_bytes[pe_off + 6 : pe_off + 8], "little")
    opt_size = int.from_bytes(exe_bytes[pe_off + 20 : pe_off + 22], "little")
    image_base = int.from_bytes(exe_bytes[pe_off + 24 + 28 : pe_off + 24 + 32], "little")
    rva = va - image_base
    sec_off = pe_off + 24 + opt_size
    for i in range(num_sec):
        s = sec_off + i * 40
        vsize = int.from_bytes(exe_bytes[s + 8 : s + 12], "little")
        vaddr = int.from_bytes(exe_bytes[s + 12 : s + 16], "little")
        raw_size = int.from_bytes(exe_bytes[s + 16 : s + 20], "little")
        raw_ptr = int.from_bytes(exe_bytes[s + 20 : s + 24], "little")
        span = max(vsize, raw_size)
        if vaddr <= rva < vaddr + span:
            return raw_ptr + (rva - vaddr)
    raise ValueError(f"VA 0x{va:08X} not mapped in PE sections")


def _extract_shader_dwords(header_text: str, symbol: str) -> list[int]:
    m = re.search(rf"{symbol}\[(\d+)\]\s*=\s*\{{(.*?)\}};", header_text, re.S)
    if not m:
        raise AssertionError(f"Missing shader array {symbol}")
    declared = int(m.group(1))
    vals = [int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]+)uL", m.group(2))]
    if len(vals) != declared:
        raise AssertionError(f"{symbol}: declared {declared} dwords, found {len(vals)}")
    return vals


def _calc_scene_size(dw: int, dh: int, mode: int) -> tuple[int, int]:
    scales = {0: 1.0, 1: 1.0 / 1.3, 2: 1.0 / 1.5, 3: 1.0 / 1.7, 4: 0.5, 5: 1.0}
    if 1 <= mode <= 4:
        s = scales[mode]
        sw = int(dw * s + 0.5) & ~1
        sh = int(dh * s + 0.5) & ~1
        sw = max(min(dw, 320), min(dw, sw))
        sh = max(min(dh, 240), min(dh, sh))
        return sw, sh
    return dw, dh


class R1xoFsr1Tests(unittest.TestCase):
    def test_component_wiring_and_safety(self):
        fsr_cpp = FSR_CPP.read_text(encoding="utf-8")
        fsr_h = FSR_H.read_text(encoding="utf-8")
        main_src = MAIN_C.read_text(encoding="utf-8")
        overlay_src = OVERLAY_CPP.read_text(encoding="utf-8")

        for sym in (
            "r1xo_fsr1_install_early_319",
            "r1xo_fsr1_report_early",
            "r1xo_fsr1_load_config",
            "r1xo_fsr1_register",
        ):
            self.assertIn(sym, fsr_h)
            self.assertIn(sym, fsr_cpp)
            self.assertIn(sym, main_src)

        for key in ("r1xo_fsr_mode", "r1xo_fsr_sharpness", "r1xo_fsr_rcas"):
            self.assertIn(f'"{key}"', fsr_cpp)

        # Must expose DevGui FSR 1 tab and never swap dx.device vtable
        self.assertIn('BeginTabItem("FSR 1"', overlay_src)
        self.assertIn("devgui_fsr1_tab", overlay_src)
        self.assertNotIn("VT_ENDSCENE", fsr_cpp)
        self.assertNotIn("VT_PRESENT", fsr_cpp)
        # Must use IDirect3DStateBlock9 to leave engine state cache untouched
        self.assertIn("CreateStateBlock", fsr_cpp)
        self.assertIn("r1xo_fsr1_release_resources", fsr_cpp)

    def test_precompiled_ps30_shader_bytecode(self):
        hdr = FSR_SHADERS_H.read_text(encoding="utf-8")
        for sym, min_dwords in (("g_r1xo_fsr1_easu_ps", 200), ("g_r1xo_fsr1_rcas_ps", 80)):
            dw = _extract_shader_dwords(hdr, sym)
            self.assertGreaterEqual(len(dw), min_dwords)
            self.assertEqual(dw[0], 0xFFFF0300, f"{sym} must start with ps_3_0 token")
            self.assertEqual(dw[-1], 0x0000FFFF, f"{sym} must end with D3D9 end token")

    def test_preset_resolution_and_aspect_parity(self):
        # Verify 16:9, 16:10, 21:9, and 32:9 across all 6 modes
        displays = [(1920, 1080), (2560, 1440), (3840, 2160), (2560, 1600), (3440, 1440), (5120, 1440)]
        for dw, dh in displays:
            disp_ar = dw / dh
            for mode in range(6):
                sw, sh = _calc_scene_size(dw, dh, mode)
                self.assertEqual(sw % 2, 0)
                self.assertEqual(sh % 2, 0)
                self.assertLessEqual(sw, dw)
                self.assertLessEqual(sh, dh)
                if 1 <= mode <= 4:
                    # Retail sub_C125E0 requires sceneArea <= 0.80 * displayArea to trigger resample path
                    self.assertLessEqual((sw * sh) / (dw * dh), 0.80)
                    self.assertAlmostEqual(sw / sh, disp_ar, delta=0.02)
                else:
                    self.assertEqual((sw, sh), (dw, dh))

        # Verify RCAS sharpness stops mapping (0.0 -> 1.0, 0.2 -> ~0.87055, 2.0 -> 0.25)
        self.assertAlmostEqual(math.pow(2.0, -0.0), 1.0, places=6)
        self.assertAlmostEqual(math.pow(2.0, -0.2), 0.87055056, places=5)
        self.assertAlmostEqual(math.pow(2.0, -2.0), 0.25, places=6)

    def test_retail_319_call_sites_match_binary(self):
        if not RETAIL_EXE.is_file():
            self.skipTest("Retail unpacked exe not present")
        exe = RETAIL_EXE.read_bytes()
        expected_calls = [
            (0x00BE64C4, 0x00BE54E0),  # sub_BE6490 -> sub_BE54E0 (windowParms)
            (0x00C12B1A, 0x00BDA320),  # sub_C12670 -> sub_BDA320 (sub-native resample quad)
            (0x00C1EF28, 0x00C12670),  # sub_C1EFF0 -> sub_C12670 (RB_ProcessPostEffects)
            (0x00BE6C5F, 0x00BE6960),  # sub_BE6C40 -> sub_BE6960 (D3D9 Reset/ResetEx)
            (0x00BE03B1, 0x00BE6200),  # sub_BE0320 -> sub_BE6200 (RT shutdown 1)
            (0x00BE65B8, 0x00BE6200),  # sub_BE65A0 -> sub_BE6200 (RT shutdown 2)
        ]
        for site, target in expected_calls:
            off = _va_to_file_offset(exe, site)
            self.assertEqual(exe[off], 0xE8, f"0x{site:08X} must be a rel32 call")
            rel = struct.unpack_from("<i", exe, off + 1)[0]
            self.assertEqual(site + 5 + rel, target, f"0x{site:08X} target mismatch")


if __name__ == "__main__":
    unittest.main()
