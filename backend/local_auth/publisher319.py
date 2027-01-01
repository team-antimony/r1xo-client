"""Clean-room generated publisher files for the CoD Online 3.19.26.22 client (service 10 task 21).

Used by lobby.py whenever backend/publisher/319/<name> is not present on disk so drop-in
distributions do not need to bundle official Tencent/Activision .info files.

Formats (verified against 3.19 client parsers):
  mp_playlists_shipRetail_release.info  playlist parser (sub_75ED90)
  daily_challenge_config.info           zlib INI, [YYYYMMDD] challenge_1..10 / reward_1..4
  market_ui.info                        zlib INI, [tags] + empty supply drop sections
  tlogconfig.info, market-down.info     plain INI, telemetry and market polling off
"""
import datetime
from functools import lru_cache
import zlib

GAMETYPES = (
    ('tdm', 'MPUI_TEAM_DEATHMATCH', 'war', True, 'Team Deathmatch'),
    ('ffa', 'MPUI_DEATHMATCH', 'dm', False, 'Free-for-All'),
    ('dom', 'MPUI_DOMINATION', 'dom', True, 'Domination'),
    ('sd', 'MPUI_SEARCH_AND_DESTROY', 'sd', True, 'Search and Destroy'),
    ('kc', 'MPUI_CONF', 'conf', True, 'Kill Confirmed'),
    ('cha', 'MPUI_CHA', 'cha', True, 'Charge'),
)

