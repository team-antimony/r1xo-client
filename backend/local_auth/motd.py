"""MOTD.info for the 3.19.26.22 client: a notice that shows session telemetry and quick help for this r1xo build.

The client (publisher callback sub_50E260 -> sub_7216D0 / sub_7213C0) reads MOTD.info as INI:

    [config]   type=config, lastupdatetime=<unix time>; notices are only taken when this is newer than the last
               value the client saw, so it is the current time on every request
    [noticeN]  type=message, id, category, timestamp, format, sender, othersender (base64 UTF-8),
               caption (base64 UTF-8), message (base64 UTF-8, at most 2048 bytes decoded), imagePath (base64 or
               empty); all of these must be present, the client strlen()s them unchecked

Every field is handed to the Scaleform MOTD panel (codo.objects.MOTDMessageObj, sub_721AC0) unchanged; the panel
decides what `format` means (see FORMAT_TEXT / FORMAT_WEB below, found in the game). Colour comes from a web
notice: the panel opens the message as a URL, served by local_auth.content.
"""
import base64
import json
import re
import socket
import subprocess
import time
from pathlib import Path

MOTD_NAME = 'MOTD.info'
MOTD_FORMAT = 1
MOTD_SENDER = 3
MAX_MESSAGE = 2048
REPO = Path(__file__).resolve().parent.parent.parent
STARTED = time.time()

GOLD, GREEN, RED, GREY, BLUE, WHITE = '#FFC64A', '#7CFC7C', '#FF6B6B', '#A0A0A0', '#6BC8FF', '#FFFFFF'


def _b64(text):
    return base64.b64encode(text.encode('utf-8')).decode('ascii')


def _esc(text):
    return str(text).replace('&', '&amp;').replace('<', '&lt;').replace('>', '&gt;')


def color(text, value):
    return '<font color="%s">%s</font>' % (value, _esc(text))


def repo_version(repo=REPO):
    """'<branch>@<short commit>[+dirty]', or 'unknown' outside a git checkout."""
    def git(*args):
        return subprocess.run(('git', '-C', str(repo)) + args, capture_output=True, text=True, timeout=3,
                              creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0)).stdout.strip()
    try:
        commit = git('rev-parse', '--short', 'HEAD')
        branch = git('rev-parse', '--abbrev-ref', 'HEAD')
        dirty = bool(git('status', '--porcelain', '--untracked-files=no'))
    except (OSError, subprocess.SubprocessError):
        return 'unknown'
    if not commit:
        return 'unknown'
    return '%s@%s%s' % (branch or '?', commit, '+dirty' if dirty else '')


def query_server_info(address, *, timeout=0.4):
    """getinfo -> {key: value} from the game server, or None when it does not answer."""
    try:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
            sock.settimeout(timeout)
            sock.sendto(b'\xff\xff\xff\xffgetinfo r1motd', address)
            data, _ = sock.recvfrom(4096)
    except OSError:
        return None
    head, _, body = data[4:].decode('utf-8', 'replace').partition('\n')
    if not head.startswith('infoResponse'):
        return None
    parts = body.strip().strip('\\').split('\\')
    return dict(zip(parts[0::2], parts[1::2]))


