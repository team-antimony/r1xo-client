"""Comprehensive tests for the clean-room r1xo economy domain, spool ingestion, and HTTP API."""
import json
from pathlib import Path
import random
import tempfile
import threading
import time
import unittest
import urllib.error
import urllib.request

from economy import (
    CURRENCY_CP,
    CURRENCY_GP,
    ERR_CONFLICT,
    ERR_FUNDS,
    ERR_MAX_OWNED,
    ERR_NOT_FOUND,
    ERR_STALE,
    ERR_TOO_MANY_REROLLS,
    ITEM_AMMO_REFILL,
    ITEM_LOADOUT4,
    ITEM_LOADOUT5,
    ITEM_RENAME_CARD,
    ITEM_REPAIR_KIT,
    ITEM_RESPAWN_TOKEN,
    ITEM_SUPPLY_ADVANCED,
    ITEM_SUPPLY_BASIC,
    ITEM_TEAM_REVIVE,
    MODE_PROGRESSION,
    MODE_UNLOCK_ALL,
    EconomyError,
    EconomyService,
    SqliteEconomyRepository,
)
from economy.http_api import make_economy_http_server, sign_request
from economy.http_client import RemoteEconomyClient
from economy.models import BadgeEffect, DailyChallengeDef, SupplyDropEntry, SupplyDropPool
from economy.spool import consume_spool
from economy.tables import build_rich_catalog
from local_auth.catalog319 import SOLD_TYPES, discount_record, product_records
from local_auth.publisher319 import build_market_ui_with_pools
from local_auth.store319 import MarketRow


class EconomyDomainTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.db_path = Path(self.tmp.name) / 'eco.sqlite'
        self.repo = SqliteEconomyRepository(self.db_path, persistent=True)
        self.catalog = {
            1001: {
                'name': 'respawn_pack_5',
                'currency': CURRENCY_GP,
                'price': 1000,
                'items': [{'item_id': ITEM_RESPAWN_TOKEN, 'qty': 5, 'max_owned': 10}],
            },
            1002: {
                'name': 'starter_bundle',
                'currency': CURRENCY_GP,
                'price': 2000,
                'discount_pct': 25,  # -> 1500
                'items': [
                    {'item_id': ITEM_TEAM_REVIVE, 'qty': 2, 'max_owned': 99},
                    {'item_id': ITEM_AMMO_REFILL, 'qty': 3, 'max_owned': 99},
                    {'item_id': ITEM_LOADOUT4, 'qty': 1, 'duration_s': 604800},
                ],
            },
            1003: {
                'name': 'loadout4_perm',
                'currency': CURRENCY_CP,
                'price': 300,
                'items': [{'item_id': ITEM_LOADOUT4, 'qty': 1, 'max_owned': 1}],
            },
            1004: {
                'name': 'loadout4_7d',
                'currency': CURRENCY_GP,
                'price': 500,
                'items': [{'item_id': ITEM_LOADOUT4, 'qty': 1, 'duration_s': 604800}],
            },
            1005: {
                'name': 'rename_card_1',
                'currency': CURRENCY_CP,
                'price': 100,
                'items': [{'item_id': ITEM_RENAME_CARD, 'qty': 1, 'max_owned': 5}],
            },
        }
        self.pools = {
            ITEM_SUPPLY_BASIC: SupplyDropPool(
                drop_id=ITEM_SUPPLY_BASIC,
                name='supply_basic',
                entries=(
                    SupplyDropEntry(item_id=7001, weight=100, qty=1, rarity='common',
                                    duplicate_currency_id=CURRENCY_GP, duplicate_amount=250),
                    SupplyDropEntry(item_id=7002, weight=1, qty=1, rarity='legendary',
                                    duplicate_currency_id=CURRENCY_GP, duplicate_amount=1000, featured=True),
                ),
                slot_count=3,
                pity_threshold=3,
                dust_currency_id=CURRENCY_GP,
                dust_requirement=500,
                enabled=True,
            ),
        }
        self.daily_defs = [
            DailyChallengeDef(1, 'ch_ar', 'N', 'D', (15,), (1000,), (100,), 1),
            DailyChallengeDef(2, 'ch_ads', 'N', 'D', (20,), (1000,), (100,), 1),
            DailyChallengeDef(3, 'ch_smg', 'N', 'D', (10,), (1000,), (100,), 1),
            DailyChallengeDef(4, 'ch_lmg', 'N', 'D', (10,), (1000,), (100,), 1),
            DailyChallengeDef(88, 'ch_zm', 'N', 'D', (10,), (1000,), (100,), 16),
            DailyChallengeDef(89, 'ch_zm2', 'N', 'D', (100,), (1000,), (100,), 16),
            DailyChallengeDef(90, 'ch_zm3', 'N', 'D', (1,), (1000,), (100,), 8),
            DailyChallengeDef(95, 'ch_za', 'N', 'D', (100,), (1000,), (100,), 4),
        ]
        self.badge_map = {
            60209: [BadgeEffect(60209, 'badge_xp', 'xpboost', 0.5),
                    BadgeEffect(60209, 'badge_gp', 'gpboost', 0.25),
                    BadgeEffect(60209, 'badge_wep', 'weaponxpboost', 0.1)],
        }
        self.svc = EconomyService(
            self.repo,
            mode=MODE_PROGRESSION,
            catalog_provider=lambda: self.catalog,
            seed_wallet={CURRENCY_GP: 5000, CURRENCY_CP: 500},
            supply_pools=self.pools,
            supply_drops_enabled=True,
            daily_challenges=self.daily_defs,
            badge_map=self.badge_map,
            level_rewards={1: {'gp': 500, 'cp': 50, 'items': []}},
            reward_tiers={'zm_asylum_sh': (1000, 5000, 10000)},
            rank_table=[(0, 0), (1, 1000), (2, 3000)],
            rng=random.Random(42),
        )

    def tearDown(self):
        self.repo.close()
        self.tmp.cleanup()

    def test_ledger_credit_debit_transfer_refund_and_idempotency(self):
        r1 = self.svc.credit_currency(1, CURRENCY_GP, 500, tx_key='c1', reason='bonus')
        r2 = self.svc.credit_currency(1, CURRENCY_GP, 500, tx_key='c1', reason='bonus')
        self.assertEqual(r1, r2)
        self.assertEqual(dict(self.svc.get_wallet(1))[CURRENCY_GP], 5500)

        with self.assertRaises(EconomyError) as ctx:
            self.svc.debit_currency(1, CURRENCY_GP, 99999, tx_key='too_big')
        self.assertEqual(ctx.exception.code, ERR_FUNDS)

        d = self.svc.debit_currency(1, CURRENCY_GP, 200, tx_key='d1')
        self.assertEqual(d['balance_after'], 5300)
        self.svc.refund_currency(1, CURRENCY_GP, 200, orig_tx_key='d1')
        self.assertEqual(dict(self.svc.get_wallet(1))[CURRENCY_GP], 5500)

        x = self.svc.transfer_currency(1, 2, CURRENCY_GP, 1000, tx_key='x1')
        self.assertEqual(x['from_balance_after'], 4500)
        self.assertEqual(x['to_balance_after'], 6000)
        self.assertGreaterEqual(len(self.svc.get_ledger(1)), 4)

    def test_purchases_bundles_rentals_permanent_and_max_owned(self):
        now = 1_700_000_000
        err, n1 = self.svc.purchase(10, 1001, 1, client_tx='buy1', now=now)
        self.assertEqual(err, 0)
        self.assertEqual(n1['balance_after'], 4000)
        self.assertEqual(self.svc.get_item_count(10, ITEM_RESPAWN_TOKEN, now=now), 5)

        # Idempotent replay does not double-debit or double-grant
        err, n1_dup = self.svc.purchase(10, 1001, 1, client_tx='buy1', now=now)
        self.assertEqual(err, 0)
        self.assertEqual(n1_dup['balance_after'], 4000)
        self.assertEqual(self.svc.get_item_count(10, ITEM_RESPAWN_TOKEN, now=now), 5)

        # Exceeding max_owned=10 fails atomically
        err, _ = self.svc.purchase(10, 1001, 2, client_tx='buy_too_many', now=now)
        self.assertEqual(err, ERR_MAX_OWNED)
        self.assertEqual(dict(self.svc.get_wallet(10))[CURRENCY_GP], 4000)

        # Multi-item bundle with 25% discount (2000 -> 1500) + timed rental
        err, nb = self.svc.purchase(10, 1002, 1, client_tx='bundle1', now=now)
        self.assertEqual(err, 0)
        self.assertEqual(nb['price'], 1500)
        self.assertEqual(nb['balance_after'], 2500)
        self.assertTrue(self.svc.has_loadout_slot(10, 4, now=now))
        self.assertFalse(self.svc.has_loadout_slot(10, 5, now=now))

        # Stacking a second 7d rental extends expiry
        err, _ = self.svc.purchase(10, 1004, 1, client_tx='rent2', now=now)
        self.assertEqual(err, 0)
        inv = {r.item_id: r for r in self.svc.get_inventory(10, now=now)}
        self.assertEqual(inv[ITEM_LOADOUT4].expires_at, now + 2 * 604800)

        # Upgrading to permanent ignores subsequent rental downgrade
        err, _ = self.svc.purchase(10, 1003, 1, client_tx='perm4', now=now)
        self.assertEqual(err, 0)
        err, _ = self.svc.purchase(10, 1004, 1, client_tx='rent_after_perm', now=now)
        self.assertEqual(err, 0)
        inv2 = {r.item_id: r for r in self.svc.get_inventory(10, now=now)}
        self.assertIsNone(inv2[ITEM_LOADOUT4].expires_at)

        # Unknown SKU returns 8001
        err, _ = self.svc.purchase(10, 999999, 1, now=now)
        self.assertEqual(err, ERR_NOT_FOUND)

    def test_consumable_tokens_consume_refund_and_conflict(self):
        with self.repo.transaction() as tx:
            self.repo.upsert_item(tx, 20, ITEM_RESPAWN_TOKEN, 2, 0, None, 1000)
        c1 = self.svc.consume_item(20, ITEM_RESPAWN_TOKEN, 1, tx_key='m1:20:1', match_id='m1', now=1000)
        self.assertEqual(c1['remaining'], 1)
        self.assertFalse(c1['idempotent'])
        # Replay is idempotent
        c1_rep = self.svc.consume_item(20, ITEM_RESPAWN_TOKEN, 1, tx_key='m1:20:1', match_id='m1', now=1001)
        self.assertTrue(c1_rep['idempotent'])
        self.assertEqual(c1_rep['remaining'], 1)
        # Parameter mismatch raises conflict
        with self.assertRaises(EconomyError) as ctx:
            self.svc.consume_item(20, ITEM_TEAM_REVIVE, 1, tx_key='m1:20:1', match_id='m1', now=1001)
        self.assertEqual(ctx.exception.code, ERR_CONFLICT)
        # Refund once
        rf1 = self.svc.refund_item(20, tx_key='m1:20:1', now=1002)
        self.assertEqual(rf1['remaining'], 2)
        rf2 = self.svc.refund_item(20, tx_key='m1:20:1', now=1003)
        self.assertTrue(rf2['idempotent'])
        self.assertEqual(rf2['remaining'], 2)

        # Rename card consumption updates display_name metadata
        err, _ = self.svc.purchase(20, 1005, 1, now=1004)
        self.assertEqual(err, 0)
        rn = self.svc.consume_rename_card(20, 'Soap', tx_key='rename:1', now=1005)
        self.assertEqual(rn['display_name'], 'Soap')
        self.assertEqual(self.svc.get_item_count(20, ITEM_RENAME_CARD, now=1005), 0)

    def test_supply_drops_sub4afb10_duplicates_pity_and_dust_exchange(self):
        # Exchange dust (500 GP) for 2 basic crates
        ex1 = self.svc.exchange_dust(30, ITEM_SUPPLY_BASIC, tx_key='dust1', now=2000)
        self.assertEqual(ex1['crates_after'], 1)
        ex2 = self.svc.exchange_dust(30, ITEM_SUPPLY_BASIC, tx_key='dust2', now=2001)
        self.assertEqual(ex2['crates_after'], 2)

        # First open: 3 slots; guarantees sub_4AFB10 schema and triggers pity by slot 3
        r1 = self.svc.consume_supply_drop(30, ITEM_SUPPLY_BASIC, client_tx='txopen0001', now=2002)
        self.assertEqual(r1['Action'], 'ConsumeSupplyDrop')
        self.assertEqual(r1['Status'], 'ok')
        self.assertEqual(r1['SupplyDropID'], ITEM_SUPPLY_BASIC)
        self.assertEqual(len(r1['ConsumedItems']), 1)
        self.assertEqual(len(r1['GrantedItems']), 3)
        self.assertLessEqual(len(r1['GrantedCurrencies']), 1)
        for item in r1['GrantedItems']:
            for k in ('item_id', 'item_quantity', 'item_quantity_delta', 'expire_date_time',
                      'duration', 'duration_unit', 'alternative_granted'):
                self.assertIn(k, item)
        # Replay returns identical cached response and does not consume crate 2
        r1_dup = self.svc.consume_supply_drop(30, ITEM_SUPPLY_BASIC, client_tx='txopen0001', now=2003)
        self.assertEqual(r1, r1_dup)
        self.assertEqual(self.svc.get_item_count(30, ITEM_SUPPLY_BASIC, now=2003), 1)

        # Second open hits duplicates -> alternative_granted + GrantedCurrencies credit
        r2 = self.svc.consume_supply_drop(30, ITEM_SUPPLY_BASIC, client_tx='txopen0002', now=2004)
        self.assertTrue(any(g['alternative_granted'] for g in r2['GrantedItems']))
        self.assertEqual(len(r2['GrantedCurrencies']), 1)
        self.assertGreater(r2['GrantedCurrencies'][0]['balance_delta'], 0)

    def test_daily_challenges_reroll_and_claim(self):
        now = 1_700_000_000
        g = self.svc.get_daily_challenges(40, now=now)
        daily = g['Challenges']['Daily']
        self.assertIn(daily['pvp_easy'], (1, 2, 3, 4))
        self.assertIn(daily['pve_easy'], (88, 89, 90, 95))
        with self.assertRaises(EconomyError) as ctx:
            self.svc.reroll_daily_challenge(40, 'pvp_easy', 99999, now=now)
        self.assertEqual(ctx.exception.code, ERR_STALE)
        for _ in range(3):
            cur = self.svc.get_daily_challenges(40, now=now)['Challenges']['Daily']['pvp_easy']
            self.svc.reroll_daily_challenge(40, 'pvp_easy', cur, now=now)
        with self.assertRaises(EconomyError) as ctx:
            cur = self.svc.get_daily_challenges(40, now=now)['Challenges']['Daily']['pvp_easy']
            self.svc.reroll_daily_challenge(40, 'pvp_easy', cur, now=now)
        self.assertEqual(ctx.exception.code, ERR_TOO_MANY_REROLLS)
        c1 = self.svc.claim_daily_reward(40, 1, tx_key='day1', now=now)
        self.assertFalse(c1['already_claimed'])
        self.assertEqual(c1['gp'], 250)
        c1_dup = self.svc.claim_daily_reward(40, 1, tx_key='day1', now=now)
        self.assertTrue(c1_dup['already_claimed'])

    def test_match_report_spool_boosts_and_level_up(self):
        # Grant XP/GP boost badge
        with self.repo.transaction() as tx:
            self.repo.upsert_item(tx, 50, 60209, 1, 0, None, 3000)
        boosts = self.svc.get_boosts(50, now=3000)
        self.assertAlmostEqual(boosts.xp_mult, 1.5)
        self.assertAlmostEqual(boosts.gp_mult, 1.25)

        spool_dir = Path(self.tmp.name) / 'spool'
        spool_dir.mkdir()
        report = {
            'format': 1,
            'map': 'zm_asylum_sh',
            'players': [
                {'slot': 0, 'name': 'bot', 'bot': True, 'score': 9999},
                {
                    'slot': 1, 'name': 'Alice', 'bot': False, 'uid': '50',
                    'team': 1, 'kills': 10, 'deaths': 1, 'assists': 2,
                    'score': 6000, 'outcome': 'win',
                    'lifetime': {'kills': 10, 'wins': 1},
                    'xp': {'kill_xp': 1000, 'match_bonus': 0, 'total': 1000, 'applied_live': 0},
                    'progression': {'challenges': {'1': 5}, 'weapons': {'ak47_mp': 200}},
                },
            ],
        }
        rpath = spool_dir / 'match_report.q.0000000100.28969.000001.json'
        rpath.write_text(json.dumps(report), encoding='utf-8')
        # Also drop a corrupt file to confirm quarantine
        bad_path = spool_dir / 'match_report.q.0000000200.28969.000002.json'
        bad_path.write_text('{not json', encoding='utf-8')

        results = consume_spool(spool_dir, self.svc, now=3001)
        self.assertEqual(len(results), 1)
        self.assertFalse(rpath.exists())
        self.assertTrue(bad_path.with_suffix('.json.bad').exists())
        ps = results[0]['players'][0]
        # 1000 * 1.5 XP boost = 1500 XP -> crosses rank 1 (1000) -> +500 GP + 50 CP level reward
        self.assertEqual(ps['xp_earned'], 1500)
        self.assertEqual(ps['rank_after'], 1)
        self.assertEqual(ps['cp_earned'], 50)
        self.assertEqual(ps['aar_tier'], 2)  # 6000 >= 5000 tier 2
        with self.repo.transaction() as tx:
            prog = self.repo.get_progression(tx, 50)
        self.assertEqual(prog['weapons']['ak47_mp'], 220)  # 200 * 1.1
        self.assertEqual(prog['challenges']['1'], 5)
        self.assertEqual(prog['lifetime']['wins'], 1)

        # Duplicate report ingestion is idempotent
        dup = self.svc.ingest_match_report(report, report_id=f'spool:{rpath.name}', now=3002)
        self.assertTrue(dup['idempotent'])

    def test_http_api_hmac_and_remote_client_roundtrip(self):
        srv = make_economy_http_server(self.svc, bind='127.0.0.1', port=0, secret='testsecret')
        port = srv.server_address[1]
        t = threading.Thread(target=srv.serve_forever, daemon=True)
        t.start()
        try:
            client = RemoteEconomyClient(f'http://127.0.0.1:{port}', secret='testsecret')
            self.assertTrue(client.health()['ok'])
            with self.repo.transaction() as tx:
                self.repo.upsert_item(tx, 77, ITEM_RESPAWN_TOKEN, 3, 0, None, 1000)
            c = client.consume_item(77, ITEM_RESPAWN_TOKEN, 1, tx_key='http:77:1', match_id='m9')
            self.assertEqual(c['remaining'], 2)
            rf = client.refund_item(77, tx_key='http:77:1')
            self.assertEqual(rf['remaining'], 3)
            ents = {r['item_id']: r['quantity'] for r in client.get_entitlements(77)}
            self.assertEqual(ents[ITEM_RESPAWN_TOKEN], 3)

            # Reject unauthorized request
            req = urllib.request.Request(f'http://127.0.0.1:{port}/v1/players/77/wallet')
            with self.assertRaises(urllib.error.HTTPError) as ctx:
                urllib.request.urlopen(req, timeout=2)
            try:
                self.assertEqual(ctx.exception.code, 401)
            finally:
                ctx.exception.close()
            # Verify signed HMAC helper produces valid signature
            self.assertEqual(len(sign_request('testsecret', 1000, b'{}')), 64)
        finally:
            srv.shutdown()
            srv.server_close()
            t.join(2)

    def test_rich_catalog_and_market_ui_ini(self):
        rows = [
            MarketRow(ITEM_RESPAWN_TOKEN, 'token', 'itm', 'tok', True),
            MarketRow(ITEM_TEAM_REVIVE, 'teamRevive', 'itm', 'etk', True),
            MarketRow(ITEM_AMMO_REFILL, 'ammoRefill', 'itm', 'etk', True),
            MarketRow(ITEM_REPAIR_KIT, 'repair_kit', 'itm', 'tok', True),
            MarketRow(ITEM_SUPPLY_BASIC, 'supply_basic', 'itm', 'sup', True),
            MarketRow(ITEM_SUPPLY_ADVANCED, 'supply_advanced', 'itm', 'sup', True),
            MarketRow(ITEM_LOADOUT4, 'loadout4enable', 'itm', 'cac', True),
            MarketRow(ITEM_LOADOUT5, 'loadout5enable', 'itm', 'cac', True),
            MarketRow(10001, 'ak47_mp', 'wea', 'ast', True),
        ]
        cat = build_rich_catalog(rows, sold_types=SOLD_TYPES)
        self.assertIn('990002', cat['skus'])   # 5-pack respawn tokens
        self.assertIn('991100', cat['skus'])   # multi-item PvE survivor bundle
        self.assertGreater(len(product_records(cat['products'])), 0)
        self.assertTrue(discount_record(990002, 10, CURRENCY_GP, 1200))
        import zlib
        ini = zlib.decompress(build_market_ui_with_pools(tags=cat['tags'], supply_pools=self.pools)).decode('ascii')
        self.assertIn('[supply_drop_list]', ini)
        self.assertIn('60216_Enabled=1', ini)
        self.assertIn('[supply_drop_featured]', ini)

    def test_unlock_all_mode_consumable_sandbox(self):
        from economy.service import INFINITE_CURRENCY
        from local_auth.store319 import INFINITE_BALANCE, Store319

        db2 = Path(self.tmp.name) / 'sandbox.sqlite'
        repo2 = SqliteEconomyRepository(db2, persistent=True)
        try:
            svc2 = EconomyService(
                repo2,
                mode=MODE_UNLOCK_ALL,
                catalog_provider=lambda: self.catalog,
                seed_items_provider=lambda: [ITEM_RESPAWN_TOKEN, ITEM_AMMO_REFILL],
                supply_pools=self.pools,
                supply_drops_enabled=True,
                daily_challenges=self.daily_defs,
                rank_table=[(0, 0), (1, 1000)],
                rng=random.Random(7),
            )
            wallet = dict(svc2.get_wallet(99))
            for cid in (1, 2, 8, 9):
                self.assertEqual(wallet[cid], INFINITE_CURRENCY)

            # Purchases and debits never fail or deplete currency
            err, note = svc2.purchase(99, 1003, 1, client_tx='free_perm')
            self.assertEqual(err, 0)
            self.assertEqual(note['price'], 0)
            self.assertEqual(note['balance_after'], INFINITE_CURRENCY)
            deb = svc2.debit_currency(99, CURRENCY_GP, 500000, tx_key='free_deb')
            self.assertEqual(deb['balance_after'], INFINITE_CURRENCY)

            # All consumables remain usable without depleting below 99
            self.assertEqual(svc2.get_item_count(99, ITEM_RESPAWN_TOKEN), 99)
            self.assertTrue(svc2.has_loadout_slot(99, 5))
            res = svc2.consume_item(99, ITEM_RESPAWN_TOKEN, 1, tx_key='sb1')
            self.assertTrue(res['ok'])
            self.assertEqual(res['remaining'], 99)

            # Supply drops & dust exchange never fail or deplete currency
            sd = svc2.consume_supply_drop(99, ITEM_SUPPLY_BASIC, client_tx='sd_inf_1')
            self.assertEqual(sd['Status'], 'ok')
            ex = svc2.exchange_dust(99, ITEM_SUPPLY_BASIC, tx_key='dust_inf_1')
            self.assertEqual(ex['spent'], 0)
            self.assertEqual(ex['balance_after'], INFINITE_CURRENCY)

            # Daily claim & match report do not earn currency (XP/progression still persist)
            dc = svc2.claim_daily_reward(99, 1, tx_key='dc_inf')
            self.assertEqual(dc['gp'], 0)
            self.assertGreater(dc['xp'], 0)
            mr = svc2.ingest_match_report({
                'format': 1, 'map': 'zm_asylum_sh',
                'players': [{
                    'slot': 0, 'name': 'Free', 'bot': False, 'uid': '99',
                    'team': 1, 'kills': 3, 'deaths': 0, 'assists': 0, 'score': 900,
                    'outcome': 'win', 'xp': {'total': 500},
                }],
            }, report_id='mr_inf_1')
            self.assertEqual(mr['players'][0]['gp_earned'], 0)
            self.assertEqual(mr['players'][0]['cp_earned'], 0)
            self.assertEqual(mr['players'][0]['xp_earned'], 500)

            # Store319 infinite_currency=True keeps Demonware 80/130 & 80/154 non-depleting
            cat_path = Path(self.tmp.name) / 'inf_cat.json'
            cat_path.write_text(json.dumps({'skus': {'1001': self.catalog[1001]}}), encoding='utf-8')
            st = Store319(db2, catalog_path=cat_path, infinite_currency=True, persistent=True)
            try:
                sw = dict(st.wallet(101))
                for cid in (1, 2, 8, 9):
                    self.assertEqual(sw[cid], INFINITE_BALANCE)
                err, sn = st.purchase(101, 1001, 1, client_tx='dw_inf_1')
                self.assertEqual(err, 0)
                self.assertEqual(sn['price'], 0)
                self.assertEqual(sn['balance_after'], INFINITE_BALANCE)
            finally:
                st.close()
        finally:
            repo2.close()

    def test_apply_progression_to_mpdata_and_store319_ledger(self):
        import struct
        from local_auth import secure319
        from local_auth.store319 import Store319

        pdir = Path(self.tmp.name) / 'profiles'
        pdir.mkdir()
        # Missing file is safely ignored (never synthesizes zeros)
        self.assertFalse(secure319.apply_progression_to_mpdata(55, {'xp': 2000, 'rank': 3}, profiles_dir=pdir))
        self.assertFalse((pdir / 'mpdata_s.55').exists())

        base = bytearray(secure319.RECORD_SIZE)
        struct.pack_into('<i', base, secure319.EXPERIENCE_OFFSET, 1000)
        struct.pack_into('<i', base, secure319.RANK_OFFSET, 2)
        target = pdir / 'mpdata_s.55'
        target.write_bytes(secure319.encode_stored(base))

        # Monotonic upwards only
        self.assertTrue(secure319.apply_progression_to_mpdata(55, {'xp': 2500, 'rank': 1}, profiles_dir=pdir))
        ddl = secure319.decode_stored(target.read_bytes())
        self.assertIsNotNone(ddl)
        self.assertEqual(struct.unpack_from('<i', ddl, secure319.EXPERIENCE_OFFSET)[0], 2500)
        self.assertEqual(struct.unpack_from('<i', ddl, secure319.RANK_OFFSET)[0], 2)

        # Store319 purchase writes to shared currency_ledger when table exists
        cat_path = Path(self.tmp.name) / 'store319_catalog.json'
        cat_path.write_text(json.dumps({'skus': {'1001': self.catalog[1001]}}), encoding='utf-8')
        st = Store319(self.db_path, catalog_path=cat_path, seed_wallet={CURRENCY_GP: 5000}, persistent=True)
        try:
            err, note = st.purchase(88, 1001, 1, client_tx='dwtx1', now=5000)
            self.assertEqual(err, 0)
            self.assertEqual(note['price'], 1000)
            ledger = self.svc.get_ledger(88)
            self.assertTrue(any(e['tx_key'] == 'purchase:dwtx1' and e['delta'] == -1000 for e in ledger))
        finally:
            st.close()

    def test_revive_token_localization_fallback_and_economy_api_wiring(self):
        repo_root = Path(__file__).resolve().parents[2]
        loc_c = (repo_root / 'src' / 'client' / 'component' / 'localize.c').read_text(encoding='utf-8')
        self.assertIn('const char *synth[2];', loc_c)
        self.assertIn('synth_entry = (void *)mine->synth;', loc_c)

        srv_py = (repo_root / 'backend' / 'local_auth' / 'server.py').read_text(encoding='utf-8')
        self.assertIn("'R1_ECONOMY_API_PORT', '18443'", srv_py)
        self.assertIn('lobby_mod.ECONOMY_API_URL =', srv_py)

        cs_py = (repo_root / 'backend' / 'local_auth' / 'custom_server.py').read_text(encoding='utf-8')
        self.assertIn("'+set', 'codol_backendUrl', eco_url", cs_py)
        self.assertIn('set codol_backendUrl "{eco_url}"', cs_py)


if __name__ == '__main__':
    unittest.main()