MAPS = (
    ('mp_crash_tropical', 'Crash (Tropical)', 'tdm ffa dom sd kc'),
    ('mp_cross_fire', 'Crossfire', 'tdm ffa dom sd kc'),
    ('mp_estate_tropical', 'Estate (Tropical)', 'tdm ffa dom sd kc'),
    ('mp_fav_tropical', 'Favela (Tropical)', 'tdm ffa dom sd kc'),
    ('mp_highrise', 'Highrise', 'tdm ffa dom sd kc cha'),
    ('mp_killhouse_sh', 'Killhouse', 'tdm ffa dom sd kc'),
    ('mp_mountain', 'Mountain', 'tdm ffa dom sd kc cha'),
    ('mp_nuked', 'Nuketown', 'tdm ffa dom sd kc cha'),
    ('mp_overgrown', 'Overgrown', 'tdm ffa dom sd kc cha'),
    ('mp_raid', 'Raid', 'tdm ffa dom sd kc cha'),
    ('mp_rust_long', 'Rust (Long)', 'tdm ffa dom sd kc cha'),
    ('mp_seatown', 'Seatown', 'tdm ffa dom sd kc'),
    ('mp_storm_spring', 'Storm (Spring)', 'tdm ffa dom sd kc'),
    ('mp_subbase_sh', 'Sub Base', 'tdm ffa dom sd kc cha'),
    ('mp_terminal_cls', 'Terminal', 'tdm ffa dom sd kc cha'),
    ('mp_cargoship', 'Wet Work', 'tdm ffa dom sd kc'),
    ('mp_afghan', 'Afghan', 'tdm ffa dom sd kc'),
    ('mp_shipment_long', 'Shipment (Long)', 'ffa kc cha'),
    ('mp_mideast', 'Mideast', 'ffa kc cha'),
    ('mp_abandon_sh_mk', 'Abandon', 'tdm dom sd'),
    ('mp_ambush_sh', 'Ambush', 'tdm dom sd'),
    ('mp_bog_sh', 'Bog', 'tdm dom sd'),
    ('mp_boomtown', 'Boomtown', 'cha'),
    # 2026-12-02: every remaining MP map zone of the 3.19.26.22 client. Each map below was verified to
    # spawn on codoMP_319 (hidden debug server, dm, 2026-12-02) and to carry its own level script from its
    # zone -- no server overlay needed. kc is capped at 26 maps (playlist numbers max at 319, retail limit):
    # playlists per gametype cost 1 ("All maps") + 1 per map, so full tdm/ffa/dom/sd/kc coverage of every
    # map overflows the 3.19 playlist-id budget. Coop special-ops maps (mp_bridge, mp_con_spring,
    # mp_hunted_spring, mp_suburbs) and the deathmarch chapters load but stay out of MP playlists.
    ('mp_arkaden_sh', 'Arkaden', 'tdm ffa dom sd kc'),
    ('mp_awp_arena', 'AWP Arena', 'tdm ffa dom sd'),
    ('mp_backlot_sh', 'Backlot', 'tdm ffa dom sd kc'),
    ('mp_battlecity', 'Zone 18', 'tdm ffa dom sd'),
    ('mp_battlecity_mountains', 'Zone 7', 'tdm ffa dom sd'),
    ('mp_battlecity_mountains_td', 'Infected Zone', 'tdm'),
    ('mp_bootleg_sh', 'Bootleg', 'tdm ffa dom sd kc'),
    ('mp_carbon_sh', 'Carbon', 'tdm ffa dom sd kc'),
    ('mp_cha_quad', 'Monastery', 'cha'),
    ('mp_clash_killhouse_sh', 'Killhouse Melee Edition', 'cha'),
    ('mp_conflict', 'Power Plant', 'tdm ffa dom sd'),
    ('mp_derail_sh', 'Derail', 'tdm ffa dom sd kc'),
    ('mp_district', 'District', 'tdm ffa dom sd kc'),
    ('mp_dome', 'Dome', 'tdm ffa kc'),
    ('mp_dr_box', 'Sandbox (Mad Mystery Rooms)', 'tdm ffa kc'),
    ('mp_dr_cistern', 'Cistern (Mad Mystery Rooms)', 'tdm ffa kc'),
    ('mp_dr_shipment', 'Dark Shipment', 'tdm ffa'),
    ('mp_dwarf_sh', 'Dwarf', 'tdm ffa dom sd'),
    ('mp_fallen_sh', 'Fallen', 'tdm ffa dom sd'),
    ('mp_foundation_sh', 'Foundation', 'tdm ffa dom sd'),
    ('mp_firingrange', 'Firing Range', 'tdm ffa dom sd'),
    ('mp_hardhat_sh', 'Hardhat', 'tdm ffa dom sd kc'),
    ('mp_interchange_sh', 'Interchange', 'tdm ffa dom sd'),
    ('mp_invasion_sh', 'Invasion', 'tdm ffa dom sd kc'),
    ('mp_italy_sh', 'Piazza', 'tdm ffa dom sd kc'),
    ('mp_liberation_sh', 'Liberation', 'tdm ffa dom sd'),
    ('mp_lockdown_sh', 'Lockdown', 'tdm ffa dom sd kc'),
    ('mp_lookout_sh', 'Lookout', 'tdm ffa dom sd kc'),
    ('mp_melee_resort', 'Resort', 'tdm ffa dom sd'),
    ('mp_mission_sh', 'Mission', 'tdm ffa dom sd kc'),
    ('mp_mogadishu_sh', 'Bakaara', 'tdm ffa dom sd kc'),
    ('mp_nightshift_sh', 'Apartment Block', 'tdm ffa dom sd kc'),
    ('mp_nukearena_sh', 'Nuclear Arena', 'tdm ffa dom sd'),
    ('mp_offshore', 'Doomsday Rig', 'tdm ffa dom sd'),
    ('mp_overwatch_sh', 'Overwatch', 'tdm ffa dom sd'),
    ('mp_overwatch_sh_lg', 'Overwatch - Low Gravity', 'tdm ffa dom sd'),
    ('mp_qadeem_sh', 'Oasis', 'tdm ffa dom sd kc'),
    ('mp_radiation_sh', 'Radiation', 'tdm ffa dom sd kc'),
    ('mp_resistance_sh', 'Resistance', 'tdm ffa dom sd'),
    ('mp_sd_jardin', 'Jardin', 'tdm ffa dom sd'),
    ('mp_sd_proto1', 'Western Training Ground', 'tdm ffa dom sd'),
    ('mp_showdown', 'Showdown', 'tdm ffa dom sd'),
    ('mp_streamline', 'Skyline Plaza', 'tdm ffa dom sd'),
    ('mp_strike_sh', 'Strike', 'tdm ffa dom sd'),
    ('mp_tunisia', 'Tunisia', 'tdm ffa dom sd'),
    ('mp_underground_sh', 'Underground', 'tdm ffa dom sd'),
    ('mp_village', 'Standoff', 'tdm ffa dom sd'),
    ('mp_wasteland_sh', 'Wasteland', 'tdm ffa dom sd'),
)
CATEGORY_BASE = 101
# Playlist ids are ours to choose; the 3.19 parser (sub_75ED90) caps them at 319.
# Each PVP mode keeps an "All maps" rotation (every eligible map from MAPS) plus curated signature maps so
# PVP, Brave Game (DMZ), and all PVE/Training tabs fit comfortably under 319.
PLAYLIST_BASE = 1
PER_TEAM = 9

