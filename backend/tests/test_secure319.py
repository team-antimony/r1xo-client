import csv
import struct
import tempfile
import unittest
import zlib
from pathlib import Path

from local_auth import publisher319, secure319

USER = 0x1122334455667788
FLAGS = 'uf_prestige_rank,7,\nuf_map_a,3,\ncf_ch_coop_x,4,\n'
# mp_terminal_cls is the calibration row (it must list `war`) and stands in for every nameless PvP row.
MAPS = (
    ('mp_terminal_cls', 'war;gun;conf;cha', ''),
    ('mp_map_a', 'war;dm;conf', 'uf_map_a'),
    ('coop_b', 'zsurv;zchamp', 'cf_ch_coop_x'),
    ('coop_c', '', 'cf_ch_coop_x'),
)


def map_row(map_id, modes, unlock_flag):
    row = [''] * 23
    row[0], row[4], row[9], row[22] = '1', map_id, modes, unlock_flag
    return row


def write_tables(directory, *, maps=MAPS, flags=FLAGS):
    """The two client tables, in the column order the client's own readers use (Map.as)."""
    with open(Path(directory) / secure319.MAP_LIST_CSV, 'w', newline='', encoding='utf-8') as handle:
        csv.writer(handle).writerows(map_row(*row) for row in maps)
    (Path(directory) / secure319.UNLOCK_FLAGS_CSV).write_text(flags, encoding='utf-8')


def parse_record(record):
    """The tagged values of one profile record: u32 counter, u32 compressed, u32 1, u32 checksum, blob."""
    values, offset = [], 0
    while offset < len(record):
        tag = record[offset]
        offset += 1
        if tag == 8:
            values.append(struct.unpack_from('<I', record, offset)[0])
            offset += 4
        elif tag == 19:
            assert record[offset] == 8, 'blob length is not a tagged u32'
            length = struct.unpack_from('<I', record, offset + 1)[0]
            offset += 5
            values.append(record[offset:offset + length])
            offset += length
        else:
            raise AssertionError('unexpected tag %d' % tag)
    return values


def flag(ddl, index):
    return struct.unpack_from('<h', ddl, secure319.FLAGS_OFFSET + 2 * index)[0]


def stamp(ddl, index):
    struct.pack_into('<h', ddl, secure319.FLAGS_OFFSET + 2 * index, secure319.FLAG_LEVEL)


def write_profile(profiles_dir, name, ddl):
    profiles_dir.mkdir(parents=True, exist_ok=True)
    (profiles_dir / name).write_bytes(secure319.encode_stored(ddl))


