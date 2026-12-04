"""Scaleform GFx 4 binary parser for Call of Duty: Online (.gfx / .swf).

Extracts stage header, DefineExternalImage2 (1009), DefineSubImage (1008),
DefineShape bounds + vector geometry, DefineEditText (37), DefineFont2/3
glyph outlines, DefineSprite (39) display lists (PlaceObject2/3), masks and
SymbolClass (76) mappings using only the Python standard library.
"""
import html
import os
import re
import struct
import zlib


class BitReader:
    """SWF MSB-first bit reader."""

    __slots__ = ("data", "byte_pos", "bit_pos")

    def __init__(self, data, offset=0):
        self.data = data
        self.byte_pos = offset
        self.bit_pos = 0

    def align(self):
        if self.bit_pos:
            self.byte_pos += 1
            self.bit_pos = 0

    def read_ub(self, nbits):
        val = 0
        while nbits > 0:
            if self.byte_pos >= len(self.data):
                return val << nbits
            avail = 8 - self.bit_pos
            take = nbits if nbits < avail else avail
            shift = avail - take
            mask = (1 << take) - 1
            bits = (self.data[self.byte_pos] >> shift) & mask
            val = (val << take) | bits
            self.bit_pos += take
            if self.bit_pos == 8:
                self.bit_pos = 0
                self.byte_pos += 1
            nbits -= take
        return val

    def read_sb(self, nbits):
        if nbits == 0:
            return 0
        v = self.read_ub(nbits)
        if v & (1 << (nbits - 1)):
            v -= 1 << nbits
        return v

    def read_fb(self, nbits):
        return self.read_sb(nbits) / 65536.0

    def read_ui16(self):
        """Byte-aligned SWF UI16 field (little-endian)."""
        self.align()
        if self.byte_pos + 2 > len(self.data):
            self.byte_pos = len(self.data)
            return 0
        val = struct.unpack_from("<H", self.data, self.byte_pos)[0]
        self.byte_pos += 2
        return val

    def read_rect(self):
        self.align()
        nbits = self.read_ub(5)
        xmin = self.read_sb(nbits) / 20.0
        xmax = self.read_sb(nbits) / 20.0
        ymin = self.read_sb(nbits) / 20.0
        ymax = self.read_sb(nbits) / 20.0
        self.align()
        return [xmin, ymin, xmax, ymax]

    def read_matrix(self):
        self.align()
        a = 1.0
        d = 1.0
        b = 0.0
        c = 0.0
        if self.read_ub(1):
            nb = self.read_ub(5)
            a = self.read_fb(nb)
            d = self.read_fb(nb)
        if self.read_ub(1):
            nb = self.read_ub(5)
            b = self.read_fb(nb)
            c = self.read_fb(nb)
        nb_t = self.read_ub(5)
        tx = self.read_sb(nb_t) / 20.0
        ty = self.read_sb(nb_t) / 20.0
        self.align()
        return [round(a, 5), round(b, 5), round(c, 5), round(d, 5), round(tx, 2), round(ty, 2)]

    def read_cxform(self, with_alpha=True):
        self.align()
        has_add = self.read_ub(1)
        has_mul = self.read_ub(1)
        nb = self.read_ub(4)
        mr, mg, mb, ma = 1.0, 1.0, 1.0, 1.0
        ar, ag, ab, aa = 0, 0, 0, 0
        if has_mul:
            mr = self.read_sb(nb) / 256.0
            mg = self.read_sb(nb) / 256.0
            mb = self.read_sb(nb) / 256.0
            if with_alpha:
                ma = self.read_sb(nb) / 256.0
        if has_add:
            ar = self.read_sb(nb)
            ag = self.read_sb(nb)
            ab = self.read_sb(nb)
            if with_alpha:
                aa = self.read_sb(nb)
        self.align()
        return [round(mr, 3), round(mg, 3), round(mb, 3), round(ma, 3), ar, ag, ab, aa]


def _decode_swf(raw):
    for enc in ("utf-8", "gbk"):
        try:
            return raw.decode(enc)
        except UnicodeDecodeError:
            pass
    return raw.decode("latin-1")


def _read_cstr(data, pos):
    end = data.find(b"\x00", pos)
    if end < 0:
        return _decode_swf(data[pos:]), len(data)
    return _decode_swf(data[pos:end]), end + 1


