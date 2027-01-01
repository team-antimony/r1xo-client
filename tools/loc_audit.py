"""Static audit of English UI strings against localization usage and Scaleform fields.

Static companion to the live AS3 overflow audit. It reads the local localization table
(r1xo-english.txt), GSC &"KEY" references and AS3 "@KEY" / Dict.* references, classifies
each referenced key by surface (prompt, weapon_stat, spectator, hud, menu), computes
visible text metrics (see check_localization.visible_metrics) and, where a usage maps to
a Scaleform text field in codo.gfx/codoingame.gfx, estimates rendered width from the font
metrics already parsed by gfx_parser (per-glyph advance, emUnits, ascent/descent/leading)
and reports the overflow ratio.

Outputs (--out-json / --out-tsv / --p0-out) are local files; no game text is written into
the repository. Width estimates are approximations for ranking; the live AVM2 textWidth
audit is the authoritative check.
"""
from __future__ import annotations

import argparse
import collections
import json
import re
import sys
from pathlib import Path

TOOL_DIR = Path(__file__).resolve().parent
if str(TOOL_DIR) not in sys.path:
    sys.path.insert(0, str(TOOL_DIR))

from check_localization import CJK_RE, c_unescape, placeholders, visible_metrics

GSC_REF_RE = re.compile(r'&"([A-Za-z0-9_]+)"')
AT_KEY_RE = re.compile(r'"@([A-Za-z0-9_]+)"')
DICT_MEMBER_RE = re.compile(r"\b(Dict[A-Za-z0-9_]*)\.([A-Za-z_]\w*)\b")
DICT_CONST_RE = re.compile(
    r'\bstatic\s+const\s+([A-Za-z_]\w*)\s*:\s*String\s*=\s*"@([A-Za-z0-9_]+)"'
)
CLASS_RE = re.compile(r"\bclass\s+([A-Za-z_]\w*)(?:\s+extends\s+([A-Za-z0-9_.]+))?")
PACKAGE_RE = re.compile(r"\bpackage\s+([A-Za-z0-9_.]*)\s*\{")
TEXT_ASSIGN_RE = re.compile(
    r"((?:this\s*\.\s*)?[A-Za-z_]\w*(?:\s*\.\s*[A-Za-z_]\w*)*)\s*\.\s*text\s*="
)
TEXT_RESET_RE = re.compile(r"\btext\s*=\s*")

HINT_KEY_RE = re.compile(
    r"(PICKUP|REVIVE|HACK|DEFUSE|PLANT|INTERACT|CAREPACKAGE|HINT|HELP_|PLATFORM_REVIVE|MP_PICKUP)"
)
WEAPON_STAT_KEY_RE = re.compile(r"^SF_WEAPON_")
WEAPON_STAT_PATH_RE = re.compile(
    r"(weaponstat|weaponstatsgraph|marketplaceitemstatbar|itemstatbar|statbar|weaponstatsobj)",
    re.IGNORECASE,
)
SPECTATOR_RE = re.compile(r"spectat", re.IGNORECASE)
HUD_RE = re.compile(r"(^UI_HUD_|/hud/|codoination|hud_)", re.IGNORECASE)


def _load_loc(path: Path) -> dict[str, tuple[str, str]]:
    entries: dict[str, tuple[str, str]] = {}
    text = path.read_text(encoding="utf-8", errors="replace")
    for line in text.splitlines():
        if not line or line.startswith("#"):
            continue
        key, sep, val = line.partition("\t")
        if not sep or not key:
            continue
        entries[key.upper()] = (key, c_unescape(val))
    return entries


def _scan_gsc(root: Path) -> dict[str, list[dict]]:
    uses: dict[str, list[dict]] = collections.defaultdict(list)
    for path in sorted(root.rglob("*")):
        if path.suffix.lower() not in (".gsc", ".csc"):
            continue
        try:
            text = path.read_text(encoding="utf-8", errors="ignore")
        except OSError:
            continue
        rel = path.relative_to(root).as_posix()
        rel_low = rel.lower()
        for lineno, line in enumerate(text.splitlines(), 1):
            stripped = line.lstrip()
            if stripped.startswith("//") or stripped.startswith("*"):
                continue
            for match in GSC_REF_RE.finditer(line):
                key = match.group(1).upper()
                looks_like_hint = (
                    "hint" in line.lower()
                    or "pickup" in rel_low
                    or "hint" in rel_low
                    or bool(HINT_KEY_RE.search(key))
                )
                uses[key].append(
                    {
                        "kind": "gsc_hint" if looks_like_hint else "gsc_text",
                        "file": rel,
                        "line": lineno,
                        "snippet": line.strip()[:140],
                    }
                )
    return uses