class TableTests(unittest.TestCase):
    def test_scope_matches_the_published_gametypes(self):
        self.assertEqual(secure319.TYPICAL_PVP_SCRIPTS,
                         tuple(script for _id, _name, script, _teams, _label in publisher319.GAMETYPES))

    def test_unlock_flags_skip_rows_without_a_name_or_index(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / secure319.UNLOCK_FLAGS_CSV
            path.write_text(',1,1\nuf_a,7,\nuf_b,,\nnope,x,\nuf_big,5000,\n', encoding='utf-8')
            self.assertEqual(secure319.load_unlock_flags(path), {'uf_a': 7})

    def test_map_rows_are_calibrated_on_mp_terminal_cls(self):
        with tempfile.TemporaryDirectory() as directory:
            write_tables(directory)
            path = Path(directory) / secure319.MAP_LIST_CSV
            self.assertIn(('mp_terminal_cls', ['war', 'gun', 'conf', 'cha'], ''),
                          secure319.load_map_rows(path))
            path.write_text(','.join(map_row('mp_terminal_cls', 'gun;conf', '')), encoding='utf-8')
            with self.assertRaises(ValueError) as caught:
                secure319.load_map_rows(path)
            self.assertIn('mp_coMapList.csv', str(caught.exception))


class StampTests(unittest.TestCase):
    def build(self, directory, **kwargs):
        return secure319.build_secure_ddl(USER, profiles_dir=Path(directory) / 'profiles',
                                          tables_dir=directory, **kwargs)

    def test_typical_pvp_gates_are_stamped_and_pve_gates_are_not(self):
        with tempfile.TemporaryDirectory() as directory:
            write_tables(directory)
            ddl, note = self.build(directory)
            self.assertEqual((note['tables'], note['base']), ('ok', 'zeros'))
            self.assertEqual(len(ddl), secure319.RECORD_SIZE)
            self.assertEqual(flag(ddl, 3), secure319.FLAG_LEVEL)      # mp_map_a's own gate
            self.assertEqual(flag(ddl, 4), 0)                         # cf_ch_coop_x: PvE rows only
            self.assertEqual(flag(ddl, 7), 0)                         # uf_prestige_rank: no in-scope row names it
            for index in secure319.NAMELESS_GATE_INDICES:             # mp_terminal_cls' empty gate
                self.assertEqual(flag(ddl, index), secure319.FLAG_LEVEL)
            self.assertEqual(sorted(note['stamped']), sorted(['uf_map_a', 'index 0', 'index 1']))

    def test_a_named_gate_needs_no_nameless_slot_and_the_coop_gate_is_untouched(self):
        with tempfile.TemporaryDirectory() as directory:
            write_tables(directory, maps=(('mp_terminal_cls', 'war;gun', 'uf_map_a'),
                                          ('coop_b', 'zsurv;zhunt', 'cf_ch_coop_x'),
                                          ('coop_c', '', 'cf_ch_coop_x')))
            ddl, note = self.build(directory)
            self.assertEqual(note['stamped'], ['uf_map_a'])
            for index in (0, 1, 4, 7):
                self.assertEqual(flag(ddl, index), 0)

    def test_a_profile_keeps_its_own_values_and_higher_tiers(self):
        with tempfile.TemporaryDirectory() as directory:
            write_tables(directory)
            profiles = Path(directory) / 'profiles'
            base = bytearray(secure319.RECORD_SIZE)
            struct.pack_into('<i', base, 4840, 1234)      # experience
            struct.pack_into('<i', base, 4883, 12)        # rank
            struct.pack_into('<h', base, secure319.FLAGS_OFFSET + 2 * 3, 200)
            write_profile(profiles, 'mpdata_s.%d' % USER, base)
            ddl, note = self.build(directory)
            self.assertEqual(note['base'], 'mpdata_s.%d' % USER)
            self.assertEqual(struct.unpack_from('<i', ddl, 4883)[0], 12)
            self.assertEqual(struct.unpack_from('<i', ddl, 4840)[0], 1234)
            self.assertEqual(flag(ddl, 3), 200)                       # already higher, kept
            self.assertEqual(flag(ddl, 1), secure319.FLAG_LEVEL)
            self.assertNotIn('uf_map_a', note['stamped'])
            self.assertEqual(secure319.decode_stored(secure319.encode_stored(ddl)), ddl)

    def test_a_shared_mpdata_s_is_used_when_the_player_has_none(self):
        with tempfile.TemporaryDirectory() as directory:
            write_tables(directory)
            base = bytearray(secure319.RECORD_SIZE)
            struct.pack_into('<i', base, 4883, 30)
            write_profile(Path(directory) / 'profiles', 'mpdata_s', base)
            ddl, note = self.build(directory)
            self.assertEqual(note['base'], 'mpdata_s')
            self.assertEqual(struct.unpack_from('<i', ddl, 4883)[0], 30)

    def test_a_corrupt_stored_profile_falls_back_to_zeros(self):
        with tempfile.TemporaryDirectory() as directory:
            write_tables(directory)
            profiles = Path(directory) / 'profiles'
            profiles.mkdir()
            (profiles / ('mpdata_s.%d' % USER)).write_bytes(b'not a profile')
            ddl, note = self.build(directory)
            self.assertEqual(note['base'], 'zeros')
            self.assertEqual(flag(ddl, 3), secure319.FLAG_LEVEL)

    def test_missing_tables_give_an_unstamped_profile(self):
        with tempfile.TemporaryDirectory() as directory:
            ddl, note = self.build(directory)
            self.assertEqual((note['tables'], note['stamped']), ('missing', []))
            self.assertEqual(flag(ddl, 3), 0)
            results, note = secure319.handle(b'\x00', USER, profiles_dir=Path(directory) / 'profiles',
                                             tables_dir=directory)
            # no stored profile: the client keeps its old empty-success path (zeros crash it)
            self.assertEqual((note['tables'], len(results)), ('missing', 0))


class EnvelopeTests(unittest.TestCase):
    """The record the reply carries: the shape of the client's own 8/3 upload (live capture)."""

    def test_every_envelope_variant_carries_the_same_buffer(self):
        ddl = bytearray(secure319.RECORD_SIZE)
        stamp(ddl, 3)
        stored = secure319.secure_record(ddl)
        for variant in ('a', 'b', 'c'):
            with self.subTest(variant=variant):
                counter, compressed, one, checksum, payload = parse_record(
                    secure319.encode_record(stored, variant=variant))
                self.assertEqual((counter, one), (1, 1))
                self.assertEqual(checksum, struct.unpack_from('<I', stored)[0])
                if variant == 'a':
                    self.assertEqual((compressed, payload), (1, zlib.compress(stored)))
                elif variant == 'b':
                    self.assertEqual((compressed, payload), (1, zlib.compress(bytes(stored[4:]))))
                else:
                    self.assertEqual((compressed, payload), (0, bytes(stored)))

    def test_checksum_covers_the_stamped_buffer(self):
        with tempfile.TemporaryDirectory() as directory:
            write_tables(directory)
            ddl, _note = secure319.build_secure_ddl(
                USER, profiles_dir=Path(directory) / 'profiles', tables_dir=directory)
            stored = secure319.secure_record(ddl)
            self.assertEqual(len(stored), secure319.RECORD_SIZE + 4)
            self.assertEqual(struct.unpack_from('<I', stored)[0], zlib.crc32(bytes(ddl)) & 0xFFFFFFFF)
            self.assertEqual(secure319.decode_stored(zlib.compress(stored)), ddl)
            damaged = bytearray(stored)
            damaged[-1] ^= 0xFF
            self.assertIsNone(secure319.decode_stored(zlib.compress(bytes(damaged))))
            self.assertIsNone(secure319.decode_stored(zlib.compress(stored[:-1])))

    def test_handle_tags_the_player_id_and_carries_the_blob(self):
        with tempfile.TemporaryDirectory() as directory:
            write_tables(directory)
            write_profile(Path(directory) / 'profiles', 'mpdata_s.%d' % USER, bytearray(secure319.RECORD_SIZE))
            results, note = secure319.handle(b'\x00', USER, profiles_dir=Path(directory) / 'profiles',
                                             tables_dir=directory)
            self.assertEqual(len(results), 1)
            self.assertEqual(results[0][0], 10)
            self.assertEqual(struct.unpack_from('<Q', results[0], 1)[0], USER)
            _counter, _compressed, _one, checksum, payload = parse_record(results[0][9:])
            ddl = secure319.decode_stored(payload)
            self.assertEqual(flag(ddl, 3), secure319.FLAG_LEVEL)
            self.assertEqual(checksum, zlib.crc32(bytes(ddl)) & 0xFFFFFFFF)
            self.assertEqual(note['tables'], 'ok')


class DispatchTests(unittest.TestCase):
    """A 3.19 connection asking 8/2 gets the record instead of the empty fallback."""

    P = bytes.fromhex('c8000000c8000000d2000000d2000000000008002e7360dafd16fae7')

    def client_body(self, title=1002, seed=0, ticket=bytes(128)):
        # Same bit offsets as tests/test_lobby.py (exact-build analysis).
        fields = [(0, 8, 7), (8, 1, 1), (9, 5, 8), (14, 32, title),
                  (46, 5, 8), (51, 32, seed), (83, 1024, int.from_bytes(ticket, 'little'))]
        result = bytearray(139)
        for offset, width, value in fields:
            for bit in range(width):
                if value & (1 << bit):
                    result[(offset + bit) // 8] |= 1 << ((offset + bit) % 8)
        return bytes(result)

    def test_task_2_answers_with_the_secure_record(self):
        import hashlib
        import hmac
        import socket
        import threading
        import time
        from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
        from local_auth.frames import decode_server_data
        from local_auth.profiles import ProfileStore
        from local_auth.server import make_server
        import local_auth.lobby as lobby

        P = self.P[:12] + bytes.fromhex('dc000000') + self.P[16:]      # 3.19.26.22: protocol 220
        with tempfile.TemporaryDirectory() as directory:
            write_tables(directory)
            profiles = Path(directory) / 'profiles'
            saved = (lobby.SECURE_PROFILES_DIR, lobby.TABLES_DIR, lobby.FRIENDS_319_PATH)
            lobby.SECURE_PROFILES_DIR, lobby.TABLES_DIR = profiles, Path(directory)
            lobby.FRIENDS_319_PATH = Path(directory) / 'friends319.sqlite'
            player = ProfileStore(Path(directory) / 'profiles.db').get_or_create('SecureTest')
            write_profile(profiles, 'mpdata_s.%d' % player.user_id, bytearray(secure319.RECORD_SIZE))
            auth = make_server(player, port=0)
            token = b'T' * 128
            auth.sessions[token] = {'profile': player, 'expires': time.time() + 300,
                                    'iv_seed': 42, 'title_id': 1002}
            events = []
            server = lobby.make_lobby_server(auth, port=0, event=lambda kind, **kw: events.append((kind, kw)))
            thread = threading.Thread(target=server.serve_forever, daemon=True)
            thread.start()

            def read_exact(conn, length):
                result = b''
                while len(result) < length:
                    chunk = conn.recv(length - len(result))
                    if not chunk:
                        raise AssertionError('premature close')
                    result += chunk
                return result

            try:
                with socket.create_connection(server.server_address, timeout=5) as conn:
                    conn.sendall(P)
                    header = read_exact(conn, 26)
                    prefix = bytes.fromhex('95000000ab82') + self.client_body(seed=42, ticket=token)
                    th = hashlib.sha1(P[8:] + header + prefix).digest()
                    prk = hmac.digest(th, player.auth_key, 'sha1')
                    challenge = hmac.digest(prk, b'CLIENTCHAL\x01', 'sha1')[:16]
                    conn.sendall(prefix + challenge[:8])
                    read_exact(conn, 14)
                    previous = b''
                    material = b''
                    for counter in range(1, 5):
                        previous = hmac.digest(prk, previous + b'BDDATA' + bytes([counter]), 'sha1')
                        material += previous
                    # the client's own frame for service 8 task 2: no arguments
                    plain = struct.pack('<I', 4) + b'\x86' + bytes([8, 3, 2, 0])
                    plain += bytes((-len(plain)) % 16)
                    iv = bytes(16)
                    cipher = Cipher(algorithms.AES(material[40:56]), modes.CBC(iv)).encryptor()
                    encrypted = cipher.update(plain) + cipher.finalize()
                    frame = (struct.pack('<I', 30 + len(encrypted)) + b'\xab\x85' + struct.pack('<I', 1) + iv
                             + encrypted)
                    conn.sendall(frame + hmac.digest(material[:20], frame, 'sha1')[:8])
                    for _ in range(200):
                        if any(kind == 'secure_profile_served' for kind, _kw in events):
                            break
                        time.sleep(.01)
                    served = [kw for kind, kw in events if kind == 'secure_profile_served']
                    self.assertEqual(len(served), 1)
                    self.assertEqual((served[0]['player'], served[0]['tables']), ('SecureTest', 'ok'))

                    class Keys:
                        s2c_aes = material[56:72]
                        s2c_mac = material[20:40]

                    length = struct.unpack('<I', read_exact(conn, 4))[0]
                    reply = struct.pack('<I', length) + read_exact(conn, length)
                    inner_type, body = decode_server_data(reply, Keys, expected_counter=1)
                    self.assertEqual(inner_type, 1)
                    self.assertEqual(body[:9], bytes([10]) + struct.pack('<Q', 1))    # transaction 1
                    self.assertEqual(body[9:14], bytes([8, 0, 0, 0, 0]))              # error 0
                    self.assertEqual(body[14:16], bytes([3, 2]))                      # task 2
                    self.assertEqual(body[16:21], bytes([8, 1, 0, 0, 0]))             # one result
                    self.assertEqual(body[21:26], bytes([8, 1, 0, 0, 0]))             # record length 1
                    self.assertEqual(body[26:35], bytes([10]) + struct.pack('<Q', player.user_id))
                    self.assertEqual(body[35], 8)                                    # record: u32 counter
                    ddl = secure319.decode_stored(parse_record(body[35:])[4])
                    self.assertEqual(flag(ddl, 3), secure319.FLAG_LEVEL)
            finally:
                if lobby._friends_319 is not None:      # releases its sqlite handle so the temp dir can go
                    lobby._friends_319.close()
                    lobby._friends_319 = None
                lobby.SECURE_PROFILES_DIR, lobby.TABLES_DIR, lobby.FRIENDS_319_PATH = saved
                server.shutdown()
                server.server_close()
                thread.join(3)
                auth.server_close()


if __name__ == '__main__':
    unittest.main()
