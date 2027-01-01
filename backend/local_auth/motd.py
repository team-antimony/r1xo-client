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
import os
import re
import socket
import subprocess
import threading
import time
import urllib.error
import urllib.request
from pathlib import Path
from urllib.parse import urlsplit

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


_REPO_VERSION_CACHE = {}
_REPO_VERSION_LOCK = threading.Lock()


def repo_version(repo=REPO):
    """'<branch>@<short commit>[+dirty]', or 'unknown' outside a git checkout. Cached per repo path."""
    key = str(Path(repo).resolve())
    with _REPO_VERSION_LOCK:
        cached = _REPO_VERSION_CACHE.get(key)
    if cached is not None:
        return cached

    def git(*args):
        return subprocess.run(('git', '-C', str(repo)) + args, capture_output=True, text=True, timeout=3,
                              creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0)).stdout.strip()
    try:
        commit = git('rev-parse', '--short', 'HEAD')
        branch = git('rev-parse', '--abbrev-ref', 'HEAD')
        dirty = bool(git('status', '--porcelain', '--untracked-files=no'))
    except (OSError, subprocess.SubprocessError):
        result = 'unknown'
    else:
        result = '%s@%s%s' % (branch or '?', commit, '+dirty' if dirty else '') if commit else 'unknown'
    with _REPO_VERSION_LOCK:
        _REPO_VERSION_CACHE[key] = result
    return result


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
DEFAULT_RELEASE = '0.10.3'
DEFAULT_REMOTE_MOTD_URL = 'https://r1xo.imaginary.network/api/motd.json'
DEFAULT_MASTER_SERVERS_URL = 'https://master.imaginary.network/api/v1/servers'
MAX_REMOTE_MOTD_BYTES = 65536
DEFAULT_ORIGIN = 'motd.imaginary.network'
_MODE_LABELS = {
    'war': 'TDM', 'dm': 'FFA', 'dom': 'DOM', 'sd': 'S&D', 'conf': 'KC', 'cha': 'CHA',
    'hq': 'HQ', 'koth': 'HP', 'ctf': 'CTF', 'sab': 'SAB', 'dd': 'DEM', 'zm': 'ZM',
    'zarena': 'ZARENA', 'coop': 'CO-OP', 'dmz': 'DMZ', 'gun': 'GUN', 'oic': 'OIC', 'infect': 'INF',
}
DEFAULT_SERVICES = (
    {'name': 'Authentication', 'sub': 'Sign-in & player profiles', 'state': 'ok', 'label': 'Online'},
    {'name': 'Master Server', 'sub': 'Server browser & counts', 'state': 'ok', 'label': 'Online'},
    {'name': 'Relay Services', 'sub': 'Presence, chat & invites', 'state': 'ok', 'label': 'Online'},
    {'name': 'Updates & Notices', 'sub': 'News, alerts & downloads', 'state': 'ok', 'label': 'Online'},
)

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


def _semver_key(text):
    """Parse leading 'MAJOR.MINOR.PATCH' -> (int, int, int), or None."""
    m = re.match(r'^v?(\d+)\.(\d+)\.(\d+)', str(text or '').strip())
    return (int(m.group(1)), int(m.group(2)), int(m.group(3))) if m else None


