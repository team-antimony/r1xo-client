"""Apply preview layout overrides to a Scaleform .gfx binary.

The previewer stores non-destructive node overrides keyed by display-list depth
path (``0.584.21``).  This module bakes translation/scale edits into the
``PlaceObject2`` matrices inside the affected ``DefineSprite`` tags and writes a
deployable movie.  Only matrices are rewritten; tags, shapes, text, fonts,
images and the rest of each placement are preserved byte-for-byte.

Deploy the output as a loose Scaleform file:

    <mods_dir>\\<client_mod>\\ui\\scaleform\\default\\codoingame.gfx
    <dll dir>\\ui_319\\scaleform\\default\\codoingame.gfx
"""
from __future__ import annotations

import argparse
import json
import os
import struct
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import gfx_parser


class BitWriter:
    """SWF MSB-first bit writer."""

    __slots__ = ("out", "cur", "n")

    def __init__(self):
        self.out = bytearray()
        self.cur = 0
        self.n = 0

    def write_bit(self, bit):
        self.cur = (self.cur << 1) | (bit & 1)
        self.n += 1
        if self.n == 8:
            self.out.append(self.cur)
            self.cur = 0
            self.n = 0

    def write_ub(self, value, nbits):
        for i in range(nbits - 1, -1, -1):
            self.write_bit((value >> i) & 1)

    def write_sb(self, value, nbits):
        self.write_ub(value & ((1 << nbits) - 1), nbits)

    def align(self):
        if self.n:
            self.out.append(self.cur << (8 - self.n))
            self.cur = 0
            self.n = 0

    def bytes(self):
        self.align()
        return bytes(self.out)


def _fixed(v):
    return int(round(v * 65536))


def _signed_bits(values, minimum=2):
    n = minimum
    while n < 32:
        lo = -(1 << (n - 1))
        hi = (1 << (n - 1)) - 1
        if all(lo <= v <= hi for v in values):
            return n
        n += 1
    return 32


def encode_matrix(m):
    """Encode [a,b,c,d,tx,ty] as an SWF MATRIX in twips."""
    a, b, c, d, tx, ty = m
    fa, fb, fc, fd = _fixed(a), _fixed(b), _fixed(c), _fixed(d)
    bw = BitWriter()
    has_scale = fa != 65536 or fd != 65536
    bw.write_ub(1 if has_scale else 0, 1)
    if has_scale:
        nb = _signed_bits([fa, fd])
        bw.write_ub(nb, 5)
        bw.write_sb(fa, nb)
        bw.write_sb(fd, nb)
    has_rotate = fb != 0 or fc != 0
    bw.write_ub(1 if has_rotate else 0, 1)
    if has_rotate:
        nb = _signed_bits([fb, fc])
        bw.write_ub(nb, 5)
        bw.write_sb(fb, nb)
        bw.write_sb(fc, nb)
    itx, ity = int(round(tx * 20.0)), int(round(ty * 20.0))
    if itx == 0 and ity == 0:
        bw.write_ub(0, 5)
    else:
        nb = _signed_bits([itx, ity])
        bw.write_ub(nb, 5)
        bw.write_sb(itx, nb)
        bw.write_sb(ity, nb)
    return bw.bytes()


def encode_cxform(cx):
    """Encode [mr,mg,mb,ma,ar,ag,ab,aa] as CXFORMWITHALPHA."""
    mr, mg, mb, ma, ar, ag, ab, aa = cx
    mul = [int(round(v * 256)) for v in (mr, mg, mb, ma)]
    add = [int(round(v)) for v in (ar, ag, ab, aa)]
    has_mul = any(v != 256 for v in mul)
    has_add = any(v != 0 for v in add)
    bw = BitWriter()
    bw.write_ub(1 if has_add else 0, 1)
    bw.write_ub(1 if has_mul else 0, 1)
    nb = _signed_bits(mul + add)
    bw.write_ub(nb, 4)
    if has_mul:
        for v in mul:
            bw.write_sb(v, nb)
    if has_add:
        for v in add:
            bw.write_sb(v, nb)
    return bw.bytes()