def _scan_as3(ui319: Path, roots: tuple[str, ...] = ("patches", "codo_as3", "codoingame_as3")):
    files: list[Path] = []
    for sub in roots:
        root = ui319 / sub
        if root.is_dir():
            files.extend(sorted(root.rglob("*.as")))
    dict_defs: dict[tuple[str, str], str] = {}
    defined_keys: set[str] = set()
    file_info: dict[Path, tuple[str, str]] = {}
    raw_parent: dict[str, str | None] = {}
    class_fqns: set[str] = set()
    for path in files:
        try:
            text = path.read_text(encoding="utf-8", errors="ignore")
        except OSError:
            continue
        cls_m = CLASS_RE.search(text)
        pkg_m = PACKAGE_RE.search(text)
        cls = cls_m.group(1) if cls_m else path.stem
        pkg = pkg_m.group(1).strip(".") if pkg_m else ""
        fqn = f"{pkg}.{cls}" if pkg else cls
        file_info[path] = (cls, fqn)
        class_fqns.add(fqn)
        parent = cls_m.group(2) if cls_m else None
        raw_parent[fqn] = f"{pkg}.{parent}" if parent and "." not in parent and pkg else parent
        for m in DICT_CONST_RE.finditer(text):
            const, key = m.group(1), m.group(2).upper()
            dict_defs[(cls, const)] = key
            dict_defs.setdefault((fqn, const), key)
            defined_keys.add(key)
    parents: dict[str, str] = {}
    descendants: dict[str, list[str]] = collections.defaultdict(list)
    for fqn, parent in raw_parent.items():
        if not parent:
            continue
        if parent not in class_fqns:
            short = parent.rsplit(".", 1)[-1]
            matches = [c for c in class_fqns if c.rsplit(".", 1)[-1] == short]
            parent = matches[0] if len(matches) == 1 else parent
        parents[fqn] = parent
        descendants[parent].append(fqn)
    for fqn in list(parents):
        seen = {fqn}
        parent = parents.get(fqn)
        while parent and parent not in seen:
            seen.add(parent)
            descendants[parent].append(fqn)
            parent = parents.get(parent)

    uses: dict[str, list[dict]] = collections.defaultdict(list)
    for path in files:
        try:
            text = path.read_text(encoding="utf-8", errors="ignore")
        except OSError:
            continue
        cls, fqn = file_info.get(path, (path.stem, path.stem))
        rel = path.relative_to(ui319).as_posix()
        for lineno, line in enumerate(text.splitlines(), 1):
            stripped = line.lstrip()
            if stripped.startswith("//") or stripped.startswith("*"):
                continue
            scan_line = DICT_CONST_RE.sub("", line) if DICT_CONST_RE.search(line) else line
            found: set[str] = set()
            for m in AT_KEY_RE.finditer(scan_line):
                found.add(m.group(1).upper())
            for m in DICT_MEMBER_RE.finditer(scan_line):
                key = dict_defs.get((m.group(1), m.group(2)))
                if key:
                    found.add(key)
            if not found:
                continue
            is_text = bool(TEXT_RESET_RE.search(line)) or "localize(" in line
            kind = "as3_text" if is_text else "as3_ref"
            assign = TEXT_ASSIGN_RE.search(line)
            field = None
            if assign:
                field = re.sub(r"\s+", "", assign.group(1))
                if field.startswith("this."):
                    field = field[5:]
            for key in sorted(found):
                uses[key].append(
                    {
                        "kind": kind,
                        "file": rel,
                        "line": lineno,
                        "class": fqn,
                        "field": field,
                        "snippet": line.strip()[:140],
                    }
                )
    return uses, defined_keys, parents, descendants


def _mat_scale(matrix) -> float:
    if not isinstance(matrix, list) or len(matrix) < 4:
        return 1.0
    try:
        a, b = float(matrix[0]), float(matrix[1])
    except (TypeError, ValueError):
        return 1.0
    scale = (a * a + b * b) ** 0.5
    return scale if scale > 1e-6 else 1.0


