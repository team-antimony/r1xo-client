"""Encrypt or decrypt a QA 3.3.3.3 publisher config (configs_s.info), the INI the client downloads from Demonware.

    uv run --with cryptography python -I tools\\data\\publisher_config.py encode <plain.ini> <configs_s.info> <exe>
    uv run --with cryptography python -I tools\\data\\publisher_config.py decode <configs_s.info> <plain.ini> <exe>

exe is the QA client exe (<game>\\codoMP_client_shipRetail.exe). The local backend serves
backend\\publisher\\configs_s.info as it is, so write the encoded file there. tools\\data\\configs_s.ini is the
current source (MP-only menu locks).

Client side: sub_592190 decrypts the blob in place with sub_59FB60, then parses it as INI
(sub_58FDE0: `[section]`, `key=value`, no spaces around `=`). The cipher is libtomcrypt AES-192 CTR with a
big-endian counter (ctr_start mode 1), keystream E(IV), E(IV+1), ... The IV is the blob length as a little-endian
u32 followed by twelve 0x01 bytes. The key is the 256-byte blob at 0xC56FF8, RSA-OAEP (SHA-256) decrypted with the
client's archive key at 0xC59FA0 (sub_59FA40), the same key that opens the fastfiles.
"""
import hashlib
import struct
import sys

from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import padding
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes

IMAGE_BASE = 0x400000
RSA_DER_VA, RSA_DER_SIZE = 0xC59FA0, 1191
RSA_DER_SHA256 = '3a2f7891ac98f1fdf6a9a221c5586725157df270d6831e0ff82c383cd262cbb5'
WRAPPED_KEY_VA, WRAPPED_KEY_SIZE = 0xC56FF8, 256


def config_key(exe):
    """-> the 24-byte AES key (sections are raw-mapped in the exe, so file offset = VA - image base)."""
    data = open(exe, 'rb').read()
    der = data[RSA_DER_VA - IMAGE_BASE:][:RSA_DER_SIZE]
    if hashlib.sha256(der).hexdigest() != RSA_DER_SHA256:
        raise SystemExit('%s: no QA archive key at 0x%X' % (exe, RSA_DER_VA))
    rsa = serialization.load_der_private_key(der, password=None)
    wrapped = data[WRAPPED_KEY_VA - IMAGE_BASE:][:WRAPPED_KEY_SIZE]
    key = rsa.decrypt(wrapped, padding.OAEP(mgf=padding.MGF1(hashes.SHA256()), algorithm=hashes.SHA256(), label=None))
    if len(key) != 24:
        raise SystemExit('unexpected key length %d' % len(key))
    return key


def crypt(key, blob):
    """AES-CTR in either direction; the IV depends only on the length."""
    iv = struct.pack('<I', len(blob)) + b'\x01' * 12
    return Cipher(algorithms.AES(key), modes.CTR(iv)).encryptor().update(blob)


def main():
    if len(sys.argv) != 5 or sys.argv[1] not in ('encode', 'decode'):
        raise SystemExit(__doc__)
    key = config_key(sys.argv[4])
    data = open(sys.argv[2], 'rb').read()
    if sys.argv[1] == 'encode':
        data = data.replace(b'\r\n', b'\n')
    out = crypt(key, data)
    open(sys.argv[3], 'wb').write(out)
    print('%s: %d bytes -> %s' % (sys.argv[1], len(out), sys.argv[3]))


if __name__ == '__main__':
    main()
