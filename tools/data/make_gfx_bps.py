"""Clean-room BPS1 binary delta generator and verifier for Scaleform .gfx files.

Produces compact standard BPS1 patches (Beat Patch System) containing only
copy instructions for unchanged retail spans and minimal TargetRead diffs for
the modified DoABC tags, plus CRC-32 integrity checks for source, target, and
patch. Never writes retail .gfx binaries to git.

Usage:
    python tools/data/make_gfx_bps.py <retail.gfx> <patched.gfx> <out.bps>
    python tools/data/make_gfx_bps.py --verify <retail.gfx> <out.bps> <expected.gfx>
"""
import argparse
import difflib
import hashlib
import os
import struct
import sys
import zlib

ACT_SOURCE_READ = 0
ACT_TARGET_READ = 1
ACT_SOURCE_COPY = 2
ACT_TARGET_COPY = 3


def encode_varint(n: int) -> bytes:
    out = bytearray()
    while True:
        x = n & 0x7F
        n >>= 7
        if n == 0:
            out.append(0x80 | x)
            return bytes(out)
        out.append(x)
        n -= 1


def decode_varint(buf: bytes, pos: int):
    data = 0
    shift = 1
    while True:
        if pos >= len(buf):
            raise ValueError("truncated varint")
        x = buf[pos]
        pos += 1
        data += (x & 0x7F) * shift
        if x & 0x80:
            return data, pos
        shift <<= 7
        data += shift


def encode_signed(delta: int) -> bytes:
    if delta < 0:
        return encode_varint(((-delta) << 1) | 1)
    return encode_varint(delta << 1)