def _collect_fields(chars, sprite, prefix, sx, sy, out, depth, seen):
    if depth > 8 or not isinstance(sprite, dict):
        return
    key = id(sprite)
    if key in seen:
        return
    seen.add(key)
    for child in sprite.get("children") or []:
        char = chars.get(child.get("charId"))
        if not isinstance(char, dict):
            continue
        name = child.get("name") or ""
        scale = _mat_scale(child.get("matrix"))
        nx, ny = sx * scale, sy * scale
        path = f"{prefix}.{name}" if prefix and name else (name or prefix)
        ctype = char.get("type")
        if ctype == "text":
            bounds = char.get("bounds")
            info = {
                "path": path,
                "name": name or char.get("varName") or "",
                "width_px": round((float(bounds[2]) - float(bounds[0])) * nx, 1) if bounds else None,
                "height_px": round((float(bounds[3]) - float(bounds[1])) * ny, 1) if bounds else None,
                "font_size": char.get("fontSize"),
                "font_id": char.get("fontId"),
                "font_class": char.get("fontClass"),
                "auto_size": bool(char.get("autoSize")),
                "word_wrap": bool(char.get("wordWrap")),
                "align": char.get("align"),
                "left_margin": char.get("leftMargin", 0),
                "right_margin": char.get("rightMargin", 0),
            }
            if info["name"]:
                out.setdefault(info["name"], []).append(info)
                if path and path != info["name"]:
                    out.setdefault(path, []).append(info)
        elif ctype == "sprite":
            _collect_fields(chars, char, path, nx, ny, out, depth + 1, seen)


def index_gfx(gfx_dir: Path):
    """Return (symbols, fonts): symbols[name][field] = [field info], fonts[(movie, id)] = font."""
    preview_dir = TOOL_DIR / "scaleform_preview"
    if str(preview_dir) not in sys.path:
        sys.path.insert(0, str(preview_dir))
    import gfx_parser  # optional dependency; only needed for field resolution

    symbols: dict[str, dict[str, list[dict]]] = {}
    short_names: dict[str, str] = {}
    fonts: dict[tuple[str, object], dict] = {}
    short_seen: set[str] = set()
    for movie in ("codo.gfx", "codoingame.gfx"):
        path = gfx_dir / movie
        if not path.is_file():
            continue
        data = gfx_parser.parse_gfx_file(str(path))
        chars = data.get("characters", {})
        for font_id, font in (data.get("fonts") or {}).items():
            fonts[(movie, font_id)] = font
        for sym, cid in (data.get("symbols") or {}).items():
            root = chars.get(cid)
            fields: dict[str, list[dict]] = {}
            if isinstance(root, dict):
                _collect_fields(chars, root, "", 1.0, 1.0, fields, 0, set())
            for infos in fields.values():
                for info in infos:
                    info["movie"] = movie
            if fields:
                symbols[sym] = fields
                short = sym.rsplit(".", 1)[-1]
                if short in short_seen:
                    short_names.pop(short, None)
                else:
                    short_seen.add(short)
                    short_names[short] = sym
    return symbols, fonts, short_names


def estimate_width_px(text: str, font_size, font, placeholder_width: int = 4) -> float | None:
    if not font_size or not text:
        return None
    fs = float(font_size)
    em = float((font or {}).get("emUnits") or 1024)
    glyphs = (font or {}).get("glyphs") or {}
    total = 0.0

    def char_width(cp: int) -> float:
        glyph = glyphs.get(str(cp)) or glyphs.get(str(cp).lower())
        if glyph and glyph.get("advance"):
            return float(glyph["advance"]) / em * fs
        return 0.56 * fs

    i = 0
    n = len(text)
    while i < n:
        ch = text[i]
        if ch == "^" and i + 1 < n:
            nxt = text[i + 1]
            if nxt == "^":
                total += char_width(ord("^"))
                i += 2
                continue
            if "0" <= nxt <= "9":
                i += 2
                continue
        if ch == "&" and i + 2 < n and text[i + 1] == "&" and "1" <= text[i + 2] <= "9":
            total += placeholder_width * 0.6 * fs
            i += 3
            continue
        if ch in "\n\r\t":
            i += 1
            continue
        total += char_width(ord(ch))
        i += 1
    return round(total, 1)