def build_po2(depth, char_id, matrix, cxform=None):
    """Build a PlaceObject2 payload for a new display-list entry."""
    flags = 0x02 | 0x04  # HasCharacter, HasMatrix
    if cxform is not None:
        flags |= 0x08
    out = bytearray([flags])
    out += struct.pack("<HH", depth, char_id)
    out += encode_matrix(matrix)
    if cxform is not None:
        out += encode_cxform(cxform)
    return bytes(out)


def apply_override(matrix, override):
    """M * T(dx,dy) * S(scale), matching the previewer's canvas order."""
    a, b, c, d, tx, ty = matrix
    scale = override.get("scale", 1)
    dx = override.get("dx", 0)
    dy = override.get("dy", 0)
    return [
        a * scale,
        b * scale,
        c * scale,
        d * scale,
        a * dx + c * dy + tx,
        b * dx + d * dy + ty,
    ]


def _iter_tags(buf, start=0):
    pos = start
    end = len(buf)
    while pos + 2 <= end:
        hdr = struct.unpack_from("<H", buf, pos)[0]
        tag = hdr >> 6
        length = hdr & 0x3F
        pos += 2
        long_form = False
        if length == 0x3F:
            if pos + 4 > end:
                return
            length = struct.unpack_from("<I", buf, pos)[0]
            pos += 4
            long_form = True
        if pos + length > end:
            return
        yield tag, pos, length, long_form
        pos += length
        if tag == 0:
            return


def _tag_bytes(tag, payload, long_form=False):
    if long_form or len(payload) >= 0x3F:
        return struct.pack("<HI", (tag << 6) | 0x3F, len(payload)) + payload
    return struct.pack("<H", (tag << 6) | len(payload)) + payload


def _rebuild_tags(buf, start, transform):
    """Rebuild a tag stream, giving every (tag, payload) tuple to transform.

    Returning None from transform drops the tag.
    """
    out = bytearray()
    for tag, off, length, long_form in _iter_tags(buf, start):
        payload = transform(tag, bytes(buf[off : off + length]))
        if payload is None:
            continue
        out += _tag_bytes(tag, payload, long_form)
    return bytes(out)


def _patch_po2(payload, depth, override):
    if len(payload) < 3:
        return payload
    flags = payload[0]
    if struct.unpack_from("<H", payload, 1)[0] != depth:
        return payload
    pos = 3
    if flags & 0x02:  # character id
        pos += 2
    if pos + 2 > len(payload):
        return payload
    if not (flags & 0x04):  # no matrix present
        return payload
    br = gfx_parser.BitReader(payload, pos)
    try:
        matrix = br.read_matrix()
    except Exception:
        return payload
    matrix_end = br.byte_pos

    has_cxform = bool(flags & 0x08)
    cxform = None
    cx_end = matrix_end
    if has_cxform:
        try:
            cxform = br.read_cxform(True)
            cx_end = br.byte_pos
        except Exception:
            has_cxform = False
            cx_end = matrix_end

    new_matrix = apply_override(matrix, override)
    matrix_changed = any(abs(x - y) >= 1e-6 for x, y in zip(matrix, new_matrix))
    alpha = override.get("alpha", 1)
    alpha_changed = alpha is not None and abs(alpha - 1) > 1e-6
    if not matrix_changed and not alpha_changed:
        return payload

    matrix_bytes = encode_matrix(new_matrix) if matrix_changed else payload[pos:matrix_end]
    rest = payload[cx_end:]
    new_flags = flags | 0x08 if (has_cxform or alpha_changed) else flags
    out = bytearray(payload[:pos])
    out[0] = new_flags
    out += matrix_bytes
    if has_cxform and not alpha_changed:
        out += payload[matrix_end:cx_end]
    elif has_cxform or alpha_changed:
        cx = list(cxform) if cxform else [1, 1, 1, 1, 0, 0, 0, 0]
        cx[3] *= alpha if alpha_changed else 1
        out += encode_cxform(cx)
    out += rest
    return bytes(out)


