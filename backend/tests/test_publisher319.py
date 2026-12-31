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
        import re
        text = PUBLISHER_319_GENERATORS['mp_playlists_shipRetail_release.info']().decode('ascii')
        self.assertIn('gametype zm\nname MPUI_ZOMBIE\nscript zm', text)
        self.assertIn('0 0 "" "Zombie Siege" "Zombie Siege"', text)
        pids = [int(m) for m in re.findall(r'^playlist (\d+)$', text, re.M)]
        self.assertGreater(len(pids), 0)
        self.assertLessEqual(max(pids), 319)
        self.assertEqual(len(pids), len(set(pids)))
        missing = Path('nonexistent_dir_12345') / 'mp_playlists_shipRetail_release.info'
        maps, modes = mm.names_from_playlists(missing)
        self.assertIn('zm', modes)
        for zm_map in ('zm_asylum_sh', 'zm_prototype_sh', 'zm_sumpf_sh', 'zm_factory_sh'):
            self.assertIn(zm_map, maps)
        factory_match = re.search(
            r'^playlist (\d+)\n(?:(?!^playlist ).)*?name english "Factory - Hero"\n(?:(?!^playlist ).)*?^zm_factory_sh,zm,1$',
            text, re.M | re.S)
        self.assertIsNotNone(factory_match)
        choice = mm.playlist_choice(missing, int(factory_match.group(1)))
        self.assertEqual(choice, ('zm_factory_sh', 'zm'))

    def test_generated_playlists_cover_all_pve_dmz_and_training_tabs(self):
        import re
        text = PUBLISHER_319_GENERATORS['mp_playlists_shipRetail_release.info']().decode('ascii')
        for gt, script in (
            ('zarena', 'zarena'),
            ('coop', 'coop'),
            ('zhunt', 'zhunt'),
            ('dmz', 'dmz'),
            ('tdmz', 'tdmz'),
        ):
            self.assertIn('gametype %s\n' % gt, text)
            self.assertIn('script %s\n' % script, text)
        # PVE categories (page 0)
        for label in ('Zombie Siege', 'Zombie Arena', 'Survival', 'Zombie Hunter', 'Training'):
            self.assertRegex(text, re.compile(r'^catinfo \d+ 0 0 "" "%s" "%s"$' % (re.escape(label), re.escape(label)), re.M))
        # Brave Game category on PVP page (and auto-populated into Brave Game tab via dmz/tdmz gametypes)
        self.assertRegex(text, re.compile(r'^catinfo \d+ 1 0 "" "Brave Game" "Brave Game"$', re.M))
        # Unlimited difficulty rules matching retail 3.19 Scaleform AS3 (UiCppMatchSelectView)
        self.assertIn('rule zarena_round_table unlimited', text)
        self.assertIn('rule scr_survival_unlimited_waves 1', text)
        self.assertIn('rule scr_survival_plus_mode 1', text)
        # Firing range training + Zombie Arena + Survival + Zombie Hunter + DMZ maps
        missing = Path('nonexistent_dir_12345') / 'mp_playlists_shipRetail_release.info'
        maps, modes = mm.names_from_playlists(missing)
        for expected_mode in ('war', 'dm', 'dom', 'sd', 'conf', 'cha', 'zm', 'zarena', 'coop', 'zhunt', 'dmz', 'tdmz'):
            self.assertIn(expected_mode, modes)
        for expected_map in (
            'za_coliseum', 'za_island',
            'coop_survival_mp_cross_fire', 'coop_survival_mp_firingrange',
            'coop_train_mp_firingrange', 'coop_training_mp_cargoship',
            'mp_deathmarch_chap1', 'mp_battlecity', 'mp_battlecity_mountains',
        ):
            self.assertIn(expected_map, maps)

    def test_every_generated_playlist_has_retail_type_flag(self):
        """Every generated playlist must emit a 3.19 PlayListType flag (sub_762470).

        MatchController.listPlayListMP() only keeps RANKED (1) and COMBAT (2), and
        listPlayListPve() only keeps PVE_TYPES (SURVIVAL=4, CYBORG=5, ZARENA=6,
        ZOMBIESURVIVAL=7, ZCHAMP=8, ZHUNTER=9, TD=10). Without a flag keyword,
        sub_762470 returns 0 (NONE) and the UI displays 'Playlist not found'.
        """
        import re
        from local_auth import publisher319 as p319

        text = PUBLISHER_319_GENERATORS['mp_playlists_shipRetail_release.info']().decode('ascii')
        blocks = re.split(r'(?m)^(?=playlist \d+$)', text)
        playlist_blocks = [b for b in blocks if b.startswith('playlist ')]
        self.assertGreater(len(playlist_blocks), 0)

        expected_flag_by_category = {
            p319.CATEGORY_BASE + idx: 'ranked' for idx in range(len(p319.GAMETYPES))
        }
        expected_flag_by_category.update({
            p319.BRAVE_GAME_CATEGORY: 'ranked',
            p319.PVE_ZOMBIE_SIEGE_CATEGORY: 'cyborg',
            p319.PVE_ZOMBIE_ARENA_CATEGORY: 'zarena',
            p319.PVE_SURVIVAL_CATEGORY: 'survival',
            p319.PVE_ZOMBIE_HUNTER_CATEGORY: 'zhunt',
            p319.PVE_TRAINING_CATEGORY: 'survival',
        })

        for block in playlist_blocks:
            lines = [line.strip() for line in block.splitlines() if line.strip()]
            pid = lines[0]
            cat_match = re.search(r'^category (\d+)$', block, re.M)
            self.assertIsNotNone(cat_match, pid)
            cat_id = int(cat_match.group(1))
            self.assertIn(cat_id, expected_flag_by_category, f'{pid} has unexpected category {cat_id}')
            expected_flag = expected_flag_by_category[cat_id]
            self.assertIn(
                expected_flag,
                lines,
                f'{pid} (category {cat_id}) missing retail type flag {expected_flag!r}',
            )


if __name__ == '__main__':
    unittest.main()