def _classify(key: str, uses: list[dict]) -> tuple[str, str]:
    files = " ".join(u.get("file", "") for u in uses)
    classes = " ".join(u.get("class", "") for u in uses)
    kinds = {u.get("kind") for u in uses}
    if "gsc_hint" in kinds or HINT_KEY_RE.search(key):
        return "P0", "prompt"
    if WEAPON_STAT_KEY_RE.search(key) or WEAPON_STAT_PATH_RE.search(files + " " + classes):
        return "P0", "weapon_stat"
    if SPECTATOR_RE.search(key) or SPECTATOR_RE.search(files + " " + classes):
        return "P1", "spectator"
    if HUD_RE.search(key) or HUD_RE.search(files):
        return "P1", "hud"
    if "gsc_text" in kinds:
        return "P1", "gsc"
    return "P2", "menu"


def _candidate_tables(symbols, short_names, cls_fqn: str, parents, descendants):
    cands: list[str] = [cls_fqn]
    cands.extend(descendants.get(cls_fqn, []))
    seen = set(cands)
    parent = cls_fqn
    while parent in parents and parents[parent] not in seen:
        parent = parents[parent]
        seen.add(parent)
        cands.append(parent)
        cands.extend(descendants.get(parent, []))
    tables = []
    table_ids = set()
    for cand in cands:
        options = [cand, cand.rsplit(".", 1)[-1]]
        mapped = short_names.get(cand.rsplit(".", 1)[-1])
        if mapped:
            options.append(mapped)
        for opt in options:
            table = symbols.get(opt)
            if table is not None and id(table) not in table_ids:
                table_ids.add(id(table))
                tables.append(table)
    return tables


def _attach_field(usage: dict, text: str, symbols, short_names, fonts, placeholder_width: int):
    field_name = usage.get("field")
    cls_fqn = usage.get("class") or ""
    if not field_name or not symbols:
        return None
    infos = []
    for table in usage.get("_tables") or []:
        for entry_key, items in table.items():
            if "." not in entry_key:
                continue  # path keys carry the nested placement path
            for info in items:
                if info.get("path") == field_name and info not in infos:
                    infos.append(info)
    if not infos and "." not in field_name:
        for table in usage.get("_tables") or []:
            for info in table.get(field_name, []):
                if info.get("path") == field_name and info not in infos:
                    infos.append(info)
    if not infos:
        return None
    best = None
    for info in infos:
        width = info.get("width_px")
        if not width or width <= 0:
            continue
        font = fonts.get((info.get("movie"), info.get("font_id")))
        est = estimate_width_px(text, info.get("font_size"), font, placeholder_width)
        if est is None:
            continue
        usable = max(float(width) - float(info.get("left_margin") or 0) - float(info.get("right_margin") or 0), 1.0)
        ratio = round(est / usable, 3)
        candidate = {
            "field": f"{info.get('movie', '')}:{info.get('path') or info.get('name')}",
            "field_width_px": width,
            "field_font_size": info.get("font_size"),
            "field_auto_size": info.get("auto_size"),
            "field_word_wrap": info.get("word_wrap"),
            "est_width_px": est,
            "overflow_ratio": ratio,
        }
        if best is None or candidate["overflow_ratio"] > best["overflow_ratio"]:
            best = candidate
    return best


