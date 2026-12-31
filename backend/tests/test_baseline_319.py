"""Executable regression guards for AGENTS.md §2 protected 3.19 client baselines
and recent root-caused regressions."""

import re
import sys
import unittest
from pathlib import Path

BACKEND_DIR = Path(__file__).resolve().parents[1]
REPO_ROOT = BACKEND_DIR.parent
if str(BACKEND_DIR) not in sys.path:
    sys.path.insert(0, str(BACKEND_DIR))

from local_auth import matchmaking319  # noqa: E402


def _read(rel: str) -> str:
    return (REPO_ROOT / rel).read_text(encoding="utf-8", errors="replace")


class ProtectedClientBaseline319Tests(unittest.TestCase):
    def test_tdm_war_scorelimit_contract(self):
        src = _read("backend/local_auth/matchmaking319.py")
        self.assertIn("set scr_war_scorelimit %d", src, "r1xo-client#1 protected TDM scorelimit contract missing")

    def test_zone_class_category_isolation(self):
        expected = {
            "war": "mp",
            "dom": "mp",
            "dm": "mp",
            "zm": "zm",
            "zarena": "zarena",
            "coop": "coop",
            "dmz": "dmz",
        }
        for mode, cls in expected.items():
            self.assertEqual(matchmaking319.zone_class(mode), cls, f"zone_class({mode!r}) drifted")

    def test_known_modes_include_core_modes(self):
        for mode in ("war", "dm", "dom", "sd", "zm", "zarena", "dmz", "zhunt"):
            self.assertIn(mode, matchmaking319.KNOWN_MODES, f"{mode!r} dropped from KNOWN_MODES")

    def test_lobby_inline_server_search_preserved(self):
        lobby = _read("backend/local_auth/lobby.py")
        self.assertIn("def _answer_server_search(", lobby)
        self.assertIn("2026-11-17", lobby, "§2 deliberate-code comment on _answer_server_search must remain")

    def test_compat_header_matches_docs(self):
        header = _read("src/common/compat.h")
        doc = _read("docs/COMPATIBILITY.md")
        h = re.search(r"^#define R1_COMPAT (\d+)\s*$", header, re.M)
        d = re.search(r"^\*\*r1_compat: (\d+)\*\*\s*$", doc, re.M)
        self.assertIsNotNone(h)
        self.assertIsNotNone(d)
        self.assertEqual(h.group(1), d.group(1), "R1_COMPAT out of sync with docs/COMPATIBILITY.md")

    def test_wine_iips_local_namespace_propagation(self):
        iips = _read("src/iips/main.c")
        self.assertIn('L"R1MOD_IIPS_LOCAL"', iips, "Wine/Proton Local\\ namespace propagation missing (066e8c6)")

    def test_composed_null_guard_has_test_al_al(self):
        cs = _read("src/client/component/checksum.c")
        m = re.search(r"static int patch_composed_null_319\s*\(void\)\s*\{.*?\n\}", cs, re.S)
        self.assertIsNotNone(m, "patch_composed_null_319 missing in checksum.c")
        body = m.group(0)
        self.assertIn("0x84", body, "patch_composed_null_319 must preserve 84 C0 (test al, al) (73cb609)")
        self.assertIn("0xC0", body, "patch_composed_null_319 must preserve 84 C0 (test al, al) (73cb609)")

    def test_legacy_anims_yy_idle_blend_preserved(self):
        la = _read("src/client/component/legacy_anims.c")
        m = re.search(r"change_back_stub\s*\(void\)\s*\{.*?\n\}", la, re.S)
        self.assertIsNotNone(m, "change_back_stub missing in legacy_anims.c")
        self.assertIn("mov ebx, 2", m.group(0), "0.5s YY idle blend (mov ebx, 2 -> weapAnim 1) regressed (82bec3b)")


if __name__ == "__main__":
    unittest.main(verbosity=2)