def _iter_tags(buf, start=0):
    pos = start
    end = len(buf)
    while pos + 2 <= end:
        hdr = struct.unpack_from("<H", buf, pos)[0]
        pos += 2
        tag = hdr >> 6
        tlen = hdr & 0x3F
        if tlen == 0x3F:
            if pos + 4 > end:
                break
            tlen = struct.unpack_from("<I", buf, pos)[0]
            pos += 4
        if pos + tlen > end:
            break
        yield tag, buf[pos : pos + tlen]
        pos += tlen
        if tag == 0:
            break


def _parse_place_object2(data):
    if len(data) < 3:
        return None
    flags = data[0]
    depth = struct.unpack_from("<H", data, 1)[0]
    pos = 3
    has_actions = bool(flags & 0x80)
    has_clip_depth = bool(flags & 0x40)
    has_name = bool(flags & 0x20)
    has_ratio = bool(flags & 0x10)
    has_cxform = bool(flags & 0x08)
    has_matrix = bool(flags & 0x04)
    has_char = bool(flags & 0x02)
    move = bool(flags & 0x01)

    char_id = None
    if has_char and pos + 2 <= len(data):
        char_id = struct.unpack_from("<H", data, pos)[0]
        pos += 2

    matrix = [1.0, 0.0, 0.0, 1.0, 0.0, 0.0]
    cxform = None
    if has_matrix or has_cxform:
        br = BitReader(data, pos)
        if has_matrix:
            matrix = br.read_matrix()
        if has_cxform:
            cxform = br.read_cxform(True)
        pos = br.byte_pos

    ratio = None
    if has_ratio and pos + 2 <= len(data):
        ratio = struct.unpack_from("<H", data, pos)[0]
        pos += 2
    name = ""
    if has_name and pos < len(data):
        name, pos = _read_cstr(data, pos)
    clip_depth = 0
    if has_clip_depth and pos + 2 <= len(data):
        clip_depth = struct.unpack_from("<H", data, pos)[0]
        pos += 2

    return {
        "depth": depth,
        "move": move,
        "charId": char_id,
        "matrix": matrix,
        "cxform": cxform,
        "ratio": ratio,
        "name": name,
        "clipDepth": clip_depth,
        "hasActions": has_actions,
        "hasChar": has_char,
        "hasMatrix": has_matrix,
        "hasCxform": has_cxform,
        "hasName": has_name,
        "hasRatio": has_ratio,
        "hasClipDepth": has_clip_depth,
    }


def _parse_place_object3(data):
    if len(data) < 4:
        return None
    flags1 = data[0]
    flags2 = data[1]
    depth = struct.unpack_from("<H", data, 2)[0]
    pos = 4
    has_clip_depth = bool(flags1 & 0x40)
    has_name = bool(flags1 & 0x20)
    has_ratio = bool(flags1 & 0x10)
    has_cxform = bool(flags1 & 0x08)
    has_matrix = bool(flags1 & 0x04)
    has_char = bool(flags1 & 0x02)
    move = bool(flags1 & 0x01)
    has_filter_list = bool(flags2 & 0x01)
    has_blend_mode = bool(flags2 & 0x02)
    has_cache_as_bitmap = bool(flags2 & 0x04)
    has_class_name = bool(flags2 & 0x08)
    has_visible = bool(flags2 & 0x20)

    class_name = ""
    if has_class_name and pos < len(data):
        class_name, pos = _read_cstr(data, pos)

    char_id = None
    if has_char and pos + 2 <= len(data):
        char_id = struct.unpack_from("<H", data, pos)[0]
        pos += 2

    matrix = [1.0, 0.0, 0.0, 1.0, 0.0, 0.0]
    cxform = None
    if has_matrix or has_cxform:
        br = BitReader(data, pos)
        if has_matrix:
            matrix = br.read_matrix()
        if has_cxform:
            cxform = br.read_cxform(True)
        pos = br.byte_pos

    ratio = None
    if has_ratio and pos + 2 <= len(data):
        ratio = struct.unpack_from("<H", data, pos)[0]
        pos += 2
    name = ""
    if has_name and pos < len(data):
        name, pos = _read_cstr(data, pos)
    clip_depth = 0
    if has_clip_depth and pos + 2 <= len(data):
        clip_depth = struct.unpack_from("<H", data, pos)[0]
        pos += 2

    blend_mode = None
    visible = None
    if has_filter_list and pos < len(data):
        filter_len = data[pos]
        pos += 1 + filter_len
    if has_blend_mode and pos < len(data):
        blend_mode = data[pos]
        pos += 1
    if has_cache_as_bitmap and pos < len(data):
        pos += 1
    if has_visible and pos < len(data):
        visible = data[pos]
        pos += 1

    return {
        "depth": depth,
        "move": move,
        "charId": char_id,
        "matrix": matrix,
        "cxform": cxform,
        "ratio": ratio,
        "name": name,
        "className": class_name,
        "clipDepth": clip_depth,
        "blendMode": blend_mode,
        "visible": visible,
        "hasChar": has_char,
        "hasMatrix": has_matrix,
        "hasCxform": has_cxform,
        "hasName": has_name,
        "hasRatio": has_ratio,
        "hasClipDepth": has_clip_depth,
    }