def audit(
    loc_path: Path,
    scripts_dir: Path | None = None,
    ui319: Path | None = None,
    gfx_dir: Path | None = None,
    placeholder_width: int = 4,
) -> dict:
    loc = _load_loc(loc_path)
    gsc_uses: dict[str, list[dict]] = {}
    as3_uses: dict[str, list[dict]] = {}
    defined_keys: set[str] = set()
    if scripts_dir and scripts_dir.is_dir():
        gsc_uses = _scan_gsc(scripts_dir)
    parents: dict[str, str] = {}
    descendants: dict[str, list[str]] = {}
    if ui319 and ui319.is_dir():
        as3_uses, defined_keys, parents, descendants = _scan_as3(ui319)
    symbols, fonts, short_names = ({}, {}, {})
    if gfx_dir and gfx_dir.is_dir():
        try:
            symbols, fonts, short_names = index_gfx(gfx_dir)
        except Exception as exc:  # missing movie or parser failure: keep text-only audit
            sys.stderr.write(f"note: gfx field index skipped: {exc}\n")

    all_keys = set(gsc_uses) | set(as3_uses)
    entries: list[dict] = []
    for key in all_keys:
        uses = list(gsc_uses.get(key, [])) + list(as3_uses.get(key, []))
        priority, category = _classify(key, uses)
        hit = loc.get(key)
        display_key = hit[0] if hit else key
        current = hit[1] if hit else None
        if current is None:
            entries.append(
                {
                    "key": display_key,
                    "priority": priority,
                    "category": category,
                    "status": "missing_in_loc",
                    "visible_chars": None,
                    "longest_line": None,
                    "placeholders": None,
                    "has_cjk": False,
                    "current": None,
                    "est_width_px": None,
                    "field": None,
                    "field_width_px": None,
                    "overflow_ratio": None,
                    "usage_count": len(uses),
                    "sources": [f"{u['file']}:{u['line']}" for u in uses[:5]],
                }
            )
            continue
        total, longest = visible_metrics(current, placeholder_width)
        best_field = None
        for usage in uses:
            if usage.get("kind") == "as3_text":
                cls_fqn = usage.get("class") or ""
                usage = dict(usage)
                usage["_tables"] = _candidate_tables(symbols, short_names, cls_fqn, parents, descendants)
                candidate = _attach_field(usage, current, symbols, short_names, fonts, placeholder_width)
                if candidate and (best_field is None or candidate["overflow_ratio"] > best_field["overflow_ratio"]):
                    best_field = candidate
        entry = {
            "key": display_key,
            "priority": priority,
            "category": category,
            "status": "ok",
            "visible_chars": total,
            "longest_line": longest,
            "placeholders": placeholders(current),
            "has_cjk": bool(CJK_RE.search(current)),
            "current": current,
            "est_width_px": None,
            "field": None,
            "field_width_px": None,
            "overflow_ratio": None,
            "usage_count": len(uses),
            "sources": [f"{u['file']}:{u['line']}" for u in uses[:5]],
        }
        if best_field:
            entry.update(best_field)
        entries.append(entry)

    pri_rank = {"P0": 0, "P1": 1, "P2": 2}
    entries.sort(
        key=lambda e: (
            pri_rank.get(e["priority"], 3),
            0 if e["status"] == "ok" else 1,
            -(e["overflow_ratio"] or 0.0),
            -(e["visible_chars"] or 0),
            e["key"],
        )
    )
    summary = {
        "loc_keys": len(loc),
        "referenced_keys": len(all_keys),
        "gsc_keys": len(gsc_uses),
        "as3_keys": len(as3_uses),
        "defined_as3_keys": len(defined_keys),
        "missing_in_loc": sum(1 for e in entries if e["status"] == "missing_in_loc"),
        "missing_gsc": sum(1 for k in gsc_uses if k not in loc),
        "missing_as3": sum(1 for k in as3_uses if k not in loc),
        "priority_counts": dict(collections.Counter(e["priority"] for e in entries)),
        "category_counts": dict(collections.Counter(e["category"] for e in entries)),
        "field_resolved": sum(1 for e in entries if e["field"]),
        "overflowing": sum(1 for e in entries if (e["overflow_ratio"] or 0.0) > 1.0),
    }
    return {"summary": summary, "entries": entries}


def _one_line(value: str | None) -> str:
    if value is None:
        return ""
    return value.replace("\t", "\\t").replace("\r", "\\r").replace("\n", "\\n")


TSV_COLUMNS = [
    "priority",
    "category",
    "key",
    "status",
    "visible_chars",
    "longest_line",
    "est_width_px",
    "field_width_px",
    "overflow_ratio",
    "field",
    "current",
    "sources",
]
P0_COLUMNS = [
    "priority",
    "category",
    "key",
    "status",
    "visible_chars",
    "longest_line",
    "est_width_px",
    "field_width_px",
    "overflow_ratio",
    "field",
    "sources",
    "current_en",
    "proposed_en",
    "note",
]


def _write_tsv(path: Path, columns: list[str], rows: list[dict]) -> None:
    lines = ["\t".join(columns)]
    for entry in rows:
        vals = []
        for col in columns:
            if col == "current_en":
                vals.append(_one_line(entry.get("current")))
            elif col == "proposed_en" or col == "note":
                vals.append(entry.get(col, ""))
            elif col == "sources":
                vals.append(";".join(entry.get("sources") or []))
            else:
                val = entry.get(col)
                vals.append("" if val is None else str(val))
        lines.append("\t".join(vals))
    path.write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")


