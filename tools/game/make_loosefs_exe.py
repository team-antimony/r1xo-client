"""Make the loose-file QA client exe r1-mod launches, from the build's own codoMP_client_shipRetail.exe.

    py -3 -I tools\\game\\make_loosefs_exe.py <game_dir>

Writes <game_dir>\\codoMP_client_shipRetail_loosefs_v2.exe (r1-mod.ini game_exe) and never touches the original.
Two patches:
- WinMain 0x6421BB stores the file source mode: mov [0x783F654], edi (1, IIPS) -> mov [0x783F654], ebx (0, loose
  files; EBX is zero at that site);
- the IIPS file-object factory 0x62F590 jumps to the loose-file one (0x58EE40), so explicit IIPS requests read
  loose files too.
Refuses to run unless the input is the 3.3.3.3 QA exe (SHA-256 below) and both sites hold the expected bytes.
"""
import hashlib
import json
import struct
import sys
from pathlib import Path

EXPECTED = 'e3823fd6afc80fb25fa84747e6e9634707b9a0b189357a5466921cda354af37b'
OUTPUT = 'codoMP_client_shipRetail_loosefs_v2.exe'


def file_offset(data, va, base):
    pe = struct.unpack_from('<I', data, 60)[0]
    section_start = pe + 24 + struct.unpack_from('<H', data, pe + 20)[0]
    rva = va - base
    for i in range(struct.unpack_from('<H', data, pe + 6)[0]):
        sec = section_start + i * 40
        sva, size, raw = struct.unpack_from('<III', data, sec + 12)
        if sva <= rva < sva + size:
            return raw + rva - sva
    return None


def build(root):
    source = root / 'codoMP_client_shipRetail.exe'
    data = source.read_bytes()
    if hashlib.sha256(data).hexdigest() != EXPECTED:
        raise SystemExit('%s is not the 3.3.3.3 QA exe (hash mismatch); refusing to patch' % source)
    pe = struct.unpack_from('<I', data, 60)[0]
    base = struct.unpack_from('<I', data, pe + 24 + 28)[0]
    patched = bytearray(data)

    offset = file_offset(data, 0x6421BB, base)
    if offset is None or data[offset:offset + 6] != bytes.fromhex('893d54f68307'):
        raise SystemExit('file source store: unexpected bytes; refusing to patch')
    patched[offset + 1] = 0x1D

    factory = file_offset(data, 0x62F590, base)
    if factory is None or data[factory:factory + 9].hex() != '558bec51a1a08adb02':
        raise SystemExit('IIPS factory: unexpected bytes; refusing to patch')
    patched[factory:factory + 5] = b'\xe9' + struct.pack('<i', 0x58EE40 - (0x62F590 + 5))

    differences = [i for i, (a, b) in enumerate(zip(data, patched)) if a != b]
    assert set(differences) <= {offset + 1, *range(factory, factory + 5)}
    output = root / OUTPUT
    if output.exists() and output.read_bytes() != patched:
        raise SystemExit('%s exists and differs; move it away first' % output)
    output.write_bytes(patched)
    print(json.dumps({'input': str(source), 'output': str(output),
                      'output_sha256': hashlib.sha256(patched).hexdigest(),
                      'changed_bytes': len(differences)}, indent=2))


if __name__ == '__main__':
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    build(Path(sys.argv[1]))
