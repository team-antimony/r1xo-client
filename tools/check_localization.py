"""Validate an r1xo localization file (r1xo-english.txt / custom_localization.txt)
against localize.c's exact runtime parser and placeholder rules.

Checks:
  1. Valid UTF-8 with NO leading UTF-8 BOM (a BOM on line 1 corrupts the first key in localize.c).
  2. Every physical line < 8191 bytes (localize.c uses fgets(line, 8192)).
  3. Every non-empty, non-'#' line has KEY<TAB>value with a non-empty key.
  4. Zero duplicate case-insensitive keys (unless --allow-duplicates is passed).
  5. At least --min-entries valid entries.
  6. Optional --reference <localize.json>: verifies key coverage and asserts zero
     '&&1'..'&&9' placeholder bitmask mismatches (which localize.c marks skipped=1).
  7. Optional --budgets <budgets.json>: per-key visible length budgets (max_chars /
     max_line). Color codes (^0..^9, ^^) are not counted; &&1..&&9 placeholders count as
     --budget-placeholder-width characters (default 4); newlines split lines for max_line.
"""
import argparse
import json
import pathlib
import re
import sys

CJK_RE = re.compile(r"[\u4e00-\u9fff]")


def placeholders(text: str) -> int:
    mask = 0
    for i in range(len(text) - 2):
        if text[i] == "&" and text[i + 1] == "&" and "1" <= text[i + 2] <= "9":
            mask |= 1 << (ord(text[i + 2]) - ord("0"))
    return mask


def visible_metrics(text: str, placeholder_width: int = 4) -> tuple[int, int]:
    """Return (visible_chars, longest_line) for a localization value.

    Color codes (^0..^9) and tabs/CRs are ignored, ^^ counts as one literal caret,
    &&1..&&9 placeholder tokens count as placeholder_width characters, and newlines
    start a new line for longest_line.
    """
    total = 0
    line = 0
    longest = 0
    i = 0
    n = len(text)
    while i < n:
        ch = text[i]
        if ch == "^" and i + 1 < n:
            nxt = text[i + 1]
            if nxt == "^":
                total += 1
                line += 1
                i += 2
                continue
            if "0" <= nxt <= "9":
                i += 2
                continue
        if ch == "&" and i + 2 < n and text[i + 1] == "&" and "1" <= text[i + 2] <= "9":
            total += placeholder_width
            line += placeholder_width
            i += 3
            continue
        if ch == "\n":
            longest = max(longest, line)
            line = 0
            i += 1
            continue
        if ch in "\t\r":
            i += 1
            continue
        total += 1
        line += 1
        i += 1
    longest = max(longest, line)
    return total, longest


def load_budgets(path: pathlib.Path) -> dict[str, dict]:
    data = json.loads(path.read_text(encoding="utf-8"))
    keys = data.get("keys") if isinstance(data, dict) and "keys" in data else data
    out: dict[str, dict] = {}
    if isinstance(keys, dict):
        items = list(keys.items())
    elif isinstance(keys, list):
        items = [(entry.get("key"), entry) for entry in keys if isinstance(entry, dict)]
    else:
        raise ValueError("budgets file must be an object or a list of entries")
    for key, entry in items:
        if not isinstance(key, str) or not key:
            raise ValueError("budget entry has no key")
        if not isinstance(entry, dict):
            raise ValueError(f"budget entry for {key} is not an object")
        norm: dict = {"key": key, "note": entry.get("note")}
        for field in ("max_chars", "max_line"):
            val = entry.get(field)
            if val is None:
                continue
            if not isinstance(val, int) or isinstance(val, bool) or val < 0:
                raise ValueError(f"budget {key}: {field} must be a non-negative integer")
            norm[field] = val
        if "max_chars" not in norm and "max_line" not in norm:
            raise ValueError(f"budget {key}: needs max_chars and/or max_line")
        out[key.lower()] = norm
    return out


def validate_budgets(entries: dict, budgets: dict[str, dict], placeholder_width: int = 4) -> list[str]:
    errors: list[str] = []
    for klow, budget in budgets.items():
        hit = entries.get(klow)
        if hit is None:
            errors.append(f"budget key '{budget['key']}' not found in localization")
            continue
        key, val, lineno = hit
        total, longest = visible_metrics(val, placeholder_width)
        if "max_chars" in budget and total > budget["max_chars"]:
            errors.append(
                f"line {lineno}: {key}: visible chars {total} > budget {budget['max_chars']} (value: {val[:60]!r})"
            )
        if "max_line" in budget and longest > budget["max_line"]:
            errors.append(
                f"line {lineno}: {key}: longest line {longest} > budget {budget['max_line']} (value: {val[:60]!r})"
            )
    return errors