_TAG_RE = re.compile(r"<[^>]+>")
_ATTR_RE = re.compile(r'([\w-]+)\s*=\s*"([^"]*)"')
_FONT_RE = re.compile(r"<font\b([^>]*)>(.*?)</font>", re.S | re.I)
_P_RE = re.compile(r"<p\b([^>]*)>(.*?)</p>", re.S | re.I)


def _tag_attrs(text):
    return dict(_ATTR_RE.findall(text))


def _plain_text(markup):
    return html.unescape(_TAG_RE.sub("", markup or ""))


def _run(text, size, color, face, bold, spacing):
    return {
        "text": text,
        "size": size,
        "color": color,
        "face": face,
        "bold": bold,
        "spacing": spacing,
    }


def parse_text_markup(markup, default_size, default_color, default_face="", default_align="left"):
    """Parse the HTML subset used by CoDOL text fields into paragraph runs."""
    if not markup:
        return []
    parts = _P_RE.findall(markup)
    if not parts:
        parts = [("", markup)]
    paragraphs = []
    for pattrs, body in parts:
        align = _tag_attrs(pattrs).get("align", default_align)
        runs = []
        pos = 0
        for match in _FONT_RE.finditer(body):
            pre = _plain_text(body[pos : match.start()])
            if pre:
                runs.append(_run(pre, default_size, default_color, default_face, False, 0.0))
            attrs = _tag_attrs(match.group(1))
            inner = match.group(2)
            bold = "<b>" in inner.lower()
            text = _plain_text(inner)
            try:
                size = float(attrs.get("size", default_size))
            except ValueError:
                size = default_size
            color = attrs.get("color", default_color)
            face = attrs.get("face", default_face)
            try:
                spacing = float(attrs.get("letterSpacing", 0.0))
            except ValueError:
                spacing = 0.0
            if text:
                runs.append(_run(text, size, color, face, bold, spacing))
            pos = match.end()
        tail = _plain_text(body[pos:])
        if tail:
            runs.append(_run(tail, default_size, default_color, default_face, False, 0.0))
        if not runs:
            plain = _plain_text(body)
            if plain:
                runs.append(_run(plain, default_size, default_color, default_face, False, 0.0))
        paragraphs.append({"align": align or default_align, "runs": runs})
    return paragraphs


