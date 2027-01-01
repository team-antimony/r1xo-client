"""Regression tests for supply drop simulation, 100% unlock-all coverage, and 3.19 client unlock hooks."""
from pathlib import Path
import random
import re
import struct
import tempfile
import unittest
import zlib

from economy.models import ITEM_SUPPLY_ADVANCED, ITEM_SUPPLY_BASIC, MODE_UNLOCK_ALL
from economy.service import EconomyService
from economy.sqlite_store import SqliteEconomyRepository
from economy.tables import build_default_supply_pools
from local_auth import lobby, secure319
from local_auth.publisher319 import build_market_ui_with_pools
from local_auth.store319 import (
    ITEMS_CSV,
    MAX_REPLY,
    SUPPLY_DROP_ITEM_IDS,
    UNRESOLVABLE_ITEMS,
    WEAPON_MAX_XP,
    Store319,
    grant_item_rows,
    grant_items,
    marketplace_rows,
)

CLIENT_ROOT = Path(__file__).resolve().parent.parent.parent
TABLES_DIR = CLIENT_ROOT / 'data' / '319' / 'tables'
USER = 0x1122334455667788


class SupplyDropSimulationAndUnlockAllTests(unittest.TestCase):
    def test_supply_drops_enabled_by_default_in_lobby(self):
        self.assertTrue(lobby.SUPPLY_DROPS_ENABLED)

    def test_synthetic_unlock_all_store_and_supply_simulation(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            csv_path = tmp_path / 'items.csv'
            csv_path.write_text(
                '10001,m4_mp,wea,ast,,,1,0,1,0\n'
                '10014,uzi_mp,wea,smg,,,0,0,0,0\n'
                '10068,spbcgunship_mp,wea,ast,,,0,0,1,0\n'
                '10500,m4_dragon_mp,wea,w0,,,1,3,1,0\n'
                '545,cha_INFbaseA,cha,cha,,,1,0,1,0\n'
                '100,heg_scarfmask,cat,heg,,,1,0,1,0\n'
                '10005,pcb_pick10,pcb,,,,1,2,1,0\n'
                '40000,badge_xpboost,bdg,,,,1,0,1,0\n'
                '60013,emo_fingerwag,itm,emo,,,1,0,1,0\n'
                '60023,emo_UNUSED1,itm,emo,,,0,0,0,0\n'
                '60216,supply_basic,itm,sup,,,1,1,1,1\n'
                '60217,supply_advanced,itm,sup,,,1,1,1,1\n',
                encoding='utf-8',
            )
            st = Store319(tmp_path / 'store.sqlite', items_csv=csv_path, infinite_currency=True)
            inv = {item_id: (qty, xp, exp) for item_id, qty, xp, exp in st.inventory(USER)}
            # Blocked placeholders excluded; offer=0 usable weapon (uzi_mp) included!
            self.assertNotIn(10068, inv)
            self.assertNotIn(60023, inv)
            self.assertIn(10014, inv)
            self.assertEqual(inv[10001][1], WEAPON_MAX_XP)
            self.assertEqual(inv[10014][1], WEAPON_MAX_XP)
            self.assertEqual(inv[10500][1], WEAPON_MAX_XP)
            self.assertEqual(inv[60216][0], 99)
            self.assertEqual(inv[60217][0], 99)

            rows = marketplace_rows(csv_path)
            pools = build_default_supply_pools(rows, unresolvable=UNRESOLVABLE_ITEMS)
            repo = SqliteEconomyRepository(tmp_path / 'eco.sqlite', persistent=True)
            try:
                svc = EconomyService(
                    repo,
                    mode=MODE_UNLOCK_ALL,
                    seed_items_provider=lambda: sorted(inv.keys()),
                    supply_pools=pools,
                    supply_drops_enabled=True,
                    rng=random.Random(42),
                )
                reply = svc.consume_supply_drop(USER, ITEM_SUPPLY_ADVANCED, client_tx='synth_sim_0001', now=6000)
                self.assertEqual(reply['Action'], 'ConsumeSupplyDrop')
                self.assertEqual(reply['Status'], 'ok')
                self.assertEqual(reply['ReplacedItems'], [])
                self.assertEqual(len(reply['GrantedItems']), 3)
                self.assertGreaterEqual(reply['ConsumedItems'][0]['item_quantity'], 99)
                for g in reply['GrantedItems']:
                    self.assertFalse(g['alternative_granted'])
                    self.assertEqual(g['expire_date_time'], 0xFFFFFFFF)
            finally:
                repo.close()

    def test_unlock_all_store_seeds_crates_99_and_max_weapon_xp(self):
        rows = marketplace_rows(ITEMS_CSV)
        if not rows:
            self.skipTest('3.19 marketplace table not staged')
        with tempfile.TemporaryDirectory() as tmp:
            st = Store319(Path(tmp) / 'store.sqlite', items_csv=ITEMS_CSV, infinite_currency=True)
            inv = {item_id: (qty, xp, exp) for item_id, qty, xp, exp in st.inventory(USER)}
            for cid in SUPPLY_DROP_ITEM_IDS:
                self.assertIn(cid, inv)
                self.assertGreaterEqual(inv[cid][0], 99)
                self.assertIsNone(inv[cid][2])
            wea_rows = [r for r in grant_item_rows(ITEMS_CSV) if r.type == 'wea']
            self.assertGreater(len(wea_rows), 1000)
            for r in wea_rows:
                self.assertIn(r.id, inv)
                self.assertEqual(inv[r.id][1], WEAPON_MAX_XP)
            # Fits inside a single Demonware task 203 reply with zero drops
            body, note = st.handle(203, b'\x10\x00\x06\x20\x4e\x00', user_id=USER, transaction_id=1)
            self.assertEqual(note['items'], len(grant_items(ITEMS_CSV)))
            self.assertNotIn('dropped', note)
            self.assertLess(len(body) + 20, MAX_REPLY)

    def test_supply_drop_pools_are_subset_of_unlock_all_and_simulate_cleanly(self):
        rows = marketplace_rows(ITEMS_CSV)
        if not rows:
            self.skipTest('3.19 marketplace table not staged')
        granted = set(grant_items(ITEMS_CSV))
        unresolvable_ids = {r.id for r in rows if r.name in UNRESOLVABLE_ITEMS}
        pools = build_default_supply_pools(rows, unresolvable=UNRESOLVABLE_ITEMS)
        self.assertIn(ITEM_SUPPLY_BASIC, pools)
        self.assertIn(ITEM_SUPPLY_ADVANCED, pools)

        for drop_id, pool in pools.items():
            self.assertTrue(pool.enabled)
            self.assertGreater(len(pool.entries), 30, f'pool {drop_id} should be rich')
            entry_ids = {e.item_id for e in pool.entries}
            self.assertFalse(entry_ids & unresolvable_ids)
            # Every supply-drop item is ALSO already unlocked by unlock-all
            self.assertTrue(entry_ids.issubset(granted),
                            f'pool {drop_id} contains items missing from unlock-all: {entry_ids - granted}')

        # market_ui.info INI publishes both supply drops cleanly in retail sub_4AECE0 format
        ini = zlib.decompress(build_market_ui_with_pools(supply_pools=pools)).decode('ascii')
        self.assertIn('[supply_drop_list]', ini)
        self.assertIn('0=60216', ini)
        self.assertIn('1=60217', ini)
        self.assertIn('60216_Enabled=1', ini)
        self.assertIn('60217_Enabled=1', ini)
        self.assertIn('60216_SupplyMultipleConsume=1', ini)
        self.assertIn('60217_SupplyMultipleConsume=1', ini)
        self.assertIn('[supply_drop_samples]', ini)
        self.assertIn('[supply_drop_featured]', ini)

        # Simulate opening both Basic and Advanced crates in MODE_UNLOCK_ALL
        with tempfile.TemporaryDirectory() as tmp:
            repo = SqliteEconomyRepository(Path(tmp) / 'eco.sqlite', persistent=True)
            try:
                svc = EconomyService(
                    repo,
                    mode=MODE_UNLOCK_ALL,
                    seed_items_provider=lambda: sorted(granted),
                    supply_pools=pools,
                    supply_drops_enabled=True,
                    rng=random.Random(1337),
                )
                for idx, drop_id in enumerate((ITEM_SUPPLY_BASIC, ITEM_SUPPLY_ADVANCED), 1):
                    reply = svc.consume_supply_drop(USER, drop_id, client_tx=f'sim_tx_{idx:012d}', now=5000 + idx)
                    self.assertEqual(reply['Action'], 'ConsumeSupplyDrop')
                    self.assertEqual(reply['Status'], 'ok')
                    self.assertEqual(reply['SupplyDropID'], drop_id)
                    self.assertEqual(len(reply['GrantedItems']), 3)
                    self.assertGreaterEqual(reply['ConsumedItems'][0]['item_quantity'], 99)
                    for item in reply['GrantedItems']:
                        self.assertFalse(item['alternative_granted'])
                        self.assertEqual(item['expire_date_time'], 0xFFFFFFFF)
                        self.assertIn(item['item_id'], granted)
            finally:
                repo.close()

    def test_secure319_unlock_all_flags_raises_all_gate_flags(self):
        flags_csv = TABLES_DIR / secure319.UNLOCK_FLAGS_CSV
        if not flags_csv.is_file():
            self.skipTest('3.19 unlockFlags.csv not staged')
        unlock_flags = secure319.load_unlock_flags(flags_csv)
        gate_slots = secure319.all_gate_slots(unlock_flags)
        self.assertGreaterEqual(len(gate_slots), 780)
        self.assertNotIn(unlock_flags.get('uf_player_init', -1), gate_slots)

        with tempfile.TemporaryDirectory() as tmp:
            ddl, note = secure319.build_secure_ddl(
                USER, profiles_dir=Path(tmp) / 'profiles', tables_dir=TABLES_DIR,
                item_names=(), unlock_all_flags=True,
            )
            self.assertEqual(note['tables'], 'ok')
            self.assertGreaterEqual(note['item_flags'], 780)
            for idx in gate_slots:
                val = struct.unpack_from('<h', ddl, secure319.FLAGS_OFFSET + 2 * idx)[0]
                self.assertGreaterEqual(val, secure319.FLAG_LEVEL)
            # State flag uf_player_init stays 0
            init_idx = unlock_flags['uf_player_init']
            self.assertEqual(struct.unpack_from('<h', ddl, secure319.FLAGS_OFFSET + 2 * init_idx)[0], 0)

    def test_client_c_invariants_supply_drops_unlock_and_weapon_xp(self):
        mf = (CLIENT_ROOT / 'src' / 'client' / 'component' / 'menu_features.c').read_text(encoding='utf-8')
        self.assertIn('{"ui_enable_supply_drops", "1", 0x7658744u}', mf)

        uc = (CLIENT_ROOT / 'src' / 'client' / 'component' / 'unlock.c').read_text(encoding='utf-8')
        self.assertIn('#define VA319_ITEM_VIS    0x5E66F0u', uc)
        self.assertIn('#define VA319_ITEM_AVAIL  0x5E5D20u', uc)
        # Blocked IDs in unlock.c stay in sync with UNRESOLVABLE_ITEMS
        rows = marketplace_rows(ITEMS_CSV)
        if rows:
            for r in rows:
                if r.name in UNRESOLVABLE_ITEMS:
                    self.assertRegex(uc, re.compile(rf'\bcase\s+{r.id}\s*:'))

        sc = (CLIENT_ROOT / 'src' / 'client' / 'component' / 'stats.c').read_text(encoding='utf-8')
        self.assertIn('#define VA319_ITEM_OWNED_TAIL 0x5E37CDu', sc)
        self.assertIn('item_owned_tail_319', sc)
        self.assertNotIn('if (g_stats_on && !g_is319 && !set_weapon_xp_patch(1))', sc)

    def test_supply_drop_server_default_prefer_generated_and_client_wedge_fix(self):
        from local_auth.frames import w_str
        from local_auth.storage import publisher_file_reply

        # 1. server.py must default supply drops to enabled (matching lobby.py)
        srv_src = (CLIENT_ROOT / 'backend' / 'local_auth' / 'server.py').read_text(encoding='utf-8')
        self.assertIn("os.environ.get('R1_SUPPLY_DROPS', '1') != '0'", srv_src)
        self.assertIn('--no-supply-drops', srv_src)

        # 2. prefer_generated overrides a stale on-disk market_ui.info
        with tempfile.TemporaryDirectory() as tmp:
            pub_dir = Path(tmp)
            (pub_dir / 'market_ui.info').write_bytes(b'stale-53-byte-empty-file')
            gen_bytes = b'generated-supply-pools'
            results, note = publisher_file_reply(
                w_str('market_ui.info'),
                pub_dir,
                generate={'market_ui.info': lambda: gen_bytes},
                prefer_generated=('market_ui.info',),
            )
            self.assertEqual(note['source'], 'generated')
            self.assertEqual(note['bytes'], len(gen_bytes))
            self.assertTrue(results[0].endswith(gen_bytes))

        # 3. lobby.py passes prefer_generated=('market_ui.info',) when supply drops are enabled
        lobby_src = (CLIENT_ROOT / 'backend' / 'local_auth' / 'lobby.py').read_text(encoding='utf-8')
        self.assertIn("prefer_generated = ('market_ui.info',)", lobby_src)
        self.assertIn('prefer_generated=prefer_generated', lobby_src)

        # 4. Retail sub_4AFA00 wedge fix (clears word_82C4EF8 / word_82C4EFC on error)
        mf = (CLIENT_ROOT / 'src' / 'client' / 'component' / 'menu_features.c').read_text(encoding='utf-8')
        self.assertIn('0x4AFA00u', mf)
        self.assertIn('0x82C4EF8u', mf)
        self.assertIn('0x82C4EFCu', mf)

        # 5. Built-in English fallback for missing SF_UI_ERROR_REWARD_* keys in localize.c
        loc_c = (CLIENT_ROOT / 'src' / 'client' / 'component' / 'localize.c').read_text(encoding='utf-8')
        self.assertIn('SF_UI_ERROR_REWARD_SUPPLY_DROP_NOT_FOUND', loc_c)
        self.assertIn('SF_UI_ERROR_REWARD_INVALID_RESPONSE', loc_c)
        self.assertIn('SF_UI_ERROR_REWARD_CHALLENGE_TOO_MANY_REROLLS', loc_c)
        self.assertIn('SF_UI_ERROR_REWARD_CHALLENGE_REROLL_INSUFFICIENT_FUNDS', loc_c)

    def test_unlock_all_consumable_stacking_and_inventory_editor_api(self):
        from economy.models import (
            ITEM_AMMO_REFILL,
            ITEM_RESPAWN_TOKEN,
            ITEM_TEAM_REVIVE,
            SupplyDropEntry,
            SupplyDropPool,
        )

        with tempfile.TemporaryDirectory() as tmp:
            repo = SqliteEconomyRepository(Path(tmp) / 'eco.sqlite', persistent=True)
            try:
                # Pool that only drops Respawn Tokens (qty=1) so every open must increment by +3
                pools = {
                    ITEM_SUPPLY_BASIC: SupplyDropPool(
                        drop_id=ITEM_SUPPLY_BASIC,
                        name='basic',
                        slot_count=3,
                        entries=(SupplyDropEntry(ITEM_RESPAWN_TOKEN, weight=100, qty=1, rarity='common'),),
                    ),
                }
                svc = EconomyService(
                    repo,
                    mode=MODE_UNLOCK_ALL,
                    seed_items_provider=lambda: [ITEM_RESPAWN_TOKEN, ITEM_TEAM_REVIVE, ITEM_AMMO_REFILL, ITEM_SUPPLY_BASIC],
                    supply_pools=pools,
                    supply_drops_enabled=True,
                    rng=random.Random(1),
                )
                before_inv = {r.item_id: r.quantity for r in svc.get_inventory(USER)}
                start_tokens = before_inv[ITEM_RESPAWN_TOKEN]
                reply = svc.consume_supply_drop(USER, ITEM_SUPPLY_BASIC, client_tx='stack_tx_000000000000001', now=7000)
                self.assertEqual(len(reply['GrantedItems']), 3)
                # Each card must increment quantity by +1 (delta=1) rather than staying stuck at 1
                self.assertEqual([g['item_quantity_delta'] for g in reply['GrantedItems']], [1, 1, 1])
                self.assertEqual([g['item_quantity'] for g in reply['GrantedItems']],
                                 [start_tokens + 1, start_tokens + 2, start_tokens + 3])
                after_inv = {r.item_id: r.quantity for r in svc.get_inventory(USER)}
                self.assertEqual(after_inv[ITEM_RESPAWN_TOKEN], start_tokens + 3)

                # Explicit set & pending delta adjust APIs on EconomyService
                res_set = svc.set_item_quantity(USER, ITEM_TEAM_REVIVE, 25, reason='stats_editor', now=7001)
                self.assertEqual(res_set['quantity'], 25)
                res_adj = svc.adjust_item_quantity(USER, ITEM_TEAM_REVIVE, 7, reason='stats_editor_delta', now=7002)
                self.assertEqual(res_adj['quantity'], 32)
                res_sub = svc.adjust_item_quantity(USER, ITEM_TEAM_REVIVE, -100, reason='stats_editor_delta', now=7003)
                self.assertEqual(res_sub['quantity'], 0)
            finally:
                repo.close()

        # Backend HTTP + Control + Client C Stats Editor wiring
        http_src = (CLIENT_ROOT / 'backend' / 'economy' / 'http_api.py').read_text(encoding='utf-8')
        self.assertIn('/v1/inventory/set', http_src)
        self.assertIn('/v1/inventory/adjust', http_src)

        ctl_src = (CLIENT_ROOT / 'backend' / 'local_auth' / 'control.py').read_text(encoding='utf-8')
        self.assertIn("op == 'inventory_get'", ctl_src)
        self.assertIn("op == 'inventory_set'", ctl_src)
        self.assertIn("op == 'inventory_adjust'", ctl_src)

        stats_c = (CLIENT_ROOT / 'src' / 'client' / 'component' / 'stats.c').read_text(encoding='utf-8')
        self.assertIn('0x82E1310u', stats_c)
        self.assertIn('0xE585E0u', stats_c)
        self.assertIn('stats_get_inventory', stats_c)

        ov_cpp = (CLIENT_ROOT / 'src' / 'client' / 'component' / 'overlay.cpp').read_text(encoding='utf-8')
        self.assertIn('stats_get_inventory', ov_cpp)


if __name__ == '__main__':
    unittest.main()
