"""Scaleform GFx 4 binary parser for Call of Duty: Online (.gfx / .swf).

Extracts stage header, DefineExternalImage2 (1009), DefineSubImage (1008),
DefineShape bounds, DefineEditText (37), DefineSprite (39) display lists
(PlaceObject2 / PlaceObject3), and SymbolClass (76) mappings using only the
Python standard library.
"""
import os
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


def _read_cstr(data, pos):
    end = data.find(b"\x00", pos)
    if end < 0:
        return data[pos:].decode("utf-8", "replace"), len(data)
    return data[pos:end].decode("utf-8", "replace"), end + 1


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

    if has_ratio:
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
        "name": name,
        "clipDepth": clip_depth,
        "hasActions": has_actions,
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
    has_class_name = bool(flags2 & 0x08)
    has_image = bool(flags2 & 0x10)

    class_name = ""
    if has_class_name or (has_image and has_char):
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

    if has_ratio:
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
        "name": name,
        "className": class_name,
        "clipDepth": clip_depth,
    }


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
    has_color = bool(flags1 & 0x04)
    has_max_len = bool(flags1 & 0x02)
    has_font = bool(flags1 & 0x01)
    has_font_class = bool(flags2 & 0x80)
    has_layout = bool(flags2 & 0x20)

    font_size = 16.0
    color = "#F2F4F7"
    align = "left"
    if has_font and pos + 2 <= len(data):
        pos += 2
    if has_font_class and pos < len(data):
        _, pos = _read_cstr(data, pos)
    if has_font and pos + 2 <= len(data):
        font_size = round(struct.unpack_from("<H", data, pos)[0] / 20.0, 1)
        pos += 2
    if has_color and pos + 4 <= len(data):
        r, g, b, _a = data[pos : pos + 4]
        color = "#{:02X}{:02X}{:02X}".format(r, g, b)
        pos += 4
    if has_max_len:
        pos += 2
    if has_layout and pos + 9 <= len(data):
        al = data[pos]
        align = ("left", "right", "center", "justify")[al] if al < 4 else "left"
        pos += 9
    var_name = ""
    if pos < len(data):
        var_name, pos = _read_cstr(data, pos)
    initial_text = ""
    if has_text and pos < len(data):
        initial_text, pos = _read_cstr(data, pos)
    return {
        "id": char_id,
        "type": "text",
        "bounds": bounds,
        "fontSize": font_size,
        "color": color,
        "align": align,
        "varName": var_name,
        "text": initial_text,
    }


def _parse_shape(data):
    if len(data) < 6:
        return None
    char_id = struct.unpack_from("<H", data, 0)[0]
    br = BitReader(data, 2)
    bounds = br.read_rect()
    return {"id": char_id, "type": "shape", "bounds": bounds}


def _parse_sprite(data):
    if len(data) < 4:
        return None
    char_id, frame_count = struct.unpack_from("<HH", data, 0)
    children = {}
    order = []
    for tag, tdata in _iter_tags(data, 4):
        if tag == 1:  # ShowFrame — capture first frame snapshot for static layout preview
            break
        if tag == 26:
            p = _parse_place_object2(tdata)
            if p:
                d = p["depth"]
                if p["move"] and d in children:
                    cur = children[d]
                    if p["charId"] is not None:
                        cur["charId"] = p["charId"]
                    if p["matrix"] != [1.0, 0.0, 0.0, 1.0, 0.0, 0.0]:
                        cur["matrix"] = p["matrix"]
                    if p["name"]:
                        cur["name"] = p["name"]
                else:
                    children[d] = p
                    if d not in order:
                        order.append(d)
        elif tag == 70:
            try:
                p = _parse_place_object3(tdata)
                if p:
                    d = p["depth"]
                    children[d] = p
                    if d not in order:
                        order.append(d)
            except Exception:
                pass
        elif tag == 28 and len(tdata) >= 2:  # RemoveObject2
            d = struct.unpack_from("<H", tdata, 0)[0]
            children.pop(d, None)
    ordered = [children[d] for d in sorted(children.keys())]
    return {
        "id": char_id,
        "type": "sprite",
        "frameCount": frame_count,
        "children": ordered,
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
    root_children = {}
    root_frame_done = False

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
            sh = _parse_shape(tdata)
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
        elif not root_frame_done:
            if tag == 1:
                root_frame_done = True
            elif tag == 26:
                po = _parse_place_object2(tdata)
                if po:
                    root_children[po["depth"]] = po
            elif tag == 70:
                try:
                    po = _parse_place_object3(tdata)
                    if po:
                        root_children[po["depth"]] = po
                except Exception:
                    pass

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
            "frames": frame_count,
        },
        "counts": {
            "externalImages": len(external_images),
            "subImages": len(sub_images),
            "characters": len(characters),
            "symbols": len(symbols),
        },
        "externalImages": external_images,
        "subImages": sub_images,
        "characters": characters,
        "symbols": symbols,
        "rootChildren": [root_children[d] for d in sorted(root_children.keys())],
    }