def _parse_edit_text(data):
    if len(data) < 6:
        return None
    char_id = struct.unpack_from("<H", data, 0)[0]
    br = BitReader(data, 2)
    bounds = br.read_rect()
    pos = br.byte_pos
    if pos + 2 > len(data):
        return {"id": char_id, "type": "text", "bounds": bounds}
    flags1 = data[pos]
    flags2 = data[pos + 1]
    pos += 2
    has_text = bool(flags1 & 0x80)
    word_wrap = bool(flags1 & 0x40)
    multiline = bool(flags1 & 0x20)
    password = bool(flags1 & 0x10)
    read_only = bool(flags1 & 0x08)
    has_color = bool(flags1 & 0x04)
    has_max_len = bool(flags1 & 0x02)
    has_font = bool(flags1 & 0x01)
    has_font_class = bool(flags2 & 0x80)
    auto_size = bool(flags2 & 0x40)
    has_layout = bool(flags2 & 0x20)
    border = bool(flags2 & 0x08)
    html = bool(flags2 & 0x02)
    use_outlines = bool(flags2 & 0x01)

    font_size = 16.0
    font_id = None
    font_class = ""
    color = "#F2F4F7"
    color_alpha = 255
    align = "left"
    left_margin = right_margin = indent = leading = 0
    if has_font and pos + 2 <= len(data):
        font_id = struct.unpack_from("<H", data, pos)[0]
        pos += 2
    if has_font_class and pos < len(data):
        font_class, pos = _read_cstr(data, pos)
    # Scaleform emits FontHeight whenever a font is selected, including the
    # font-class path where HasFont itself is clear.
    if (has_font or has_font_class) and pos + 2 <= len(data):
        font_size = round(struct.unpack_from("<H", data, pos)[0] / 20.0, 1)
        pos += 2
    if has_color and pos + 4 <= len(data):
        r, g, b, _a = data[pos : pos + 4]
        color = "#{:02X}{:02X}{:02X}".format(r, g, b)
        color_alpha = _a
        pos += 4
    if has_max_len:
        pos += 2
    if has_layout and pos + 9 <= len(data):
        al = data[pos]
        align = ("left", "right", "center", "justify")[al] if al < 4 else "left"
        left_margin = struct.unpack_from("<H", data, pos + 1)[0] / 20.0
        right_margin = struct.unpack_from("<H", data, pos + 3)[0] / 20.0
        indent = struct.unpack_from("<H", data, pos + 5)[0] / 20.0
        leading = struct.unpack_from("<H", data, pos + 7)[0] / 20.0
        pos += 9
    var_name = ""
    if pos < len(data):
        var_name, pos = _read_cstr(data, pos)
    initial_text = ""
    if has_text and pos < len(data):
        initial_text, pos = _read_cstr(data, pos)
    paragraphs = parse_text_markup(initial_text, font_size, color, font_class, align)
    return {
        "id": char_id,
        "type": "text",
        "bounds": bounds,
        "fontSize": font_size,
        "fontId": font_id,
        "fontClass": font_class,
        "color": color,
        "align": align,
        "colorAlpha": color_alpha,
        "leftMargin": left_margin,
        "rightMargin": right_margin,
        "indent": indent,
        "leading": leading,
        "wordWrap": word_wrap,
        "multiline": multiline,
        "password": password,
        "readOnly": read_only,
        "autoSize": auto_size,
        "border": border,
        "html": html,
        "useOutlines": use_outlines,
        "varName": var_name,
        "htmlText": initial_text,
        "text": _plain_text(initial_text),
        "textRuns": paragraphs,
    }


def _read_rgba(br, with_alpha):
    r = br.read_ub(8)
    g = br.read_ub(8)
    b = br.read_ub(8)
    a = br.read_ub(8) if with_alpha else 255
    return [r, g, b, a]


def _read_gradient(br, with_alpha):
    br.align()
    spread = br.read_ub(2)
    interp = br.read_ub(2)
    count = br.read_ub(4)
    stops = []
    for _ in range(count):
        ratio = br.read_ub(8)
        stops.append([ratio] + _read_rgba(br, with_alpha))
    return {"spread": spread, "interpolation": interp, "stops": stops}


def _read_fill_style(br, with_alpha):
    ftype = br.read_ub(8)
    if ftype == 0x00:
        return {"kind": "solid", "color": _read_rgba(br, with_alpha)}
    if ftype in (0x10, 0x12, 0x13):
        matrix = br.read_matrix()
        style = {
            "kind": "linear" if ftype == 0x10 else ("radial" if ftype == 0x12 else "focal"),
            "matrix": matrix,
            "gradient": _read_gradient(br, with_alpha),
        }
        if ftype == 0x13:
            style["focalPoint"] = round(br.read_ui16() / 256.0, 3)
        return style
    if ftype in (0x40, 0x41, 0x42, 0x43):
        return {
            "kind": "bitmap",
            "imageId": br.read_ui16(),
            "matrix": br.read_matrix(),
            "repeat": bool(ftype & 0x01),
        }
    return {"kind": "unsupported", "fillType": ftype}


def _read_fill_styles(br, with_alpha):
    count = br.read_ub(8)
    if count == 0xFF:
        count = br.read_ub(16)
    return [_read_fill_style(br, with_alpha) for _ in range(count)]


