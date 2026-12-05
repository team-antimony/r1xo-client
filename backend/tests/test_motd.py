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

    def test_broadcast_names_the_release(self):
        from local_auth.motd import broadcast_text, debug_broadcast
        expected = ('r1xo 0.3.0 PUBLIC BETA 3 - work in progress: expect bugs, crashes and resets. '
                    'Please report any problems. | '
                    'r1xo 0.3.0 公开测试版 Beta 3 - 开发测试中：可能出现错误、崩溃或数据重置，如有问题请及时反馈。')
        self.assertEqual(broadcast_text(), expected)
        data = debug_broadcast(now=1800000000)
        self.assertTrue(data.startswith(b'<MSG P=1,T=1800003600 />'))
        self.assertTrue(data.endswith(expected.encode('utf-8') + b'\n'))
        self.assertLessEqual(len(data), 2047)
        remote = debug_broadcast(now=1800000000, text='remote notice')
        self.assertTrue(remote.endswith(b'remote notice\n'))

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
    def test_welcome_page_is_published_and_opened_by_a_format_2_notice(self):
        published = {}
        data = debug_motd(player=PLAYER, client_version=220, game_server=None, now=1800000000,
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
        for text_ in ('"name": "tester"', '"Release"', '"Game build", "3.19.26.22 (build 1649370)"',
                      '"Source", "main@abc1234"', '"Uptime"', '"menus": ['):
            self.assertIn(text_, page)
        self.assertIn('imagePath', web)
        # versions on the page come from the data, not from the template
        self.assertIn('"title": "r1xo 0.3.0 — beta 3"', page)
        self.assertIn('"Release", "r1xo 0.3.0 (beta 3)"', page)
        self.assertIn('"channel": "Beta 3"', page)
        self.assertIn('"game": "3.19.26.22"', page)
        self.assertNotIn('{release}', page)
        self.assertNotIn('Welcome to r1-mod', page)
        # console key and accurate DevGui controller note are present in quick-help menus
        self.assertIn('Press `~` (the key left of `1`) to open the r1xo console', page)
        self.assertIn('the `Controller` tab works anywhere', page)

    def test_packaged_build_without_git_or_version_header_stays_clean(self):
        from local_auth.motd import DEFAULT_RELEASE, release_version, welcome_page
        self.assertEqual(release_version(Path('/nonexistent/version.h')), DEFAULT_RELEASE)
        page = welcome_page(name='tester', version='unknown')
        self.assertIn('"Source", "packaged release"', page)
        self.assertNotIn('"Source", "unknown"', page)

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