PVP_FEATURED_MAPS = {
    'tdm': ('mp_crash_tropical', 'mp_cross_fire', 'mp_nuked', 'mp_rust_long',
            'mp_terminal_cls', 'mp_highrise', 'mp_raid', 'mp_firingrange'),
    'ffa': ('mp_crash_tropical', 'mp_cross_fire', 'mp_nuked', 'mp_rust_long',
            'mp_shipment_long', 'mp_dome', 'mp_killhouse_sh', 'mp_firingrange'),
    'dom': ('mp_crash_tropical', 'mp_cross_fire', 'mp_nuked', 'mp_terminal_cls',
            'mp_highrise', 'mp_raid'),
    'sd': ('mp_crash_tropical', 'mp_cross_fire', 'mp_backlot_sh', 'mp_strike_sh',
           'mp_overgrown', 'mp_terminal_cls'),
    'kc': ('mp_crash_tropical', 'mp_cross_fire', 'mp_nuked', 'mp_rust_long',
           'mp_shipment_long', 'mp_raid'),
    'cha': ('mp_nuked', 'mp_rust_long', 'mp_shipment_long', 'mp_highrise',
            'mp_raid', 'mp_terminal_cls'),
}

BRAVE_GAME_CATEGORY = CATEGORY_BASE + len(GAMETYPES)
BRAVE_GAME_MAPS = ('mp_battlecity', 'mp_battlecity_mountains')
BRAVE_GAME_PLAYLISTS = (
    ('Brave Game Solo', '1-18 players, Brave Game Solo.', 'dmz', 1, 18, ()),
    ('Brave Game Hardcore Solo', '1-18 players, Hardcore Brave Game Solo.', 'dmz', 1, 18, ('rule g_hardcore 1',)),
    ('Brave Game Escape', '1-18 players, Brave Game Escape.', 'tdmz', 4, 18, ()),
    ('Weekend Brave League Solo', '1-18 players, Weekend Brave League Solo.', 'dmz', 1, 18, ()),
)

PVE_ZOMBIE_SIEGE_CATEGORY = BRAVE_GAME_CATEGORY + 1
PVE_ZOMBIE_ARENA_CATEGORY = BRAVE_GAME_CATEGORY + 2
PVE_SURVIVAL_CATEGORY = BRAVE_GAME_CATEGORY + 3
PVE_ZOMBIE_HUNTER_CATEGORY = BRAVE_GAME_CATEGORY + 4
PVE_TRAINING_CATEGORY = BRAVE_GAME_CATEGORY + 5

PVE_ZOMBIE_MAPS = (
    ('Random Map', '1-4 players, Random Map', ('zm_asylum_sh', 'zm_prototype_sh', 'zm_sumpf_sh', 'zm_factory_sh')),
    ('Asylum', '1-4 players, Asylum', ('zm_asylum_sh',)),
    ('Outpost', '1-4 players, Outpost', ('zm_prototype_sh',)),
    ('Swamp', '1-4 players, Swamp', ('zm_sumpf_sh',)),
    ('Factory', '1-4 players, Factory', ('zm_factory_sh',)),
)
PVE_DIFFICULTIES = (
    ('Normal', 0),
    ('Hero', 2),
)