def release_version(path=VERSION_H, *, installed_json=INSTALLED_JSON, changelog=CHANGELOG_MD):
    """Resolve the SemVer release version from:
    1. src/common/version.h (source checkouts)
    2. Highest SemVer between CHANGELOG.md and <staging>/metadata/installed.json
       (so dev-synced builds over an older launcher install never report a stale version)
    3. DEFAULT_RELEASE fallback.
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
        candidates = [c for c in (_version_from_changelog(changelog), _version_from_installed_json(installed_json))
                      if c]
        if candidates:
            return max(candidates, key=lambda v: _semver_key(v) or (0, 0, 0))
    return DEFAULT_RELEASE


def _summarize_note(text, max_chars=185):
    """Trim a multi-clause changelog bullet into a crisp 1-sentence sidebar summary."""
    clean = str(text or '').strip()
    if len(clean) <= max_chars:
        return clean
    first_sent = re.split(r'(?<=[.!?])\s+', clean, maxsplit=1)[0]
    if 32 <= len(first_sent) <= max_chars:
        return first_sent
    cut = clean[:max_chars].rsplit(' ', 1)[0].rstrip(' ,;:-(')
    return cut + '.'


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
            # Strip trailing parenthetical file/commit citations, bold markers, and inline markdown backticks.
            b = re.sub(r'\s*\((?:`[^`]+`(?:,\s*)?)+\)(\.?)\s*$', r'\1', b).strip()
            if b.endswith('..') and not b.endswith('...'):
                b = b[:-1]
            b = b.replace('**', '').replace('`', '')
            if b:
                cleaned.append(b)
        body = ' · '.join(cleaned) if cleaned else ('Updated to %s %s.' % (PRODUCT, ver))
        summary = _summarize_note(cleaned[0]) if cleaned else ('Updated to %s %s.' % (PRODUCT, ver))
        items.append({
            'version': ver,
            'title': '%s %s' % (PRODUCT, ver),
            'when': when,
            'new': idx == 0,
            'bullets': tuple(cleaned) if cleaned else ('Updated to %s %s.' % (PRODUCT, ver),),
            'body': body,
            'summary': summary,
        })
    return tuple(items) if items else None


def welcome_page(*, name, version, game_server=None, server_info=None, uptime=0, news=None, tips=TIPS,
                 menus=HELP_MENUS, release=None, client_version=220, channel=CHANNEL, notice=None,
                 remote_feed=None, live_servers=None, role=''):
    """The embedded Notifications panel (motd_page.html, Chromium 49 safe) filled with player-facing data."""
    release_ver = release or release_version()
    if news is None:
        news = changelog_news(limit=12) or NEWS
    feed = remote_feed if isinstance(remote_feed, dict) else None
    is_online = bool(feed and feed.get('online', True))
    origin = (feed.get('origin') if feed and feed.get('origin') else DEFAULT_ORIGIN)

    # Alerts (remote sticky alerts -> legacy single notice -> empty)
    alerts = []
    if feed and isinstance(feed.get('alerts'), list) and feed['alerts']:
        alerts = list(feed['alerts'])
    elif isinstance(notice, dict) and (notice.get('title') or notice.get('body')):
        alerts = [{
            'level': 'warn' if str(notice.get('level', '')).lower() in ('warn', 'warning', 'alert') else 'info',
            'label': notice.get('title') or 'Notice',
            'time': '',
            'text': notice.get('body') or '',
        }]

    # Latest release & previous changelogs (remote feed preferred; local CHANGELOG.md fallback)
    rel_data = None
    prev_data = []
    if feed and isinstance(feed.get('release'), dict) and feed['release'].get('version'):
        rel_data = dict(feed['release'])
        if isinstance(feed.get('previous'), list):
            prev_data = list(feed['previous'])
    else:
        first = news[0] if news else {}
        rel_ver = first.get('version') or release_ver
        first_title = fill(first.get('title', ''), {'product': PRODUCT, 'release': rel_ver})
        bullets = []
        for b in (first.get('bullets') or ([first.get('body')] if first.get('body') else [])):
            text = fill(str(b), {'product': PRODUCT, 'release': rel_ver}).replace('`', '')
            head, sep, rest = text.partition(': ')
            if sep and 0 < len(head) <= 44:
                bullets.append({'head': head, 'text': rest})
            else:
                bullets.append({'head': '', 'text': text})
        rel_data = {
            'version': rel_ver,
            'title': first_title or ('%s %s' % (PRODUCT, rel_ver)),
            'date': fill(first.get('when', ''), {'product': PRODUCT, 'release': rel_ver}),
            'lead': '',
            'bullets': bullets,
        }
        for item in news[1:]:
            item_ver = item.get('version') or release_ver
            raw_note = item.get('summary') or item.get('body') or ''
            prev_data.append({
                'ver': fill(item.get('title', ''), {'product': PRODUCT, 'release': item_ver}),
                'date': fill(item.get('when', ''), {'product': PRODUCT, 'release': item_ver}),
                'note': fill(raw_note, {'product': PRODUCT, 'release': item_ver}).replace('`', ''),
            })

    # Master server list (remote MOTD feed -> live master fallback -> local standing server)
    servers = []
    master_live = None
    if feed and isinstance(feed.get('servers'), list):
        servers = list(feed['servers'])
        master_live = True
    elif isinstance(live_servers, dict):
        servers = list(live_servers.get('servers') or ())
        master_live = bool(live_servers.get('online'))
    elif game_server and game_server != ON_DEMAND and server_info:
        try:
            players = int(server_info.get('clients', 0) or 0)
        except (TypeError, ValueError):
            players = 0
        try:
            max_p = int(server_info.get('sv_maxclients', 0) or 0)
        except (TypeError, ValueError):
            max_p = 0
        servers.append({
            'name': strip_color_codes(server_info.get('hostname') or ('%s:%d' % game_server)),
            'addr': '%s:%d' % game_server,
            'map': str(server_info.get('mapname') or 'unknown'),
            'mode': str(server_info.get('gametype') or 'MP').upper(),
            'players': max(0, players),
            'max': max(0, max_p),
        })

    # Core services (4 player-facing services only)
    if feed and isinstance(feed.get('services'), list) and feed['services']:
        services = list(feed['services'])
    else:
        srv_status = server_status(game_server, server_info)
        if master_live is not None:
            master_ok = master_live
        else:
            master_ok = srv_status['state'] in ('ready', 'online') or feed is None
        services = []
        for svc in DEFAULT_SERVICES:
            if svc['name'] == 'Master Server' and not master_ok:
                services.append({'name': svc['name'], 'sub': svc['sub'], 'state': 'degraded', 'label': 'Offline'})
            elif svc['name'] == 'Updates & Notices' and not is_online:
                services.append({'name': svc['name'], 'sub': svc['sub'], 'state': 'degraded',
                                 'label': 'Cached' if feed is not None else 'Local'})
            else:
                services.append(dict(svc))

    latest_ver = release_ver
    if feed and isinstance(feed.get('latest'), dict) and feed['latest'].get('client'):
        cand = str(feed['latest']['client']).lstrip('v')
        # Only advertise an update when the remote version is strictly newer than installed.
        cand_key, inst_key = _semver_key(cand), _semver_key(release_ver)
        if cand_key and inst_key:
            latest_ver = cand if cand_key > inst_key else release_ver
        elif cand:
            latest_ver = cand

    data = {
        'online': is_online,
        'origin': origin,
        'player': {'name': strip_color_codes(name), 'role': _clean_line(role) if role else ''},
        'installed': {'client': release_ver},
        'latest': {'client': latest_ver},
        'alerts': alerts,
        'release': rel_data,
        'previous': prev_data,
        'services': services,
        'servers': servers,
    }
    # JSON inside <script>: escape "<" so a value can never close the script element
    blob = json.dumps(data, ensure_ascii=False).replace('<', '\\u003c')
    html = PAGE_TEMPLATE.read_text(encoding='utf-8')
    return PAGE_DATA.sub(lambda _: blob, html, count=1)


BROADCAST_NAME = 'broadcast.info'
BROADCAST_SECONDS = 3600
MAX_BROADCAST_BYTES = 2047

NOTICE_URL_ENV = 'R1MOD_NOTICE_URL'
NOTICE_URL_ALIAS_ENV = 'R1XO_NOTICE_URL'
MAX_REMOTE_NOTICE_BYTES = 8192
NOTICE_CACHE_TTL = 300.0
NOTICE_FETCH_TIMEOUT = 2.0
MAX_NOTICE_TIMEOUT = 3.0
ALLOWED_NOTICE_SCHEMES = ('http', 'https')
_CTL_LINE_RE = re.compile(r'[\r\n\x00-\x1f\x7f]+')
_CTL_BODY_RE = re.compile(r'[\x00-\x09\x0b-\x1f\x7f]+')


def _truncate_utf8(text, max_bytes):
    return text.encode('utf-8')[:max_bytes].decode('utf-8', 'ignore')


def _clean_line(text):
    return _CTL_LINE_RE.sub(' ', str(text)).strip()


def _clean_body(text):
    normalized = str(text).replace('\r\n', '\n').replace('\r', '\n')
    return _CTL_BODY_RE.sub('', normalized).strip()


_DISABLE_NOTICE_VALUES = ('0', 'off', 'false', 'no', 'none', 'disabled')


def configured_notice_url():
    """Return the opt-in remote notice URL from the environment, or None when unset/disabled."""
    raw = os.environ.get(NOTICE_URL_ENV)
    if raw is None:
        raw = os.environ.get(NOTICE_URL_ALIAS_ENV)
    if raw is None:
        return None
    url = raw.strip()
    if not url or url.lower() in _DISABLE_NOTICE_VALUES:
        return None
    return url


def server_notice_url():
    """Return the remote MOTD URL for live backend runs (defaults to DEFAULT_REMOTE_MOTD_URL unless disabled)."""
    raw = os.environ.get(NOTICE_URL_ENV)
    if raw is None:
        raw = os.environ.get(NOTICE_URL_ALIAS_ENV)
    if raw is None:
        return DEFAULT_REMOTE_MOTD_URL
    url = raw.strip()
    if not url or url.lower() in _DISABLE_NOTICE_VALUES:
        return None
    return url


def validate_notice_url(url):
    """Validate that `url` uses http:// or https:// with a host; raise ValueError otherwise."""
    if not isinstance(url, str):
        raise ValueError('notice URL must be a string')
    cleaned = url.strip()
    if not cleaned or any(ch.isspace() or ord(ch) < 32 for ch in cleaned):
        raise ValueError('invalid notice URL')
    parsed = urlsplit(cleaned)
    if parsed.scheme.lower() not in ALLOWED_NOTICE_SCHEMES:
        raise ValueError('unsupported notice URL scheme: %r' % (parsed.scheme,))
    if not parsed.netloc or not parsed.hostname:
        raise ValueError('notice URL missing host')
    return cleaned