def _read_line_style(br, with_alpha, shape4):
    style = {"width": round(br.read_ui16() / 20.0, 2)}
    if shape4:
        style["startCap"] = br.read_ub(2)
        style["join"] = br.read_ub(2)
        has_fill = bool(br.read_ub(1))
        style["noHScale"] = bool(br.read_ub(1))
        style["noVScale"] = bool(br.read_ub(1))
        style["pixelHinting"] = bool(br.read_ub(1))
        br.read_ub(5)
        style["noClose"] = bool(br.read_ub(1))
        style["endCap"] = br.read_ub(2)
        if style["join"] == 2:
            style["miterLimit"] = round(br.read_ui16() / 256.0, 2)
        if has_fill:
            style["fill"] = _read_fill_style(br, with_alpha)
        else:
            style["color"] = _read_rgba(br, with_alpha)
    else:
        style["color"] = _read_rgba(br, with_alpha)
    return style


def _read_line_styles(br, with_alpha, shape4):
    count = br.read_ub(8)
    if count == 0xFF:
        count = br.read_ub(16)
    return [_read_line_style(br, with_alpha, shape4) for _ in range(count)]


def _parse_shape_records(data, pos, with_alpha, shape4):
    """Parse SHAPEWITHSTYLE into fill/line style tables and subpath commands."""
    br = BitReader(data, pos)
    fills = _read_fill_styles(br, with_alpha)
    lines = _read_line_styles(br, with_alpha, shape4)
    num_fill = br.read_ub(4)
    num_line = br.read_ub(4)
    total = len(data)
    paths = []
    cur = None
    x = y = 0.0
    fill0 = fill1 = line = -1
    fill_offset = line_offset = 0
    while br.byte_pos < total and len(paths) < 20000:
        if br.read_ub(1):  # edge record
            straight = br.read_ub(1)
            nbits = br.read_ub(4) + 2
            if straight:
                general = br.read_ub(1)
                if general:
                    x += br.read_sb(nbits) / 20.0
                    y += br.read_sb(nbits) / 20.0
                elif br.read_ub(1):  # vertical
                    y += br.read_sb(nbits) / 20.0
                else:  # horizontal
                    x += br.read_sb(nbits) / 20.0
                if cur is None:
                    cur = {"f0": fill0, "f1": fill1, "line": line,
                           "cmds": [[0, round(x, 2), round(y, 2)]]}
                    paths.append(cur)
                else:
                    cur["cmds"].append([1, round(x, 2), round(y, 2)])
            else:
                cx = x + br.read_sb(nbits) / 20.0
                cy = y + br.read_sb(nbits) / 20.0
                x = cx + br.read_sb(nbits) / 20.0
                y = cy + br.read_sb(nbits) / 20.0
                if cur is None:
                    cur = {"f0": fill0, "f1": fill1, "line": line,
                           "cmds": [[0, round(x, 2), round(y, 2)]]}
                    paths.append(cur)
                cur["cmds"].append([2, round(cx, 2), round(cy, 2), round(x, 2), round(y, 2)])
            continue

        flags = (
            br.read_ub(1),
            br.read_ub(1),
            br.read_ub(1),
            br.read_ub(1),
            br.read_ub(1),
        )
        state_new, state_line, state_f1, state_f0, state_move = flags
        if not any(flags):  # EndOfShape
            break
        if state_move:
            nbits = br.read_ub(5)
            x = br.read_sb(nbits) / 20.0
            y = br.read_sb(nbits) / 20.0
        if state_f0:
            raw = br.read_ub(num_fill)
            fill0 = raw + fill_offset - 1 if raw > 0 else -1
        if state_f1:
            raw = br.read_ub(num_fill)
            fill1 = raw + fill_offset - 1 if raw > 0 else -1
        if state_line:
            raw = br.read_ub(num_line)
            line = raw + line_offset - 1 if raw > 0 else -1
        if state_new:
            br.align()
            fill_offset = len(fills)
            line_offset = len(lines)
            fills = fills + _read_fill_styles(br, with_alpha)
            lines = lines + _read_line_styles(br, with_alpha, shape4)
            num_fill = br.read_ub(4)
            num_line = br.read_ub(4)
        if state_move:
            cur = {"f0": fill0, "f1": fill1, "line": line,
                   "cmds": [[0, round(x, 2), round(y, 2)]]}
            paths.append(cur)
    return fills, lines, paths