PVE_ZARENA_PLAYLISTS = (
    ('Zombie Arena - Normal', '1-4 players, Zombie Arena, Normal difficulty.', 0, ('za_coliseum',), ()),
    ('Zombie Arena - Hero', '1-4 players, Zombie Arena, Hero difficulty.', 2, ('za_coliseum',), ()),
    ('Zombie Island - Hero', '1-4 players, Zombie Island, Hero difficulty.', 2, ('za_island',), ()),
    ('Unlimited Zombie Arena', '1-4 players, Zombie Arena, Unlimited waves.', 2, ('za_coliseum',),
     ('rule zarena_round_table unlimited',)),
    ('Unlimited Zombie Island', '1-4 players, Zombie Island, Unlimited waves.', 2, ('za_island',),
     ('rule zarena_round_table unlimited',)),
)

PVE_SURVIVAL_ALL_MAPS = (
    'coop_survival_mp_cross_fire',
    'coop_survival_mp_crash_tropical',
    'coop_survival_mp_fav_tropical',
    'coop_survival_mp_firingrange',
    'coop_survival_mp_hardhat_sh',
    'coop_survival_mp_highrise',
    'coop_survival_mp_mountain',
    'coop_survival_mp_overgrown',
    'coop_survival_mp_qadeem_sh',
    'coop_survival_mp_raid',
    'coop_survival_mp_seatown',
    'coop_survival_mp_storm_spring',
    'coop_survival_mp_subbase_sh',
    'coop_survival_mp_terminal_cls',
    'coop_survival_mp_village',
)
PVE_SURVIVAL_FEATURED = (
    ('Crossfire', 'coop_survival_mp_cross_fire'),
    ('Crash (Tropical)', 'coop_survival_mp_crash_tropical'),
    ('Favela (Tropical)', 'coop_survival_mp_fav_tropical'),
    ('Firing Range', 'coop_survival_mp_firingrange'),
    ('Highrise', 'coop_survival_mp_highrise'),
    ('Raid', 'coop_survival_mp_raid'),
)

PVE_ZHUNT_PLAYLISTS = (
    ('Chapter 1 - Derailment', '1-6 players, Zombie Hunter Chapter 1.',
     ('mp_deathmarch_chap1', 'mp_deathmarch_chap1_b', 'mp_deathmarch_chap1_c', 'mp_deathmarch_chap1_d')),
    ('Chapter 3', '1-6 players, Zombie Hunter Chapter 3.',
     ('mp_deathmarch_chap3_a', 'mp_deathmarch_chap3_b')),
    ('Chapter 4', '1-6 players, Zombie Hunter Chapter 4.',
     ('mp_deathmarch_chap4_a', 'mp_deathmarch_chap4_b')),
)

PVE_TRAINING_PLAYLISTS = (
    ('Firing Range Training', 'Solo weapon and movement training on Firing Range.', ('coop_train_mp_firingrange',)),
    ('Cargo Ship Training', 'Solo CQB training on Cargo Ship.', ('coop_training_mp_cargoship',)),
)


DAILY_CHALLENGES = (
    'ch_ar_kill_daily', 'ch_ads_kill_daily', 'ch_sprinter_daily', 'ch_grenade_thrower',
    'ch_completion_daily', 'ch_crouchshot_daily', 'ch_jump_daily', 'ch_uav_daily',
    'ch_mantle_daily', 'ch_lmg_kill_daily',
)
DAILY_START = (2026, 11, 17)
DAILY_DAYS = 7


def _emit_playlist(out, number, category, title, description, order, *, playlist_type, difficulty=0,
                   minparty=1, maxparty=4, maxhuman=4, rules=('rule 1011 1',), entries=()):
    """Emit one playlist block with its retail 3.19 PlayListType flag (sub_75ED90 / sub_762470).

    Without a type flag, sub_762470 returns 0 (PlayListType.NONE), which MatchController
    filters out of both listPlayListMP() and listPlayListPve() ('Playlist not found').
    """
    out += [
        'playlist %d' % number,
        'category %d' % category,
        'name english "%s"' % title,
        'description english "%s"' % description,
        'displayorder %d' % order,
        'difficulty %d' % difficulty,
        'minparty %d' % minparty,
        'maxparty %d' % maxparty,
        'maxhumanplayersperteam %d' % maxhuman,
        'unlocklevelstart 1',
        'unlocklevelend 80',
        playlist_type,
    ]
    out += list(rules)
    out += ['%s,%s,1' % (map_name, gt) for map_name, gt in entries]
    return number + 1


