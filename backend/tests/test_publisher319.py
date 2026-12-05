import tempfile
import unittest
import zlib
from pathlib import Path

from local_auth.publisher319 import PUBLISHER_319_GENERATORS
from local_auth.storage import publisher_file_reply
from local_auth import matchmaking319 as mm


def _req(name):
    return bytes.fromhex('100010') + name.encode('ascii') + b'\x00\x00'


class Publisher319Tests(unittest.TestCase):
    def test_generated_files_served_when_folder_empty(self):
        with tempfile.TemporaryDirectory() as tmp:
            for name in ('mp_playlists_shipRetail_release.info', 'daily_challenge_config.info',
                         'market_ui.info', 'tlogconfig.info', 'market-down.info'):
                results, note = publisher_file_reply(_req(name), tmp, generate=PUBLISHER_319_GENERATORS)
                self.assertEqual(note['source'], 'generated', name)
                self.assertGreater(note['bytes'], 0, name)
                self.assertEqual(len(results), 1)

            # configs_s.info has no generator and must return an empty blob cleanly
            results, note = publisher_file_reply(_req('configs_s.info'), tmp, generate=PUBLISHER_319_GENERATORS)
            self.assertEqual(note['source'], 'empty')
            self.assertEqual(note['bytes'], 0)

    def test_zlib_files_decompress_cleanly(self):
        daily = zlib.decompress(PUBLISHER_319_GENERATORS['daily_challenge_config.info']()).decode('ascii')
        self.assertIn('challenge_1=', daily)
        market = zlib.decompress(PUBLISHER_319_GENERATORS['market_ui.info']()).decode('ascii')
        self.assertIn('[supply_drop_info]', market)

    def test_matchmaking_falls_back_to_generated_playlists(self):
        missing = Path('nonexistent_dir_12345') / 'mp_playlists_shipRetail_release.info'
        maps, modes = mm.names_from_playlists(missing)
        self.assertIn('mp_nuked', maps)
        self.assertIn('mp_raid', maps)
        self.assertIn('war', modes)
        choice = mm.playlist_choice(missing, 1)
        self.assertIsNotNone(choice)
        self.assertEqual(choice[1], 'tdm')

    def test_generated_playlists_include_zombie_siege_pve(self):
        text = PUBLISHER_319_GENERATORS['mp_playlists_shipRetail_release.info']().decode('ascii')
        self.assertIn('gametype zm\nname MPUI_ZOMBIE\nscript zm', text)
        self.assertIn('catinfo 107 0 0 "" "Zombie Siege" "Zombie Siege"', text)
        self.assertIn('playlist 319\n', text)
        self.assertNotIn('playlist 320\n', text)
        missing = Path('nonexistent_dir_12345') / 'mp_playlists_shipRetail_release.info'
        maps, modes = mm.names_from_playlists(missing)
        self.assertIn('zm', modes)
        for zm_map in ('zm_asylum_sh', 'zm_prototype_sh', 'zm_sumpf_sh', 'zm_factory_sh'):
            self.assertIn(zm_map, maps)
        choice = mm.playlist_choice(missing, 319)
        self.assertEqual(choice, ('zm_factory_sh', 'zm'))


if __name__ == '__main__':
    unittest.main()
