"""Verify a live r1xo-ui-inspect tree against the Extracted AS3 theme state.

Consumes the JSON written by the client command ``cx_uitree`` (component/ui_inspect.c,
build 1649370) and checks the invariants the theming workflow depends on:

* exact-image gate passed (PE header + code/data probe contract) and the tree is complete
  within its declared capture scope (no structural/text issues, not truncated);
* the viewport matrix is observed and, when the client rectangle is known, matches the
  viewport buffer size;
* ``ui_theme`` (state.dvars) equals the theme under test (``ui_theme=6`` by default);
* the expected texts extracted from the patched AS3 (``as3_sync.extract_live_theme_state``)
  are present as rendered TextField nodes (effective_visible + non-zero alpha), with
  text bounds in the AS3 pixel coordinate space;
* layout invariants: footer text inside the footer band, blade eyebrow/title inside the
  blade width, blade row labels and subtitles aligned to the blade x range with the AS3
  row stride, and switch pills inside their declared x ranges.

The reader cannot see vector fill colours (AS3 ``graphics.beginFill``) or occlusion, so
this verifies live text, visibility, alpha and geometry, not pixels. Use the previewer
screenshot or a client capture for the remaining visual check.
"""
from __future__ import annotations

import argparse
import json
import math
import os
from pathlib import Path
import sys
from typing import Any

TOOL_DIR = Path(__file__).resolve().parent
if str(TOOL_DIR) not in sys.path:
    sys.path.insert(0, str(TOOL_DIR))

import as3_sync

BUILD = 1649370
STAGE_W = 1920.0
STAGE_H = 1080.0
DEFAULT_THEME = 6


def _is_num(value: Any) -> bool:
    return isinstance(value, (int, float)) and not isinstance(value, bool) and math.isfinite(float(value))


def _is_rendered(node: dict[str, Any]) -> bool:
    return node.get("effective_visible") is True and node.get("render_candidate") is True


def _bounds(node: dict[str, Any]) -> list[float] | None:
    raw = node.get("text_bounds_as3_global_pixels")
    if isinstance(raw, list) and len(raw) == 4 and all(_is_num(v) for v in raw):
        return [float(v) for v in raw]
    return None


def walk_nodes(node: Any):
    """Yield every node dict in depth-first order."""
    if not isinstance(node, dict):
        return
    yield node
    children = node.get("children")
    if isinstance(children, list):
        for child in children:
            yield from walk_nodes(child)


class _Report:
    def __init__(self) -> None:
        self.checks: list[dict[str, Any]] = []

    def add(self, name: str, ok: bool, detail: str = "") -> bool:
        self.checks.append({"name": name, "ok": bool(ok), "detail": detail})
        return bool(ok)

    @property
    def ok(self) -> bool:
        return bool(self.checks) and all(check["ok"] for check in self.checks)

    def as_dict(self) -> dict[str, Any]:
        return {
            "ok": self.ok,
            "checks": self.checks,
            "failed": [check for check in self.checks if not check["ok"]],
        }


def _matches(nodes: list[dict[str, Any]], text: str) -> list[dict[str, Any]]:
    return [n for n in nodes if n.get("text_status") == "observed" and n.get("text") == text]


def _rendered_matches(nodes: list[dict[str, Any]], text: str) -> list[dict[str, Any]]:
    return [n for n in _matches(nodes, text) if _is_rendered(n)]


def _rendered_with_bounds(nodes: list[dict[str, Any]], text: str) -> list[tuple[dict[str, Any], list[float]]]:
    out = []
    for node in _rendered_matches(nodes, text):
        rect = _bounds(node)
        if rect is not None:
            out.append((node, rect))
    return out


def _check_texts(rep: _Report, nodes: list[dict[str, Any]], name: str, texts: list[str]) -> list[str]:
    missing, hidden = [], []
    for text in texts:
        if not text:
            continue
        hits = _matches(nodes, text)
        if not hits:
            missing.append(text)
        elif not any(_is_rendered(n) for n in hits):
            hidden.append(text)
    detail = ""
    if missing:
        detail += f"missing={missing}"
    if hidden:
        detail += (" " if detail else "") + f"not_rendered={hidden}"
    rep.add(name, not missing and not hidden, detail)
    return [text for text in texts if text and any(_is_rendered(n) for n in _matches(nodes, text))]


def _in_stage(rect: list[float], tol: float) -> bool:
    return (rect[0] >= -tol and rect[1] >= -tol and rect[2] <= STAGE_W + tol
            and rect[3] <= STAGE_H + tol and rect[0] <= rect[2] and rect[1] <= rect[3])


