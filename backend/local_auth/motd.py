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
PRODUCT = 'r1xo'
CHANNEL = 'Pre-release'
DEFAULT_RELEASE = '0.7.4'

_COLOR_CODE_RE = re.compile(r'\^[^^]')


def strip_color_codes(text):
    """Remove Quake/IW ^0..^K colour codes for clean HTML display."""
    cleaned = _COLOR_CODE_RE.sub('', str(text or '')).replace('^^', '^').strip()
    return cleaned or 'player'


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
PAGE_TEXT = {
    'greeting': 'Welcome, ',
    'intro': 'Call of Duty: Online {game} on {product} {release} — unfinished pre-release software under active development.',
    'play': 'How to Play',
    'news': "What's New",
    'tips': 'Quick Help',
    'disclaimer': 'Pre-release build — expect bugs and changes between versions. Full docs at r1xo.imaginary.network/docs',
}

# Fallback release notes when CHANGELOG.md is not present alongside the backend.
NEWS = (
    {
        'title': '{product} {release}',
        'when': '',
        'new': True,
        'bullets': (
            'Browse community servers with `F6` or host local Custom Games from the room menu.',
            'Native Xbox & PlayStation controller support, raw mouse input, and in-game `F7` stats / `F8` settings.',
            'Official English localization (`r1xo-english.txt`) with optional `custom_localization.txt` overrides.',
        ),
        'body': 'Browse community servers with `F6`, host local Custom Games, and customize input/mods via `F7`/`F8`.',
    },
)

# Concise player-facing help sections (all shown in one scroll pane by default, with tab filters).
HELP_MENUS = (
    {
        'id': 'controls',
        'title': 'Controls',
        'badge': 'Hotkeys',
        'compact': True,
        'open': True,
        'rows': (
            ('~', 'Open the {product} console (`Shift + ~` for full height)'),
            ('F6', 'Open the community server browser'),
            ('F7', 'Open the rank, prestige, and unlock panel'),
            ('F8', 'Open DevGui (`Controller` works anywhere; visual aids need `sv_cheats 1`)'),
            ('T / Y', 'In-match All / Team chat (`cx_chatbox 1` switches to Scaleform chat)'),
        ),
    },
    {
        'id': 'matches',
        'title': 'Matches',
        'badge': 'Multiplayer',
        'compact': False,
        'open': False,
        'rows': (
            ('Room Menu', 'Start a local Custom Game (map, mode, bots, and cheats in Advanced Options)'),
            ('connect <ip:port>', 'Join a dedicated or LAN server directly (default port `28960`)'),
            ('devmap <map> [mode]', 'Start a local private match with cheats enabled'),
            ('host <map> [mode]', 'Host a local match (add `public` to list on the master server)'),
            ('cx_endgame', 'End the current local/hosted match cleanly with final killcam'),
            ('disconnect', 'Leave the current match and return to the lobby'),
        ),
    },
    {
        'id': 'setup',
        'title': 'Setup',
        'badge': 'Config',
        'compact': False,
        'open': False,
        'rows': (
            ('Controller', 'Xbox & PlayStation (`DualSense`, `DS4`) work natively; configure in `F8`'),
            ('Raw Mouse', 'Enabled by default (`cx_rawinput 1` / `0` to toggle)'),
            ('Display & FOV', 'Adjust field of view with `cg_fov` and FPS cap with `com_maxfps`'),
            ('Localization', 'Ships `r1xo-english.txt`; place overrides or other languages in `custom_localization.txt`'),
            ('Mods & Maps', 'Use `cx_mod <name>` for server GSC mods, `cx_clientmod` for client mods, or `usermaps/`'),
            ('Console Help', 'Type `help` or `cmdlist [filter]` in console for all commands'),
        ),
    },
)