def _uptime(seconds):
    seconds = int(seconds)
    return '%dh %02dm' % (seconds // 3600, seconds // 60 % 60)


# --game-server auto (custom_server.py): no standing server to show
ON_DEMAND = 'on demand'

# User-facing branding (matches src/common/brand.h BRAND_NAME = "r1xo").
# Note: r1xo.ini [r1xo] is the schema-1 registry; old r1-mod.ini / [r1-mod] / [launcher] names stay readable
# for one release. Data file names (r1-mod_binds.txt, r1_english.txt, r1_draw*) are unchanged.
PRODUCT = 'r1xo'
CHANNEL = 'Release'
DEFAULT_RELEASE = '0.6.2'


def debug_rows(*, player, client_version, game_server, version, server_info, now):
    """-> [(label, value, colour)] describing this build and session."""
    rows = [('build', version, GREEN if not version.endswith('+dirty') and version != 'unknown' else RED),
            ('client', '3.19.26.22 (protocol %d)' % client_version if client_version == 220 else
             'QA (protocol %d)' % client_version, BLUE),
            ('player', '%s (id %s)' % (player.name, player.user_id), BLUE),
            ('backend up', _uptime(now - STARTED), WHITE)]
    if game_server is None:
        rows.append(('game server', 'none (--game-server none)', GREY))
    elif game_server == ON_DEMAND:
        rows.append(('game server', 'on demand: each custom game starts its own', BLUE))
    elif server_info is None:
        rows.append(('game server', '%s:%d not answering' % game_server, RED))
    else:
        rows.append(('game server', '%s:%d' % game_server, GREEN))
        for key in ('hostname', 'mapname', 'gametype', 'shortversion', 'protocol'):
            if server_info.get(key):
                rows.append(('  ' + key, server_info[key], WHITE))
        if 'clients' in server_info:
            rows.append(('  players', '%s / %s' % (server_info['clients'], server_info.get('sv_maxclients', '?')),
                         WHITE))
    rows.append(('generated', time.strftime('%Y-%m-%d %H:%M:%S', time.localtime(now)), WHITE))
    return rows


def plain_text(rows):
    return '\n'.join('%s: %s' % (label, value) for label, value, _ in rows)


def html_text(rows):
    return '<br>'.join(color(label + ': ', GREY) + color(value, value_color) for label, value, value_color in rows)


def debug_lines(**kwargs):
    """HTML lines (kept for callers that want the coloured form)."""
    return [color(label + ': ', GREY) + color(value, c) for label, value, c in debug_rows(**kwargs)]


def notice(message, *, caption, notice_id, now, fmt=0, sender=MOTD_SENDER, other_sender=PRODUCT):
    message = message.encode('utf-8')[:MAX_MESSAGE].decode('utf-8', 'ignore')
    return {'id': notice_id, 'caption': caption, 'message': message, 'format': fmt, 'timestamp': now,
            'sender': sender, 'othersender': other_sender}


def build_notices(notices, *, now=None):
    """-> MOTD.info bytes with one [noticeN] per entry of `notices` (dicts from notice())."""
    now = int(time.time() if now is None else now)
    out = ['[config]\ntype=config\nlastupdatetime=%d\n' % now]
    for index, n in enumerate(notices):
        # every key below is read without a NULL check (strlen in sub_7211B0 / sub_721110 / sub_721160 /
        # sub_721200): leaving imagePath out crashed the client at 0x721245
        out.append('[notice%d]\ntype=message\nid=%d\ncategory=0\ntimestamp=%d\nformat=%d\nsender=%d\n'
                   'othersender=%s\ncaption=%s\nmessage=%s\nimagePath=\n'
                   % (index, n['id'], int(n['timestamp']), n['format'], n['sender'], _b64(n['othersender']),
                      _b64(n['caption']), _b64(n['message'])))
    return '\n'.join(out).encode('ascii')


def build_motd(lines, *, caption=PRODUCT + ' debug', now=None, notice_id=1, fmt=MOTD_FORMAT, joiner='<br>'):
    """-> MOTD.info bytes with one notice whose message is `lines` joined by `joiner`."""
    now = int(time.time() if now is None else now)
    return build_notices([notice(joiner.join(lines), caption=caption, notice_id=notice_id, now=now, fmt=fmt)],
                         now=now)


# What the MOTD panel does with `format`, seen in the game on 2026-11-17:
#   0  plain text; real line breaks work, ^ colour codes are shown as-is
#   1  plain text too (<font>/<br> printed literally)
#   2  a web view: the message is loaded as a URL
#   3  nothing shown (probably an image notice, imagePath)
FORMAT_TEXT, FORMAT_WEB = 0, 2

# Base URL of local_auth.content, set by server.py when it starts the content server (None: no web notices).
CONTENT_URL = None


PAGE_TEMPLATE = Path(__file__).resolve().parent / 'motd_page.html'
PAGE_DATA = re.compile(r'/\*R1_DATA\*/.*?/\*R1_END\*/', re.S)

# The welcome page's text. Every string below may use {release} (R1_VERSION from version.h), {channel}, {game}
# (the requesting client's game version) and {product}; welcome_page() fills them, so nothing here names a version.
# `x` in a tip or note is drawn as a key cap. A section with no entries is not shown.
PAGE_TEXT = {
    'greeting': 'Welcome, ',
    'intro': 'You are running Call of Duty Online {game} on {product} {release} ({channel_lower}) over a local '
             'backend. Use the quick-help menu on the right for console commands, overlays, and hosting tips.',
    'boot_sub': 'CALL OF DUTY ONLINE  ·  {channel_upper}',
    'info': 'Session & Build',
    'news': 'Release Notes',
    'tips': 'Quick Help',
}

# Fallback release notes when CHANGELOG.md is not present alongside the backend.
NEWS = (
    {'title': '{product} {release}', 'when': '', 'new': True,
     'body': '{product} for CoD Online {game}: local Demonware backend with playlists, on-demand custom game hosting, '
             'and daily challenges; server browser `F6`, non-destructive stats panel `F7`, DevGui `F8`, and overlay '
             'console `~`; native Xbox & PlayStation controller support with rumble, raw mouse input, 100 Hz packet '
             'rate, FastDL usermaps, layered mods, Discord Rich Presence, and optional Steam integration.'},
)

# Categorised collapsible quick-help menus (each renders as an accordion section with its own nested scroll pane).
HELP_MENUS = (
    {
        'id': 'overlays',
        'title': 'Overlays, Panels & Console',
        'badge': 'Hotkeys',
        'open': True,
        'items': (
            'Press `~` (the key left of `1`) to open the {product} console; `Shift` + `~` opens the full-height console',
            'Press `F6` (or type `cx_browser`) to open the in-game server browser',
            'Press `F7` (or type `cx_statspanel`) to edit rank, prestige, weapon XP and unlock flags non-destructively',
            'Press `F8` (or type `cx_devgui`) for the DevGui: the `Controller` tab works anywhere; `Lighting`, '
            '`Sun and time`, `Collision` and `Path` work in the lobby or on servers with `sv_cheats 1`',
            'Use `dvar <name>` to inspect a dvar\'s range and default, or `cmdlist [filter]` to search commands',
        ),
    },
    {
        'id': 'servers',
        'title': 'Joining & Hosting Matches',
        'badge': 'Multiplayer',
        'open': False,
        'items': (
            'Join directly with `connect <ip[:port]> [password]` (default port `28960`; e.g. `connect 127.0.0.1:28962`)',
            'Type `devmap <map> [gametype]` to launch a local private match with `sv_cheats 1` (run again to switch map/mode)',
            'Type `host <map> [gametype] [public] [password]` to host a standard match (cheats off); `public` lists it on the master',
            'Type `cx_stopserver` to stop the server started by `devmap` or `host` (also stops automatically on exit)',
            'Host RCON shortcuts: `cx_god`, `cx_noclip`, `cx_ufo`, `cx_devmap <map> [mode]`, `cx_endgame`, and `cx_rcon <cmd>`',
        ),
    },
    {
        'id': 'input',
        'title': 'Controller & Mouse Input',
        'badge': 'Input',
        'open': False,
        'items': (
            'Xbox (XInput) and PlayStation (`DualSense`, `DualShock 4` via USB/Bluetooth) pads work natively (`cx_gpad 0` / `1`)',
            'Open `F8` -> `Controller` for a live pad viewer, deadzones, response curves, and button binds (`cx_gpadbind`)',
            'Button hints: `cx_gpadset prompts <0-3>` (`1` auto by last input, `2` Xbox, `3` PlayStation, `0` off)',
            'Rumble: `cx_gpadset rumble <0..1>` sets strength; `cx_gpad rumble` fires a test pulse in menus or matches',
            'Raw mouse input is on by default (`cx_rawinput 1` / `0`) to bypass Windows pointer speed and acceleration',
            'Turn speeds: `cx_yawspeed <deg/s>` and `cx_pitchspeed <deg/s>` set `+left`/`+right` rates (`off` resets)',
        ),
    },
    {
        'id': 'mods',
        'title': 'Mods & Custom Maps',
        'badge': 'Modding',
        'open': False,
        'items': (
            'Server GSC mods: `cx_mod` lists `mods\\`; `cx_mod <name>` loads over RCON, `cx_mod add <name>` layers another, `cx_mod off` clears',
            'Client mods: `cx_clientmod <name>` loads `mods\\<name>` (`images`, `models`, `sound`, `ui`) in the lobby; `cx_clientmod off` unloads',
            'Included GSC mod: `cx_mod r1dbg` loads the asset & weapon test tools (`cx_rcon set r1dbg <cmd>` for weapons, models, animations & dummies)',
            'Usermaps: place fastfiles in `usermaps\\<map_name>\\*.ff`, check with `cx_usermaps` (`cx_usermaps rescan`), then `devmap <map_name>`',
        ),
    },
    {
        'id': 'loc_binds',
        'title': 'Language, Chat & Keybinds',
        'badge': 'Config',
        'open': False,
        'items': (
            'Text overrides: `cx_loc on` / `cx_loc off` switches `r1_english_319.txt` / `r1_english.txt` and `custom_localization.txt`',
            'Manage text files with `cx_loc files` (list or set `;`-separated files) and `cx_loc reload` after editing',
            'Command binds: `cx_bind <key> <command>` saves to `r1-mod_binds.txt` (`cx_binds` lists, `cx_unbind <key>` removes; active in matches)',
            'Console `bind <key> <action>` persists across restarts in `r1-mod_gamebinds.txt` (`cx_bindforget <key|all>` releases)',
            'Match chat: `T` / `Y` open the classic IW chat line (`cx_chatbox 1` uses Scaleform chat; `cx_emoji` lists `:emoji:` codes)',
        ),
    },
    {
        'id': 'hud',
        'title': 'HUD Telemetry & Practice Aids',
        'badge': 'HUD & Cheats',
        'open': False,
        'items': (
            'FPS & frame times: `r1_drawFps <0-4>` (`4` = verbose min/max, hitches & `ms/frame`); `cx_fps <cap|off>` sets `com_maxfps` (up to `1000`)',
            'Network & packet rate: `r1_drawNet <0-4>` (`cx_drawping`) shows ping/jitter/loss; `cx_packets <15-100|off>` sets `cl_maxpackets`',
            'Speed, camera & placement: `r1_drawSpeed <0-2>`, `r1_drawCamera <0-3>` (`cx_camera` copies coords), `r1_hudInfoCorner <0-5>`',
            'Cheats-only aids (`sv_cheats 1`): `cx_thirdperson 1`, `cx_cgaz <1-2>` (strafe HUD), `r1_drawCollision 1`, and `r1_drawPath 1`',
        ),
    },
)

# Flat tips list derived from HELP_MENUS (kept for callers/tests that inspect R1.tips or pass custom tips=).
TIPS = tuple(item for menu in HELP_MENUS for item in menu['items'])

# Game build by the client's protocol (lobby client_version); anything else is shown by its protocol number.
GAME_BUILDS = {220: ('3.19.26.22', '3.19.26.22 (build 1649370)')}


def game_build(client_version=220):
    """-> (short version, long label) of the client that asked, e.g. ('3.19.26.22', '3.19.26.22 (build 1649370)')."""
    if client_version in GAME_BUILDS:
        return GAME_BUILDS[client_version]
    return ('QA', 'QA (protocol %s)' % client_version)


def fill(text, fields):
    """str.format with the page fields; a text with a stray brace is returned unchanged."""
    try:
        return text.format(**fields)
    except (KeyError, IndexError, ValueError):
        return text


def server_status(game_server, server_info):
    """-> {'state': online|offline|none, 'text', 'detail'} for the page's status chip."""
    if game_server is None:
        return {'state': 'none', 'text': 'not set', 'detail': ''}
    if game_server == ON_DEMAND:
        return {'state': 'online', 'text': 'on demand', 'detail': 'custom games start their own server'}
    if server_info is None:
        return {'state': 'offline', 'text': 'offline', 'detail': '%s:%d' % game_server}
    detail = ' · '.join(x for x in (server_info.get('hostname', ''), server_info.get('mapname', ''),
                                    '%s/%s' % (server_info['clients'], server_info.get('sv_maxclients', '?'))
                                    if 'clients' in server_info else '') if x)
    return {'state': 'online', 'text': 'online', 'detail': detail}


VERSION_H = REPO / 'src' / 'common' / 'version.h'
CHANGELOG_MD = REPO / 'CHANGELOG.md'
INSTALLED_JSON = REPO.parent / 'metadata' / 'installed.json'
GAME_BUILD = GAME_BUILDS[220][1]      # kept for callers that predate game_build()


def _version_from_installed_json(path=INSTALLED_JSON):
    try:
        data = json.loads(Path(path).read_text(encoding='utf-8'))
    except (OSError, ValueError):
        return None
    ver = (data.get('client') or {}).get('version') if isinstance(data, dict) else None
    if isinstance(ver, str) and re.match(r'^\d+\.\d+\.\d+', ver.strip()):
        return ver.strip().lstrip('v')
    return None


def _version_from_changelog(path=CHANGELOG_MD):
    try:
        text = Path(path).read_text(encoding='utf-8')
    except OSError:
        return None
    m = re.search(r'^##\s+v?(\d+\.\d+\.\d+)\b', text, re.M)
    return m.group(1) if m else None


def release_version(path=VERSION_H, *, installed_json=INSTALLED_JSON, changelog=CHANGELOG_MD):
    """Resolve the SemVer release version from:
    1. src/common/version.h (source checkouts)
    2. <staging>/metadata/installed.json (launcher-managed installs)
    3. CHANGELOG.md (packaged releases)
    4. DEFAULT_RELEASE fallback.
    """
    try:
        text = Path(path).read_text(encoding='utf-8')
    except OSError:
        text = None
    if text:
        parts = []
        for key in ('MAJOR', 'MINOR', 'PATCH'):
            match = re.search(r'#define\s+R1_VERSION_%s\s+(\d+)' % key, text)
            if not match:
                parts = []
                break
            parts.append(match.group(1))
        if parts:
            return '.'.join(parts)
    if path == VERSION_H:
        for candidate in (_version_from_installed_json(installed_json), _version_from_changelog(changelog)):
            if candidate:
                return candidate
    return DEFAULT_RELEASE


def changelog_news(path=CHANGELOG_MD, *, limit=3):
    """Parse the newest `limit` versioned sections from CHANGELOG.md into MOTD news cards."""
    try:
        text = Path(path).read_text(encoding='utf-8')
    except OSError:
        return None
    sections = list(re.finditer(r'^##\s+v?(\d+\.\d+\.\d+)(?:\s*[-—–]\s*([^\r\n]+))?\s*$', text, re.M))
    if not sections:
        return None
    items = []
    for idx, match in enumerate(sections[:limit]):
        ver = match.group(1).strip()
        when = (match.group(2) or '').strip()
        start = match.end()
        end = sections[idx + 1].start() if idx + 1 < len(sections) else len(text)
        block = text[start:end].strip()
        bullets = []
        for raw_line in block.splitlines():
            line = raw_line.strip()
            if line.startswith('- '):
                bullets.append(line[2:].strip())
            elif line and bullets and not line.startswith('#'):
                bullets[-1] = bullets[-1] + ' ' + line
        # Keep each card concise for the in-game panel; strip trailing file-path citations in parens.
        cleaned = []
        for b in bullets[:4]:
            b = re.sub(r'\s*\((?:`[^`]+`(?:,\s*)?)+\)\s*$', '', b).strip()
            cleaned.append(b)
        body = ' · '.join(cleaned) if cleaned else ('Updated to %s %s.' % (PRODUCT, ver))
        if len(body) > 520:
            body = body[:517].rstrip() + '...'
        items.append({
            'title': '%s %s' % (PRODUCT, ver),
            'when': when,
            'new': idx == 0,
            'body': body,
        })
    return tuple(items) if items else None


def welcome_page(*, name, version, game_server=None, server_info=None, uptime=0, news=None, tips=TIPS,
                 menus=HELP_MENUS, release=None, client_version=220, channel=CHANNEL):
    """The welcome page (motd_page.html, written for the panel's Chromium 49) filled with this session. Every
    version, build and channel string on the page comes from here (none is written in the HTML)."""
    server = server_status(game_server, server_info)
    release = release or release_version()
    if news is None:
        news = changelog_news() or NEWS
    game_short, game_long = game_build(client_version)
    fields = {'release': release, 'channel': channel, 'channel_lower': channel.lower(),
              'channel_upper': channel.upper(), 'game': game_short, 'product': PRODUCT}
    source_row = ['Source', 'packaged release' if version == 'unknown' else version]
    info = [['Release', '%s %s (%s)' % (PRODUCT, release, channel.lower())],
            source_row,
            ['Game build', game_long],
            ['Uptime', ''],               # filled and kept ticking by the page from data.uptime
            ['Server', server['text'] + (' · ' + server['detail'] if server['detail'] else '')]]
    filled_menus = [
        {
            'id': m.get('id', 'sec'),
            'title': fill(m['title'], fields),
            'badge': fill(m.get('badge', ''), fields),
            'open': bool(m.get('open', False)),
            'items': [fill(item, fields) for item in m.get('items', ())],
        }
        for m in (menus or ()) if m.get('items')
    ]
    source_foot = 'packaged' if version == 'unknown' else version
    data = {'name': name, 'server': server, 'info': info, 'uptime': int(uptime),
            'product': PRODUCT, 'release': release, 'channel': channel, 'game': game_short,
            'text': {k: fill(v, fields) for k, v in PAGE_TEXT.items()},
            'news': [dict(n, title=fill(n['title'], fields), body=fill(n.get('body', ''), fields),
                          when=fill(n.get('when', ''), fields)) for n in news],
            'menus': filled_menus,
            'tips': [fill(t, fields) for t in tips],
            'build': '%s %s %s  ·  %s  ·  CoD Online %s' % (PRODUCT, release, channel.lower(), source_foot,
                                                            game_long)}
    # JSON inside <script>: escape "<" so a value can never close the script element
    blob = json.dumps(data, ensure_ascii=False).replace('<', '\\u003c')
    html = PAGE_TEMPLATE.read_text(encoding='utf-8')
    return PAGE_DATA.sub(lambda _: blob, html, count=1)


BROADCAST_NAME = 'broadcast.info'
BROADCAST_SECONDS = 3600


def build_broadcast(text, *, now=None, priority=1, seconds=BROADCAST_SECONDS):
    """broadcast.info (parser sub_72E2D0): `<MSG P=<priority>,T=<unix time it runs out> />text`, at most 2047 bytes;
    the client passes text, time and priority to the menu's cppSetServerMessage."""
    now = int(time.time() if now is None else now)
    data = ('<MSG P=%d,T=%d />%s\n' % (priority, now + seconds, text)).encode('utf-8')
    return data[:2047]


# The red notice at the top centre of the 3.19 screen. It used to repeat the version, which the client's own
# bottom-left banner already shows (r1_drawVersion); now it is a bilingual beta notice.
BROADCAST_TEXT = (
    'PUBLIC TESTING BRANCH - work in progress: expect bugs, crashes and resets. Please report any problems. | '
    '公开测试版 - 开发测试中：可能出现错误、崩溃或数据重置，如有问题请及时反馈。'
)


def debug_broadcast(*, now=None, version=None):
    """broadcast.info for the 3.19 client: the beta notice (version is accepted and unused)."""
    return build_broadcast(BROADCAST_TEXT, now=now)


def debug_motd(*, player, client_version, game_server, now=None, query=query_server_info, version=None,
               content_url=None, publish=None):
    """The r1xo notice: the welcome page in the panel's web view (format 2) when the content server runs, else the
    build information as plain text (format 0)."""
    now = int(time.time() if now is None else now)
    info = query(game_server) if game_server and game_server != ON_DEMAND else None
    version = version or repo_version()
    rows = debug_rows(player=player, client_version=client_version, game_server=game_server,
                      version=version, server_info=info, now=now)
    notices = []
    base = content_url if content_url is not None else CONTENT_URL
    if base:
        if publish is None:
            from .content import publish
        path = '/%s/welcome/%s' % (PRODUCT, player.user_id)
        publish(path, welcome_page(name=player.name, version=version, game_server=game_server, server_info=info,
                                   uptime=now - STARTED, client_version=client_version))
        notices.append(notice(base.rstrip('/') + path, caption='Welcome to ' + PRODUCT, notice_id=1, now=now,
                              fmt=FORMAT_WEB))
    else:
        # no page server (--content-port 0 or the port was taken): the same information as plain text
        notices.append(notice(plain_text(rows), caption=PRODUCT + ' build info', notice_id=2, now=now,
                              fmt=FORMAT_TEXT))
    return build_notices(notices, now=now)