def _detect_screen(nodes: list[dict[str, Any]], content: dict[str, Any]) -> str:
    title = content.get("titleText")
    if isinstance(title, str) and _rendered_matches(nodes, title):
        return "home"
    pills = content.get("pills") or []
    for pill in pills:
        if isinstance(pill, dict) and _rendered_matches(nodes, str(pill.get("label", ""))):
            return "matchselect"
    return "persistent"


def verify_tree(tree: dict[str, Any], state: dict[str, Any] | None, *, theme: int = DEFAULT_THEME,
                screen: str = "auto", tolerance: float = 1.5,
                require_complete: bool = True) -> dict[str, Any]:
    """Check a cx_uitree document against extracted AS3 theme state; returns a report dict."""
    rep = _Report()
    if not isinstance(tree, dict):
        rep.add("tree", False, "tree is not a JSON object")
        return rep.as_dict()

    gate = tree.get("image_gate") if isinstance(tree.get("image_gate"), dict) else {}
    gate_ok = (tree.get("schema") == 1 and tree.get("tool") == "r1xo-ui-inspect"
               and tree.get("build") == BUILD and gate.get("ok") is True
               and isinstance(gate.get("probes_total"), int) and gate["probes_total"] > 0
               and gate.get("probes_verified") == gate.get("probes_total"))
    rep.add("image_gate", gate_ok,
            "" if gate_ok else f"schema/tool/build/gate mismatch: {gate}")

    root = tree.get("root")
    root_ok = isinstance(root, dict) and root.get("status") == "observed"
    rep.add("root_observed", root_ok, "" if root_ok else "root is null or unavailable")

    scope = tree.get("capture_scope", "full_display_tree")
    issues = [i for i in (tree.get("issues") or []) if isinstance(i, dict)]
    if require_complete:
        blocking = [i for i in issues if i.get("field") in ("root", "node", "children", "text")]
        if scope == "full_display_tree":
            complete_ok = tree.get("complete") is True
            detail = "" if complete_ok else f"complete={tree.get('complete')} issues={len(issues)}"
        else:
            complete_ok = (tree.get("visible_structure_complete") is True
                           and tree.get("visible_text_complete") is True)
            detail = "" if complete_ok else "visible structure/text incomplete"
        complete_ok = (complete_ok and tree.get("structure_complete") is True
                       and tree.get("text_complete") is True and tree.get("truncated") is False
                       and not blocking)
        if blocking and not detail:
            detail = f"blocking issues={blocking[:3]}"
        rep.add("completeness", complete_ok, detail)
    else:
        rep.add("completeness", True, "skipped (--no-require-complete)")

    vp = tree.get("viewport_mapping") if isinstance(tree.get("viewport_mapping"), dict) else {}
    vp_matrix = vp.get("stage_twips_to_event_pixels")
    vp_ok = (vp.get("status") == "observed" and isinstance(vp_matrix, list) and len(vp_matrix) == 8
             and all(_is_num(v) for v in vp_matrix)
             and isinstance(vp.get("buffer_size"), list) and len(vp["buffer_size"]) == 2
             and all(isinstance(v, int) and v > 0 for v in vp["buffer_size"]))
    detail = ""
    if vp_ok:
        client = vp.get("observed_client_size")
        if client is not None:
            if not (isinstance(client, list) and len(client) == 2
                    and client == vp["buffer_size"] and vp.get("client_size_verified") is True):
                vp_ok = False
                detail = f"client_size={client} buffer_size={vp['buffer_size']} verified={vp.get('client_size_verified')}"
        else:
            detail = "client size unavailable (dimensions only, origin never used)"
    else:
        detail = f"status={vp.get('status')} reason={vp.get('reason')}"
    rep.add("viewport", vp_ok, detail)

    state_block = tree.get("state") if isinstance(tree.get("state"), dict) else {}
    dvars = state_block.get("dvars") if isinstance(state_block.get("dvars"), list) else []
    theme_dvar = next((d for d in dvars if isinstance(d, dict) and d.get("name") == "ui_theme"), None)
    theme_ok = (isinstance(theme_dvar, dict) and theme_dvar.get("registered") is True
                and theme_dvar.get("value") == theme)
    rep.add("theme_dvar", theme_ok,
            f"ui_theme={theme_dvar.get('value') if isinstance(theme_dvar, dict) else 'missing'} expected={theme}")

    if not isinstance(state, dict) or not state.get("synced"):
        rep.add("theme_state", False, "no extracted AS3 theme state (patches directory missing)")
        return rep.as_dict()
    layout = state.get("layout") if isinstance(state.get("layout"), dict) else {}
    content = state.get("content") if isinstance(state.get("content"), dict) else {}
    if not layout or not content:
        rep.add("theme_state", False, "theme state has no layout/content")
        return rep.as_dict()
    rep.add("theme_state", True, "extracted AS3 layout/content")

    nodes = list(walk_nodes(root)) if root_ok else []
    if not root_ok:
        return rep.as_dict()

    nav_tabs = [t for t in (content.get("navTabs") or []) if isinstance(t, str) and t]
    if nav_tabs:
        seen = _check_texts(rep, nodes, "nav_tab_texts", nav_tabs)
        bad = []
        for text in seen:
            rects = _rendered_with_bounds(nodes, text)
            if not rects:
                bad.append(text)
            elif not any(_in_stage(rect, tolerance) for _, rect in rects):
                bad.append(text)
        rep.add("nav_tab_bounds", not bad and len(seen) == len(nav_tabs),
                "" if not bad and len(seen) == len(nav_tabs) else f"out_of_stage={bad}")

    footer_text = content.get("footerText")
    footer_h = layout.get("footerH")
    if isinstance(footer_text, str) and footer_text:
        _check_texts(rep, nodes, "footer_text", [footer_text])
        rects = _rendered_with_bounds(nodes, footer_text)
        if rects and _is_num(footer_h):
            top, bottom = STAGE_H - float(footer_h) - tolerance, STAGE_H + tolerance
            ok = any(r[1] >= top and r[3] <= bottom and r[0] >= -tolerance and r[2] <= STAGE_W + tolerance
                     for _, r in rects)
            rep.add("footer_bounds", ok,
                    "" if ok else f"footer band y=[{STAGE_H - footer_h}, {STAGE_H}], rects={[r for _, r in rects]}")
        else:
            rep.add("footer_bounds", False, "footer text bounds missing")

    canvas = screen
    if canvas == "auto":
        canvas = _detect_screen(nodes, content)
    rep.add("screen", True, canvas)

    if canvas == "home":
        eyebrow = content.get("eyebrowText")
        title = content.get("titleText")
        rows = [row for row in (content.get("bladeRows") or []) if isinstance(row, dict)]
        texts = []
        if isinstance(eyebrow, str) and eyebrow:
            texts.append(eyebrow)
        if isinstance(title, str) and title:
            texts.append(title)
        for row in rows:
            label, sub = row.get("label"), row.get("sub")
            if isinstance(label, str) and label:
                texts.append(label)
            if isinstance(sub, str) and sub:
                texts.append(sub)
        _check_texts(rep, nodes, "home_texts", texts)

        blade_x, blade_y = layout.get("bladeX"), layout.get("bladeY")
        blade_w = layout.get("bladeW")
        if _is_num(blade_x) and _is_num(blade_y) and _is_num(blade_w):
            x1, x2, y1 = float(blade_x), float(blade_x) + float(blade_w), float(blade_y)
            problems = []
            for name, text in (("eyebrow", eyebrow), ("title", title)):
                if not isinstance(text, str) or not text:
                    continue
                rects = _rendered_with_bounds(nodes, text)
                good = [r for _, r in rects
                        if r[0] >= x1 - tolerance and r[2] <= x2 + tolerance and r[1] >= y1 - tolerance
                        and _in_stage(r, tolerance)]
                if not good:
                    problems.append(f"{name} bounds={[r for _, r in rects]}")
            rep.add("home_blade_header_bounds", not problems,
                    "" if not problems else f"outside blade x=[{x1}, {x2}] y>={y1}: {problems}")

            ey = _rendered_with_bounds(nodes, eyebrow) if isinstance(eyebrow, str) else []
            ti = _rendered_with_bounds(nodes, title) if isinstance(title, str) else []
            order_ok = bool(ey) and bool(ti) and min(r[1] for _, r in ey) < min(r[1] for _, r in ti)
            rep.add("home_title_below_eyebrow", order_ok,
                    "" if order_ok else "title must sit below the eyebrow")

            row_h, row_gap = layout.get("rowH"), layout.get("rowGap")
            if rows and _is_num(row_h) and _is_num(row_gap):
                stride = float(row_h) + float(row_gap)
                picked_labels, picked_subs, bad_rows = [], [], []
                for row in rows:
                    label, sub = row.get("label"), row.get("sub")
                    def pick(text: str):
                        if not isinstance(text, str) or not text:
                            return None
                        cands = [r for _, r in _rendered_with_bounds(nodes, text)
                                 if r[0] >= x1 - tolerance and r[2] <= x2 + tolerance
                                 and r[1] >= y1 - tolerance and _in_stage(r, tolerance)]
                        return min(cands, key=lambda r: (r[1], r[0])) if cands else None
                    lr, sr = pick(label), pick(sub)
                    if lr is None or sr is None:
                        bad_rows.append({"label": label, "sub": sub, "label_rect": lr, "sub_rect": sr})
                        continue
                    picked_labels.append(lr)
                    picked_subs.append(sr)
                rep.add("home_blade_rows", not bad_rows,
                        "" if not bad_rows else f"rows outside blade bounds: {bad_rows}")
                if len(picked_labels) == len(rows) and len(picked_labels) >= 2:
                    deltas = [round(picked_labels[i + 1][1] - picked_labels[i][1], 3)
                              for i in range(len(picked_labels) - 1)]
                    ok = all(abs(delta - stride) <= tolerance for delta in deltas)
                    rep.add("home_blade_row_stride", ok,
                            "" if ok else f"label y deltas={deltas} expected stride={stride}")
                if len(picked_labels) == len(picked_subs) == len(rows) and rows:
                    pairs_ok = all(abs(lr[0] - sr[0]) <= tolerance and lr[1] < sr[1]
                                   for lr, sr in zip(picked_labels, picked_subs))
                    rep.add("home_blade_row_pairing", pairs_ok,
                            "" if pairs_ok else "label/subtitle x alignment or vertical order differs")

    if canvas == "matchselect":
        pills = [p for p in (content.get("pills") or []) if isinstance(p, dict)]
        pill_w = layout.get("pillW")
        if pills and _is_num(pill_w):
            bad = []
            ys = []
            for pill in pills:
                label = str(pill.get("label", ""))
                px = pill.get("x")
                if not _is_num(px) or not label:
                    continue
                rects = [r for _, r in _rendered_with_bounds(nodes, label)]
                match = [r for r in rects
                         if r[0] >= float(px) - tolerance and r[2] <= float(px) + float(pill_w) + tolerance
                         and _in_stage(r, tolerance)]
                if not match:
                    bad.append({"label": label, "x": px, "rects": rects})
                else:
                    ys.append(round(match[0][1], 3))
            rep.add("matchselect_pills", not bad,
                    "" if not bad else f"pills missing or outside x range: {bad}")
            if len(ys) >= 2:
                aligned = max(ys) - min(ys) <= tolerance
                rep.add("matchselect_pill_row", aligned,
                        "" if aligned else f"pill label y values={ys}")

    return rep.as_dict()