# Backwards-compatible flat tips list derived from HELP_MENUS.
TIPS = tuple('%s — %s' % (k, v) for menu in HELP_MENUS for k, v in menu['rows'])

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
    """-> {'state': ready|online|offline|none, 'text', 'detail'} for the Custom Games play-mode row."""
    if game_server is None:
        return {
            'state': 'none',
            'text': 'Server not configured',
            'detail': 'Install r1xo Server in the launcher to host local Custom Games.',
        }
    if game_server == ON_DEMAND:
        return {
            'state': 'ready',
            'text': 'Local hosting ready',
            'detail': 'Create a room in-game to start a local Custom Game.',
        }
    if server_info is None:
        return {
            'state': 'offline',
            'text': 'Custom target offline',
            'detail': '%s:%d is not answering.' % game_server,
        }
    detail = ' · '.join(x for x in (server_info.get('hostname', ''), server_info.get('mapname', ''),
                                    '%s/%s' % (server_info['clients'], server_info.get('sv_maxclients', '?'))
                                    if 'clients' in server_info else '') if x)
    return {'state': 'online', 'text': 'Custom target online', 'detail': detail or ('%s:%d' % game_server)}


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
    """Parse the newest `limit` versioned sections from CHANGELOG.md into MOTD release highlights."""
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
        cleaned = []
        for b in bullets[:4]:
            # Strip trailing parenthetical file/commit citations and bold markdown markers; let CSS wrap full text.
            b = re.sub(r'\s*\((?:`[^`]+`(?:,\s*)?)+\)(\.?)\s*$', r'\1', b).strip()
            if b.endswith('..') and not b.endswith('...'):
                b = b[:-1]
            b = b.replace('**', '')
            if b:
                cleaned.append(b)
        body = ' · '.join(cleaned) if cleaned else ('Updated to %s %s.' % (PRODUCT, ver))
        items.append({
            'title': '%s %s' % (PRODUCT, ver),
            'when': when,
            'new': idx == 0,
            'bullets': tuple(cleaned) if cleaned else ('Updated to %s %s.' % (PRODUCT, ver),),
            'body': body,
        })
    return tuple(items) if items else None


def welcome_page(*, name, version, game_server=None, server_info=None, uptime=0, news=None, tips=TIPS,
                 menus=HELP_MENUS, release=None, client_version=220, channel=CHANNEL):
    """The welcome page (motd_page.html, written for Chromium 49) filled with player-facing session info."""
    server = server_status(game_server, server_info)
    release = release or release_version()
    if news is None:
        news = changelog_news() or NEWS
    game_short, game_long = game_build(client_version)
    fields = {'release': release, 'channel': channel, 'channel_lower': channel.lower(),
              'channel_upper': channel.upper(), 'game': game_short, 'product': PRODUCT}
    play_modes = [
        {
            'key': 'F6',
            'title': 'Community Servers',
            'detail': 'Open the server browser to find and join public dedicated servers.',
            'state': 'ready',
        },
        {
            'key': 'Room',
            'title': 'Custom Games — ' + server['text'],
            'detail': server['detail'],
            'state': server['state'],
        },
        {
            'key': '~',
            'title': 'Console & Direct Connect',
            'detail': 'Press `~` and type `connect <ip:port>` to join any LAN or dedicated server.',
            'state': 'ready',
        },
    ]
    filled_menus = []
    for m in (menus or ()):
        rows = m.get('rows')
        if rows:
            filled_rows = [{'key': fill(k, fields), 'text': fill(v, fields)} for k, v in rows]
        else:
            filled_rows = [{'key': '', 'text': fill(item, fields)} for item in m.get('items', ())]
        if filled_rows:
            filled_menus.append({
                'id': m.get('id', 'sec'),
                'title': fill(m['title'], fields),
                'badge': fill(m.get('badge', ''), fields),
                'compact': bool(m.get('compact', False)),
                'open': bool(m.get('open', False)),
                'rows': filled_rows,
            })
    filled_news = []
    for n in news:
        raw_bullets = n.get('bullets') or ([n['body']] if n.get('body') else [])
        filled_news.append({
            'title': fill(n['title'], fields),
            'when': fill(n.get('when', ''), fields),
            'new': bool(n.get('new', False)),
            'bullets': [fill(b, fields) for b in raw_bullets],
            'body': fill(n.get('body', ''), fields),
        })
    data = {
        'name': strip_color_codes(name),
        'server': server,
        'play_modes': play_modes,
        'product': PRODUCT,
        'release': release,
        'channel': channel,
        'game': game_short,
        'text': {k: fill(v, fields) for k, v in PAGE_TEXT.items()},
        'news': filled_news,
        'menus': filled_menus,
        'tips': [fill(t, fields) for t in tips],
        'build': '%s %s  ·  CoD Online %s' % (PRODUCT, release, game_short),
    }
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