def parse_remote_notices(raw, *, max_bytes=MAX_REMOTE_NOTICE_BYTES):
    """Parse and validate a bounded remote notice JSON payload -> {'broadcast': ..., 'motd': ...}."""
    cap = min(max(int(max_bytes), 1), MAX_REMOTE_NOTICE_BYTES)
    if isinstance(raw, (bytes, bytearray)):
        if len(raw) > cap:
            raise ValueError('remote notice payload exceeds %d bytes' % cap)
        text = bytes(raw).decode('utf-8')
    elif isinstance(raw, str):
        if len(raw.encode('utf-8')) > cap:
            raise ValueError('remote notice payload exceeds %d bytes' % cap)
        text = raw
    else:
        raise ValueError('remote notice payload must be bytes or str')

    data = json.loads(text)
    if not isinstance(data, dict):
        raise ValueError('remote notice payload must be a JSON object')

    broadcast = None
    raw_b = data.get('broadcast')
    if isinstance(raw_b, str):
        b_text = _clean_line(raw_b)
        if b_text:
            broadcast = {'text': b_text, 'priority': 1, 'seconds': BROADCAST_SECONDS}
    elif isinstance(raw_b, dict):
        b_val = raw_b.get('text') if 'text' in raw_b else raw_b.get('message')
        if b_val is not None and not isinstance(b_val, str):
            raise ValueError('broadcast text must be a string')
        priority = raw_b.get('priority', 1)
        if isinstance(priority, bool) or not isinstance(priority, int):
            raise ValueError('broadcast priority must be an integer')
        seconds = raw_b.get('seconds', BROADCAST_SECONDS)
        if isinstance(seconds, bool) or not isinstance(seconds, int) or seconds <= 0:
            raise ValueError('broadcast seconds must be a positive integer')
        b_text = _clean_line(b_val or '')
        if b_text:
            broadcast = {'text': b_text, 'priority': priority, 'seconds': min(seconds, 86400 * 7)}
    elif raw_b is not None:
        raise ValueError('broadcast field must be a string or object')

    motd_notice = None
    raw_m = data['motd'] if 'motd' in data else data.get('notice')
    if isinstance(raw_m, str):
        m_body = _truncate_utf8(_clean_body(raw_m), MAX_MESSAGE)
        if m_body:
            motd_notice = {'title': 'Notice', 'body': m_body, 'level': 'info'}
    elif isinstance(raw_m, dict):
        m_title = raw_m.get('title') if 'title' in raw_m else raw_m.get('caption')
        if 'body' in raw_m:
            m_body = raw_m.get('body')
        elif 'message' in raw_m:
            m_body = raw_m.get('message')
        else:
            m_body = raw_m.get('text')
        m_level = raw_m.get('level', 'info')
        if m_title is not None and not isinstance(m_title, str):
            raise ValueError('motd title must be a string')
        if m_body is not None and not isinstance(m_body, str):
            raise ValueError('motd body must be a string')
        if not isinstance(m_level, str):
            raise ValueError('motd level must be a string')
        title = _clean_line(m_title or '')[:120]
        body = _truncate_utf8(_clean_body(m_body or ''), MAX_MESSAGE)
        level = 'warn' if m_level.strip().lower() in ('warn', 'warning', 'alert') else 'info'
        if title or body:
            motd_notice = {'title': title, 'body': body, 'level': level}
    elif raw_m is not None:
        raise ValueError('motd field must be a string or object')

    return {'broadcast': broadcast, 'motd': motd_notice}


