"""Unit tests for tools/check_localization.py budget mode and tools/loc_audit.py."""
from __future__ import annotations

import contextlib
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path

TOOLS_DIR = Path(__file__).resolve().parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import check_localization
import loc_audit


class TestVisibleMetrics(unittest.TestCase):
    def test_color_codes_placeholders_and_lines(self) -> None:
        # ^2/^7 ignored, ^^ is one literal caret, &&1 counts as placeholder_width (4),
        # newline splits the longest line, tab/CR ignored.
        total, longest = check_localization.visible_metrics("Press ^2&&1^7 to go\nNow ^^ ok\t!", 4)
        self.assertEqual(total, len("Press " + "####" + " to go" + "Now ^ ok!"))
        self.assertEqual(longest, len("Press #### to go"))

    def test_placeholder_width_parameter(self) -> None:
        self.assertEqual(check_localization.visible_metrics("&&1", 1), (1, 1))
        self.assertEqual(check_localization.visible_metrics("&&9 &&1", 2)[0], 5)  # 2+1+2


class TestBudgets(unittest.TestCase):
    def _entries(self) -> dict:
        return {
            "key_a": ("KEY_A", "Press ^2&&1^7: pick up", 1),
            "key_b": ("KEY_B", "Short", 2),
        }

    def test_validate_budgets(self) -> None:
        budgets = {
            "key_a": {"key": "KEY_A", "max_chars": 19, "max_line": 19},
            "key_b": {"key": "KEY_B", "max_chars": 5},
        }
        self.assertEqual(check_localization.validate_budgets(self._entries(), budgets, 4), [])
        tight = {"key_a": {"key": "KEY_A", "max_chars": 18}}
        errs = check_localization.validate_budgets(self._entries(), tight, 4)
        self.assertEqual(len(errs), 1)
        self.assertIn("visible chars 19 > budget 18", errs[0])
        missing = {"nope": {"key": "NOPE", "max_chars": 1}}
        errs = check_localization.validate_budgets(self._entries(), missing, 4)
        self.assertIn("not found", errs[0])

    def test_load_budgets_shapes(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "b.json"
            path.write_text(json.dumps({"keys": {"k": {"max_chars": 3, "note": "n"}}}), encoding="utf-8")
            loaded = check_localization.load_budgets(path)
            self.assertEqual(loaded["k"]["max_chars"], 3)
            path.write_text(json.dumps([{"key": "K", "max_line": 2}]), encoding="utf-8")
            self.assertEqual(check_localization.load_budgets(path)["k"]["max_line"], 2)
            path.write_text(json.dumps({"K": {"note": "no limit"}}), encoding="utf-8")
            with self.assertRaises(ValueError):
                check_localization.load_budgets(path)

    def test_cli_budget_pass_and_fail(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            loc = root / "loc.txt"
            loc.write_text("KEY_A\tPress ^2&&1^7: pick up\n", encoding="utf-8")
            budgets = root / "b.json"
            budgets.write_text(json.dumps({"keys": {"KEY_A": {"max_chars": 19}}}), encoding="utf-8")
            with contextlib.redirect_stdout(io.StringIO()) as out:
                rc = check_localization.main([str(loc), "--min-entries", "0", "--budgets", str(budgets)])
            self.assertEqual(rc, 0)
            self.assertIn("budgets=1 checked, 0 over", out.getvalue())

            budgets.write_text(json.dumps({"keys": {"KEY_A": {"max_chars": 18}}}), encoding="utf-8")
            with contextlib.redirect_stderr(io.StringIO()) as err:
                rc = check_localization.main([str(loc), "--min-entries", "0", "--budgets", str(budgets)])
            self.assertEqual(rc, 1)
            self.assertIn("visible chars 19 > budget 18", err.getvalue())


class TestLocAudit(unittest.TestCase):
    def test_estimate_width_px_uses_glyph_advances(self) -> None:
        font = {"emUnits": 1024, "glyphs": {"65": {"advance": 512}, "66": {"advance": 1024}}}
        # 'A' = 0.5em, 'B' = 1em at 10px -> 15px; color code and newline ignored
        self.assertEqual(loc_audit.estimate_width_px("^2AB^7\n", 10, font), 15.0)
        # &&1 placeholder counts as placeholder_width * 0.6 * font_size
        self.assertEqual(loc_audit.estimate_width_px("&&1", 10, font, 4), 24.0)
        # unknown glyph falls back to 0.56em
        self.assertEqual(loc_audit.estimate_width_px("Z", 10, font), 5.6)

    def test_collect_fields_paths_and_scale(self) -> None:
        chars = {
            1: {"id": 1, "type": "sprite", "children": [
                {"name": "myLabel", "charId": 2, "matrix": [2.0, 0.0, 0.0, 2.0, 10.0, 0.0]},
                {"name": "group", "charId": 3, "matrix": [1.0, 0.0, 0.0, 1.0, 0.0, 0.0]},
            ]},
            2: {"id": 2, "type": "text", "bounds": [0.0, 0.0, 100.0, 20.0], "fontSize": 14.0,
                "fontId": None, "fontClass": "$font_1", "autoSize": False, "wordWrap": False, "align": "left"},
            3: {"id": 3, "type": "sprite", "children": [
                {"name": "inner", "charId": 4, "matrix": [1.0, 0.0, 0.0, 1.0, 0.0, 0.0]},
            ]},
            4: {"id": 4, "type": "text", "bounds": [0.0, 0.0, 50.0, 10.0], "fontSize": 12.0,
                "fontId": None, "fontClass": "$font_1", "autoSize": True, "wordWrap": True, "align": "center"},
        }
        out: dict = {}
        loc_audit._collect_fields(chars, chars[1], "", 1.0, 1.0, out, 0, set())
        self.assertEqual(out["myLabel"][0]["width_px"], 200.0)  # bounds 100 * placement scale 2
        self.assertEqual(out["myLabel"][0]["font_size"], 14.0)
        self.assertEqual(out["group.inner"][0]["width_px"], 50.0)
        self.assertTrue(out["group.inner"][0]["auto_size"])

    def test_audit_classifies_prompt_weapon_and_missing(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "loc.txt").write_text(
                "WEAPON_CLAYMORE_PICKUP\tPress ^2&&1^7 to pick up the Claymore\n"
                "SF_WEAPON_ACCURACY\tHipfire Accuracy\n",
                encoding="utf-8",
            )
            scripts = root / "scripts"
            scripts.mkdir()
            (scripts / "hints.gsc").write_text(
                'trigger setHintString(&"WEAPON_CLAYMORE_PICKUP");\nprecacheString(&"MP_PICKUP_TI");\n',
                encoding="utf-8",
            )
            ui319 = root / "ui319"
            (ui319 / "codo_as3" / "scripts" / "codo" / "localization").mkdir(parents=True)
            (ui319 / "codo_as3" / "scripts" / "codo" / "localization" / "Dict.as").write_text(
                'package codo.localization {\n public class Dict {\n'
                '  public static const ACC:String = "@SF_WEAPON_ACCURACY";\n } }\n',
                encoding="utf-8",
            )
            (ui319 / "codo_as3" / "scripts" / "codo" / "component").mkdir(parents=True)
            (ui319 / "codo_as3" / "scripts" / "codo" / "component" / "StatsView.as").write_text(
                'package codo.component {\n import codo.localization.Dict;\n public class StatsView {\n'
                '  function f():void { this.myLabel.text = Dict.ACC; }\n } }\n',
                encoding="utf-8",
            )
            result = loc_audit.audit(root / "loc.txt", scripts, ui319, None)
            by_key = {e["key"]: e for e in result["entries"]}
            self.assertEqual(by_key["WEAPON_CLAYMORE_PICKUP"]["priority"], "P0")
            self.assertEqual(by_key["WEAPON_CLAYMORE_PICKUP"]["category"], "prompt")
            self.assertEqual(by_key["SF_WEAPON_ACCURACY"]["category"], "weapon_stat")
            self.assertEqual(by_key["SF_WEAPON_ACCURACY"]["visible_chars"], 16)
            self.assertEqual(by_key["MP_PICKUP_TI"]["status"], "missing_in_loc")
            self.assertEqual(by_key["MP_PICKUP_TI"]["priority"], "P0")
            self.assertEqual(result["summary"]["missing_in_loc"], 1)
            self.assertEqual(result["summary"]["gsc_keys"], 2)
            self.assertEqual(result["summary"]["as3_keys"], 1)

    def test_cli_writes_json_tsv_and_p0_seed(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            loc = root / "loc.txt"
            loc.write_text("WEAPON_CLAYMORE_PICKUP\tPress ^2&&1^7 to pick up the Claymore\n", encoding="utf-8")
            scripts = root / "s"
            scripts.mkdir()
            (scripts / "a.gsc").write_text('setHintString(&"WEAPON_CLAYMORE_PICKUP");\n', encoding="utf-8")
            out_json, out_tsv, p0 = root / "a.json", root / "a.tsv", root / "p0.tsv"
            with contextlib.redirect_stdout(io.StringIO()):
                rc = loc_audit.main([
                    "--loc", str(loc), "--scripts", str(scripts), "--no-gfx",
                    "--out-json", str(out_json), "--out-tsv", str(out_tsv), "--p0-out", str(p0),
                ])
            self.assertEqual(rc, 0)
            data = json.loads(out_json.read_text(encoding="utf-8"))
            self.assertEqual(data["entries"][0]["key"], "WEAPON_CLAYMORE_PICKUP")
            self.assertIn("current", out_tsv.read_text(encoding="utf-8").splitlines()[0])
            self.assertIn("proposed_en", p0.read_text(encoding="utf-8").splitlines()[0])


if __name__ == "__main__":
    unittest.main()
