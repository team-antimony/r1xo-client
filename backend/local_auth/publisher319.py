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
# Playlist ids are ours to choose; the 3.19 parser caps them at 319. One playlist per gametype ("All
# maps") plus one per (map, gametype) pair of the 71-map table is 309 ids, so the base has to sit low.
PLAYLIST_BASE = 1
PER_TEAM = 9

PVE_ZOMBIE_SIEGE_CATEGORY = CATEGORY_BASE + len(GAMETYPES)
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


DAILY_CHALLENGES = (
    'ch_ar_kill_daily', 'ch_ads_kill_daily', 'ch_sprinter_daily', 'ch_grenade_thrower',
    'ch_completion_daily', 'ch_crouchshot_daily', 'ch_jump_daily', 'ch_uav_daily',
    'ch_mantle_daily', 'ch_lmg_kill_daily',
)
DAILY_START = (2026, 11, 17)
DAILY_DAYS = 7


@lru_cache(maxsize=1)
def build_playlists_text(version=1):
    out = ['version %d' % version, 'set playlistMapRotateSequentially 0', '']
    for name, key, script, team, _ in GAMETYPES:
        out += ['gametype %s' % name, 'name %s' % key, 'script %s' % script]
        if team:
            out.append('teambased')
    out += ['gametype zm', 'name MPUI_ZOMBIE', 'script zm']
    out.append('')
    for index, (_, _, _, _, label) in enumerate(GAMETYPES):
        out.append('catinfo %d 1 0 "" "%s" "%s"' % (CATEGORY_BASE + index, label, label))
    out.append('catinfo %d 0 0 "" "Zombie Siege" "Zombie Siege"' % PVE_ZOMBIE_SIEGE_CATEGORY)
    out.append('')
    number = PLAYLIST_BASE
    for index, (gametype, _, _, team, label) in enumerate(GAMETYPES):
        maps = [(map_name, title) for map_name, title, modes in MAPS if gametype in modes.split()]
        entries = [('All maps', 'Every %s map in rotation.' % label, maps)]
        entries += [(title, '%s on %s.' % (label, title), [(map_name, title)]) for map_name, title in maps]
        for order, (title, description, rotation) in enumerate(entries):
            out += [
                'playlist %d' % number,
                'category %d' % (CATEGORY_BASE + index),
                'name english "%s"' % title,
                'description english "%s"' % description,
                'displayorder %d' % order,
                'difficulty 0',
                'minparty 1',
                'maxparty %d' % PER_TEAM,
                'maxhumanplayersperteam %d' % (PER_TEAM if team else 2 * PER_TEAM),
                'unlocklevelstart 1',
                'unlocklevelend 80',
                'rule 1011 1',
            ]
            out += ['%s,%s,1' % (map_name, gametype) for map_name, _ in rotation]
            number += 1
    pve_order = 0
    for map_label, base_desc, rotation in PVE_ZOMBIE_MAPS:
        for diff_label, diff_id in PVE_DIFFICULTIES:
            out += [
                'playlist %d' % number,
                'category %d' % PVE_ZOMBIE_SIEGE_CATEGORY,
                'name english "%s - %s"' % (map_label, diff_label),
                'description english "%s, %s difficulty."' % (base_desc, diff_label),
                'displayorder %d' % pve_order,
                'difficulty %d' % diff_id,
                'minparty 1',
                'maxparty 4',
                'maxhumanplayersperteam 4',
                'unlocklevelstart 1',
                'unlocklevelend 80',
                'cyborg',
                'rule 1011 1',
                'rule 3265 4',
            ]
            out += ['%s,zm,1' % map_name for map_name in rotation]
            pve_order += 1
            number += 1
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
    for p in pools:
        lines.append('%d=1' % int(p.drop_id))
    lines += ['', '[supply_drop_info]', 'supply_drop_version=%s' % version]
    for p in pools:
        lines.append('%d_Enabled=1' % int(p.drop_id))
        lines.append('%d_SlotCount=%d' % (int(p.drop_id), int(p.slot_count)))
        lines.append('%d_DustRequirement=%d' % (int(p.drop_id), int(p.dust_requirement)))
    lines += ['', '[supply_drop_samples]']
    for p in pools:
        for idx, entry in enumerate(p.entries[:12]):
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
