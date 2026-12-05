"""Minimal pure-Python TGA decoder -> PNG bytes (zero dependencies).

Scaleform ``DefineExternalImage2`` records in the CoDOL menus reference
``.tga`` atlas names (e.g. ``codo_I66.tga``).  The shipped engine stores them as
IWi after cooking, but loose/QA dumps and community rips are often real TGA
files, so the previewer accepts both.
"""
import struct

from iwi_decoder import rgba_to_png


def _decode_truecolor(data, pos, bpp, count):
    out = []
    if bpp == 32:
        for i in range(count):
            b, g, r, a = data[pos + i * 4 : pos + i * 4 + 4]
            out.append((r, g, b, a))
    elif bpp == 24:
        for i in range(count):
            b, g, r = data[pos + i * 3 : pos + i * 3 + 3]
            out.append((r, g, b, 255))
    elif bpp in (15, 16):
        for i in range(count):
            v = struct.unpack_from("<H", data, pos + i * 2)[0]
            r = ((v >> 10) & 0x1F) * 255 // 31
            g = ((v >> 5) & 0x1F) * 255 // 31
            b = (v & 0x1F) * 255 // 31
            a = 255 if not (v & 0x8000) else 0
            out.append((r, g, b, a))
    else:
        raise ValueError(f"Unsupported TGA bit depth: {bpp}")
    return out


def _decode_gray(data, pos, bpp, count):
    out = []
    step = 2 if bpp == 16 else 1
    for i in range(count):
        v = data[pos + i * step]
        a = data[pos + i * step + 1] if step == 2 else 255
        out.append((v, v, v, a))
    return out


def decode_tga_to_png(raw):
    """Decode an uncompressed or RLE true-colour/grayscale TGA into PNG bytes."""
    if len(raw) < 18:
        raise ValueError("TGA too short")
    id_len = raw[0]
    cmap_type = raw[1]
    image_type = raw[2]
    cmap_len = struct.unpack_from("<H", raw, 5)[0]
    cmap_depth = raw[7]
    width, height = struct.unpack_from("<HH", raw, 12)
    bpp = raw[16]
    descriptor = raw[17]
    if width <= 0 or height <= 0:
        raise ValueError("TGA has zero dimensions")
    if cmap_type and cmap_len:
        raise ValueError("Colour-mapped TGA is not supported")

    pos = 18 + id_len
    total = width * height
    pixels = []
    if image_type in (2, 3):
        if image_type == 2:
            pixels = _decode_truecolor(raw, pos, bpp, total)
        else:
            pixels = _decode_gray(raw, pos, bpp, total)
    elif image_type in (10, 11):
        while len(pixels) < total:
            if pos >= len(raw):
                raise ValueError("Truncated TGA RLE stream")
            header = raw[pos]
            pos += 1
            count = (header & 0x7F) + 1
            if header & 0x80:
                if image_type == 10:
                    px = _decode_truecolor(raw, pos, bpp, 1)[0]
                    pos += bpp // 8
                else:
                    px = _decode_gray(raw, pos, bpp, 1)[0]
                    pos += 1 if bpp == 8 else 2
                pixels.extend([px] * count)
            else:
                if image_type == 10:
                    pixels.extend(_decode_truecolor(raw, pos, bpp, count))
                    pos += count * (bpp // 8)
                else:
                    pixels.extend(_decode_gray(raw, pos, bpp, count))
                    pos += count * (1 if bpp == 8 else 2)
    else:
        raise ValueError(f"Unsupported TGA image type: {image_type}")

    pixels = pixels[:total]
    if len(pixels) < total:
        raise ValueError("Truncated TGA pixel data")

    if not (descriptor & 0x20):  # bottom-left origin
        rows = [pixels[y * width : (y + 1) * width] for y in range(height)]
        pixels = [px for row in reversed(rows) for px in row]

    rgba = bytearray()
    for r, g, b, a in pixels:
        rgba.extend((r, g, b, a))
    return rgba_to_png(width, height, bytes(rgba))
