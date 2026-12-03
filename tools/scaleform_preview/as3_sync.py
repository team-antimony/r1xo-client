"""Live AS3 <-> Scaleform Previewer parser and writer for ui_theme=6.

Extracts real layout coordinates, typography (font face + size + color),
element appearance (fill, border, alpha, accent bar widths), nav labels,
Home blade rows, and Play switcher pills directly from the patched AS3
sources so the 1920x1080 previewer live-reflects every edit on disk.
"""

from __future__ import annotations

import os
import re
from typing import Any


def _read_text(path: str) -> str:
    if not path or not os.path.isfile(path):
        return ""
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        return f.read()


def _hex6(val: str) -> str:
    v = val.strip().lower()
    if v.startswith("0x"):
        v = v[2:]
    v = v.lstrip("#")
    if len(v) == 6:
        return "#" + v.upper()
    return "#FFFFFF"


def _to_as3_hex(val: str) -> str:
    v = val.strip().lstrip("#")
    if v.lower().startswith("0x"):
        v = v[2:]
    return "0x" + v.upper().zfill(6)[:6]


def _resolve_font_expr(expr: str, font_map: dict[str, str]) -> str:
    e = expr.strip()
    if e.startswith('"') and e.endswith('"'):
        return e.strip('"')
    if e.startswith("'") and e.endswith("'"):
        return e.strip("'")
    if e.startswith("GlobalGuide."):
        key = e.split(".", 1)[1]
        if key in font_map:
            return font_map[key]
    return e


def _font_to_css(face: str) -> str:
    f = (face or "").strip()
    low = f.lower()
    if "agency" in low:
        return f"'{f}', 'Bahnschrift Condensed', 'Arial Narrow', sans-serif"
    if "fzlanting" in low or "fzzongyi" in low:
        return f"'{f}', 'Segoe UI', 'Microsoft YaHei', sans-serif"
    if f:
        return f"'{f}', 'Segoe UI', sans-serif"
    return "'Segoe UI', sans-serif"


def _parse_global_guide_fonts(codo_as3_dir: str) -> dict[str, str]:
    fonts = {
        "FONT_FACE_MEDIUM": "FZLanTingHei-R-GBK",
        "FONT_FACE_BOLD": "FZZongYi-M05S",
        "FONT_FACE_NUMBERS": "Agency FB",
        "FONT_FACE_NUMBERS_BOLD": "Agency FB Bold",
    }
    gg_path = os.path.join(codo_as3_dir, "scripts", "codo", "style", "GlobalGuide.as")
    src = _read_text(gg_path)
    for m in re.finditer(r'FONT_FACE_([A-Z_]+)\s*:\s*String\s*=\s*"([^"]+)"', src):
        fonts["FONT_FACE_" + m.group(1)] = m.group(2)
    return fonts


def _m_float(src: str, pattern: str, default: float) -> float:
    m = re.search(pattern, src)
    if not m:
        return default
    try:
        return float(m.group(1))
    except ValueError:
        return default


def _m_int(src: str, pattern: str, default: int) -> int:
    return int(round(_m_float(src, pattern, float(default))))


def _m_str(src: str, pattern: str, default: str) -> str:
    m = re.search(pattern, src)
    return m.group(1) if m else default


def _m_hex(src: str, pattern: str, default: str) -> str:
    m = re.search(pattern, src)
    return _hex6(m.group(1)) if m else default


