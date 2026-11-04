"""Turn a raw 3.19 module memory dump (tools/dump319.py output) into a loadable PE for IDA.

The dump is the module image in memory order (file offset == RVA). Most of the 241 MB exe image is
zero BSS, so the output keeps only the initialized sections at compact file offsets and marks the
BSS as uninitialized. Usage: patch_dump319.py <dump.bin> <out.exe>
"""
import mmap, struct, sys

src, dst = sys.argv[1], sys.argv[2]
f = open(src, 'rb')
m = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
e = struct.unpack_from('<I', m, 0x3C)[0]
nsec, opt = struct.unpack_from('<H', m, e + 6)[0], struct.unpack_from('<H', m, e + 20)[0]
so = e + 24 + opt
secs = []
for i in range(nsec):
    name, vsz, va, rsz, rptr, *_rest, chars = struct.unpack_from('<8sIIIIIIHHI', m, so + 40 * i)
    secs.append([name.rstrip(b'\0').decode('latin1'), vsz, va, chars])

# initialized extent of each section = last non-zero 4 KB page inside it
def extent(va, vsz):
    end = va
    page = 0x1000
    for off in range(va, va + vsz, page):
        n = min(page, va + vsz - off)
        if m[off:off + n].count(0) != n:
            end = off + n
    return end - va

hdr = bytearray(m[:0x1000])
out_sections = []
ptr = 0x1000
body = bytearray()
for k, (name, vsz, va, chars) in enumerate(secs):
    raw = extent(va, vsz)
    raw_aligned = (raw + 0xFFF) & ~0xFFF
    kind = ['.code', '.rdata', '.data'][k] if k < 3 else '.x%d' % k
    flags = 0x60000020 if k == 0 else (0x40000040 if k == 1 else 0xC0000040)
    out_sections.append((kind, vsz, va, raw_aligned, ptr if raw_aligned else 0, flags))
    if raw_aligned:
        body += m[va:va + raw_aligned]
        ptr += raw_aligned
for i, (kind, vsz, va, rsz, rptr, flags) in enumerate(out_sections):
    struct.pack_into('<8sIIIIIIHHI', hdr, so + 40 * i, kind.encode(), vsz, va, rsz, rptr, 0, 0, 0, 0, flags)
oh = e + 24
struct.pack_into('<I', hdr, oh + 16, 0x1000)       # entry point -> start of code
struct.pack_into('<I', hdr, oh + 32, 0x1000)       # section alignment
struct.pack_into('<I', hdr, oh + 36, 0x1000)       # file alignment
struct.pack_into('<I', hdr, oh + 60, 0x1000)       # size of headers
for d in range(16):                                # keep imports (1), drop the rest
    if d != 1:
        struct.pack_into('<II', hdr, oh + 96 + 8 * d, 0, 0)
with open(dst, 'wb') as o:
    o.write(hdr)
    o.write(body)
print(dst, 'size', len(hdr) + len(body))
for s in out_sections:
    print('  %-6s va=%#010x vsz=%#010x raw=%#x @%#x' % (s[0], s[2], s[1], s[3], s[4]))