def parse_remote_motd(raw, *, max_bytes=MAX_REMOTE_MOTD_BYTES):
    """Parse a full /api/motd.json feed (or legacy {broadcast, motd} payload) with strict bounds."""
    cap = min(max(int(max_bytes), 1), MAX_REMOTE_MOTD_BYTES)
    if isinstance(raw, (bytes, bytearray)):
        if len(raw) > cap:
            raise ValueError('remote motd payload exceeds %d bytes' % cap)
        text = bytes(raw).decode('utf-8')
    elif isinstance(raw, str):
        if len(raw.encode('utf-8')) > cap:
            raise ValueError('remote motd payload exceeds %d bytes' % cap)
        text = raw
    else:
        raise ValueError('remote motd payload must be bytes or str')
    data = json.loads(text)
    if not isinstance(data, dict):
        raise ValueError('remote motd payload must be a JSON object')

    legacy = parse_remote_notices(raw, max_bytes=cap)
    result = {
        'broadcast': legacy['broadcast'],
        'motd': legacy['motd'],
        'online': True,
        'origin': _clean_line(data.get('origin') or DEFAULT_ORIGIN)[:120],
        'latest': {},
        'alerts': [],
        'release': None,
        'previous': [],
        'services': [],
        'servers': [],
    }
    raw_latest = data.get('latest')
    if isinstance(raw_latest, dict) and isinstance(raw_latest.get('client'), str):
        ver = _clean_line(raw_latest['client']).lstrip('v')[:32]
        if ver:
            result['latest'] = {'client': ver}

    raw_alerts = data.get('alerts')
    if isinstance(raw_alerts, list):
        for a in raw_alerts[:4]:
            if not isinstance(a, dict):
                continue
            a_text = _truncate_utf8(_clean_body(a.get('text') or ''), 400)
            if not a_text:
                continue
            lvl = 'warn' if str(a.get('level', 'info')).strip().lower() in ('warn', 'warning', 'alert') else 'info'
            result['alerts'].append({
                'level': lvl,
                'label': _clean_line(a.get('label') or 'Notice')[:32],
                'time': _clean_line(a.get('time') or '')[:32],
                'text': a_text,
            })

    raw_rel = data.get('release')
    if isinstance(raw_rel, dict) and isinstance(raw_rel.get('version'), str):
        bullets = []
        for b in (raw_rel.get('bullets') or [])[:24]:
            if isinstance(b, str) and b.strip():
                bullets.append({'head': '', 'text': _truncate_utf8(_clean_body(b), 400)})
            elif isinstance(b, dict) and (b.get('text') or b.get('head')):
                bullets.append({
                    'head': _clean_line(b.get('head') or '')[:64],
                    'text': _truncate_utf8(_clean_body(b.get('text') or ''), 400),
                })
        result['release'] = {
            'version': _clean_line(raw_rel['version']).lstrip('v')[:32],
            'title': _clean_line(raw_rel.get('title') or '')[:100],
            'date': _clean_line(raw_rel.get('date') or '')[:32],
            'lead': _truncate_utf8(_clean_body(raw_rel.get('lead') or ''), 400),
            'bullets': bullets,
        }

    raw_prev = data.get('previous')
    if isinstance(raw_prev, list):
        for item in raw_prev[:16]:
            if not isinstance(item, dict):
                continue
            ver = _clean_line(item.get('ver') or '')[:48]
            note = _truncate_utf8(_clean_body(item.get('note') or ''), 400)
            if ver and note:
                result['previous'].append({
                    'ver': ver,
                    'date': _clean_line(item.get('date') or '')[:32],
                    'note': note,
                })

    raw_svcs = data.get('services')
    if isinstance(raw_svcs, list):
        for s in raw_svcs[:8]:
            if not isinstance(s, dict):
                continue
            s_name = _clean_line(s.get('name') or '')[:48]
            if not s_name:
                continue
            state = 'ok' if str(s.get('state', 'ok')).strip().lower() == 'ok' else 'degraded'
            result['services'].append({
                'name': s_name,
                'sub': _clean_line(s.get('sub') or '')[:80],
                'state': state,
                'label': _clean_line(s.get('label') or ('Online' if state == 'ok' else 'Degraded'))[:24],
            })

    raw_srvs = data.get('servers')
    if isinstance(raw_srvs, list):
        for sv in raw_srvs[:24]:
            if not isinstance(sv, dict):
                continue
            addr = _clean_line(sv.get('addr') or '')[:80]
            if not addr:
                continue
            try:
                players = max(0, int(sv.get('players', 0) or 0))
                max_p = max(0, int(sv.get('max', 0) or 0))
            except (TypeError, ValueError):
                players, max_p = 0, 0
            row = {
                'name': _clean_line(sv.get('name') or addr)[:96],
                'addr': addr,
                'map': _clean_line(sv.get('map') or 'unknown')[:48],
                'mode': _clean_line(sv.get('mode') or 'MP')[:16],
                'players': players,
                'max': max_p,
            }
            if isinstance(sv.get('ping'), (int, float)) and not isinstance(sv.get('ping'), bool):
                row['ping'] = int(sv['ping'])
            result['servers'].append(row)

    return result


