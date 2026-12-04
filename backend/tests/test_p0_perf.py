import json
import sys
import tempfile
import unittest
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from local_auth.friends319 import Friends319
from local_auth.matchmaking319 import KNOWN_MAPS, name_for_crc, names_from_playlists
from local_auth.server import RotatingJsonlLog
from local_auth.store319 import MAX_REPLY, SUMMARY_TASK, Store319


class P0PerfTests(unittest.TestCase):
    def test_store319_wal_catalog_cache_and_summary_budget(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            csv_path = tmp_path / 'items.csv'
            csv_path.write_text('\n'.join(f'{i},item_{i},wea,,,' for i in range(1, 3001)), encoding='utf-8')
            cat_path = tmp_path / 'store319_catalog.json'
            cat_path.write_text(json.dumps({'skus': {'1': {'price': 10, 'currency': 1, 'items': []}}}), encoding='utf-8')

            store = Store319(tmp_path / 'store.sqlite3', items_csv=csv_path, catalog_path=cat_path, persistent=True)
            try:
                mode = store._conn.execute('PRAGMA journal_mode').fetchone()[0]
                self.assertEqual(mode.lower(), 'wal')

                cat1 = store.catalog()
                self.assertIn(1, cat1)
                cat_path.write_text(json.dumps({'skus': {'2': {'price': 20, 'currency': 1, 'items': []}}}), encoding='utf-8')
                cat2 = store.catalog()
                self.assertIn(2, cat2)
                self.assertNotIn(1, cat2)

                body, note = store.handle(SUMMARY_TASK, b'', user_id=42, transaction_id=1)
                self.assertLess(len(body), MAX_REPLY)
                self.assertGreater(note['items'], 100)
            finally:
                store.close()

    def test_friends319_batched_names(self):
        with tempfile.TemporaryDirectory() as tmp:
            f = Friends319(Path(tmp) / 'friends.sqlite3', persistent=True)
            try:
                f.register(101, 'Alice')
                f.register(102, 'Bob')
                f.register(103, 'Charlie')
                with f.lock, f._conn as conn:
                    names = f._names(conn, [101, 102, 999])
                self.assertEqual(names, {101: 'Alice', 102: 'Bob'})
            finally:
                f.close()

    def test_matchmaking_crc_and_playlist_cache(self):
        self.assertEqual(name_for_crc(zlib.crc32(b'mp_nuked'), KNOWN_MAPS), 'mp_nuked')
        self.assertIsNone(name_for_crc(0x12345678, KNOWN_MAPS))
        with tempfile.TemporaryDirectory() as tmp:
            p = Path(tmp) / 'pl.info'
            p.write_text('mp_nuked\nscript war\n', encoding='utf-8')
            maps1, modes1 = names_from_playlists(p)
            self.assertIn('mp_nuked', maps1)
            self.assertIn('war', modes1)
            p.write_text('mp_raid\nscript dm\n', encoding='utf-8')
            maps2, modes2 = names_from_playlists(p)
            self.assertIn('mp_raid', maps2)
            self.assertIn('dm', modes2)

    def test_rotating_jsonl_log(self):
        with tempfile.TemporaryDirectory() as tmp:
            log_path = Path(tmp) / 'local-auth.jsonl'
            rot = RotatingJsonlLog(log_path, max_bytes=100, echo=False)
            try:
                for i in range(10):
                    rot.write_line(json.dumps({'i': i, 'pad': 'x' * 20}))
            finally:
                rot.close()
            self.assertTrue(log_path.exists())
            self.assertTrue((Path(tmp) / 'local-auth.jsonl.1').exists())
            self.assertLessEqual(log_path.stat().st_size, 100)


if __name__ == '__main__':
    unittest.main()
