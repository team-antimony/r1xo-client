import unittest

from local_auth.steam.presence import Presence


class FakePresenceApi:
    def __init__(self):
        self.set = []
        self.cleared = []

    def set_presence(self, key, value):
        self.set.append((key, value))
        return True

    def clear_presence(self, key):
        self.cleared.append(key)


class PresenceTests(unittest.TestCase):
    def test_change_only_dedupe(self):
        presence = Presence()
        api = FakePresenceApi()
        self.assertTrue(presence.set('r1xo', '0.1.0-dev.39'))
        self.assertFalse(presence.set('r1xo', '0.1.0-dev.39'))
        self.assertEqual(presence.apply(api), 1)
        self.assertEqual(api.set, [('r1xo', '0.1.0-dev.39')])
        self.assertEqual(presence.apply(api), 0)
        self.assertTrue(presence.set('r1xo', '0.1.0-dev.40'))
        self.assertEqual(presence.apply(api), 1)
        self.assertEqual(api.set[-1], ('r1xo', '0.1.0-dev.40'))

    def test_empty_value_clears(self):
        presence = Presence()
        api = FakePresenceApi()
        presence.set('connect', 'connect 1.2.3.4:28960')
        presence.apply(api)
        presence.set('connect', '')
        self.assertEqual(presence.apply(api), 1)
        self.assertEqual(api.cleared, ['connect'])
        self.assertEqual(presence.values(), {})

    def test_clear_on_shutdown(self):
        presence = Presence()
        api = FakePresenceApi()
        presence.set('r1xo', 'v1')
        presence.set('connect', 'connect h:28960')
        presence.apply(api)
        presence.clear(api)
        self.assertEqual(sorted(api.cleared), ['connect', 'r1xo'])
        self.assertEqual(api.set, [('r1xo', 'v1'), ('connect', 'connect h:28960')])

    def test_two_keys_are_independent(self):
        presence = Presence()
        api = FakePresenceApi()
        presence.set('r1xo', 'v1')
        presence.set('connect', 'connect h:1')
        presence.apply(api)
        presence.set('connect', '')
        presence.apply(api)
        self.assertEqual(presence.values(), {'r1xo': 'v1'})


if __name__ == '__main__':
    unittest.main()