def fetch_remote_notices(url, *, timeout=NOTICE_FETCH_TIMEOUT, max_bytes=MAX_REMOTE_NOTICE_BYTES):
    """Fetch, size-check, and parse remote notices over http(s) with bounded timeout and payload cap."""
    clean_url = validate_notice_url(url)
    bounded_timeout = min(max(float(timeout), 0.1), MAX_NOTICE_TIMEOUT)
    cap = min(max(int(max_bytes), 1), MAX_REMOTE_NOTICE_BYTES)
    req = urllib.request.Request(
        clean_url,
        headers={'Accept': 'application/json', 'User-Agent': '%s-backend' % PRODUCT},
    )
    with urllib.request.urlopen(req, timeout=bounded_timeout) as resp:
        final_url = resp.geturl() if hasattr(resp, 'geturl') else None
        if isinstance(final_url, str) and final_url:
            validate_notice_url(final_url)
        headers = getattr(resp, 'headers', None)
        content_length = headers.get('Content-Length') if headers is not None else None
        if content_length is not None:
            try:
                declared = int(content_length)
            except (TypeError, ValueError):
                declared = None
            if declared is not None and declared > cap:
                raise ValueError('remote notice Content-Length exceeds %d bytes' % cap)
        raw = resp.read(cap + 1)
    if len(raw) > cap:
        raise ValueError('remote notice payload exceeds %d bytes' % cap)
    return parse_remote_notices(raw, max_bytes=cap)


