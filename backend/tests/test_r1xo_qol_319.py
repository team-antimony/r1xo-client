"""Static & binary-contract tests for r1xo 3.19 QoL and Tencent-bloat patches."""

import re
import unittest
from pathlib import Path

BACKEND_DIR = Path(__file__).resolve().parents[1]
REPO_ROOT = BACKEND_DIR.parent
COMP_DIR = REPO_ROOT / "src" / "client" / "component"
QOL_C = COMP_DIR / "r1xo_qol.c"
MENU_C = COMP_DIR / "menu_features.c"
DEVGUI_C = COMP_DIR / "devgui.c"
MAIN_C = REPO_ROOT / "src" / "client" / "main.c"
TIMESCALE_C = COMP_DIR / "timescale.c"
DVARS_TSV = REPO_ROOT / "tools" / "data" / "dvars319.tsv"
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


def _load_dvars_tsv() -> dict[str, set[int]]:
    mapping: dict[str, set[int]] = {}
    with DVARS_TSV.open(encoding="utf-8", errors="replace") as f:
        for line in f.readlines()[1:]:
            cols = line.rstrip("\r\n").split("\t")
            if len(cols) < 6 or not cols[5].startswith("0x"):
                continue
            ptr = int(cols[5], 16)
            for key in (cols[0], cols[1]):
                if key:
                    mapping.setdefault(key, set()).add(ptr)
    return mapping


class R1xoQol319Tests(unittest.TestCase):
    def test_wiring_and_safety_invariants(self):
        qol = QOL_C.read_text(encoding="utf-8")
        menu = MENU_C.read_text(encoding="utf-8")
        devgui = DEVGUI_C.read_text(encoding="utf-8")
        main_src = MAIN_C.read_text(encoding="utf-8")
        ts_src = TIMESCALE_C.read_text(encoding="utf-8")

        # Main & keep-thread wiring
        for sym in (
            "r1xo_qol_install_early_319",
            "r1xo_qol_report_early",
            "r1xo_qol_load_config",
            "r1xo_qol_register",
        ):
            self.assertIn(sym, main_src, f"main.c missing {sym}")
        self.assertIn("r1xo_qol_keep", ts_src, "timescale.c missing r1xo_qol_keep")

        # 30 FPS connecting cap (0x4FE220) must NOT be patched by r1xo_qol.c
        self.assertNotIn("0x4FE220", qol)
        self.assertNotIn("0x004FE220", qol)

        # Steam Friends TCLS_LOGON_FLAG (0x331C5C0) must NOT be written by r1xo_qol or menu_features
        self.assertNotIn("A(0x331C5C0", qol)
        self.assertNotIn("A(0x0331C5C0", qol)
        self.assertNotIn("A(0x331C5C0", menu)

        # menu_features.c buffer sized >= 1024 and exception TLog silenced
        m = re.search(r"char\s+cmd\[(\d+)\]", menu)
        self.assertIsNotNone(m, "menu_features.c missing cmd buffer")
        self.assertGreaterEqual(int(m.group(1)), 1024)
        self.assertIn("ui_enable_exception_tlog", menu)

        # DevGui exposes LOD bias dvars alongside r_dof_enable
        self.assertIn("r_lodBiasRigid", devgui)
        self.assertIn("r_lodBiasSkinned", devgui)

        # Listen-host exit triggers endgame via listen_exec("endgame\n")
        self.assertIn("listen_is_running_match", qol)
        self.assertIn('listen_exec("endgame\\n")', qol)

    def test_dvar_pointers_match_tsv(self):
        dvars = _load_dvars_tsv()
        expected = {
            # r1xo_qol.c
            "r_aspectRatio": 0x00E89B5C,
            "snd_volume": 0x08272034,
            "cg_fov": 0x01C24E24,
            "cg_fovScale": 0x01C24B10,
            "cg_fovMin": 0x01C1664C,
            "3101": 0x01C24C30,
            "r_dof_enable": 0x00E89A58,
            "r_lodBiasRigid": 0x00E89A5C,
            "r_lodBiasSkinned": 0x00E8993C,
            # menu_features.c additions
            "ui_lock_blue_diamond_deluxe": 0x0849B98C,
            "ui_lockQuestionnaire": 0x0849B964,
            "ui_lockRecruitmentBtn": 0x0849B97C,
            "ui_lockWeb": 0x0849B978,
            "ui_lock_clan": 0x0849B9A4,
            "ui_lock_bestClan": 0x0849B9A0,
            "ui_lock_purchaseRobot": 0x0849B960,
            "ui_lock_dmz_leaderboard": 0x0849B9C0,
            "ui_enable_exception_tlog": 0x07658760,
        }
        for name, ptr in expected.items():
            self.assertIn(name, dvars, f"{name} missing from dvars319.tsv")
            self.assertIn(ptr, dvars[name], f"{name} expected 0x{ptr:X}, got {dvars[name]}")

    def test_retail_binary_prologue_bytes(self):
        if not RETAIL_EXE.is_file():
            self.skipTest(f"retail binary not present: {RETAIL_EXE}")
        exe = RETAIL_EXE.read_bytes()
        expected_sites = [
            (0x00BE52F0, bytes([0xA1, 0x5C, 0x9B, 0xE8, 0x00, 0x8B, 0x40, 0x0C])),
            (0x00756EF0, bytes([0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8])),
            (0x007560C0, bytes([0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x10])),
            (0x00780200, bytes([0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8])),
            (0x004FB1D0, bytes([0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x14])),
            (0x004FB3C0, bytes([0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x24])),
            (0x005DA460, bytes([0x55, 0x8B, 0xEC, 0xB8, 0x04, 0x20, 0x00, 0x00])),
            (0x005BFAD0, bytes([0x8B, 0x0D, 0x10, 0x69, 0x30, 0x03])),
            (0x0060CF60, bytes([0x55, 0x8B, 0xEC, 0x56, 0x57, 0xBF])),
        ]
        for va, want in expected_sites:
            off = _va_to_file_offset(exe, va)
            got = exe[off : off + len(want)]
            self.assertEqual(got, want, f"VA 0x{va:08X} mismatch: got {got.hex()} want {want.hex()}")


if __name__ == "__main__":
    unittest.main()