@lru_cache(maxsize=1)
def build_playlists_text(version=1):
    out = ['version %d' % version, 'set playlistMapRotateSequentially 0', '']
    for name, key, script, team, _ in GAMETYPES:
        out += ['gametype %s' % name, 'name %s' % key, 'script %s' % script]
        if team:
            out.append('teambased')
    out += [
        'gametype dmz', 'name MPUI_DMZ', 'script dmz',
        'gametype tdmz', 'name MPUI_TDMZ', 'script tdmz', 'teambased',
        'gametype zm', 'name MPUI_ZOMBIE', 'script zm',
        'gametype zarena', 'name MPUI_ZARENA', 'script zarena',
        'gametype coop', 'name MPUI_COOP', 'script coop',
        'gametype zhunt', 'name MPUI_ZHUNT', 'script zhunt',
    ]
    out.append('')
    for index, (_, _, _, _, label) in enumerate(GAMETYPES):
        out.append('catinfo %d 1 0 "" "%s" "%s"' % (CATEGORY_BASE + index, label, label))
    out += [
        'catinfo %d 1 0 "" "Brave Game" "Brave Game"' % BRAVE_GAME_CATEGORY,
        'catinfo %d 0 0 "" "Zombie Siege" "Zombie Siege"' % PVE_ZOMBIE_SIEGE_CATEGORY,
        'catinfo %d 0 0 "" "Zombie Arena" "Zombie Arena"' % PVE_ZOMBIE_ARENA_CATEGORY,
        'catinfo %d 0 0 "" "Survival" "Survival"' % PVE_SURVIVAL_CATEGORY,
        'catinfo %d 0 0 "" "Zombie Hunter" "Zombie Hunter"' % PVE_ZOMBIE_HUNTER_CATEGORY,
        'catinfo %d 0 0 "" "Training" "Training"' % PVE_TRAINING_CATEGORY,
    ]
    out.append('')
    number = PLAYLIST_BASE
    map_titles = {map_name: title for map_name, title, _ in MAPS}
    for index, (gametype, _, _, team, label) in enumerate(GAMETYPES):
        maps = [(map_name, title) for map_name, title, modes in MAPS if gametype in modes.split()]
        featured = [(m, map_titles[m]) for m in PVP_FEATURED_MAPS.get(gametype, ()) if m in map_titles]
        entries = [('All maps', 'Every %s map in rotation.' % label, maps)]
        entries += [(title, '%s on %s.' % (label, title), [(map_name, title)]) for map_name, title in featured]
        for order, (title, description, rotation) in enumerate(entries):
            number = _emit_playlist(
                out, number, CATEGORY_BASE + index, title, description, order,
                playlist_type='ranked',
                maxparty=PER_TEAM, maxhuman=PER_TEAM if team else 2 * PER_TEAM,
                entries=[(map_name, gametype) for map_name, _ in rotation],
            )
    for order, (title, description, gt, maxparty, maxhuman, extra_rules) in enumerate(BRAVE_GAME_PLAYLISTS):
        number = _emit_playlist(
            out, number, BRAVE_GAME_CATEGORY, title, description, order,
            playlist_type='ranked',
            maxparty=maxparty, maxhuman=maxhuman,
            rules=('rule 1011 1',) + extra_rules,
            entries=[(m, gt) for m in BRAVE_GAME_MAPS],
        )
    pve_order = 0
    for map_label, base_desc, rotation in PVE_ZOMBIE_MAPS:
        for diff_label, diff_id in PVE_DIFFICULTIES:
            number = _emit_playlist(
                out, number, PVE_ZOMBIE_SIEGE_CATEGORY,
                '%s - %s' % (map_label, diff_label),
                '%s, %s difficulty.' % (base_desc, diff_label),
                pve_order, playlist_type='cyborg', difficulty=diff_id, maxparty=4, maxhuman=4,
                rules=('rule 1011 1', 'rule 3265 4'),
                entries=[(m, 'zm') for m in rotation],
            )
            pve_order += 1
    for order, (title, description, diff_id, rotation, extra_rules) in enumerate(PVE_ZARENA_PLAYLISTS):
        number = _emit_playlist(
            out, number, PVE_ZOMBIE_ARENA_CATEGORY, title, description, order,
            playlist_type='zarena', difficulty=diff_id, maxparty=4, maxhuman=4,
            rules=('rule 1011 1',) + extra_rules,
            entries=[(m, 'zarena') for m in rotation],
        )
    surv_order = 0
    for diff_label, diff_id in PVE_DIFFICULTIES:
        number = _emit_playlist(
            out, number, PVE_SURVIVAL_CATEGORY,
            'Survival - %s' % diff_label,
            '1-6 players, Survival, %s difficulty.' % diff_label,
            surv_order, playlist_type='survival', difficulty=diff_id, maxparty=6, maxhuman=6,
            entries=[(m, 'coop') for m in PVE_SURVIVAL_ALL_MAPS],
        )
        surv_order += 1
        for title, map_name in PVE_SURVIVAL_FEATURED:
            number = _emit_playlist(
                out, number, PVE_SURVIVAL_CATEGORY,
                '%s - %s' % (title, diff_label),
                '1-6 players, Survival on %s, %s difficulty.' % (title, diff_label),
                surv_order, playlist_type='survival', difficulty=diff_id, maxparty=6, maxhuman=6,
                entries=[(map_name, 'coop')],
            )
            surv_order += 1
    number = _emit_playlist(
        out, number, PVE_SURVIVAL_CATEGORY,
        'Unlimited Survival', '1-6 players, Unlimited Survival waves.',
        surv_order, playlist_type='survival', difficulty=2, maxparty=6, maxhuman=6,
        rules=('rule 1011 1', 'rule scr_survival_unlimited_waves 1'),
        entries=[(m, 'coop') for m in PVE_SURVIVAL_ALL_MAPS],
    )
    surv_order += 1
    number = _emit_playlist(
        out, number, PVE_SURVIVAL_CATEGORY,
        'Unlimited Survivor', '1-6 players, Unlimited Survival Plus mode.',
        surv_order, playlist_type='survival', difficulty=2, maxparty=6, maxhuman=6,
        rules=('rule 1011 1', 'rule scr_survival_unlimited_waves 1', 'rule scr_survival_plus_mode 1'),
        entries=[(m, 'coop') for m in PVE_SURVIVAL_ALL_MAPS],
    )
    for order, (title, description, rotation) in enumerate(PVE_ZHUNT_PLAYLISTS):
        number = _emit_playlist(
            out, number, PVE_ZOMBIE_HUNTER_CATEGORY, title, description, order,
            playlist_type='zhunt', difficulty=0, maxparty=6, maxhuman=6,
            entries=[(m, 'zhunt') for m in rotation],
        )
    for order, (title, description, rotation) in enumerate(PVE_TRAINING_PLAYLISTS):
        number = _emit_playlist(
            out, number, PVE_TRAINING_CATEGORY, title, description, order,
            playlist_type='survival', difficulty=0, maxparty=1, maxhuman=1,
            entries=[(m, 'coop') for m in rotation],
        )
    if number - 1 > 319:
        raise ValueError('the 3.19 parser accepts playlist numbers up to 319')
    return '\n'.join(out) + '\n'