def fetch_remote_motd(url, *, timeout=NOTICE_FETCH_TIMEOUT, max_bytes=MAX_REMOTE_MOTD_BYTES):
    """Fetch, size-check, and parse a full /api/motd.json feed over http(s)."""
    clean_url = validate_notice_url(url)
    bounded_timeout = min(max(float(timeout), 0.1), MAX_NOTICE_TIMEOUT)
    cap = min(max(int(max_bytes), 1), MAX_REMOTE_MOTD_BYTES)
    req = urllib.request.Request(
        clean_url,
        headers={'Accept': 'application/json', 'User-Agent': '%s-backend' % PRODUCT},
    )
    with urllib.request.urlopen(req, timeout=bounded_timeout) as resp:
        final_url = resp.geturl() if hasattr(resp, 'geturl') else None
        if isinstance(final_url, str) and final_url:
            validate_notice_url(final_url)
        headers = getattr(resp, 'headers', None)
        content_length = headers.get('Content-Length') if headers is not None else None
        if content_length is not None:
            try:
                declared = int(content_length)
            except (TypeError, ValueError):
                declared = None
            if declared is not None and declared > cap:
                raise ValueError('remote motd Content-Length exceeds %d bytes' % cap)
        raw = resp.read(cap + 1)
    if len(raw) > cap:
        raise ValueError('remote motd payload exceeds %d bytes' % cap)
    return parse_remote_motd(raw, max_bytes=cap)


class RemoteNoticeCache:
    """Thread-safe, non-blocking TTL cache for remote broadcast/MOTD notices.

    Per-request reads never block on the network: a cold or expired cache immediately returns the current
    cached value (or disk fallback / None) and kicks off at most one background daemon fetch.
    """

    def __init__(self, *, fetcher=fetch_remote_notices, ttl=NOTICE_CACHE_TTL,
                 timeout=NOTICE_FETCH_TIMEOUT, max_bytes=MAX_REMOTE_NOTICE_BYTES,
                 clock=time.monotonic, cache_path=None):
        self._fetcher = fetcher
        self._ttl = max(0.0, float(ttl))
        self._timeout = min(max(float(timeout), 0.1), MAX_NOTICE_TIMEOUT)
        self._max_bytes = min(max(int(max_bytes), 1), MAX_REMOTE_MOTD_BYTES)
        self._clock = clock
        self._cache_path = Path(cache_path) if cache_path else None
        self._lock = threading.Lock()
        self._url = None
        self._notices = None
        self._fetched_at = None
        self._refreshing = False
        self._worker = None

    def set_cache_path(self, path):
        with self._lock:
            self._cache_path = Path(path) if path else None

    def _load_disk_locked(self, url):
        if self._cache_path is None:
            return None
        try:
            raw = self._cache_path.read_text(encoding='utf-8')
            saved = json.loads(raw)
        except (OSError, ValueError):
            return None
        if not isinstance(saved, dict) or saved.get('url') != url:
            return None
        payload = saved.get('payload')
        if not isinstance(payload, dict):
            return None
        offline_copy = dict(payload)
        offline_copy['online'] = False
        return offline_copy

    def _save_disk(self, url, payload):
        with self._lock:
            path = self._cache_path
        if path is None or not isinstance(payload, dict):
            return
        try:
            path.parent.mkdir(parents=True, exist_ok=True)
            tmp = path.with_suffix(path.suffix + '.tmp')
            tmp.write_text(json.dumps({'url': url, 'payload': payload}, ensure_ascii=False), encoding='utf-8')
            os.replace(tmp, path)
        except OSError:
            pass

    def clear(self):
        with self._lock:
            self._url = None
            self._notices = None
            self._fetched_at = None
            self._refreshing = False
            self._worker = None

    def _start_refresh_locked(self, url):
        self._refreshing = True
        worker = threading.Thread(
            target=self._run_fetch,
            args=(url,),
            name='r1xo-notice-fetch',
            daemon=True,
        )
        self._worker = worker
        worker.start()

    def _run_fetch(self, url):
        result = None
        try:
            result = self._fetcher(url, timeout=self._timeout, max_bytes=self._max_bytes)
        except Exception:
            result = None
        finally:
            finished_at = self._clock()
            with self._lock:
                if self._url == url:
                    if result is not None:
                        self._notices = result
                    elif self._notices is None:
                        self._notices = self._load_disk_locked(url)
                    self._fetched_at = finished_at
                self._refreshing = False
            if result is not None:
                self._save_disk(url, result)

    def get(self, url, *, ttl=None):
        """Return cached remote notices immediately, scheduling a background refresh if cold or expired."""
        if not url:
            return None
        try:
            clean_url = validate_notice_url(url)
        except ValueError:
            return None
        effective_ttl = self._ttl if ttl is None else max(0.0, float(ttl))
        now_ts = self._clock()
        with self._lock:
            if clean_url != self._url:
                self._url = clean_url
                self._notices = None
                self._fetched_at = None
            fresh = (self._fetched_at is not None) and ((now_ts - self._fetched_at) < effective_ttl)
            cached = self._notices
            if not fresh and not self._refreshing:
                self._start_refresh_locked(clean_url)
            return cached

    def warm(self, url):
        """Kick off a background fetch without blocking if `url` is valid and cold."""
        if not url:
            return False
        try:
            clean_url = validate_notice_url(url)
        except ValueError:
            return False
        with self._lock:
            if clean_url != self._url:
                self._url = clean_url
                self._notices = None
                self._fetched_at = None
            if self._fetched_at is None and not self._refreshing:
                self._start_refresh_locked(clean_url)
                return True
        return False

    def wait(self, timeout=MAX_NOTICE_TIMEOUT):
        """Wait for any in-flight background fetch to complete."""
        with self._lock:
            worker = self._worker
        if worker is not None and worker.is_alive():
            worker.join(timeout)
        return worker is None or not worker.is_alive()


