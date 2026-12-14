import tempfile
import unittest
from pathlib import Path

try:
    from local_auth.profiles import ProfileStore
except ImportError:
    ProfileStore = None


class ProfileTests(unittest.TestCase):
    def test_names_are_normalized_and_unsafe_names_are_rejected(self):
        self.assertIsNotNone(ProfileStore)
        with tempfile.TemporaryDirectory() as directory:
            store = ProfileStore(Path(directory) / 'profiles.sqlite3')
            self.assertEqual(store.get_or_create('  Caf\u00e9  '),
                             store.get_or_create('Cafe\u0301'))
            for name in ('', '   ', 'bad\nname', 'bad\x00name', '\u202eevil', 'x' * 32, '\u754c' * 11):
                with self.subTest(name=repr(name)), self.assertRaises(ValueError):
                    store.get_or_create(name)
            with self.assertRaises(TypeError):
                store.get_or_create(123)

    def test_cli_creates_a_named_profile_without_printing_key(self):
        import json
        import subprocess
        import sys
        with tempfile.TemporaryDirectory() as directory:
            command = [sys.executable, '-m', 'local_auth', 'profile', 'LocalPlayer',
                       '--database', str(Path(directory) / 'profiles.sqlite3')]
            first = subprocess.run(command, capture_output=True, text=True)
            self.assertEqual(first.returncode, 0, first.stderr)
            data = json.loads(first.stdout)
            self.assertEqual(set(data), {'name', 'user_id'})
            self.assertEqual(data['name'], 'LocalPlayer')
            second = subprocess.run(command, capture_output=True, text=True)
            self.assertEqual(second.returncode, 0, second.stderr)
            self.assertEqual(json.loads(second.stdout), data)

    def test_name_has_stable_local_identity_across_reopen(self):
        self.assertIsNotNone(ProfileStore, 'local profile store is not implemented')
        with tempfile.TemporaryDirectory() as directory:
            db = Path(directory) / 'profiles.sqlite3'
            first = ProfileStore(db).get_or_create('player')
            second = ProfileStore(db).get_or_create('player')
            self.assertEqual(first, second)
            self.assertEqual(first.name, 'player')
            self.assertGreater(first.user_id, 0)
            self.assertLess(first.user_id, 1 << 63)
            self.assertEqual(first.auth_key, second.auth_key)
            self.assertEqual(len(first.auth_key), 24)

    def test_account_keeps_identity_across_name_changes(self):
        with tempfile.TemporaryDirectory() as directory:
            store = ProfileStore(Path(directory) / 'profiles.sqlite3')
            first = store.get_or_create('Alpha', 'a1b2c3')
            renamed = store.get_or_create('Bravo', 'a1b2c3')
            self.assertEqual(renamed.name, 'Bravo')
            self.assertEqual((renamed.user_id, renamed.auth_key), (first.user_id, first.auth_key))
            other = store.get_or_create('Bravo', 'ffff')
            self.assertNotEqual(other.user_id, first.user_id)
            for account in ('', 'has space', 'a:b', 'x' * 65):
                with self.subTest(account=account), self.assertRaises(ValueError):
                    store.get_or_create('Alpha', account)

    def test_new_account_adopts_the_profile_of_its_name_once(self):
        with tempfile.TemporaryDirectory() as directory:
            store = ProfileStore(Path(directory) / 'profiles.sqlite3')
            legacy = store.get_or_create('Alpha')
            adopted = store.get_or_create('Alpha', 'acc1')
            self.assertEqual(adopted.user_id, legacy.user_id)
            self.assertEqual(store.get_or_create('Charlie', 'acc1').user_id, legacy.user_id)
            # the old name is free again and a second account does not inherit it
            self.assertNotEqual(store.get_or_create('Alpha', 'acc2').user_id, legacy.user_id)
            self.assertNotEqual(store.get_or_create('Alpha').user_id, legacy.user_id)

    def test_adopt_name_picks_the_profile_a_new_account_takes_over(self):
        with tempfile.TemporaryDirectory() as directory:
            store = ProfileStore(Path(directory) / 'profiles.sqlite3')
            legacy = store.get_or_create('yuzu')
            # renamed before the first launch: the launcher still names the old one
            rainbow = store.get_or_create('^:yuzu', 'acc1', adopt_name='yuzu')
            self.assertEqual((rainbow.name, rainbow.user_id), ('^:yuzu', legacy.user_id))
            other = store.get_or_create('Dup', 'acc2')
            # '' = a new launcher profile: nothing is adopted, not even its own name's profile
            store.get_or_create('Echo')
            fresh = store.get_or_create('Echo', 'acc3', adopt_name='')
            self.assertNotEqual(fresh.user_id, store.get_or_create('Echo').user_id)
            self.assertNotEqual(other.user_id, legacy.user_id)

    def test_database_from_before_accounts_is_migrated(self):
        import sqlite3
        with tempfile.TemporaryDirectory() as directory:
            db = Path(directory) / 'profiles.sqlite3'
            with sqlite3.connect(db) as conn:
                conn.execute('CREATE TABLE profiles (name TEXT PRIMARY KEY, user_id INTEGER UNIQUE NOT NULL, '
                             'auth_key BLOB NOT NULL)')
                conn.execute('INSERT INTO profiles VALUES (?, ?, ?)', ('yuzu', 4242, b'k' * 24))
            conn.close()
            store = ProfileStore(db)
            self.assertEqual(store.get_or_create('yuzu').user_id, 4242)
            self.assertEqual(store.get_or_create('NewName', 'deadbeef').user_id != 4242, True)
            self.assertEqual(ProfileStore(db).get_or_create('yuzu', 'cafe').user_id, 4242)
            self.assertEqual(store.get_or_create('Renamed', 'cafe').user_id, 4242)

    def test_merges_legacy_build_profiles319_sqlite3_into_backend_data_db(self):
        import sqlite3
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            legacy_db = root / 'build' / 'profiles319.sqlite3'
            legacy_db.parent.mkdir(parents=True)
            with sqlite3.connect(legacy_db) as conn:
                conn.execute('CREATE TABLE profiles (account TEXT PRIMARY KEY, name TEXT NOT NULL, '
                             'user_id INTEGER UNIQUE NOT NULL, auth_key BLOB NOT NULL)')
                conn.execute('INSERT INTO profiles VALUES (?, ?, ?, ?)',
                             ('31af3413829affb4', '^:root', 0x09b1ba516d50b626, b'r' * 24))
            conn.close()

            modern_db = root / 'backend' / 'data' / 'profiles.sqlite3'
            # Even if modern_db already exists with another row, the legacy account is imported cleanly.
            existing = ProfileStore(modern_db).get_or_create('^1rootedplayer')
            reopened = ProfileStore(modern_db)
            imported = reopened.get_or_create('^5root', '31af3413829affb4', adopt_name='^:root')
            self.assertEqual(imported.user_id, 0x09b1ba516d50b626)
            self.assertEqual(imported.name, '^5root')
            self.assertEqual(reopened.get_or_create('^1rootedplayer').user_id, existing.user_id)


if __name__ == '__main__':
    unittest.main()