def _parse_glyph_shape(data, pos, divisor=20.0):
    """Parse a font glyph SHAPE (no style tables) into path commands."""
    br = BitReader(data, pos)
    num_fill = br.read_ub(4)
    num_line = br.read_ub(4)
    total = len(data)
    paths = []
    cur = None
    x = y = 0.0
    while br.byte_pos < total and len(paths) < 2000:
        if br.read_ub(1):
            straight = br.read_ub(1)
            nbits = br.read_ub(4) + 2
            if straight:
                if br.read_ub(1):
                    x += br.read_sb(nbits) / divisor
                    y += br.read_sb(nbits) / divisor
                elif br.read_ub(1):
                    y += br.read_sb(nbits) / divisor
                else:
                    x += br.read_sb(nbits) / divisor
                if cur is None:
                    cur = {"cmds": [[0, round(x, 2), round(y, 2)]]}
                    paths.append(cur)
                else:
                    cur["cmds"].append([1, round(x, 2), round(y, 2)])
            else:
                cx = x + br.read_sb(nbits) / divisor
                cy = y + br.read_sb(nbits) / divisor
                x = cx + br.read_sb(nbits) / divisor
                y = cy + br.read_sb(nbits) / divisor
                if cur is None:
                    cur = {"cmds": [[0, round(x, 2), round(y, 2)]]}
                    paths.append(cur)
                cur["cmds"].append([2, round(cx, 2), round(cy, 2), round(x, 2), round(y, 2)])
            continue

        flags = (br.read_ub(1), br.read_ub(1), br.read_ub(1), br.read_ub(1), br.read_ub(1))
        if not any(flags):
            break
        state_new, state_line, state_f1, state_f0, state_move = flags
        if state_move:
            nbits = br.read_ub(5)
            x = br.read_sb(nbits) / divisor
            y = br.read_sb(nbits) / divisor
        if state_f0:
            br.read_ub(num_fill)
        if state_f1:
            br.read_ub(num_fill)
        if state_line:
            br.read_ub(num_line)
        if state_new:
            br.align()
            _read_fill_styles(br, True)
            _read_line_styles(br, True, True)
            num_fill = br.read_ub(4)
            num_line = br.read_ub(4)
        if state_move:
            cur = {"cmds": [[0, round(x, 2), round(y, 2)]]}
            paths.append(cur)
    return paths


def _parse_font(data, tag=75):
    """Parse DefineFont2/3 into glyph outlines, advances and layout metrics."""
    if len(data) < 8:
        return None
    font_id = struct.unpack_from("<H", data, 0)[0]
    flags = data[2]
    name_len = data[4]
    name = data[5 : 5 + name_len].decode("latin-1", "replace").rstrip("\x00")
    pos = 5 + name_len
    if pos + 2 > len(data):
        return None
    num_glyphs = struct.unpack_from("<H", data, pos)[0]
    pos += 2
    wide_offsets = bool(flags & 0x08)
    wide_codes = bool(flags & 0x04)
    offset_start = pos
    offsets = []
    for _ in range(num_glyphs):
        if pos + (4 if wide_offsets else 2) > len(data):
            return None
        offsets.append(struct.unpack_from("<I" if wide_offsets else "<H", data, pos)[0])
        pos += 4 if wide_offsets else 2
    if pos + (4 if wide_offsets else 2) > len(data):
        return None
    code_table_offset = struct.unpack_from("<I" if wide_offsets else "<H", data, pos)[0]
    pos += 4 if wide_offsets else 2

    glyph_paths = []
    for off in offsets:
        try:
            glyph_paths.append(_parse_glyph_shape(data, offset_start + off))
        except Exception:
            glyph_paths.append([])

    codes = []
    q = offset_start + code_table_offset
    for _ in range(num_glyphs):
        if wide_codes:
            if q + 2 > len(data):
                break
            codes.append(struct.unpack_from("<H", data, q)[0])
            q += 2
        else:
            if q + 1 > len(data):
                break
            codes.append(data[q])
            q += 1

    ascent = descent = leading = 0
    advances = [0] * num_glyphs
    bounds = []
    if flags & 0x80 and q + 6 <= len(data):
        ascent, descent, leading = struct.unpack_from("<hhh", data, q)
        q += 6
        if q + 2 * num_glyphs <= len(data):
            advances = list(struct.unpack_from("<%dh" % num_glyphs, data, q))
            q += 2 * num_glyphs
        for _ in range(num_glyphs):
            br = BitReader(data, q)
            bounds.append(br.read_rect())
            q = br.byte_pos

    glyphs = {}
    for i, code in enumerate(codes):
        glyphs[str(code)] = {
            "advance": advances[i] if i < len(advances) else 0,
            "paths": glyph_paths[i] if i < len(glyph_paths) else [],
            "bounds": bounds[i] if i < len(bounds) else None,
        }
    return {
        "id": font_id,
        "type": "font",
        "tag": tag,
        "name": name,
        "flags": flags,
        "emUnits": 20480 if tag == 75 else 1024,
        "ascent": ascent,
        "descent": descent,
        "leading": leading,
        "glyphs": glyphs,
    }


