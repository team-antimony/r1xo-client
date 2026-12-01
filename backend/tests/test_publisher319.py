import re
import unittest
import zlib

import make_publisher319 as pub
from local_auth.motd import BROADCAST_TEXT, build_broadcast, debug_broadcast


class PlaylistTests(unittest.TestCase):
    def setUp(self):
        self.text = pub.build_playlists()
        self.lines = self.text.splitlines()

    def test_numbers_and_categories_are_valid(self):
        numbers = [int(l.split()[1]) for l in self.lines if l.startswith('playlist ')]
        self.assertEqual(numbers, list(range(pub.PLAYLIST_BASE, pub.PLAYLIST_BASE + len(numbers))))
        self.assertLessEqual(max(numbers), 319)
        defined = {int(l.split()[1]) for l in self.lines if l.startswith('catinfo ')}
        used = {int(l.split()[1]) for l in self.lines if l.startswith('category ')}
        self.assertEqual(used, defined)

    def test_every_playlist_has_a_rotation_of_known_maps_and_modes(self):
        maps = {m for m, _, _ in pub.MAPS}
        modes = {g[0] for g in pub.GAMETYPES}
        blocks = self.text.split('playlist ')[1:]
        for block in blocks:
            rotation = re.findall(r'^(mp_\w+),(\w+),1$', block, re.M)
            self.assertTrue(rotation, block[:40])
            for map_name, mode in rotation:
                self.assertIn(map_name, maps)
                self.assertIn(mode, modes)

    def test_no_build_filter_and_ascii_only(self):
        self.assertNotIn('buildversion', self.text)
        self.text.encode('ascii')


class DailyAndMarketTests(unittest.TestCase):
    def test_daily_challenges_have_ten_slots_per_day(self):
        text = zlib.decompress(pub.build_daily_challenges()).decode()
        days = re.findall(r'^\[(\d{8})\]$', text, re.M)
        self.assertEqual(len(days), pub.DAILY_DAYS)
        for section in text.split('[')[1:]:
            self.assertEqual(len(re.findall(r'^challenge_\d+=ch_\w+,\d,\d$', section, re.M)), 10)
            self.assertEqual(len(re.findall(r'^reward_\d=', section, re.M)), 4)

    def test_market_ui_is_zlib_ini(self):
        self.assertIn(b'[supply_drop_list]', zlib.decompress(pub.build_market_ui()))


class BroadcastTests(unittest.TestCase):
    def test_tag_layout(self):
        data = build_broadcast('hello', now=1000, priority=2, seconds=60)
        self.assertEqual(data, b'<MSG P=2,T=1060 />hello\n')
        self.assertLessEqual(len(build_broadcast('x' * 5000, now=0)), 2047)

    def test_public_testing_branch_notice(self):
        data = debug_broadcast(now=1000)
        self.assertTrue(data.startswith(b'<MSG P=1,T=4600 />PUBLIC TESTING BRANCH'))
        self.assertIn(BROADCAST_TEXT.encode('utf-8'), data)
        self.assertIn('公开测试版'.encode('utf-8'), data)
        self.assertNotIn(b'CLOSED BETA', data)
        self.assertNotIn(b'backend online', data)