def _default_ui319() -> str | None:
    env = os.environ.get("R1_PRIVATE_UI319")
    if env and os.path.isdir(os.path.join(env, "patches")):
        return env
    fallback = r"D:\r1-mod\private\ui319"
    if os.path.isdir(os.path.join(fallback, "patches")):
        return fallback
    return None


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Verify a cx_uitree JSON capture against the patched AS3 theme state.")
    parser.add_argument("tree", help="path to ui-tree.json written by cx_uitree")
    parser.add_argument("--patches", default=None,
                        help="patched AS3 root (contains codo/scripts/...; default: R1_PRIVATE_UI319)")
    parser.add_argument("--codo-as3", default=None, help="retail codo_as3 reference root")
    parser.add_argument("--theme", type=int, default=DEFAULT_THEME, help="expected ui_theme (default 6)")
    parser.add_argument("--screen", choices=["auto", "home", "matchselect", "persistent"], default="auto")
    parser.add_argument("--tolerance", type=float, default=1.5, help="pixel tolerance (default 1.5)")
    parser.add_argument("--no-require-complete", action="store_true",
                        help="do not fail on incomplete captures or non-structural issues")
    parser.add_argument("--json", default=None, help="write the report JSON to this path")
    args = parser.parse_args(argv)

    with open(args.tree, encoding="utf-8") as stream:
        tree = json.load(stream)

    base = _default_ui319()
    patches = args.patches or (os.path.join(base, "patches") if base else None)
    codo_as3 = args.codo_as3 or (os.path.join(base, "codo_as3") if base else None)
    if patches and os.path.isdir(patches):
        state = as3_sync.extract_live_theme_state(patches, codo_as3 or "")
    else:
        state = {"synced": False, "sources": []}

    report = verify_tree(tree, state, theme=args.theme, screen=args.screen,
                         tolerance=args.tolerance, require_complete=not args.no_require_complete)
    for check in report["checks"]:
        print(f"{'PASS' if check['ok'] else 'FAIL'} {check['name']}" + (f": {check['detail']}" if check["detail"] else ""))
    print("RESULT:", "PASS" if report["ok"] else "FAIL")
    if args.json:
        with open(args.json, "w", encoding="utf-8", newline="\n") as stream:
            json.dump(report, stream, indent=2)
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
