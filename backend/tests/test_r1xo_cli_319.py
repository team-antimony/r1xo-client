"""Tests for r1xo.exe --version and --connect CLI flags and R1XO_CONNECT handoff."""

import re
import subprocess
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
LAUNCHER_MAIN = ROOT / "src" / "launcher" / "main.c"
DIRECT_CONNECT = ROOT / "src" / "client" / "component" / "direct_connect.c"
BUILD_EXE = ROOT / "build" / "bin" / "Win32" / "Release" / "r1xo.exe"


class R1xoCliTests(unittest.TestCase):
    def test_source_wires_version_and_connect_handoff(self) -> None:
        main_c = LAUNCHER_MAIN.read_text(encoding="utf-8")
        self.assertIn('"--version"', main_c)
        self.assertIn('"--connect"', main_c)
        self.assertIn('"R1XO_CONNECT"', main_c)
        self.assertIn("valid_connect_target", main_c)

        dc_c = DIRECT_CONNECT.read_text(encoding="utf-8")
        self.assertIn('"R1XO_CONNECT"', dc_c)
        self.assertIn("r1xo_startup_connect_thread", dc_c)
        self.assertIn("match_join(", dc_c)

    def test_built_launcher_version_help_and_connect_validation(self) -> None:
        if not BUILD_EXE.exists():
            self.skipTest(f"built launcher not present at {BUILD_EXE}")

        ver = subprocess.run([str(BUILD_EXE), "--version"], capture_output=True, text=True, timeout=10)
        self.assertEqual(ver.returncode, 0, ver.stdout + ver.stderr)
        self.assertRegex(ver.stdout.strip(), r"^r1xo \d+\.\d+\.\d+.*\(channel=(dev|beta|release), compat=\d+\)$")

        hlp = subprocess.run([str(BUILD_EXE), "--help"], capture_output=True, text=True, timeout=10)
        self.assertEqual(hlp.returncode, 0)
        self.assertIn("--connect <ip[:port]>", hlp.stdout)
        self.assertIn("--version", hlp.stdout)

        for bad in ("bad host", "127.0.0.1:99999", "127.0.0.1:0", ":28960", "127.0.0.1:abc"):
            res = subprocess.run([str(BUILD_EXE), "--connect", bad], capture_output=True, text=True, timeout=10)
            self.assertEqual(res.returncode, 2, f"expected exit 2 for invalid --connect {bad!r}, got {res.returncode}")

        missing = subprocess.run([str(BUILD_EXE), "--connect"], capture_output=True, text=True, timeout=10)
        self.assertEqual(missing.returncode, 2)


if __name__ == "__main__":
    unittest.main()