def _default_path(arg: str | None, env: str, fallback: str) -> Path | None:
    import os

    raw = arg or os.environ.get(env) or fallback
    if not raw:
        return None
    path = Path(raw)
    return path if path.exists() else None


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--loc", default=None, help="Path to r1xo-english.txt (localization table)")
    ap.add_argument("--scripts", default=None, help="GSC script root (overlay319) to scan for &\"KEY\"")
    ap.add_argument("--ui319", default=None, help="Private ui319 root (patches, codo_as3, codoingame_as3)")
    ap.add_argument("--gfx", default=None, help="Directory containing codo.gfx / codoingame.gfx")
    ap.add_argument("--no-gfx", action="store_true", help="Skip Scaleform field width resolution")
    ap.add_argument("--out-json", type=Path, default=None, help="Write the full audit JSON here")
    ap.add_argument("--out-tsv", type=Path, default=None, help="Write the full audit TSV here")
    ap.add_argument("--p0-out", type=Path, default=None, help="Write a P0 seed TSV (proposed_en empty) here")
    ap.add_argument("--placeholder-width", type=int, default=4, help="Visible width of an &&n placeholder (default 4)")
    ap.add_argument("--top", type=int, default=15, help="Console overflow list size (default 15)")
    args = ap.parse_args(argv)

    loc_path = _default_path(args.loc, "R1_ENGLISH", "D:/r1xo-dev/r1xo-client/client/r1xo-english.txt")
    if loc_path is None:
        sys.stderr.write("error: localization file not found (pass --loc or set R1_ENGLISH)\n")
        return 1
    scripts = _default_path(args.scripts, "R1_OVERLAY319", "D:/r1xo-dev/src/r1xo-server/scripts/overlay319")
    ui319 = _default_path(args.ui319, "R1_UI319", "D:/r1-mod/private/ui319")
    gfx = None if args.no_gfx else _default_path(args.gfx, "R1_GFX_DIR", "D:/r1-mod/build/atlas319_data/rawfiles/scaleform/default")
    if args.scripts and scripts is None:
        sys.stderr.write(f"error: scripts directory not found: {args.scripts}\n")
        return 1
    if args.ui319 and ui319 is None:
        sys.stderr.write(f"error: ui319 directory not found: {args.ui319}\n")
        return 1

    result = audit(loc_path, scripts, ui319, gfx, args.placeholder_width)
    summary, entries = result["summary"], result["entries"]
    print(
        "loc keys={loc_keys} referenced={referenced_keys} (gsc={gsc_keys} as3={as3_keys}) "
        "missing={missing_in_loc} (gsc={missing_gsc} as3={missing_as3})".format(**summary)
    )
    print("priority={} category={}".format(summary["priority_counts"], summary["category_counts"]))
    print("field_resolved={} overflowing={}".format(summary["field_resolved"], summary["overflowing"]))
    over = [e for e in entries if (e["overflow_ratio"] or 0.0) > 1.0][: args.top]
    for e in over:
        print(
            "  {:.2f}x {key} [{category}] chars={visible_chars} est={est_width_px}/{field_width_px} {field}".format(
                e["overflow_ratio"],
                key=e["key"],
                category=e["category"],
                visible_chars=e["visible_chars"],
                est_width_px=e["est_width_px"],
                field_width_px=e["field_width_px"],
                field=e["field"],
            )
        )

    if args.out_json:
        args.out_json.parent.mkdir(parents=True, exist_ok=True)
        args.out_json.write_text(json.dumps(result, ensure_ascii=False, indent=1), encoding="utf-8", newline="\n")
    if args.out_tsv:
        args.out_tsv.parent.mkdir(parents=True, exist_ok=True)
        _write_tsv(args.out_tsv, TSV_COLUMNS, entries)
    if args.p0_out:
        args.p0_out.parent.mkdir(parents=True, exist_ok=True)
        rows = []
        for e in entries:
            if e["priority"] != "P0":
                continue
            row = dict(e)
            row["current_en"] = e.get("current") or ""
            row["proposed_en"] = ""
            row["note"] = ""
            rows.append(row)
        _write_tsv(args.p0_out, P0_COLUMNS, rows)
        print(f"wrote P0 seed ({len(rows)} keys) to {args.p0_out}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
