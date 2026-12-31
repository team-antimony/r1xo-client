"""Unit & binary-contract tests for r1xo precise FPS unlocking & CoD4 physics pacing."""

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

BACKEND_DIR = Path(__file__).resolve().parents[1]
REPO_ROOT = BACKEND_DIR.parent
COMP_DIR = REPO_ROOT / "src" / "client" / "component"
TEST_C = REPO_ROOT / "tools" / "test_r1xo_fps_pacing.c"
PACING_C = COMP_DIR / "r1xo_fps_pacing.c"
FPS_C = COMP_DIR / "fps.c"
RETAIL_EXE = Path(r"D:\CODOL_v3.19.26.22\cod319_1649370_unpacked.exe")


def _find_c_compiler():
    for name in ("gcc", "clang", "cc"):
        found = shutil.which(name)
        if found:
            return ("gnu", found)
    for candidate in (
        r"C:\Users\a\tools\llvm-mingw\bin\gcc.exe",
        r"C:\msys64\mingw32\bin\gcc.exe",
        r"C:\msys64\ucrt64\bin\gcc.exe",
    ):
        if os.path.isfile(candidate):
            return ("gnu", candidate)
    cl = shutil.which("cl")
    if cl:
        return ("msvc", cl)
    return (None, None)


def _va_to_file_offset(exe_bytes: bytes, va: int) -> int:
    """Resolve a 32-bit PE virtual address to a raw file offset."""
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


class R1xoFpsPacingTests(unittest.TestCase):
    def test_c_pacing_module_suite(self):
        self.assertTrue(PACING_C.is_file(), f"missing {PACING_C}")
        kind, compiler = _find_c_compiler()
        self.assertIsNotNone(compiler, "no C compiler found to build test_r1xo_fps_pacing.c")

        with tempfile.TemporaryDirectory(prefix="r1xo_fps_test_") as td:
            out_exe = os.path.join(td, "test_r1xo_fps_pacing.exe")
            if kind == "gnu":
                cmd = [
                    compiler,
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    f"-I{COMP_DIR}",
                    str(TEST_C),
                    str(PACING_C),
                    "-o",
                    out_exe,
                    "-lm",
                ]
            else:
                cmd = [
                    compiler,
                    "/nologo",
                    "/W4",
                    f"/I{COMP_DIR}",
                    str(TEST_C),
                    str(PACING_C),
                    f"/Fe:{out_exe}",
                ]
            build = subprocess.run(cmd, capture_output=True, text=True)
            self.assertEqual(build.returncode, 0, f"compile failed:\n{build.stdout}\n{build.stderr}")

            run = subprocess.run([out_exe], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, f"C tests failed:\n{run.stdout}\n{run.stderr}")
            self.assertIn("PASS:", run.stdout)

    def test_fps_component_hooks_and_unconditional_unlock(self):
        src = FPS_C.read_text(encoding="utf-8", errors="replace")
        self.assertIn("fps_install_319", src, "3.19 frame limiter installer missing from fps.c")
        self.assertIn("0X004FE312", src.upper(), "sub_4FE220 spin-loop hook VA 0x004FE312 missing")
        self.assertIn("0X00BE0ABA", src.upper(), "sub_BE0AA0 div-by-zero call-site VA 0x00BE0ABA missing")
        self.assertIn("r1xo_fps_pacing.h", src, "fps.c must use r1xo_fps_pacing.h")
        self.assertIn("unlock_fps_range", src, "unconditional com_maxfps range unlock missing")

    def test_retail_319_hook_site_bytes(self):
        if not RETAIL_EXE.is_file():
            self.skipTest(f"retail unpacked exe not present at {RETAIL_EXE}")
        data = RETAIL_EXE.read_bytes()

        # 0x4FE312: call 0x4F9240 (e8 29 af ff ff) + cmp dword ptr [0x849b5cc], 0 (83 3d cc b5 49 08 00)
        off_spin = _va_to_file_offset(data, 0x004FE312)
        expected_spin = bytes.fromhex("e8 29 af ff ff 83 3d cc b5 49 08 00")
        self.assertEqual(data[off_spin : off_spin + len(expected_spin)], expected_spin, "0x4FE312 bytes mismatch")

        # 0x4FE385: push 0xdc9f64 (68 64 9f dc 00) — spin-loop exit target
        off_exit = _va_to_file_offset(data, 0x004FE385)
        expected_exit = bytes.fromhex("68 64 9f dc 00 6a 00")
        self.assertEqual(data[off_exit : off_exit + len(expected_exit)], expected_exit, "0x4FE385 bytes mismatch")

        # 0xBE0ABA: call 0x4FE1F0 (e8 31 d7 91 ff) + mov ecx, eax (8b c8) + mov eax, 1000 (b8 e8 03 00 00)
        off_div = _va_to_file_offset(data, 0x00BE0ABA)
        expected_div = bytes.fromhex("e8 31 d7 91 ff 8b c8 b8 e8 03 00 00")
        self.assertEqual(data[off_div : off_div + len(expected_div)], expected_div, "0xBE0ABA bytes mismatch")


if __name__ == "__main__":
    unittest.main(verbosity=2)
