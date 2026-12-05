"""Pure-Python Call of Duty .iwi texture decoder -> PNG bytes (zero dependencies).

Supports common IW-engine UI atlas formats (ARGB8888, RGB888, DXT1, DXT3, DXT5)
for CoD4/IW4/CoDOL IWI versions (v6, v8, v9, v13, v27) so loose mod or extracted
UI atlases render directly inside the Scaleform UI previewer.
"""
import struct
import zlib


def _png_chunk(tag, payload):
    crc = zlib.crc32(tag + payload) & 0xFFFFFFFF
    return struct.pack(">I", len(payload)) + tag + payload + struct.pack(">I", crc)


def rgba_to_png(width, height, rgba_bytes):
    """Encode raw RGBA8888 bytes into a valid PNG byte stream."""
    raw = bytearray()
    stride = width * 4
    for y in range(height):
        raw.append(0)
        start = y * stride
        raw.extend(rgba_bytes[start : start + stride])
    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    idat = zlib.compress(bytes(raw), 6)
    return b"\x89PNG\r\n\x1a\n" + _png_chunk(b"IHDR", ihdr) + _png_chunk(b"IDAT", idat) + _png_chunk(b"IEND", b"")


def _rgb565(c):
    r = ((c >> 11) & 0x1F) * 255 // 31
    g = ((c >> 5) & 0x3F) * 255 // 63
    b = (c & 0x1F) * 255 // 31
    return r, g, b


def _decode_dxt_block_colors(c0, c1, is_dxt1):
    r0, g0, b0 = _rgb565(c0)
    r1, g1, b1 = _rgb565(c1)
    if not is_dxt1 or c0 > c1:
        return (
            (r0, g0, b0, 255),
            (r1, g1, b1, 255),
            ((2 * r0 + r1) // 3, (2 * g0 + g1) // 3, (2 * b0 + b1) // 3, 255),
            ((r0 + 2 * r1) // 3, (g0 + 2 * g1) // 3, (b0 + 2 * b1) // 3, 255),
        )
    return (
        (r0, g0, b0, 255),
        (r1, g1, b1, 255),
        ((r0 + r1) // 2, (g0 + g1) // 2, (b0 + b1) // 2, 255),
        (0, 0, 0, 0),
    )


def _decode_dxt(data, width, height, fmt):
    out = bytearray(width * height * 4)
    bw = max(1, (width + 3) // 4)
    bh = max(1, (height + 3) // 4)
    pos = 0
    for by in range(bh):
        for bx in range(bw):
            alphas = None
            if fmt == "DXT3":
                if pos + 16 > len(data):
                    return bytes(out)
                abits = struct.unpack_from("<Q", data, pos)[0]
                alphas = [((abits >> (i * 4)) & 0xF) * 17 for i in range(16)]
                pos += 8
            elif fmt == "DXT5":
                if pos + 16 > len(data):
                    return bytes(out)
                a0, a1 = data[pos], data[pos + 1]
                pal = [a0, a1, 0, 0, 0, 0, 0, 0]
                if a0 > a1:
                    for k in range(1, 7):
                        pal[k + 1] = ((7 - k) * a0 + k * a1) // 7
                else:
                    for k in range(1, 5):
                        pal[k + 1] = ((5 - k) * a0 + k * a1) // 5
                    pal[6], pal[7] = 0, 255
                bits48 = int.from_bytes(data[pos + 2 : pos + 8], "little")
                alphas = [pal[(bits48 >> (i * 3)) & 7] for i in range(16)]
                pos += 8
            if pos + 8 > len(data):
                return bytes(out)
            c0, c1, idx_bits = struct.unpack_from("<HHI", data, pos)
            pos += 8
            colors = _decode_dxt_block_colors(c0, c1, fmt == "DXT1")
            for py in range(4):
                yy = by * 4 + py
                if yy >= height:
                    continue
                for px in range(4):
                    xx = bx * 4 + px
                    if xx >= width:
                        continue
                    i = py * 4 + px
                    r, g, b, a = colors[(idx_bits >> (i * 2)) & 3]
                    if alphas is not None:
                        a = alphas[i]
                    o = (yy * width + xx) * 4
                    out[o] = r
                    out[o + 1] = g
                    out[o + 2] = b
                    out[o + 3] = a
    return bytes(out)


def decode_iwi_to_png(iwi_bytes):
    """Decode an IW-engine .iwi file into PNG bytes, or raise ValueError if unsupported."""
    if len(iwi_bytes) < 32 or iwi_bytes[:3] != b"IWi":
        raise ValueError("Not an IWi image")
    ver = iwi_bytes[3]
    if ver in (6, 8, 9):
        fmt_id = iwi_bytes[4]
        width, height = struct.unpack_from("<HH", iwi_bytes, 6)
        mip_off = struct.unpack_from("<I", iwi_bytes, 16 if ver >= 8 else 12)[0]
    elif ver in (13, 27):
        fmt_id = iwi_bytes[4]
        width, height = struct.unpack_from("<HH", iwi_bytes, 8)
        mip_off = struct.unpack_from("<I", iwi_bytes, 24)[0]
    else:
        raise ValueError(f"Unsupported IWi version {ver}")

    if width <= 0 or height <= 0 or width > 4096 or height > 4096:
        raise ValueError(f"Invalid IWi dimensions {width}x{height}")
    if mip_off >= len(iwi_bytes):
        mip_off = 32 if ver >= 13 else 28

    pixel_data = iwi_bytes[mip_off:]
    if fmt_id == 0x01:  # ARGB8888 (BGRA on disk)
        need = width * height * 4
        rgba = bytearray(need)
        for i in range(0, min(need, len(pixel_data)), 4):
            rgba[i] = pixel_data[i + 2]
            rgba[i + 1] = pixel_data[i + 1]
            rgba[i + 2] = pixel_data[i]
            rgba[i + 3] = pixel_data[i + 3]
        return rgba_to_png(width, height, bytes(rgba))
    if fmt_id == 0x02:  # RGB888 (BGR on disk)
        rgba = bytearray(width * height * 4)
        for i in range(width * height):
            s = i * 3
            if s + 2 >= len(pixel_data):
                break
            o = i * 4
            rgba[o] = pixel_data[s + 2]
            rgba[o + 1] = pixel_data[s + 1]
            rgba[o + 2] = pixel_data[s]
            rgba[o + 3] = 255
        return rgba_to_png(width, height, bytes(rgba))
    if fmt_id == 0x0B:  # DXT1
        return rgba_to_png(width, height, _decode_dxt(pixel_data, width, height, "DXT1"))
    if fmt_id == 0x0C:  # DXT3
        return rgba_to_png(width, height, _decode_dxt(pixel_data, width, height, "DXT3"))
    if fmt_id == 0x0D:  # DXT5
        return rgba_to_png(width, height, _decode_dxt(pixel_data, width, height, "DXT5"))
    raise ValueError(f"Unsupported IWi pixel format 0x{fmt_id:02X}")