def parse_gfx_tags(data: bytes):
    """Return (header_end, [(tag_type, start_off, end_off), ...])."""
    body_start = 8
    nbits = data[body_start] >> 3
    pos = body_start + ((5 + 4 * nbits + 7) // 8) + 4
    header_end = pos
    tags = []
    while pos + 2 <= len(data):
        t_start = pos
        hdr = struct.unpack_from("<H", data, pos)[0]
        pos += 2
        tag = hdr >> 6
        tlen = hdr & 0x3F
        if tlen == 0x3F:
            tlen = struct.unpack_from("<I", data, pos)[0]
            pos += 4
        pos += tlen
        tags.append((tag, t_start, pos))
        if tag == 0:
            break
    return header_end, tags


def emit_diff_span(out: bytearray, src: bytes, s0: int, s1: int, dst: bytes, d0: int, d1: int, state):
    """Emit BPS commands transforming src[s0:s1] -> dst[d0:d1]."""
    sm = difflib.SequenceMatcher(None, src[s0:s1], dst[d0:d1], autojunk=False)
    for tag, i1, i2, j1, j2 in sm.get_opcodes():
        if tag == "equal":
            length = j2 - j1
            if length == 0:
                continue
            src_pos = s0 + i1
            if src_pos == state["dst_off"]:
                out.extend(encode_varint(((length - 1) << 2) | ACT_SOURCE_READ))
            else:
                delta = src_pos - state["src_rel"]
                out.extend(encode_varint(((length - 1) << 2) | ACT_SOURCE_COPY))
                out.extend(encode_signed(delta))
                state["src_rel"] = src_pos + length
            state["dst_off"] += length
        elif tag in ("replace", "insert"):
            chunk = dst[d0 + j1 : d0 + j2]
            if not chunk:
                continue
            out.extend(encode_varint(((len(chunk) - 1) << 2) | ACT_TARGET_READ))
            out.extend(chunk)
            state["dst_off"] += len(chunk)


def build_bps(src: bytes, dst: bytes) -> bytes:
    """Create a standard BPS1 patch from retail src to patched dst."""
    out = bytearray(b"BPS1")
    out.extend(encode_varint(len(src)))
    out.extend(encode_varint(len(dst)))
    out.extend(encode_varint(0))  # metadata length = 0

    src_hdr_end, src_tags = parse_gfx_tags(src)
    dst_hdr_end, dst_tags = parse_gfx_tags(dst)
    state = {"src_rel": 0, "dst_off": 0}

    # Header (file length field at bytes 4..7 changes when target size changes).
    emit_diff_span(out, src, 0, src_hdr_end, dst, 0, dst_hdr_end, state)

    if len(src_tags) != len(dst_tags):
        raise ValueError(f"tag count mismatch: {len(src_tags)} vs {len(dst_tags)}")

    # Coalesce consecutive identical tags into a single SourceRead/SourceCopy.
    run_s0 = run_s1 = run_d0 = run_d1 = None

    def flush_run():
        nonlocal run_s0, run_s1, run_d0, run_d1
        if run_s0 is None:
            return
        length = run_d1 - run_d0
        if run_s0 == state["dst_off"]:
            out.extend(encode_varint(((length - 1) << 2) | ACT_SOURCE_READ))
        else:
            delta = run_s0 - state["src_rel"]
            out.extend(encode_varint(((length - 1) << 2) | ACT_SOURCE_COPY))
            out.extend(encode_signed(delta))
            state["src_rel"] = run_s0 + length
        state["dst_off"] += length
        run_s0 = run_s1 = run_d0 = run_d1 = None

    for (t1, s0, s1), (t2, d0, d1) in zip(src_tags, dst_tags):
        if t1 != t2:
            raise ValueError(f"non-DoABC tag type mismatch: {t1} vs {t2}")
        if src[s0:s1] == dst[d0:d1]:
            if run_s0 is None:
                run_s0, run_s1, run_d0, run_d1 = s0, s1, d0, d1
            elif s0 == run_s1 and d0 == run_d1:
                run_s1, run_d1 = s1, d1
            else:
                flush_run()
                run_s0, run_s1, run_d0, run_d1 = s0, s1, d0, d1
        else:
            if t1 != 82:
                raise ValueError(f"unexpected non-DoABC tag diff: tag {t1}")
            flush_run()
            emit_diff_span(out, src, s0, s1, dst, d0, d1, state)
    flush_run()

    # Any trailing bytes after End tag (usually 0).
    s_tail = src_tags[-1][2] if src_tags else src_hdr_end
    d_tail = dst_tags[-1][2] if dst_tags else dst_hdr_end
    if d_tail < len(dst):
        emit_diff_span(out, src, s_tail, len(src), dst, d_tail, len(dst), state)

    if state["dst_off"] != len(dst):
        raise ValueError(f"internal size mismatch: {state['dst_off']} != {len(dst)}")

    src_crc = zlib.crc32(src) & 0xFFFFFFFF
    dst_crc = zlib.crc32(dst) & 0xFFFFFFFF
    out.extend(struct.pack("<II", src_crc, dst_crc))
    patch_crc = zlib.crc32(out) & 0xFFFFFFFF
    out.extend(struct.pack("<I", patch_crc))
    return bytes(out)


def apply_bps(src: bytes, patch: bytes) -> bytes:
    """Reference BPS1 decoder (mirrors scaleform.c's C implementation)."""
    if len(patch) < 16 or patch[:4] != b"BPS1":
        raise ValueError("not a BPS1 patch")
    src_crc, dst_crc, patch_crc = struct.unpack_from("<III", patch, len(patch) - 12)
    if (zlib.crc32(patch[:-4]) & 0xFFFFFFFF) != patch_crc:
        raise ValueError("patch CRC32 mismatch")
    pos = 4
    src_len, pos = decode_varint(patch, pos)
    dst_len, pos = decode_varint(patch, pos)
    meta_len, pos = decode_varint(patch, pos)
    pos += meta_len
    if len(src) < src_len or (zlib.crc32(src[:src_len]) & 0xFFFFFFFF) != src_crc:
        raise ValueError("source size/CRC32 mismatch")
    end = len(patch) - 12
    dst = bytearray(dst_len)
    out_off = 0
    src_rel = 0
    dst_rel = 0
    while pos < end:
        cmd, pos = decode_varint(patch, pos)
        act = cmd & 3
        length = (cmd >> 2) + 1
        if act == ACT_SOURCE_READ:
            dst[out_off : out_off + length] = src[out_off : out_off + length]
            out_off += length
        elif act == ACT_TARGET_READ:
            dst[out_off : out_off + length] = patch[pos : pos + length]
            pos += length
            out_off += length
        elif act == ACT_SOURCE_COPY:
            raw, pos = decode_varint(patch, pos)
            delta = -(raw >> 1) if (raw & 1) else (raw >> 1)
            src_rel += delta
            dst[out_off : out_off + length] = src[src_rel : src_rel + length]
            src_rel += length
            out_off += length
        elif act == ACT_TARGET_COPY:
            raw, pos = decode_varint(patch, pos)
            delta = -(raw >> 1) if (raw & 1) else (raw >> 1)
            dst_rel += delta
            for _ in range(length):
                dst[out_off] = dst[dst_rel]
                out_off += 1
                dst_rel += 1
    if out_off != dst_len:
        raise ValueError(f"output length mismatch: {out_off} != {dst_len}")
    if (zlib.crc32(dst) & 0xFFFFFFFF) != dst_crc:
        raise ValueError("target CRC32 mismatch")
    return bytes(dst)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--verify", action="store_true")
    ap.add_argument("a")
    ap.add_argument("b")
    ap.add_argument("c")
    args = ap.parse_args()
    if args.verify:
        src = open(args.a, "rb").read()
        patch = open(args.b, "rb").read()
        exp = open(args.c, "rb").read()
        got = apply_bps(src, patch)
        assert got == exp, "round-trip mismatch"
        print(f"OK: verified {args.b} ({len(patch):,} bytes) -> {hashlib.sha256(got).hexdigest()[:16]}")
    else:
        src = open(args.a, "rb").read()
        dst = open(args.b, "rb").read()
        patch = build_bps(src, dst)
        got = apply_bps(src, patch)
        assert got == dst, "self-check failed"
        os.makedirs(os.path.dirname(os.path.abspath(args.c)), exist_ok=True)
        with open(args.c, "wb") as f:
            f.write(patch)
        print(
            f"Wrote {args.c}: {len(patch):,} bytes "
            f"(src {len(src):,} -> dst {len(dst):,}, sha256 {hashlib.sha256(got).hexdigest()[:16]})"
        )


if __name__ == "__main__":
    main()