def _patch_po3(payload, depth, override):
    if len(payload) < 4:
        return payload
    flags1, flags2 = payload[0], payload[1]
    if struct.unpack_from("<H", payload, 2)[0] != depth:
        return payload
    pos = 4
    if flags2 & 0x08:  # class name
        end = payload.find(b"\x00", pos)
        pos = (end + 1) if end >= 0 else len(payload)
    if flags1 & 0x02:  # character id
        pos += 2
    if pos + 2 > len(payload):
        return payload
    has_matrix = bool(flags1 & 0x04)
    matrix = [1.0, 0.0, 0.0, 1.0, 0.0, 0.0]
    matrix_start = pos
    matrix_end = pos
    br = gfx_parser.BitReader(payload, pos)
    if has_matrix:
        try:
            matrix = br.read_matrix()
            matrix_end = br.byte_pos
        except Exception:
            return payload
    has_cxform = bool(flags1 & 0x08)
    cxform = None
    cx_end = matrix_end
    if has_cxform:
        try:
            cxform = br.read_cxform(True)
            cx_end = br.byte_pos
        except Exception:
            has_cxform = False
            cx_end = matrix_end
    new_matrix = apply_override(matrix, override)
    matrix_changed = any(abs(x - y) >= 1e-6 for x, y in zip(matrix, new_matrix))
    alpha = override.get("alpha", 1)
    alpha_changed = alpha is not None and abs(alpha - 1) > 1e-6
    if not matrix_changed and not alpha_changed:
        return payload
    new_flags = flags1
    if matrix_changed:
        new_flags |= 0x04
    if has_cxform or alpha_changed:
        new_flags |= 0x08
    out = bytearray(payload[:matrix_start])
    out[0] = new_flags
    if has_matrix and not matrix_changed:
        out += payload[matrix_start:matrix_end]
    elif new_flags & 0x04:
        out += encode_matrix(new_matrix)
    if has_cxform and not alpha_changed:
        out += payload[matrix_end:cx_end]
    elif has_cxform or alpha_changed:
        cx = list(cxform) if cxform else [1, 1, 1, 1, 0, 0, 0, 0]
        cx[3] *= alpha if alpha_changed else 1
        out += encode_cxform(cx)
    out += payload[cx_end:]
    return bytes(out)


def _patch_edit_text(payload, text):
    """Replace a DefineEditText field's initial HTML text (final field)."""
    if len(payload) < 6:
        return payload
    br = gfx_parser.BitReader(payload, 2)
    br.read_rect()
    pos = br.byte_pos
    if pos + 2 > len(payload):
        return payload
    flags_pos = pos
    f1, f2 = payload[pos], payload[pos + 1]
    pos += 2
    has_text = bool(f1 & 0x80)
    has_color = bool(f1 & 0x04)
    has_max = bool(f1 & 0x02)
    has_font = bool(f1 & 0x01)
    has_font_class = bool(f2 & 0x80)
    has_layout = bool(f2 & 0x20)
    if has_font:
        pos += 2
    if has_font_class and pos < len(payload):
        end = payload.find(b"\x00", pos)
        pos = (end + 1) if end >= 0 else len(payload)
    # FontHeight follows the font id/class whenever either is selected.
    if has_font or has_font_class:
        pos += 2
    if has_color:
        pos += 4
    if has_max:
        pos += 2
    if has_layout:
        pos += 9
    end = payload.find(b"\x00", pos)
    pos = (end + 1) if end >= 0 else len(payload)
    out = bytearray(payload[:pos])
    if not has_text:
        out[flags_pos] = f1 | 0x80
    out += text.encode("utf-8") + b"\x00"
    return bytes(out)


def _patch_external_image(payload, file_name):
    if len(payload) < 12:
        return payload
    export_len = payload[10]
    fpos = 11 + export_len
    if fpos >= len(payload):
        return payload
    encoded = file_name.encode("utf-8")[:255]
    return payload[:fpos] + bytes([len(encoded)]) + encoded


def _patch_subimage(payload, rect):
    if len(payload) < 12:
        return payload
    cid, image_id = struct.unpack_from("<HH", payload, 0)
    return struct.pack("<HHHHHH", cid, image_id, *[int(round(v)) for v in rect])


def _find_placement(characters, char_id, depth):
    ch = characters.get(char_id)
    if not ch or ch.get("type") != "sprite":
        return None
    frames = ch.get("frames") or [ch.get("children", [])]
    if not frames:
        return None
    return next((p for p in frames[0] if p.get("depth") == depth), None)