def extract_live_theme_state(patches_dir: str, codo_as3_dir: str = "") -> dict[str, Any]:
    """Parse live layout, font, and appearance values from patched AS3 files."""
    font_map = _parse_global_guide_fonts(codo_as3_dir)

    p_persist = os.path.join(patches_dir, "codo", "scripts", "codo", "views", "PersistentView.as")
    p_home = os.path.join(patches_dir, "codo", "scripts", "codo", "views", "HomeView.as")
    p_match = os.path.join(patches_dir, "codo", "scripts", "codo", "views", "MatchSelectView.as")

    s_persist = _read_text(p_persist)
    s_home = _read_text(p_home)
    s_match = _read_text(p_match)

    # --- PersistentView (Header & Footer & Primary Nav) ---
    header_fill = _m_hex(s_persist, r"headerBar\.graphics\.beginFill\(\s*(0x[0-9A-Fa-f]+)", "#0B0E12")
    header_alpha = _m_float(s_persist, r"headerBar\.graphics\.beginFill\(\s*0x[0-9A-Fa-f]+\s*,\s*([0-9.]+)\s*\)", 0.86)
    header_h = _m_int(s_persist, r"headerBar\.graphics\.drawRect\(\s*-?\d+\s*,\s*0\s*,\s*\d+\s*,\s*(\d+)\s*\)", 68)
    header_border = _m_hex(
        s_persist,
        r"headerBar\.graphics\.drawRect\([^)]+\);\s*headerBar\.graphics\.endFill\(\);\s*headerBar\.graphics\.beginFill\(\s*(0x[0-9A-Fa-f]+)",
        "#2A323B",
    )
    header_accent_matches = re.findall(r"headerBar\.graphics\.beginFill\(\s*(0x[0-9A-Fa-f]+)", s_persist)
    accent = _hex6(header_accent_matches[2]) if len(header_accent_matches) >= 3 else "#E8A838"
    header_accent_w = _m_int(s_persist, r"headerBar\.graphics\.drawRect\(\s*0\s*,\s*0\s*,\s*(\d+)\s*,\s*\d+\s*\)", 4)

    footer_alpha = _m_float(s_persist, r"footerBar\.graphics\.beginFill\(\s*0x[0-9A-Fa-f]+\s*,\s*([0-9.]+)\s*\)", 0.82)
    footer_h = _m_int(s_persist, r"footerBar\.graphics\.drawRect\(\s*-?\d+\s*,\s*\d+\s*,\s*\d+\s*,\s*(\d+)\s*\)", 50)
    footer_text = _m_str(s_persist, r'footerTF\.text\s*=\s*"([^"]+)"', "[F6] SERVER BROWSER      [F7] STATS      [F8] DEVGUI      [~] CONSOLE      [ESC] BACK")

    footer_fmt = re.search(
        r"footerTF\.defaultTextFormat\s*=\s*new\s+TextFormat\(\s*([^,]+)\s*,\s*(\d+)\s*,\s*(0x[0-9A-Fa-f]+)\s*\)",
        s_persist,
    )
    footer_font = _resolve_font_expr(footer_fmt.group(1), font_map) if footer_fmt else font_map["FONT_FACE_MEDIUM"]
    footer_size = int(footer_fmt.group(2)) if footer_fmt else 13
    footer_color = _hex6(footer_fmt.group(3)) if footer_fmt else "#9AA5B4"

    # Extract ui_theme == 6 nav tab labels
    nav_tabs = ["HOME", "PLAY", "BARRACKS", "ARMORY"]
    m_nav_block = re.search(r'Dvar_GetInt\("ui_theme"\)\s*==\s*6\)\s*\{([^}]+)\}', s_persist)
    if m_nav_block:
        found = re.findall(r'new\s+NavigationObj\(\s*BUTTON_(?:HOME|PLAY|CAREER|INVENTORY)_INDEX\s*,\s*"([^"]+)"', m_nav_block.group(1))
        if len(found) == 4:
            nav_tabs = found

    # --- HomeView (Blade Layout, Fonts, Row Appearance & Rows) ---
    blade_x = _m_int(s_home, r"blade\.x\s*=\s*(\d+)", 72)
    blade_y = _m_int(s_home, r"blade\.y\s*=\s*(\d+)", 152)
    blade_w = _m_int(s_home, r"row\.graphics\.drawRect\(\s*0\s*,\s*0\s*,\s*(\d+)\s*,\s*\d+\s*\)", 416)
    row_h = _m_int(s_home, r"row\.graphics\.drawRect\(\s*0\s*,\s*0\s*,\s*\d+\s*,\s*(\d+)\s*\)", 64)
    row_stride = _m_int(s_home, r"row\.y\s*=\s*\d+\s*\+\s*idx\s*\*\s*(\d+)", row_h + 10)
    row_gap = max(0, row_stride - row_h)

    eyebrow_text = _m_str(s_home, r'eyebrow\.text\s*=\s*"([^"]+)"', "CALL OF DUTY: ONLINE  //  R1XO")
    title_text = _m_str(s_home, r'title\.text\s*=\s*"([^"]+)"', "MULTIPLAYER")

    eyebrow_fmt = re.search(
        r"eyebrow\.defaultTextFormat\s*=\s*new\s+TextFormat\(\s*([^,]+)\s*,\s*(\d+)\s*,\s*(0x[0-9A-Fa-f]+)\s*\)",
        s_home,
    )
    eyebrow_font = _resolve_font_expr(eyebrow_fmt.group(1), font_map) if eyebrow_fmt else font_map["FONT_FACE_MEDIUM"]
    eyebrow_size = int(eyebrow_fmt.group(2)) if eyebrow_fmt else 12
    eyebrow_color = _hex6(eyebrow_fmt.group(3)) if eyebrow_fmt else "#8C95A3"

    title_fmt = re.search(
        r"title\.defaultTextFormat\s*=\s*new\s+TextFormat\(\s*([^,]+)\s*,\s*(\d+)\s*,\s*(0x[0-9A-Fa-f]+)\s*\)",
        s_home,
    )
    title_font = _resolve_font_expr(title_fmt.group(1), font_map) if title_fmt else font_map["FONT_FACE_MEDIUM"]
    title_size = int(title_fmt.group(2)) if title_fmt else 28
    title_color = _hex6(title_fmt.group(3)) if title_fmt else "#F2F4F7"

    row_title_fmt = re.search(
        r"titleTF\.defaultTextFormat\s*=\s*new\s+TextFormat\(\s*([^,]+)\s*,\s*(\d+)\s*,\s*featured\s*\?\s*(0x[0-9A-Fa-f]+)\s*:\s*(0x[0-9A-Fa-f]+)\s*\)",
        s_home,
    )
    row_label_font = _resolve_font_expr(row_title_fmt.group(1), font_map) if row_title_fmt else font_map["FONT_FACE_MEDIUM"]
    row_label_size = int(row_title_fmt.group(2)) if row_title_fmt else 18
    text_featured = _hex6(row_title_fmt.group(3)) if row_title_fmt else "#F5C25C"
    text_primary = _hex6(row_title_fmt.group(4)) if row_title_fmt else title_color

    row_sub_fmt = re.search(
        r"subTF\.defaultTextFormat\s*=\s*new\s+TextFormat\(\s*([^,]+)\s*,\s*(\d+)\s*,\s*(0x[0-9A-Fa-f]+)\s*\)",
        s_home,
    )
    row_sub_font = _resolve_font_expr(row_sub_fmt.group(1), font_map) if row_sub_fmt else font_map["FONT_FACE_MEDIUM"]
    row_sub_size = int(row_sub_fmt.group(2)) if row_sub_fmt else 12
    text_muted = _hex6(row_sub_fmt.group(3)) if row_sub_fmt else eyebrow_color

    m_fill = re.search(
        r"var\s+fill:uint\s*=\s*hovered\s*\?\s*(0x[0-9A-Fa-f]+)\s*:\s*\(featured\s*\?\s*(0x[0-9A-Fa-f]+)\s*:\s*(0x[0-9A-Fa-f]+)\)",
        s_home,
    )
    panel_hover = _hex6(m_fill.group(1)) if m_fill else "#1A222C"
    panel_featured = _hex6(m_fill.group(2)) if m_fill else "#16140F"
    panel_fill = _hex6(m_fill.group(3)) if m_fill else "#0E1217"

    m_bdr = re.search(
        r"var\s+border:uint\s*=\s*hovered\s*\?\s*(0x[0-9A-Fa-f]+)\s*:\s*\(featured\s*\?\s*(0x[0-9A-Fa-f]+)\s*:\s*(0x[0-9A-Fa-f]+)\)",
        s_home,
    )
    if m_bdr:
        accent = _hex6(m_bdr.group(1))
    border_featured = _hex6(m_bdr.group(2)) if m_bdr else "#5C4620"
    border_color = _hex6(m_bdr.group(3)) if m_bdr else header_border

    m_alpha = re.search(r"row\.graphics\.beginFill\(\s*fill\s*,\s*hovered\s*\?\s*([0-9.]+)\s*:\s*([0-9.]+)\s*\)", s_home)
    alpha_hover = float(m_alpha.group(1)) if m_alpha else 0.94
    panel_alpha = float(m_alpha.group(2)) if m_alpha else 0.86

    m_ls = re.search(r"row\.graphics\.lineStyle\(\s*([0-9.]+)\s*,\s*border", s_home)
    border_w = float(m_ls.group(1)) if m_ls else 1.0

    m_acc_w = re.search(r"row\.graphics\.drawRect\(\s*0\s*,\s*0\s*,\s*hovered\s*\?\s*(\d+)\s*:\s*(\d+)\s*,\s*\d+\s*\)", s_home)
    accent_bar_hover_w = int(m_acc_w.group(1)) if m_acc_w else 5
    accent_bar_w = int(m_acc_w.group(2)) if m_acc_w else 3

    blade_rows = []
    for m in re.finditer(
        r'this\.addBladeRow\(\s*blade\s*,\s*[^,]+\s*,\s*"([^"]+)"\s*,\s*"([^"]+)"\s*,\s*(true|false)\s*,',
        s_home,
    ):
        blade_rows.append({
            "label": m.group(1),
            "sub": m.group(2),
            "featured": m.group(3) == "true",
        })

    # --- MatchSelectView (Switcher Pills & Server Browser) ---
    sb_x = _m_int(s_match, r"SB_PANEL_X:Number\s*=\s*(\d+)", 80)
    sb_y = _m_int(s_match, r"SB_PANEL_Y:Number\s*=\s*(\d+)", 220)
    sb_w = _m_int(s_match, r"SB_PANEL_W:Number\s*=\s*(\d+)", 1540)
    sb_h = _m_int(s_match, r"SB_PANEL_H:Number\s*=\s*(\d+)", 690)
    sb_row_h = _m_int(s_match, r"SB_ROW_H:Number\s*=\s*(\d+)", 36)

    pill_w = _m_int(s_match, r"pill\.graphics\.drawRect\(\s*0\s*,\s*0\s*,\s*(\d+)\s*,\s*\d+\s*\)", 168)
    pill_h = _m_int(s_match, r"pill\.graphics\.drawRect\(\s*0\s*,\s*0\s*,\s*\d+\s*,\s*(\d+)\s*\)", 38)
    pill_active_fill = _m_hex(s_match, r"isAct\s*\?\s*(0x[0-9A-Fa-f]+)", "#1D2834")

    pill_fmt = re.search(
        r"var\s+fmt:TextFormat\s*=\s*new\s+TextFormat\(\s*([^,]+)\s*,\s*(\d+)\s*,\s*(0x[0-9A-Fa-f]+)\s*\)",
        s_match,
    )
    pill_font = _resolve_font_expr(pill_fmt.group(1), font_map) if pill_fmt else font_map["FONT_FACE_MEDIUM"]
    pill_size = int(pill_fmt.group(2)) if pill_fmt else 14

    pills = []
    for m in re.finditer(
        r'this\.addModernSwitchPill\(\s*bar\s*,\s*(\d+)\s*,\s*[^,]+\s*,\s*"([^"]+)"',
        s_match,
    ):
        pills.append({"x": int(m.group(1)), "label": m.group(2)})

    sources = []
    for fp in (p_persist, p_home, p_match):
        if os.path.isfile(fp):
            sources.append(os.path.basename(fp))

    return {
        "synced": bool(sources),
        "sources": sources,
        "fontMap": font_map,
        "palette": {
            "accent": accent,
            "panel": panel_fill,
            "panelHover": panel_hover,
            "panelFeatured": panel_featured,
            "header": header_fill,
            "border": border_color,
            "borderFeatured": border_featured,
            "text": text_primary,
            "textFeatured": text_featured,
            "muted": text_muted,
            "footerText": footer_color,
            "pillActiveFill": pill_active_fill,
        },
        "layout": {
            "alpha": panel_alpha,
            "alphaHover": alpha_hover,
            "headerH": header_h,
            "headerAlpha": header_alpha,
            "headerAccentW": header_accent_w,
            "footerH": footer_h,
            "footerAlpha": footer_alpha,
            "bladeX": blade_x,
            "bladeY": blade_y,
            "bladeW": blade_w,
            "rowH": row_h,
            "rowGap": row_gap,
            "borderW": border_w,
            "accentBarW": accent_bar_w,
            "accentBarHoverW": accent_bar_hover_w,
            "pillW": pill_w,
            "pillH": pill_h,
            "sbX": sb_x,
            "sbY": sb_y,
            "sbW": sb_w,
            "sbH": sb_h,
            "sbRowH": sb_row_h,
        },
        "typography": {
            "fontFace": row_label_font,
            "fontCss": _font_to_css(row_label_font),
            "eyebrowFont": eyebrow_font,
            "eyebrowSize": eyebrow_size,
            "titleFont": title_font,
            "titleSize": title_size,
            "rowLabelFont": row_label_font,
            "rowLabelSize": row_label_size,
            "rowSubFont": row_sub_font,
            "rowSubSize": row_sub_size,
            "footerFont": footer_font,
            "footerSize": footer_size,
            "pillFont": pill_font,
            "pillSize": pill_size,
        },
        "content": {
            "navTabs": nav_tabs,
            "footerText": footer_text,
            "eyebrowText": eyebrow_text,
            "titleText": title_text,
            "bladeRows": blade_rows,
            "pills": pills,
        },
    }