@lru_cache(maxsize=1)
def build_playlists():
    return build_playlists_text().encode('ascii')


@lru_cache(maxsize=1)
def build_daily_challenges():
    start = datetime.date(*DAILY_START)
    out = []
    for day in range(DAILY_DAYS):
        date = start + datetime.timedelta(days=day)
        out.append('[%s]' % date.strftime('%Y%m%d'))
        names = DAILY_CHALLENGES[day % len(DAILY_CHALLENGES):] + DAILY_CHALLENGES[:day % len(DAILY_CHALLENGES)]
        out += ['challenge_%d=%s,1,1' % (slot + 1, name) for slot, name in enumerate(names[:10])]
        out += ['reward_%d=gp,0,xp,0,score,0' % slot for slot in range(1, 5)]
        out.append('')
    return zlib.compress('\n'.join(out).encode('ascii'), 9)


@lru_cache(maxsize=1)
def build_market_ui():
    text = '[tags]\n\n[supply_drop_list]\n\n[supply_drop_info]\nsupply_drop_version=1\n'
    return zlib.compress(text.encode('ascii'), 9)


def build_market_ui_with_pools(*, tags=None, supply_pools=None, version='1.0'):
    """Build zlib-compressed market_ui.info INI carrying tags, supply drops, samples, and featured items."""
    lines = ['[tags]']
    for item_or_sku, tag_val in sorted((tags or {}).items(), key=lambda kv: str(kv[0])):
        lines.append('%s=%s' % (item_or_sku, tag_val))
    pools = [p for p in (supply_pools or {}).values() if getattr(p, 'enabled', False)]
    lines += ['', '[supply_drop_list]']
    for idx, p in enumerate(pools[:3]):
        lines.append('%d=%d' % (idx, int(p.drop_id)))
    lines += ['', '[supply_drop_info]', 'supply_drop_version=%s' % version]
    for p in pools:
        lines.append('%d_Enabled=1' % int(p.drop_id))
        lines.append('%d_SlotCount=%d' % (int(p.drop_id), int(p.slot_count)))
        lines.append('%d_DustSKU=0' % int(p.drop_id))
        lines.append('%d_DustRequirement=%d' % (int(p.drop_id), int(p.dust_requirement)))
        lines.append('%d_SupplyMultipleConsume=1' % int(p.drop_id))
    lines += ['', '[supply_drop_samples]']
    for p in pools:
        # Put high-rarity / featured showcase items first so the in-game carousel highlights them.
        rank = {'legendary': 0, 'epic': 1, 'rare': 2, 'uncommon': 3, 'common': 4}
        ordered = sorted(p.entries, key=lambda e: (0 if getattr(e, 'featured', False) else 1,
                                                   rank.get(getattr(e, 'rarity', 'common'), 5)))
        seen_ids = set()
        showcase = []
        for entry in ordered:
            if entry.item_id not in seen_ids:
                seen_ids.add(entry.item_id)
                showcase.append(entry)
                if len(showcase) >= 12:
                    break
        for idx, entry in enumerate(showcase):
            lines.append('%d_%d=%d_%d_RECOMMENDED' % (int(p.drop_id), idx, int(entry.item_id), 90000 + int(entry.item_id)))
    lines += ['', '[supply_drop_featured]']
    for p in pools:
        featured = [e for e in p.entries if getattr(e, 'featured', False)]
        if not featured:
            continue
        lines.append('%d_FeaturedEnabled=1' % int(p.drop_id))
        lines.append('%d_EarnSlotCount=%d' % (int(p.drop_id), int(p.pity_threshold)))
        for idx, entry in enumerate(featured[:9]):
            lines.append('%d_%d=%d_%d' % (int(p.drop_id), idx, int(entry.item_id), 90000 + int(entry.item_id)))
    lines.append('')
    return zlib.compress('\n'.join(lines).encode('ascii'), 9)


TLOG_CONFIG = b'[TLog]\nuiclickcount=0\nuiclick=0\nuipage=0\nuilastpages=0\n'
MARKET_DOWN = b'[Market]\nupdate=0\n'

PUBLISHER_319_GENERATORS = {
    'mp_playlists_shipRetail_release.info': build_playlists,
    'daily_challenge_config.info': build_daily_challenges,
    'market_ui.info': build_market_ui,
    'tlogconfig.info': lambda: TLOG_CONFIG,
    'market-down.info': lambda: MARKET_DOWN,
}
