"""Regression tests for pre-0.10.0 custom match / listen server RCON and human-first round start."""

from __future__ import annotations

import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


class Pre010CustomRconTests(unittest.TestCase):
    def test_custom_server_enables_wait_for_human_inproc_and_direct(self):
        src = (ROOT / "backend" / "local_auth" / "custom_server.py").read_text(encoding="utf-8", errors="replace")
        self.assertIn("set scr_r1xo_wait_for_human 1", src)
        self.assertIn("'+set', 'scr_r1xo_wait_for_human', '1'", src)

    def test_rcon_map_clears_stale_private_overrides(self):
        src = (ROOT / "src" / "client" / "component" / "rcon.c").read_text(encoding="utf-8", errors="replace")
        m = re.search(r"static DWORD WINAPI map_thread\s*\([^)]*\)\s*\{.*?\n\}", src, re.S)
        self.assertIsNotNone(m, "map_thread not found in rcon.c")
        body = m.group(0)
        self.assertIn("g_target_override[0] = 0;", body)
        self.assertIn("g_password_override[0] = 0;", body)

    def test_own_slot_from_status_falls_back_when_ini_name_empty(self):
        src = (ROOT / "src" / "client" / "component" / "rcon.c").read_text(encoding="utf-8", errors="replace")
        m = re.search(r"static int own_slot_from_status\s*\(\s*void\s*\)\s*\{.*?\n\}", src, re.S)
        self.assertIsNotNone(m, "own_slot_from_status not found in rcon.c")
        body = m.group(0)
        self.assertIn("first_slot", body, "own_slot_from_status must fall back to first human/active slot")


if __name__ == "__main__":
    unittest.main()
