import base64
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace

from local_auth.frames import w_u32
from local_auth.motd import MOTD_NAME, build_motd, debug_motd
from local_auth.storage import publisher_file_reply

PLAYER = SimpleNamespace(name='tester', user_id=1234)


def parse_ini(data):
    sections, current = {}, None
    for line in data.decode('ascii').split('\n'):
        if line.startswith('['):
            current = sections.setdefault(line.strip('[]'), {})
        elif '=' in line:
            key, _, value = line.partition('=')
            current[key] = value
    return sections


class MotdTests(unittest.TestCase):
    def test_layout_matches_what_the_client_reads(self):
        data = build_motd(['<font color="#FF0000">red</font>', 'second'], now=1800000000)
        self.assertNotIn(b'\r', data)
        ini = parse_ini(data)
        self.assertEqual(ini['config'], {'type': 'config', 'lastupdatetime': '1800000000'})
        notice = ini['notice0']
        self.assertEqual((notice['type'], notice['format'], notice['timestamp']), ('message', '1', '1800000000'))
        self.assertEqual(base64.b64decode(notice['message']).decode(), '<font color="#FF0000">red</font><br>second')
        self.assertEqual(base64.b64decode(notice['othersender']).decode(), 'r1xo')
        # the client reads each of these with strlen() and no NULL check (missing imagePath crashed it)
        for key in ('id', 'category', 'timestamp', 'format', 'sender', 'othersender', 'caption', 'message',
                    'imagePath'):
            self.assertIn(key, notice)

    def test_message_stays_within_the_client_buffer(self):
        data = build_motd(['x' * 600] * 10, now=1)
        self.assertLessEqual(len(base64.b64decode(parse_ini(data)['notice0']['message'])), 2048)

    def test_debug_lines_show_build_client_and_server(self):
        info = {'hostname': 'r1 & <test>', 'mapname': 'mp_crash', 'clients': '3', 'sv_maxclients': '18'}
        data = debug_motd(player=PLAYER, client_version=220, game_server=('127.0.0.1', 28960), now=1800000000,
                          query=lambda address: info, version='main@abc1234')
        ini = parse_ini(data)
        message = base64.b64decode(ini['notice0']['message']).decode()
        self.assertEqual(base64.b64decode(ini['notice0']['caption']).decode(), 'r1xo build info')
        for text in ('build: main@abc1234', '3.19.26.22', 'tester (id 1234)', '127.0.0.1:28960', 'mp_crash',
                     '3 / 18', 'hostname: r1 & <test>'):
            self.assertIn(text, message)
        # plain text with real line breaks (format 1 showed HTML tags as text in the game)
        self.assertEqual(ini['notice0']['format'], '0')
        self.assertIn('\n', message)
        self.assertNotIn('<font', message)
        self.assertEqual(len([s for s in ini if s.startswith('notice')]), 1)  # no content server: text only

    def test_server_not_answering_is_shown(self):
        data = debug_motd(player=PLAYER, client_version=220, game_server=('127.0.0.1', 28960), now=1,
                          query=lambda address: None, version='main@abc1234+dirty')
        message = base64.b64decode(parse_ini(data)['notice0']['message']).decode()
        self.assertIn('not answering', message)

    def test_generated_only_when_no_real_file_is_placed(self):
        args = bytes.fromhex('100010') + MOTD_NAME.encode() + b'\x00\x00'
        with tempfile.TemporaryDirectory() as tmp:
            results, note = publisher_file_reply(args, tmp, generate={MOTD_NAME: lambda: b'made'})
            self.assertEqual((results, note['source']), ((bytes([19]) + w_u32(4) + b'made',), 'generated'))
            (Path(tmp) / MOTD_NAME).write_bytes(b'real')
            results, note = publisher_file_reply(args, tmp, generate={MOTD_NAME: lambda: b'made'})
            self.assertEqual((results, note['source']), ((bytes([19]) + w_u32(4) + b'real',), 'file'))