def _shape_geometry_bounds(paths):
    xs = []
    ys = []
    for path in paths:
        for cmd in path["cmds"]:
            for i in range(1, len(cmd), 2):
                xs.append(cmd[i])
                ys.append(cmd[i + 1])
    if not xs:
        return None
    return [min(xs), min(ys), max(xs), max(ys)]


def _parse_shape(data, tag=2):
    if len(data) < 6:
        return None
    char_id = struct.unpack_from("<H", data, 0)[0]
    br = BitReader(data, 2)
    bounds = br.read_rect()
    shape4 = tag == 83
    winding = False
    if shape4:
        br.read_rect()  # EdgeBounds
        winding = bool(br.read_ub(8) & 0x04)
    with_alpha = tag in (32, 83)
    fills, lines, paths = _parse_shape_records(data, br.byte_pos, with_alpha, shape4)
    out = {"id": char_id, "type": "shape", "bounds": bounds}
    if paths:
        out["fills"] = fills
        out["lines"] = lines
        out["paths"] = paths
        out["winding"] = winding
        geom = _shape_geometry_bounds(paths)
        if geom:
            out["geometryBounds"] = [round(v, 2) for v in geom]
    return out


def _apply_placement(children, po):
    depth = po["depth"]
    cur = children.get(depth)
    if cur is not None and po.get("move"):
        merged = dict(cur)
        if po.get("hasChar"):
            merged["charId"] = po["charId"]
        if po.get("hasMatrix"):
            merged["matrix"] = po["matrix"]
        if po.get("hasCxform"):
            merged["cxform"] = po["cxform"]
        if po.get("hasName"):
            merged["name"] = po["name"]
        if po.get("hasClipDepth"):
            merged["clipDepth"] = po["clipDepth"]
        if po.get("hasRatio"):
            merged["ratio"] = po["ratio"]
        children[depth] = merged
    else:
        children[depth] = dict(po)


def _snapshot(children):
    return [dict(children[d]) for d in sorted(children)]


def _parse_timeline(data, start=0, max_frames=2000):
    """Replay a display list over ShowFrame boundaries, returning every frame."""
    children = {}
    frames = []
    labels = {}
    background = None
    for tag, tdata in _iter_tags(data, start):
        if tag == 0:
            break
        if tag == 1:  # ShowFrame
            frames.append(_snapshot(children))
            if len(frames) >= max_frames:
                break
        elif tag == 26:
            po = _parse_place_object2(tdata)
            if po:
                _apply_placement(children, po)
        elif tag == 70:
            try:
                po = _parse_place_object3(tdata)
                if po:
                    _apply_placement(children, po)
            except Exception:
                pass
        elif tag == 28 and len(tdata) >= 2:  # RemoveObject2
            children.pop(struct.unpack_from("<H", tdata, 0)[0], None)
        elif tag == 43:  # FrameLabel
            label, _ = _read_cstr(tdata, 0)
            labels[len(frames)] = label
        elif tag == 9 and len(tdata) >= 3:  # SetBackgroundColor
            background = [tdata[0], tdata[1], tdata[2]]
    if not frames:
        frames.append(_snapshot(children))
    return frames, labels, background


def _parse_sprite(data):
    if len(data) < 4:
        return None
    char_id, frame_count = struct.unpack_from("<HH", data, 0)
    frames, labels, _ = _parse_timeline(data, 4)
    return {
        "id": char_id,
        "type": "sprite",
        "frameCount": max(frame_count, len(frames)),
        "children": frames[0],
        "frames": frames,
        "frameLabels": labels,
    }