def c_unescape(text: str) -> str:
    out = []
    i = 0
    n = len(text)
    while i < n:
        if text[i] == "\\" and i + 1 < n:
            i += 1
            ch = text[i]
            out.append("\n" if ch == "n" else "\t" if ch == "t" else ch)
        else:
            out.append(text[i])
        i += 1
    return "".join(out)


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("path", type=pathlib.Path, help="Path to r1xo-english.txt")
    ap.add_argument("--min-entries", type=int, default=20000, help="Minimum required entry count")
    ap.add_argument("--allow-duplicates", action="store_true", help="Allow duplicate keys (last wins)")
    ap.add_argument("--forbid-cjk", action="store_true", help="Fail if any value still contains CJK characters")
    ap.add_argument("--reference", type=pathlib.Path, default=None, help="Optional 3.19 localize.json to check 100%% coverage & &&n placeholders")
    ap.add_argument("--budgets", type=pathlib.Path, default=None, help="Optional JSON of per-key UI length budgets (max_chars / max_line)")
    ap.add_argument("--budget-placeholder-width", type=int, default=4, help="Visible width counted for each &&1..&&9 placeholder in budget checks (default 4)")
    args = ap.parse_args(argv)

    if not args.path.is_file():
        sys.stderr.write(f"error: localization file not found: {args.path}\n")
        return 1

    raw = args.path.read_bytes()
    errors = []

    if raw.startswith(b"\xef\xbb\xbf"):
        errors.append("file starts with UTF-8 BOM (ef bb bf), which corrupts line 1's key in localize.c")

    entries = {}
    cjk_lines = []
    for lineno, bline in enumerate(raw.split(b"\n"), 1):
        if len(bline) >= 8191:
            errors.append(f"line {lineno}: length {len(bline)} >= 8191 bytes (truncated by fgets[8192] in localize.c)")
        try:
            s = bline.rstrip(b"\r").decode("utf-8", "strict")
        except UnicodeDecodeError as exc:
            errors.append(f"line {lineno}: invalid UTF-8 ({exc})")
            continue
        if not s or s.startswith("#"):
            continue
        tab = s.find("\t")
        if tab <= 0:
            errors.append(f"line {lineno}: missing TAB separator or empty key")
            continue
        key = s[:tab]
        val = c_unescape(s[tab + 1 :])
        klow = key.lower()
        if not args.allow_duplicates and klow in entries:
            prev_line = entries[klow][2]
            errors.append(f"line {lineno}: duplicate key '{key}' (previously on line {prev_line})")
        entries[klow] = (key, val, lineno)
        if args.forbid_cjk and CJK_RE.search(val):
            cjk_lines.append((lineno, key))

    if cjk_lines:
        errors.append(f"{len(cjk_lines)} entry value(s) still contain CJK characters (first: line {cjk_lines[0][0]} {cjk_lines[0][1]})")

    if len(entries) < args.min_entries:
        errors.append(f"only {len(entries)} entries parsed (expected >= {args.min_entries})")

    budget_summary = ""
    if args.budgets is not None:
        if not args.budgets.is_file():
            errors.append(f"budgets file not found: {args.budgets}")
        else:
            try:
                budgets = load_budgets(args.budgets)
            except (ValueError, json.JSONDecodeError) as exc:
                errors.append(f"budgets file invalid: {exc}")
            else:
                budget_errors = validate_budgets(entries, budgets, args.budget_placeholder_width)
                errors.extend(budget_errors)
                budget_summary = f", budgets={len(budgets)} checked, {len(budget_errors)} over"

    ref_summary = ""
    if args.reference is not None:
        if not args.reference.is_file():
            errors.append(f"reference file not found: {args.reference}")
        else:
            ref_data = json.loads(args.reference.read_text(encoding="utf-8"))
            items = list(ref_data.items()) if isinstance(ref_data, dict) else []
            missing = []
            ph_skipped = []
            for rkey, rorig in items:
                hit = entries.get(rkey.lower())
                if hit is None:
                    missing.append(rkey)
                else:
                    _, eng, lno = hit
                    if placeholders(rorig) != placeholders(eng):
                        ph_skipped.append((lno, rkey, rorig, eng))
            if missing:
                errors.append(f"{len(missing)} reference key(s) missing (first: {missing[0]})")
            if ph_skipped:
                lno, rkey, _, _ = ph_skipped[0]
                errors.append(f"{len(ph_skipped)} entry(s) skipped due to &&1..&&9 placeholder mismatch (first: line {lno} {rkey})")
            ref_summary = f", reference={len(items) - len(missing)}/{len(items)} matched, placeholder_skipped={len(ph_skipped)}"

    if errors:
        for err in errors[:25]:
            sys.stderr.write(f"error: {args.path.name}: {err}\n")
        if len(errors) > 25:
            sys.stderr.write(f"error: ... and {len(errors) - 25} more error(s)\n")
        return 1

    print(f"localization ok: {args.path.name} ({len(entries)} entries, {len(raw)} bytes{ref_summary}{budget_summary})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