def fetch_master_servers(url, *, timeout=NOTICE_FETCH_TIMEOUT, max_bytes=MAX_REMOTE_MOTD_BYTES):
    """Fetch live server rows directly from master HTTP /api/v1/servers as a fallback when /api/motd.json is absent."""
    clean_url = validate_notice_url(url)
    bounded_timeout = min(max(float(timeout), 0.1), MAX_NOTICE_TIMEOUT)
    cap = min(max(int(max_bytes), 1), MAX_REMOTE_MOTD_BYTES)
    req = urllib.request.Request(
        clean_url,
        headers={'Accept': 'application/json', 'User-Agent': '%s-backend' % PRODUCT},
    )
    with urllib.request.urlopen(req, timeout=bounded_timeout) as resp:
        raw = resp.read(cap + 1)
    if len(raw) > cap:
        raise ValueError('master server list exceeds %d bytes' % cap)
    data = json.loads(raw.decode('utf-8'))
    entries = data.get('servers') if isinstance(data, dict) else None
    if not isinstance(entries, list):
        return {'online': True, 'servers': []}
    out = []
    for entry in entries[:24]:
        if not isinstance(entry, dict):
            continue
        addr = _clean_line(entry.get('address') or '')[:80]
        if not addr:
            continue
        raw_mode = _clean_line(entry.get('gametype') or '').lower()
        mode = _MODE_LABELS.get(raw_mode, raw_mode.upper() or 'MP')[:16]
        try:
            max_p = max(0, int(entry.get('maxclients') or 0))
        except (TypeError, ValueError):
            max_p = 0
        raw_cnt = entry.get('humans') if entry.get('humans') is not None else entry.get('clients')
        try:
            players = max(0, int(raw_cnt or 0))
        except (TypeError, ValueError):
            players = 0
        out.append({
            'name': strip_color_codes(entry.get('hostname') or addr)[:96],
            'addr': addr,
            'map': _clean_line(entry.get('mapname') or 'unknown')[:48],
            'mode': mode,
            'players': min(players, max_p) if max_p else players,
            'max': max_p,
        })
    return {'online': True, 'servers': out}


_REMOTE_CACHE = RemoteNoticeCache(fetcher=fetch_remote_motd, max_bytes=MAX_REMOTE_MOTD_BYTES)
_MASTER_CACHE = RemoteNoticeCache(fetcher=fetch_master_servers, ttl=30.0, max_bytes=MAX_REMOTE_MOTD_BYTES)
_SERVER_NOTICE_URL = None
_SERVER_MASTER_URL = None


def configure_remote_cache(*, cache_path=None, default_url=None, master_url=None):
    """Configure disk persistence and optional live default URLs for the shared remote MOTD/master caches."""
    global _SERVER_NOTICE_URL, _SERVER_MASTER_URL
    _REMOTE_CACHE.set_cache_path(cache_path)
    _SERVER_NOTICE_URL = default_url
    _SERVER_MASTER_URL = master_url


def warm_remote_notices(*, notice_url=None, remote_cache=None):
    """Pre-warm the remote notice cache (and optional master server fallback cache) in the background."""
    if notice_url is None:
        notice_url = _SERVER_NOTICE_URL if _SERVER_NOTICE_URL is not None else configured_notice_url()
    cache = _REMOTE_CACHE if remote_cache is None else remote_cache
    if remote_cache is None and _SERVER_MASTER_URL:
        _MASTER_CACHE.warm(_SERVER_MASTER_URL)
    return cache.warm(notice_url)


