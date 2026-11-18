"""MOTD.info for the 3.19.26.22 client: a notice that shows debug information about this r1-mod build.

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


def debug_rows(*, player, client_version, game_server, version, server_info, now):
    """-> [(label, value, colour)] describing this build and session."""
    rows = [('build', version, GREEN if not version.endswith('+dirty') and version != 'unknown' else RED),
            ('client', '3.19.26.22 (protocol %d)' % client_version if client_version == 220 else
             'QA (protocol %d)' % client_version, BLUE),
            ('player', '%s (id %s)' % (player.name, player.user_id), BLUE),
            ('backend up', _uptime(now - STARTED), WHITE)]
    if game_server is None:
        rows.append(('game server', 'none (--game-server none)', GREY))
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


def notice(message, *, caption, notice_id, now, fmt=0, sender=MOTD_SENDER, other_sender='r1-mod'):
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


def build_motd(lines, *, caption='r1-mod debug', now=None, notice_id=1, fmt=MOTD_FORMAT, joiner='<br>'):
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

# The welcome page's news and tips. Edit freely; `x` in a tip is drawn as a key cap. Newest news first. A section
# with no entries is not shown.
NEWS = (
    {'title': 'Publisher files for the 3.19 client', 'when': '2026-11-17', 'new': True,
     'body': 'Playlists for six modes on 22 maps, a daily challenge rotation, and this welcome page.'},
    {'title': 'Fresh backend on every launch', 'when': '2026-11-17', 'new': True,
     'body': 'The launcher now restarts the local backend each time, so you always play on the current version.'},
    {'title': 'In-game console and stats panel', 'when': '2026-11-16', 'new': False,
     'body': 'The r1-mod console and the F7 stats panel work on the 3.19 client.'},
)
TIPS = (
    'Press `~` (the key left of 1) to open the r1-mod console',
    'Press `F7` for the stats panel',
    'Type `connect <ip>` to join a server directly',
)


def server_status(game_server, server_info):
    """-> {'state': online|offline|none, 'text', 'detail'} for the page's status chip."""
    if game_server is None:
        return {'state': 'none', 'text': 'not set', 'detail': ''}
    if server_info is None:
        return {'state': 'offline', 'text': 'offline', 'detail': '%s:%d' % game_server}
    detail = ' · '.join(x for x in (server_info.get('hostname', ''), server_info.get('mapname', ''),
                                    '%s/%s' % (server_info['clients'], server_info.get('sv_maxclients', '?'))
                                    if 'clients' in server_info else '') if x)
    return {'state': 'online', 'text': 'online', 'detail': detail}


VERSION_H = REPO / 'src' / 'common' / 'version.h'
GAME_BUILD = '3.19.26.22 (build 1649370)'


def release_version(path=VERSION_H):
    """R1_VERSION from src/common/version.h (the release the DLL and launcher carry), or 'unknown'."""
    try:
        match = re.search(r'#define\s+R1_VERSION\s+"([^"]+)"', Path(path).read_text(encoding='utf-8'))
    except OSError:
        return 'unknown'
    return match.group(1) if match else 'unknown'


def welcome_page(*, name, version, game_server=None, server_info=None, uptime=0, news=NEWS, tips=TIPS,
                 release=None):
    """The welcome page (motd_page.html, written for the panel's Chromium 49) filled with this session."""
    server = server_status(game_server, server_info)
    info = [['Release', 'r1-mod %s' % (release or release_version())],
            ['Source', version],
            ['Game build', GAME_BUILD],
            ['Uptime', ''],               # filled and kept ticking by the page from data.uptime
            ['Server', server['text'] + (' · ' + server['detail'] if server['detail'] else '')]]
    data = {'name': name, 'server': server, 'news': list(news), 'tips': list(tips), 'info': info,
            'uptime': int(uptime), 'build': 'r1-mod %s  ·  CoD Online %s' % (release or release_version(), GAME_BUILD)}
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


def debug_broadcast(*, now=None, version=None):
    return build_broadcast('r1-mod %s - local backend online' % (version or repo_version()), now=now)


def debug_motd(*, player, client_version, game_server, now=None, query=query_server_info, version=None,
               content_url=None, publish=None):
    """The r1-mod notice: the welcome page in the panel's web view (format 2) when the content server runs, else the
    build information as plain text (format 0)."""
    now = int(time.time() if now is None else now)
    info = query(game_server) if game_server else None
    version = version or repo_version()
    rows = debug_rows(player=player, client_version=client_version, game_server=game_server,
                      version=version, server_info=info, now=now)
    notices = []
    base = content_url if content_url is not None else CONTENT_URL
    if base:
        if publish is None:
            from .content import publish
        path = '/r1-mod/welcome/%s' % player.user_id
        publish(path, welcome_page(name=player.name, version=version, game_server=game_server, server_info=info,
                                  uptime=now - STARTED))
        notices.append(notice(base.rstrip('/') + path, caption='Welcome to r1-mod', notice_id=1, now=now,
                              fmt=FORMAT_WEB))
    else:
        # no page server (--content-port 0 or the port was taken): the same information as plain text
        notices.append(notice(plain_text(rows), caption='r1-mod build info', notice_id=2, now=now,
                              fmt=FORMAT_TEXT))
    return build_notices(notices, now=now)
