"""Build r1-mod's publisher files for the 3.19.26.22 client into publisher/319/ (served by storage 10/21).

    python make_publisher319.py

Writes our own content, in the formats the 3.19 client reads:
  mp_playlists_shipRetail_release.info  playlist parser sub_75ED90
  daily_challenge_config.info           zlib INI, [YYYYMMDD] challenge_1..10 / reward_1..4 (sub_50E500, sub_4F1A30);
                                        the client cycles through the dated sections when today has none
  market_ui.info                        zlib INI, [tags] + supply drop sections (sub_50E5A0, sub_4AEC70)
  tlogconfig.info, market-down.info     plain INI, telemetry and market polling off
MOTD.info and broadcast.info are made per request by the backend (local_auth/motd.py). configs_s.info is encrypted
for the client and is not built here.
"""
import zlib
from pathlib import Path

OUTPUT = Path(__file__).resolve().parent / 'publisher' / '319'

# Playlist grammar (sub_75ED90):
#   version <n>
#   gametype <name> / name <localize key> / script <gsc gametype> / teambased / rule|set <dvar> <value>
#   catinfo <id> <page> <flag> "<icon>" "<label>" ["<label in the client's language>"]   (page 1 = PvP list)
#   playlist <n <= 319> / category <id> / name <language> "<text>" / description <language> "<text>" / ...
#   <map>,<gametype>,<weight>                                                            (map rotation)
# The client takes the line in its own language and falls back to english. With no `buildversion` line a playlist
# is available on every build.
GAMETYPES = (
    # name, localize key, script, team based, label
    ('tdm', 'MPUI_TEAM_DEATHMATCH', 'war', True, 'Team Deathmatch'),
    ('ffa', 'MPUI_DEATHMATCH', 'dm', False, 'Free-for-All'),
    ('dom', 'MPUI_DOMINATION', 'dom', True, 'Domination'),
    ('sd', 'MPUI_SEARCH_AND_DESTROY', 'sd', True, 'Search and Destroy'),
    ('kc', 'MPUI_CONF', 'conf', True, 'Kill Confirmed'),
    ('cha', 'MPUI_CHA', 'cha', True, 'Charge'),
)

# Maps the 3.19 client ships that the QA server zones also have, with the modes each is played in.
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
)

CATEGORY_BASE = 101
PLAYLIST_BASE = 30
PER_TEAM = 9


def build_playlists(version=1):
    out = ['version %d' % version, 'set playlistMapRotateSequentially 0', '']
    for name, key, script, team, _ in GAMETYPES:
        out += ['gametype %s' % name, 'name %s' % key, 'script %s' % script]
        out += ['teambased'] if team else []
    out.append('')
    for index, (name, _, _, _, label) in enumerate(GAMETYPES):
        out.append('catinfo %d 1 0 "" "%s" "%s"' % (CATEGORY_BASE + index, label, label))
    out.append('')
    number = PLAYLIST_BASE
    for index, (gametype, _, _, team, label) in enumerate(GAMETYPES):
        maps = [(map_name, title) for map_name, title, modes in MAPS if gametype in modes.split()]
        entries = [('All maps', 'Every %s map in rotation.' % label, maps)]
        entries += [(title, '%s on %s.' % (label, title), [(map_name, title)]) for map_name, title in maps]
        for order, (title, description, rotation) in enumerate(entries):
            out += ['playlist %d' % number,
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
                    # party_minplayers: one player can start a room (see make_playlists.py)
                    'rule 1011 1']
            out += ['%s,%s,1' % (map_name, gametype) for map_name, _ in rotation]
            number += 1
    if number - 1 > 319:
        raise ValueError('the 3.19 parser accepts playlist numbers up to 319')
    return '\n'.join(out) + '\n'


# Challenge names must be rows of the client's mp/dailyChallengesTable.csv (sub_4F1970); these are known to exist.
DAILY_CHALLENGES = ('ch_ar_kill_daily', 'ch_ads_kill_daily', 'ch_sprinter_daily', 'ch_grenade_thrower',
                    'ch_completion_daily', 'ch_crouchshot_daily', 'ch_jump_daily', 'ch_uav_daily', 'ch_mantle_daily',
                    'ch_lmg_kill_daily')
DAILY_START = (2026, 11, 17)
DAILY_DAYS = 7


def build_daily_challenges():
    import datetime
    start = datetime.date(*DAILY_START)
    out = []
    for day in range(DAILY_DAYS):
        date = start + datetime.timedelta(days=day)
        out.append('[%s]' % date.strftime('%Y%m%d'))
        names = DAILY_CHALLENGES[day % len(DAILY_CHALLENGES):] + DAILY_CHALLENGES[:day % len(DAILY_CHALLENGES)]
        out += ['challenge_%d=%s,1,1' % (slot + 1, name) for slot, name in enumerate(names[:10])]
        # rewards: no reward service behind them yet, so none are promised
        out += ['reward_%d=gp,0,xp,0,score,0' % slot for slot in range(1, 5)]
        out.append('')
    return zlib.compress('\n'.join(out).encode('ascii'), 9)


def build_market_ui():
    # Supply drops are off in configs_s (ui_enable_supply_drops=0): no drops listed.
    text = '[tags]\n\n[supply_drop_list]\n\n[supply_drop_info]\nsupply_drop_version=1\n'
    return zlib.compress(text.encode('ascii'), 9)


STATIC = {
    'tlogconfig.info': b'[TLog]\nuiclickcount=0\nuiclick=0\nuipage=0\nuilastpages=0\n',
    'market-down.info': b'[Market]\nupdate=0\n',
}


def main():
    OUTPUT.mkdir(parents=True, exist_ok=True)
    files = dict(STATIC)
    files['mp_playlists_shipRetail_release.info'] = build_playlists().encode('ascii')
    files['daily_challenge_config.info'] = build_daily_challenges()
    files['market_ui.info'] = build_market_ui()
    for name, data in files.items():
        (OUTPUT / name).write_bytes(data)
        print('%-40s %7d' % (name, len(data)))


if __name__ == '__main__':
    main()