def _get_remote_notices(*, notice_url=None, remote_cache=None):
    url = configured_notice_url() if notice_url is None else notice_url
    if not url:
        return None
    cache = _REMOTE_CACHE if remote_cache is None else remote_cache
    return cache.get(url)


def build_broadcast(text, *, now=None, priority=1, seconds=BROADCAST_SECONDS):
    """broadcast.info (parser sub_72E2D0): `<MSG P=<priority>,T=<unix time it runs out> />text`, at most 2047 bytes;
    the client passes text, time and priority to the menu's cppSetServerMessage."""
    now = int(time.time() if now is None else now)
    prefix = ('<MSG P=%d,T=%d />' % (priority, now + seconds)).encode('utf-8')
    max_body = max(0, MAX_BROADCAST_BYTES - len(prefix) - 1)
    body = _truncate_utf8(str(text), max_body).encode('utf-8')
    return (prefix + body + b'\n')[:MAX_BROADCAST_BYTES]


# The red notice at the top centre of the 3.19 screen. It used to repeat the version, which the client's own
# bottom-left banner already shows (r1_drawVersion); now it is a bilingual beta notice.
BROADCAST_TEXT = (
    'PUBLIC TESTING BRANCH - work in progress: expect bugs, crashes and resets. Please report any problems. | '
    '公开测试版 - 开发测试中：可能出现错误、崩溃或数据重置，如有问题请及时反馈。'
)


def debug_broadcast(*, now=None, version=None, text=None, notice_url=None, remote_cache=None):
    """broadcast.info for the 3.19 client: cached remote notice if configured and available, else local fallback."""
    if text is not None:
        return build_broadcast(text, now=now)
    if notice_url is None and remote_cache is None and _SERVER_NOTICE_URL is not None:
        notice_url = _SERVER_NOTICE_URL
    remote = _get_remote_notices(notice_url=notice_url, remote_cache=remote_cache)
    b = (remote or {}).get('broadcast')
    if b and b.get('text'):
        return build_broadcast(
            b['text'],
            now=now,
            priority=b.get('priority', 1),
            seconds=b.get('seconds', BROADCAST_SECONDS),
        )
    return build_broadcast(BROADCAST_TEXT, now=now)


def debug_motd(*, player, client_version, game_server, now=None, query=query_server_info, version=None,
               content_url=None, publish=None, notice_url=None, remote_cache=None):
    """The r1xo notice: the welcome page in the panel's web view (format 2) when the content server runs, else the
    build information as plain text (format 0)."""
    now = int(time.time() if now is None else now)
    info = query(game_server) if game_server and game_server != ON_DEMAND else None
    version = version or repo_version()
    rows = debug_rows(player=player, client_version=client_version, game_server=game_server,
                      version=version, server_info=info, now=now)
    if notice_url is None and remote_cache is None and _SERVER_NOTICE_URL is not None:
        notice_url = _SERVER_NOTICE_URL
    remote = _get_remote_notices(notice_url=notice_url, remote_cache=remote_cache)
    remote_motd = (remote or {}).get('motd')
    notices = []
    base = content_url if content_url is not None else CONTENT_URL
    if base:
        if publish is None:
            from .content import publish
        path = '/%s/welcome/%s' % (PRODUCT, player.user_id)
        live_servers = None
        if not (isinstance(remote, dict) and isinstance(remote.get('servers'), list)):
            if remote_cache is None and _SERVER_MASTER_URL:
                live_servers = _MASTER_CACHE.get(_SERVER_MASTER_URL)
        publish(path, welcome_page(name=player.name, version=version, game_server=game_server, server_info=info,
                                   uptime=now - STARTED, client_version=client_version, notice=remote_motd,
                                   remote_feed=remote if isinstance(remote, dict) and remote.get('release') else None,
                                   live_servers=live_servers))
        notices.append(notice(base.rstrip('/') + path, caption='Welcome to ' + PRODUCT, notice_id=1, now=now,
                              fmt=FORMAT_WEB))
    else:
        # no page server (--content-port 0 or the port was taken): the same information as plain text
        body = plain_text(rows)
        caption = PRODUCT + ' build info'
        if remote_motd:
            banner = ('[%s]\n%s' % (remote_motd['title'], remote_motd['body'])
                      if remote_motd.get('title') and remote_motd.get('body')
                      else (remote_motd.get('body') or remote_motd.get('title')))
            body = '%s\n\n%s' % (banner, body)
            if remote_motd.get('title'):
                caption = remote_motd['title']
        notices.append(notice(body, caption=caption, notice_id=2, now=now, fmt=FORMAT_TEXT))
    return build_notices(notices, now=now)