def parse_gfx_file(path):
    """Parse a Scaleform .gfx/.swf file into a JSON-serializable scene dictionary."""
    with open(path, "rb") as f:
        raw = f.read()
    sig = raw[:3].decode("ascii", "replace")
    version = raw[3]
    file_len = struct.unpack_from("<I", raw, 4)[0]
    body = zlib.decompress(raw[8:]) if sig in ("CFX", "CWS") else raw[8:]

    br = BitReader(body, 0)
    stage_rect = br.read_rect()
    pos = br.byte_pos
    fps_fixed, frame_count = struct.unpack_from("<HH", body, pos)
    fps = round(fps_fixed / 256.0, 2)
    pos += 4

    external_images = {}
    sub_images = {}
    characters = {}
    symbols = {}
    fonts = {}
    scaling_grids = {}

    for tag, tdata in _iter_tags(body, pos):
        if tag == 1009 and len(tdata) >= 12:  # GFX_DefineExternalImage2
            cid = struct.unpack_from("<I", tdata, 0)[0]
            fmt = struct.unpack_from("<H", tdata, 4)[0]
            tw, th = struct.unpack_from("<HH", tdata, 6)
            elen = tdata[10]
            export_name = tdata[11 : 11 + elen].decode("utf-8", "replace")
            fpos = 11 + elen
            flen = tdata[fpos] if fpos < len(tdata) else 0
            file_name = tdata[fpos + 1 : fpos + 1 + flen].decode("utf-8", "replace")
            external_images[cid] = {
                "id": cid,
                "format": fmt,
                "width": tw,
                "height": th,
                "exportName": export_name,
                "fileName": file_name,
            }
        elif tag == 1008 and len(tdata) >= 12:  # GFX_DefineSubImage
            cid, img_id, x1, y1, x2, y2 = struct.unpack_from("<HHHHHH", tdata, 0)
            sub_images[cid] = {
                "id": cid,
                "imageId": img_id,
                "rect": [x1, y1, x2, y2],
            }
        elif tag in (2, 22, 32, 83):  # DefineShape1..4
            sh = _parse_shape(tdata, tag)
            if sh:
                characters[sh["id"]] = sh
        elif tag == 37:  # DefineEditText
            tx = _parse_edit_text(tdata)
            if tx:
                characters[tx["id"]] = tx
        elif tag == 39:  # DefineSprite
            sp = _parse_sprite(tdata)
            if sp:
                characters[sp["id"]] = sp
        elif tag in (48, 75):  # DefineFont2 / DefineFont3
            ft = _parse_font(tdata, tag)
            if ft:
                fonts[ft["id"]] = ft
        elif tag == 46 and len(tdata) >= 12:  # DefineMorphShape
            cid = struct.unpack_from("<H", tdata, 0)[0]
            mbr = BitReader(tdata, 2)
            start_bounds = mbr.read_rect()
            end_bounds = mbr.read_rect()
            characters[cid] = {
                "id": cid,
                "type": "morph",
                "bounds": start_bounds,
                "endBounds": end_bounds,
            }
        elif tag == 78 and len(tdata) >= 3:  # DefineScalingGrid
            cid = struct.unpack_from("<H", tdata, 0)[0]
            gbr = BitReader(tdata, 2)
            scaling_grids[cid] = gbr.read_rect()
        elif tag == 76 and len(tdata) >= 2:  # SymbolClass
            cnt = struct.unpack_from("<H", tdata, 0)[0]
            p = 2
            for _ in range(cnt):
                if p + 2 > len(tdata):
                    break
                cid = struct.unpack_from("<H", tdata, p)[0]
                p += 2
                name, p = _read_cstr(tdata, p)
                symbols[name] = cid

    for cid, grid in scaling_grids.items():
        if cid in characters:
            characters[cid]["scalingGrid"] = grid

    root_frames, root_labels, root_bg = _parse_timeline(body, pos)

    return {
        "file": os.path.basename(path),
        "path": path,
        "signature": sig,
        "version": version,
        "fileLength": file_len,
        "stage": {
            "width": round(stage_rect[2] - stage_rect[0], 1),
            "height": round(stage_rect[3] - stage_rect[1], 1),
            "fps": fps,
            "frames": max(frame_count, len(root_frames)),
            "backgroundColor": root_bg,
        },
        "counts": {
            "externalImages": len(external_images),
            "subImages": len(sub_images),
            "characters": len(characters),
            "symbols": len(symbols),
            "fonts": len(fonts),
            "shapesWithGeometry": sum(1 for c in characters.values() if c.get("paths")),
        },
        "externalImages": external_images,
        "subImages": sub_images,
        "characters": characters,
        "symbols": symbols,
        "fonts": fonts,
        "rootFrames": root_frames,
        "rootFrameLabels": root_labels,
        "rootChildren": root_frames[0] if root_frames else [],
    }