class WebNoticeTests(unittest.TestCase):
    @staticmethod
    def _extract_payload(page):
        import json as _json
        import re as _re
        m = _re.search(r'var R1 = (\{.*?\});', page, _re.S)
        assert m, 'R1 JSON payload not found in welcome page'
        return _json.loads(m.group(1))

    def test_welcome_page_is_published_and_opened_by_a_format_2_notice(self):
        published = {}
        colored_player = SimpleNamespace(name='^5tester', user_id=1234)
        data = debug_motd(player=colored_player, client_version=220, game_server=None, now=1800000000,
                          version='main@abc1234', content_url='http://127.0.0.1:8000',
                          publish=lambda path, body: published.update({path: body}))
        ini = parse_ini(data)
        # the welcome notice is the only r1xo notice
        self.assertEqual([s for s in ini if s.startswith('notice')], ['notice0'])
        web = ini['notice0']
        self.assertEqual(web['format'], '2')
        self.assertEqual(base64.b64decode(web['othersender']).decode(), 'r1xo')
        self.assertEqual(base64.b64decode(web['caption']).decode(), 'Welcome to r1xo')
        self.assertEqual(base64.b64decode(web['message']).decode(), 'http://127.0.0.1:8000/r1xo/welcome/1234')
        page = published['/r1xo/welcome/1234']
        self.assertNotIn('/*R1_DATA*/', page)
        self.assertIn('imagePath', web)

        payload = self._extract_payload(page)
        self.assertEqual(payload['name'], 'tester')
        self.assertEqual(payload['channel'], 'Pre-release')
        self.assertEqual(payload['game'], '3.19.26.22')
        # Debug telemetry rows and fake boot splash are removed from the player-facing welcome page.
        self.assertNotIn('info', payload)
        self.assertNotIn('uptime', payload)
        self.assertNotIn('main@abc1234', page)
        self.assertNotIn('id="boot"', page)

        from local_auth.motd import release_version
        rel = release_version()
        self.assertEqual(payload['release'], rel)
        self.assertIn(f'r1xo {rel}', payload['text']['intro'])
        self.assertNotIn('{release}', page)
        self.assertNotIn('Welcome to r1-mod', page)

        # Play modes accurately describe Community Servers, Custom Games, and Console/Direct Connect.
        mode_keys = [m['key'] for m in payload['play_modes']]
        self.assertEqual(mode_keys, ['F6', 'Room', '~'])
        self.assertEqual(payload['play_modes'][1]['state'], 'none')

        # Three concise help tabs with structured key/description rows.
        tab_ids = [m['id'] for m in payload['menus']]
        self.assertEqual(tab_ids, ['controls', 'matches', 'setup'])
        for m in payload['menus']:
            self.assertTrue(m['rows'])
            self.assertTrue(all('key' in r and 'text' in r for r in m['rows']))
        self.assertIn('Controller', page)
        self.assertIn('r1xo-english.txt', page)

    def test_server_status_reflects_custom_game_readiness(self):
        from local_auth.motd import ON_DEMAND, server_status
        self.assertEqual(server_status(None, None)['state'], 'none')
        self.assertIn('not configured', server_status(None, None)['text'].lower())
        ready = server_status(ON_DEMAND, None)
        self.assertEqual(ready['state'], 'ready')
        self.assertIn('Local hosting ready', ready['text'])
        offline = server_status(('127.0.0.1', 28960), None)
        self.assertEqual(offline['state'], 'offline')
        online = server_status(('127.0.0.1', 28960), {'hostname': 'test', 'mapname': 'mp_crash', 'clients': '2', 'sv_maxclients': '18'})
        self.assertEqual(online['state'], 'online')
        self.assertIn('mp_crash', online['detail'])

    def test_packaged_build_without_git_or_version_header_stays_clean(self):
        from local_auth.motd import DEFAULT_RELEASE, changelog_news, release_version, strip_color_codes
        self.assertEqual(release_version(Path('/nonexistent/version.h')), DEFAULT_RELEASE)
        self.assertEqual(strip_color_codes('^5root^7'), 'root')
        self.assertEqual(strip_color_codes('^1'), 'player')
        with tempfile.TemporaryDirectory() as tmp:
            cl = Path(tmp) / 'CHANGELOG.md'
            long_line = 'Bundled the full 3.19 English localization (22,900 entries covering every retail string with zero placeholder skips) back into every client release.'
            cl.write_text(
                '## 0.9.1 - 2026-12-10\n\n'
                '- **MOTD**: ' + long_line + ' (`backend/local_auth/motd.py`).\n'
                '- Added clean help tabs.\n\n'
                '## 0.9.0 - 2026-12-09\n\n'
                '- Previous release note.\n',
                encoding='utf-8',
            )
            cards = changelog_news(cl)
            self.assertEqual(len(cards), 2)
            self.assertEqual(cards[0]['title'], 'r1xo 0.9.1')
            self.assertEqual(cards[0]['when'], '2026-12-10')
            self.assertEqual(cards[0]['bullets'][0], 'MOTD: ' + long_line)
            self.assertNotIn('...', cards[0]['bullets'][0])
            self.assertIn('Added clean help tabs.', cards[0]['bullets'])

    def test_template_enforces_wrapping_and_chromium49_safety(self):
        from local_auth.motd import PAGE_TEMPLATE
        html = PAGE_TEMPLATE.read_text(encoding='utf-8')
        self.assertIn('overflow-wrap: break-word', html)
        self.assertIn('word-break: break-word', html)
        self.assertIn('overflow-x: hidden', html)
        self.assertNotIn('display: grid', html)
        self.assertNotIn('id="boot"', html)

    def test_release_version_comes_from_version_h(self):
        import re as _re
        from local_auth.motd import release_version
        self.assertTrue(_re.match(r'^\d+\.\d+\.\d+$', release_version()), release_version())

    def test_page_data_cannot_close_the_script(self):
        from local_auth.motd import welcome_page
        page = welcome_page(name='</script><b>x', version='v')
        self.assertNotIn('</script><b>', page)

    def test_content_server_serves_published_pages(self):
        import urllib.request
        from local_auth.content import make_content_server, publish
        server = make_content_server(0)
        try:
            port = server.server_address[1]
            publish('/r1xo/test', '<p>hi</p>')
            with urllib.request.urlopen('http://127.0.0.1:%d/r1xo/test?x=1' % port, timeout=3) as reply:
                self.assertEqual(reply.read(), b'<p>hi</p>')
                self.assertIn('text/html', reply.headers['Content-Type'])
            with self.assertRaises(urllib.error.HTTPError):
                urllib.request.urlopen('http://127.0.0.1:%d/nothing' % port, timeout=3)
        finally:
            server.shutdown()
            server.server_close()


class ProbeTests(unittest.TestCase):
    def test_probe_page_is_served_and_reports_are_logged(self):
        import urllib.request
        from local_auth.content import make_content_server
        events = []
        server = make_content_server(0, event=lambda kind, **f: events.append((kind, f)))
        try:
            port = server.server_address[1]
            with urllib.request.urlopen('http://127.0.0.1:%d/r1-mod/probe' % port, timeout=3) as reply:
                self.assertIn(b'web engine probe', reply.read())
            url = 'http://127.0.0.1:%d/r1-mod/probe/report?part=1&of=1&data=userAgent%%3DX%%0AJSON%%3Dtrue' % port
            with urllib.request.urlopen(url, timeout=3) as reply:
                self.assertEqual(reply.headers['Content-Type'], 'image/gif')
        finally:
            server.shutdown()
            server.server_close()
        reports = [f for kind, f in events if kind == 'web_probe_report']
        self.assertEqual(reports[0]['results'], {'userAgent': 'X', 'JSON': 'true'})