def _patch_sprite(payload, rules, remove_depths, insert_payloads=None):
    """rules: depth -> matrix/alpha override for this sprite character."""
    insert_payloads = insert_payloads or []
    if len(payload) < 4 or (not rules and not remove_depths and not insert_payloads):
        return payload

    out = bytearray(payload[:4])
    inserted = False
    for tag, off, length, long_form in _iter_tags(payload, 4):
        if not inserted and tag in (0, 1):  # End or first ShowFrame
            for extra in insert_payloads:
                out += _tag_bytes(26, extra)
            inserted = True
        data = bytes(payload[off : off + length])
        if tag in (26, 70) and len(data) >= 3:
            depth = struct.unpack_from("<H", data, 1 if tag == 26 else 2)[0]
            if depth in remove_depths:
                continue
            if depth in rules:
                data = (_patch_po2 if tag == 26 else _patch_po3)(data, depth, rules[depth])
        out += _tag_bytes(tag, data, long_form)
    if not inserted:
        for extra in insert_payloads:
            out += _tag_bytes(26, extra)
    return bytes(out)


def resolve_target(characters, symbol_cid, path):
    """Translate a preview depth path into (owner_sprite_cid, depth)."""
    try:
        segs = [int(x) for x in str(path).split(".") if str(x).lstrip("-").isdigit()]
    except Exception:
        return None
    if len(segs) < 2:
        return None
    cid = symbol_cid
    for depth in segs[1:-1]:
        ch = characters.get(cid)
        if not ch or ch.get("type") != "sprite":
            return None
        placement = _find_placement(characters, cid, depth)
        if not placement or placement.get("charId") is None:
            return None
        cid = placement["charId"]
    return cid, segs[-1]


def _max_depth(chars, owner):
    ch = chars.get(owner)
    if not ch:
        return 0
    frames = ch.get("frames") or [ch.get("children", [])]
    return max((p.get("depth", 0) for fr in frames for p in fr), default=0)


def build_targets(characters, symbol_cid, overrides):
    patches = {}
    removals = {}
    texts = {}
    inserts = []
    skipped = []
    for path, override in (overrides or {}).items():
        target = resolve_target(characters, symbol_cid, path)
        if not target:
            skipped.append(path)
            continue
        owner, depth = target
        if not characters.get(owner) or characters[owner].get("type") != "sprite":
            skipped.append(path)
            continue
        placement = _find_placement(characters, owner, depth)
        if override.get("hidden"):
            removals.setdefault(owner, set()).add(depth)
            continue
        if "text" in override:
            child = placement.get("charId") if placement else None
            ch = characters.get(child) if child is not None else None
            if ch and ch.get("type") == "text":
                texts[child] = str(override["text"])
            else:
                skipped.append(path + ":text")
        if any(k in override for k in ("dx", "dy", "scale")) or override.get("alpha", 1) not in (1, None):
            patches.setdefault(owner, {})[depth] = override
        dup = override.get("duplicate")
        if dup:
            if not placement or placement.get("charId") is None:
                skipped.append(path + ":duplicate")
                continue
            base = apply_override(placement.get("matrix") or [1, 0, 0, 1, 0, 0], override)
            matrix = apply_override(base, dup)
            cx = list(placement.get("cxform") or [1, 1, 1, 1, 0, 0, 0, 0])
            ov_alpha = override.get("alpha", 1)
            if ov_alpha not in (1, None):
                cx[3] *= ov_alpha
            if dup.get("alpha", 1) not in (1, None):
                cx[3] *= dup["alpha"]
            identity = all(abs(a - b) < 1e-9 for a, b in zip(cx, [1, 1, 1, 1, 0, 0, 0, 0]))
            inserts.append({
                "owner": owner,
                "depth": _max_depth(characters, owner) + 1 + sum(1 for i in inserts if i["owner"] == owner),
                "charId": placement["charId"],
                "matrix": matrix,
                "cxform": None if identity else cx,
            })
    return patches, removals, texts, inserts, skipped


def _load_raw(path):
    with open(path, "rb") as f:
        raw = f.read()
    if len(raw) < 8:
        raise ValueError("file too short")
    sig = raw[:3]
    version = raw[3]
    stored_len = struct.unpack_from("<I", raw, 4)[0]
    if sig in (b"CFX", b"CWS"):
        body = zlib.decompress(raw[8:])
    else:
        body = raw[8:]
    br = gfx_parser.BitReader(body, 0)
    br.read_rect()
    tags_start = br.byte_pos + 4
    return sig, version, stored_len, body, tags_start