def apply_theme_state_to_as3(patches_dir: str, payload: dict[str, Any]) -> dict[str, Any]:
    """Write edited palette, layout, and typography values back to the patched AS3 files."""
    p_persist = os.path.join(patches_dir, "codo", "scripts", "codo", "views", "PersistentView.as")
    p_home = os.path.join(patches_dir, "codo", "scripts", "codo", "views", "HomeView.as")
    p_match = os.path.join(patches_dir, "codo", "scripts", "codo", "views", "MatchSelectView.as")

    accent = _to_as3_hex(payload.get("accent", "#E8A838"))
    panel = _to_as3_hex(payload.get("panel", "#0E1217"))
    header = _to_as3_hex(payload.get("header", "#0B0E12"))
    border = _to_as3_hex(payload.get("border", "#2A323B"))
    text = _to_as3_hex(payload.get("text", "#F2F4F7"))
    muted = _to_as3_hex(payload.get("muted", "#8C95A3"))

    alpha = round(float(payload.get("alpha", 0.86)), 2)
    alpha_hover = round(min(1.0, alpha + 0.08), 2)
    header_h = int(payload.get("headerH", 68))
    footer_h = int(payload.get("footerH", 50))
    footer_y = 1080 - footer_h
    blade_x = int(payload.get("bladeX", 72))
    blade_y = int(payload.get("bladeY", 152))
    blade_w = int(payload.get("bladeW", 416))
    row_h = int(payload.get("rowH", 64))
    row_gap = int(payload.get("rowGap", 10))
    row_stride = row_h + row_gap
    border_w = round(float(payload.get("borderW", 1)), 1)
    border_w_str = str(int(border_w)) if border_w == int(border_w) else str(border_w)
    accent_bar_w = int(payload.get("accentBarW", 3))
    accent_bar_hover_w = max(accent_bar_w + 2, int(payload.get("accentBarHoverW", accent_bar_w + 2)))

    title_size = int(payload.get("titleSize", 28))
    row_label_size = int(payload.get("rowLabelSize", 18))
    row_sub_size = int(payload.get("rowSubSize", 12))
    footer_size = int(payload.get("footerSize", 13))

    font_expr = payload.get("fontExpr", "").strip()
    if font_expr in ("GlobalGuide.FONT_FACE_MEDIUM", "GlobalGuide.FONT_FACE_BOLD", "GlobalGuide.FONT_FACE_NUMBERS", "GlobalGuide.FONT_FACE_NUMBERS_BOLD"):
        as3_font = font_expr
    elif font_expr:
        as3_font = '"' + font_expr.replace('"', "") + '"'
    else:
        as3_font = None

    updated: list[str] = []

    # 1. PersistentView.as
    if os.path.isfile(p_persist):
        src = _read_text(p_persist)
        new_src = src
        new_src = re.sub(
            r"(headerBar\.graphics\.beginFill\()0x[0-9A-Fa-f]+,\s*[0-9.]+(\);\s*headerBar\.graphics\.drawRect\(-320,0,2560,)\d+(\);)",
            rf"\g<1>{header},{alpha}\g<2>{header_h}\g<3>",
            new_src,
            count=1,
        )
        new_src = re.sub(
            r"(headerBar\.graphics\.beginFill\()0x[0-9A-Fa-f]+(,1\);\s*headerBar\.graphics\.drawRect\(-320,)\d+(,2560,1\);)",
            rf"\g<1>{border}\g<2>{header_h}\g<3>",
            new_src,
            count=1,
        )
        new_src = re.sub(
            r"(headerBar\.graphics\.beginFill\()0x[0-9A-Fa-f]+(,1\);\s*headerBar\.graphics\.drawRect\(0,0,)\d+,\d+(\);)",
            rf"\g<1>{accent}\g<2>{max(2, accent_bar_w)},{header_h}\g<3>",
            new_src,
            count=1,
        )
        new_src = re.sub(
            r"(footerBar\.graphics\.beginFill\()0x[0-9A-Fa-f]+,\s*[0-9.]+(\);\s*footerBar\.graphics\.drawRect\(-320,)\d+(,2560,)\d+(\);)",
            rf"\g<1>{header},{round(max(0.4, alpha - 0.04), 2)}\g<2>{footer_y}\g<3>{footer_h}\g<4>",
            new_src,
            count=1,
        )
        new_src = re.sub(
            r"(footerBar\.graphics\.beginFill\()0x[0-9A-Fa-f]+(,1\);\s*footerBar\.graphics\.drawRect\(-320,)\d+(,2560,1\);)",
            rf"\g<1>{border}\g<2>{footer_y}\g<3>",
            new_src,
            count=1,
        )
        new_src = re.sub(
            r"(footerBar\.graphics\.beginFill\()0x[0-9A-Fa-f]+(,1\);\s*footerBar\.graphics\.drawRect\()\d+,\d+(,48,2\);)",
            rf"\g<1>{accent}\g<2>{blade_x},{footer_y}\g<3>",
            new_src,
            count=1,
        )
        new_src = re.sub(r"(footerTF\.x\s*=\s*)\d+(;)", rf"\g<1>{blade_x}\g<2>", new_src, count=1)
        new_src = re.sub(r"(footerTF\.y\s*=\s*)\d+(;)", rf"\g<1>{footer_y + max(8, (footer_h - footer_size) // 2 - 4)}\g<2>", new_src, count=1)
        if as3_font:
            new_src = re.sub(
                r"(footerTF\.defaultTextFormat\s*=\s*new\s+TextFormat\()[^,]+,\d+,0x[0-9A-Fa-f]+(\);)",
                rf"\g<1>{as3_font},{footer_size},{muted}\g<2>",
                new_src,
                count=1,
            )
        else:
            new_src = re.sub(
                r"(footerTF\.defaultTextFormat\s*=\s*new\s+TextFormat\([^,]+,)\d+,0x[0-9A-Fa-f]+(\);)",
                rf"\g<1>{footer_size},{muted}\g<2>",
                new_src,
                count=1,
            )
        if new_src != src:
            with open(p_persist, "w", encoding="utf-8", newline="\n") as f:
                f.write(new_src)
            updated.append("PersistentView.as")

    # 2. HomeView.as
    if os.path.isfile(p_home):
        src = _read_text(p_home)
        new_src = src
        new_src = re.sub(r"(blade\.x\s*=\s*)\d+(;)", rf"\g<1>{blade_x}\g<2>", new_src, count=1)
        new_src = re.sub(r"(blade\.y\s*=\s*)\d+(;)", rf"\g<1>{blade_y}\g<2>", new_src, count=1)
        new_src = re.sub(r"(eyebrow\.width\s*=\s*)\d+(;)", rf"\g<1>{blade_w}\g<2>", new_src, count=1)
        new_src = re.sub(r"(title\.width\s*=\s*)\d+(;)", rf"\g<1>{blade_w}\g<2>", new_src, count=1)
        new_src = re.sub(r"(blade\.graphics\.beginFill\()0x[0-9A-Fa-f]+(,1\);\s*blade\.graphics\.drawRect\(0,66,64,2\);)", rf"\g<1>{accent}\g<2>", new_src, count=1)
        new_src = re.sub(r"(blade\.graphics\.beginFill\()0x[0-9A-Fa-f]+(,0\.9\);\s*blade\.graphics\.drawRect\(64,67,)\d+(,1\);)", rf"\g<1>{border}\g<2>{max(64, blade_w - 64)}\g<3>", new_src, count=1)
        new_src = re.sub(
            r"(var\s+fill:uint\s*=\s*hovered\s*\?\s*0x[0-9A-Fa-f]+\s*:\s*\(featured\s*\?\s*0x[0-9A-Fa-f]+\s*:\s*)0x[0-9A-Fa-f]+(\);)",
            rf"\g<1>{panel}\g<2>",
            new_src,
            count=1,
        )
        new_src = re.sub(
            r"(var\s+border:uint\s*=\s*hovered\s*\?\s*)0x[0-9A-Fa-f]+(\s*:\s*\(featured\s*\?\s*0x[0-9A-Fa-f]+\s*:\s*)0x[0-9A-Fa-f]+(\);)",
            rf"\g<1>{accent}\g<2>{border}\g<3>",
            new_src,
            count=1,
        )
        new_src = re.sub(
            r"(row\.graphics\.beginFill\(fill,hovered\s*\?\s*)[0-9.]+(\s*:\s*)[0-9.]+(\);)",
            rf"\g<1>{alpha_hover}\g<2>{alpha}\g<3>",
            new_src,
            count=1,
        )
        new_src = re.sub(r"(row\.graphics\.lineStyle\()[0-9.]+(,border)", rf"\g<1>{border_w_str}\g<2>", new_src, count=1)
        new_src = re.sub(r"(row\.graphics\.drawRect\(0,0,)\d+,\d+(\);)", rf"\g<1>{blade_w},{row_h}\g<2>", new_src, count=1)
        new_src = re.sub(
            r"(row\.graphics\.beginFill\()0x[0-9A-Fa-f]+(,1\);\s*row\.graphics\.drawRect\(0,0,hovered\s*\?\s*)\d+(\s*:\s*)\d+(,)\d+(\);)",
            rf"\g<1>{accent}\g<2>{accent_bar_hover_w}\g<3>{accent_bar_w}\g<4>{row_h}\g<5>",
            new_src,
            count=1,
        )
        new_src = re.sub(r"(row\.y\s*=\s*86\s*\+\s*idx\s*\*\s*)\d+(;)", rf"\g<1>{row_stride}\g<2>", new_src, count=1)
        new_src = re.sub(r"(titleTF\.width\s*=\s*)\d+(;)", rf"\g<1>{max(160, blade_w - 36)}\g<2>", new_src, count=1)
        new_src = re.sub(r"(subTF\.width\s*=\s*)\d+(;)", rf"\g<1>{max(160, blade_w - 36)}\g<2>", new_src, count=1)
        if as3_font:
            new_src = re.sub(
                r"(title\.defaultTextFormat\s*=\s*new\s+TextFormat\()[^,]+,\d+,0x[0-9A-Fa-f]+(\);)",
                rf"\g<1>{as3_font},{title_size},{text}\g<2>",
                new_src,
                count=1,
            )
            new_src = re.sub(
                r"(titleTF\.defaultTextFormat\s*=\s*new\s+TextFormat\()[^,]+,\d+(,featured\s*\?\s*0x[0-9A-Fa-f]+\s*:\s*)0x[0-9A-Fa-f]+(\);)",
                rf"\g<1>{as3_font},{row_label_size}\g<2>{text}\g<3>",
                new_src,
                count=1,
            )
            new_src = re.sub(
                r"(subTF\.defaultTextFormat\s*=\s*new\s+TextFormat\()[^,]+,\d+,0x[0-9A-Fa-f]+(\);)",
                rf"\g<1>{as3_font},{row_sub_size},{muted}\g<2>",
                new_src,
                count=1,
            )
        else:
            new_src = re.sub(
                r"(title\.defaultTextFormat\s*=\s*new\s+TextFormat\([^,]+,)\d+,0x[0-9A-Fa-f]+(\);)",
                rf"\g<1>{title_size},{text}\g<2>",
                new_src,
                count=1,
            )
            new_src = re.sub(
                r"(titleTF\.defaultTextFormat\s*=\s*new\s+TextFormat\([^,]+,)\d+(,featured\s*\?\s*0x[0-9A-Fa-f]+\s*:\s*)0x[0-9A-Fa-f]+(\);)",
                rf"\g<1>{row_label_size}\g<2>{text}\g<3>",
                new_src,
                count=1,
            )
            new_src = re.sub(
                r"(subTF\.defaultTextFormat\s*=\s*new\s+TextFormat\([^,]+,)\d+,0x[0-9A-Fa-f]+(\);)",
                rf"\g<1>{row_sub_size},{muted}\g<2>",
                new_src,
                count=1,
            )
        if new_src != src:
            with open(p_home, "w", encoding="utf-8", newline="\n") as f:
                f.write(new_src)
            updated.append("HomeView.as")

    # 3. MatchSelectView.as (accent + panel + border colors in mModernBar)
    if os.path.isfile(p_match):
        src = _read_text(p_match)
        new_src = src
        new_src = re.sub(
            r"(pill\.graphics\.lineStyle\(1,isAct \|\| hov \? )0x[0-9A-Fa-f]+( : )0x[0-9A-Fa-f]+(,0\.95\);)",
            rf"\g<1>{accent}\g<2>{border}\g<3>",
            new_src,
            count=1,
        )
        new_src = re.sub(
            r"(if\(isAct \|\| hov\)\s*\{\s*pill\.graphics\.beginFill\()0x[0-9A-Fa-f]+(,1\);)",
            rf"\g<1>{accent}\g<2>",
            new_src,
            count=1,
        )
        if new_src != src:
            with open(p_match, "w", encoding="utf-8", newline="\n") as f:
                f.write(new_src)
            updated.append("MatchSelectView.as")

    return {"ok": True, "updated": updated}