def patch_gfx(src, out, symbol, overrides, movie_data=None, force=False, atlas=None, write=True):
    if os.path.exists(out) and os.path.abspath(out) != os.path.abspath(src) and not force:
        raise FileExistsError(out)
    data = movie_data or gfx_parser.parse_gfx_file(src)
    if "characters" not in data:
        raise ValueError(f"{src}: not a parsed movie")
    symbol_cid = data["symbols"].get(symbol)
    if symbol_cid is None:
        raise KeyError(f"symbol not found: {symbol}")
    characters = data["characters"]
    patches, removals, texts, inserts, skipped = build_targets(characters, symbol_cid, overrides)

    atlas = atlas or {}
    external = {str(k): v for k, v in (atlas.get("external") or {}).items()}
    sub_rects = {str(k): v for k, v in (atlas.get("subImages") or {}).items()}

    sig, version, _stored_len, body, tags_start = _load_raw(src)
    touched = set()
    text_ids = set()
    atlas_ids = set()

    def transform(tag, payload):
        if tag == 39 and len(payload) >= 4:
            cid = struct.unpack_from("<H", payload, 0)[0]
            if cid in patches or cid in removals or any(i["owner"] == cid for i in inserts):
                touched.add(cid)
                extra = [build_po2(i["depth"], i["charId"], i["matrix"], i["cxform"])
                         for i in inserts if i["owner"] == cid]
                return _patch_sprite(payload, patches.get(cid, {}), removals.get(cid, set()), extra)
        elif tag == 37 and len(payload) >= 2:
            cid = struct.unpack_from("<H", payload, 0)[0]
            if cid in texts:
                text_ids.add(cid)
                return _patch_edit_text(payload, texts[cid])
        elif tag == 1009 and len(payload) >= 12:
            cid = struct.unpack_from("<I", payload, 0)[0]
            name = external.get(str(cid))
            if name:
                atlas_ids.add(cid)
                return _patch_external_image(payload, name)
        elif tag == 1008 and len(payload) >= 12:
            cid = struct.unpack_from("<H", payload, 0)[0]
            rect = sub_rects.get(str(cid))
            if rect:
                atlas_ids.add(cid)
                return _patch_subimage(payload, rect)
        return payload

    new_body = body[:tags_start] + _rebuild_tags(body, tags_start, transform)
    if sig in (b"CFX", b"CWS"):
        new_payload = zlib.compress(new_body, 6)
    else:
        new_payload = new_body
    new_file = sig + bytes([version]) + struct.pack("<I", 8 + len(new_payload)) + new_payload

    if write:
        out_dir = os.path.dirname(os.path.abspath(out))
        if out_dir:
            os.makedirs(out_dir, exist_ok=True)
        with open(out, "wb") as f:
            f.write(new_file)
    return {
        "output": os.path.abspath(out),
        "source": os.path.abspath(src),
        "symbol": symbol,
        "cid": symbol_cid,
        "patchedSprites": sorted(touched),
        "patchedPlacements": sum(len(v) for v in patches.values()),
        "removedPlacements": sum(len(v) for v in removals.values()),
        "insertedPlacements": len(inserts),
        "patchedText": sorted(text_ids),
        "patchedAtlas": sorted(atlas_ids),
        "skipped": skipped,
        "bytes": len(new_file),
    }


def main():
    ap = argparse.ArgumentParser(description="Bake preview layout overrides into a .gfx")
    ap.add_argument("--gfx", required=True)
    ap.add_argument("--layout", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--force", action="store_true")
    args = ap.parse_args()
    with open(args.layout, encoding="utf-8") as f:
        layout = json.load(f)
    symbol = layout.get("symbol")
    overrides = layout.get("overrides") or {}
    if not symbol:
        sys.exit("layout has no 'symbol'")
    report = patch_gfx(args.gfx, args.out, symbol, overrides, force=args.force,
                       atlas=layout.get("atlas"))
    print(json.dumps(report, indent=2))
    if report["skipped"]:
        print(f"skipped {len(report['skipped'])} override(s): {report['skipped'][:8]}", file=sys.stderr)


if __name__ == "__main__":
    main()
