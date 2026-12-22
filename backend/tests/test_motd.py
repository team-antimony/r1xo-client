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

        from local_auth.motd import release_version
        payload = self._extract_payload(page)
        self.assertEqual(payload['player']['name'], 'tester')
        self.assertEqual(payload['installed']['client'], release_version())
        self.assertEqual(payload['latest']['client'], release_version())
        self.assertNotIn('info', payload)
        self.assertNotIn('uptime', payload)
        self.assertNotIn('main@abc1234', page)
        self.assertNotIn('id="boot"', page)
        self.assertNotIn('Quick Launch', page)
        self.assertNotIn('nav-tab', page)
        self.assertNotIn('{release}', page)
        self.assertNotIn('Welcome to r1-mod', page)

        # Right sidebar tracks the 4 core player-facing services only.
        self.assertEqual(
            [s['name'] for s in payload['services']],
            ['Authentication', 'Master Server', 'Relay Services', 'Updates & Notices'],
        )
        # Main column renders latest release + previous changelogs.
        self.assertEqual(payload['release']['version'], release_version())
        self.assertIsInstance(payload['previous'], list)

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


class RemoteNoticeTests(unittest.TestCase):
    @staticmethod
    def _serve_notice(handler_fn):
        import threading
        from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

        class NoticeHandler(BaseHTTPRequestHandler):
            def log_message(self, *args):
                pass

            def do_GET(self):
                status, headers, body = handler_fn(self.path)
                try:
                    self.send_response(status)
                    for key, value in headers.items():
                        self.send_header(key, value)
                    self.end_headers()
                    if body:
                        self.wfile.write(body)
                except OSError:
                    pass

        class QuietHTTPServer(ThreadingHTTPServer):
            def handle_error(self, request, client_address):
                pass

        server = QuietHTTPServer(('127.0.0.1', 0), NoticeHandler)
        server.daemon_threads = True
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        return server, thread, 'http://127.0.0.1:%d/notices.json' % server.server_address[1]

    def test_server_notice_url_default_and_opt_out(self):
        import os
        from unittest import mock
        from local_auth import motd

        with mock.patch.dict(os.environ, {}, clear=False):
            os.environ.pop('R1MOD_NOTICE_URL', None)
            os.environ.pop('R1XO_NOTICE_URL', None)
            self.assertEqual(motd.server_notice_url(), motd.DEFAULT_REMOTE_MOTD_URL)
            self.assertIsNone(motd.configured_notice_url())

        for off in ('0', 'off', 'false', 'none', 'disabled', ''):
            with mock.patch.dict(os.environ, {'R1XO_NOTICE_URL': off}, clear=False):
                os.environ.pop('R1MOD_NOTICE_URL', None)
                self.assertIsNone(motd.server_notice_url())
                self.assertIsNone(motd.configured_notice_url())

    def test_unset_url_uses_local_fallback_with_zero_network_calls(self):
        import os
        from unittest import mock
        from local_auth import motd

        called = []
        cache = motd.RemoteNoticeCache(fetcher=lambda *a, **kw: called.append(a))
        with mock.patch.dict(os.environ, {}, clear=False):
            os.environ.pop('R1MOD_NOTICE_URL', None)
            os.environ.pop('R1XO_NOTICE_URL', None)
            b_data = motd.debug_broadcast(now=1800000000, remote_cache=cache)
            published = {}
            m_data = motd.debug_motd(
                player=PLAYER, client_version=220, game_server=None, now=1800000000,
                query=lambda _: None, version='main@abc1234',
                content_url='http://127.0.0.1:8000',
                publish=lambda path, body: published.update({path: body}),
                remote_cache=cache,
            )
        self.assertEqual(called, [])
        self.assertEqual(b_data, motd.build_broadcast(motd.BROADCAST_TEXT, now=1800000000))
        payload = WebNoticeTests._extract_payload(published['/r1xo/welcome/1234'])
        self.assertEqual(payload['alerts'], [])
        self.assertFalse(payload['online'])
        self.assertEqual(parse_ini(m_data)['notice0']['format'], '2')

    def test_valid_remote_payload_overrides_broadcast_and_motd_banner(self):
        import json as _json
        import os
        from unittest import mock
        from local_auth import motd

        body = _json.dumps({
            'broadcast': 'Maintenance at 18:00 UTC\nExpect a brief restart.',
            'motd': {'title': 'Scheduled Maintenance', 'body': 'Use `F6` for servers.', 'level': 'warn'},
        }).encode('utf-8')
        server, thread, url = self._serve_notice(
            lambda _path: (200, {'Content-Type': 'application/json', 'Content-Length': str(len(body))}, body)
        )
        cache = motd.RemoteNoticeCache(ttl=300)
        try:
            with mock.patch.dict(os.environ, {'R1MOD_NOTICE_URL': url}):
                # Cold cache returns local fallback immediately without blocking.
                cold_b = motd.debug_broadcast(now=1800000000, remote_cache=cache)
                self.assertIn(motd.BROADCAST_TEXT.encode('utf-8'), cold_b)
                self.assertTrue(cache.wait(3.0))

                # Warm cache serves remote broadcast and MOTD banner (web + plain-text fallback).
                warm_b = motd.debug_broadcast(now=1800000000, remote_cache=cache)
                self.assertTrue(warm_b.startswith(b'<MSG P=1,T=1800003600 />'))
                self.assertTrue(warm_b.endswith(b'Maintenance at 18:00 UTC Expect a brief restart.\n'))
                self.assertLessEqual(len(warm_b), motd.MAX_BROADCAST_BYTES)

                published = {}
                motd.debug_motd(
                    player=PLAYER, client_version=220, game_server=None, now=1800000000,
                    query=lambda _: None, version='main@abc1234',
                    content_url='http://127.0.0.1:8000',
                    publish=lambda path, html: published.update({path: html}),
                    remote_cache=cache,
                )
                page = published['/r1xo/welcome/1234']
                payload = WebNoticeTests._extract_payload(page)
                self.assertEqual(payload['alerts'], [{
                    'level': 'warn',
                    'label': 'Scheduled Maintenance',
                    'time': '',
                    'text': 'Use `F6` for servers.',
                }])
                self.assertIn('id="alerts-list"', page)

                # Plain-text MOTD fallback (no content server) includes the remote banner too.
                text_ini = parse_ini(motd.debug_motd(
                    player=PLAYER, client_version=220, game_server=None, now=1800000000,
                    query=lambda _: None, version='main@abc1234',
                    content_url='', remote_cache=cache,
                ))
                self.assertEqual(base64.b64decode(text_ini['notice0']['caption']).decode(), 'Scheduled Maintenance')
                text_msg = base64.b64decode(text_ini['notice0']['message']).decode()
                self.assertTrue(text_msg.startswith('[Scheduled Maintenance]\nUse `F6` for servers.'))
                self.assertIn('build: main@abc1234', text_msg)
        finally:
            server.shutdown()
            server.server_close()
            thread.join(3)

    def test_remote_broadcast_strictly_bounded_to_2047_bytes(self):
        from local_auth import motd

        cache = motd.RemoteNoticeCache(
            fetcher=lambda _url, **_kw: {
                'broadcast': {'text': '界' * 1500, 'priority': 2, 'seconds': 120},
                'motd': None,
            }
        )
        cache.get('https://example.invalid/notice.json')
        self.assertTrue(cache.wait(2.0))
        data = motd.debug_broadcast(now=1800000000, notice_url='https://example.invalid/notice.json',
                                    remote_cache=cache)
        self.assertLessEqual(len(data), 2047)
        self.assertTrue(data.startswith(b'<MSG P=2,T=1800000120 />'))
        self.assertTrue(data.endswith(b'\n'))
        data.decode('utf-8')  # must remain valid UTF-8

    def test_cache_hit_within_ttl_and_refresh_on_expiry(self):
        from local_auth import motd

        now_clock = [1000.0]
        fetches = []

        def fake_fetch(url, **_kw):
            fetches.append((url, now_clock[0]))
            return {'broadcast': {'text': 'Notice #%d' % len(fetches), 'priority': 1, 'seconds': 3600},
                    'motd': None}

        cache = motd.RemoteNoticeCache(fetcher=fake_fetch, ttl=60.0, clock=lambda: now_clock[0])
        url = 'https://notices.example/r1xo.json'

        # Cold -> local fallback + background fetch #1
        first = motd.debug_broadcast(now=1800000000, notice_url=url, remote_cache=cache)
        self.assertIn(motd.BROADCAST_TEXT.encode('utf-8'), first)
        self.assertTrue(cache.wait(2.0))
        self.assertEqual(len(fetches), 1)

        # Within TTL -> cache hit, no re-fetch
        now_clock[0] = 1059.0
        second = motd.debug_broadcast(now=1800000000, notice_url=url, remote_cache=cache)
        self.assertTrue(second.endswith(b'Notice #1\n'))
        self.assertEqual(len(fetches), 1)

        # Past TTL -> returns immediately and triggers background refresh #2
        now_clock[0] = 1061.0
        third = motd.debug_broadcast(now=1800000000, notice_url=url, remote_cache=cache)
        self.assertTrue(third.endswith(b'Notice #1\n'))
        self.assertTrue(cache.wait(2.0))
        self.assertEqual(len(fetches), 2)

        fourth = motd.debug_broadcast(now=1800000000, notice_url=url, remote_cache=cache)
        self.assertTrue(fourth.endswith(b'Notice #2\n'))

    def test_network_error_and_timeout_do_not_block_and_fall_back(self):
        import threading
        import time
        from local_auth import motd

        release = threading.Event()

        def slow_handler(_path):
            release.wait(1.5)
            return (500, {'Content-Type': 'text/plain'}, b'error')

        server, thread, url = self._serve_notice(slow_handler)
        cache = motd.RemoteNoticeCache(timeout=0.2, ttl=60.0)
        try:
            t0 = time.monotonic()
            b_data = motd.debug_broadcast(now=1800000000, notice_url=url, remote_cache=cache)
            elapsed = time.monotonic() - t0
            self.assertLess(elapsed, 0.5)
            self.assertEqual(b_data, motd.build_broadcast(motd.BROADCAST_TEXT, now=1800000000))
            self.assertTrue(cache.wait(3.0))
            # After failed fetch, still falls back cleanly without raising.
            self.assertEqual(
                motd.debug_broadcast(now=1800000000, notice_url=url, remote_cache=cache),
                motd.build_broadcast(motd.BROADCAST_TEXT, now=1800000000),
            )
        finally:
            release.set()
            server.shutdown()
            server.server_close()
            thread.join(3)

        # Connection refused / URLError also fails soft.
        err_cache = motd.RemoteNoticeCache(timeout=0.3)
        err_cache.get('http://127.0.0.1:1/unreachable.json')
        self.assertTrue(err_cache.wait(2.0))
        self.assertEqual(
            motd.debug_broadcast(now=1800000000, notice_url='http://127.0.0.1:1/unreachable.json',
                                 remote_cache=err_cache),
            motd.build_broadcast(motd.BROADCAST_TEXT, now=1800000000),
        )

    def test_rejects_bad_scheme_oversize_and_malformed_json(self):
        from local_auth import motd

        # Bad schemes rejected before any fetch is attempted.
        called = []
        scheme_cache = motd.RemoteNoticeCache(fetcher=lambda *a, **kw: called.append(a))
        for bad_url in ('file:///etc/passwd', 'ftp://example.com/n.json', 'javascript:alert(1)', 'http:///nohost'):
            with self.subTest(bad_url=bad_url):
                self.assertIsNone(scheme_cache.get(bad_url))
                self.assertEqual(
                    motd.debug_broadcast(now=1800000000, notice_url=bad_url, remote_cache=scheme_cache),
                    motd.build_broadcast(motd.BROADCAST_TEXT, now=1800000000),
                )
        self.assertEqual(called, [])

    def test_full_remote_motd_payload_and_disk_cache_fallback(self):
        import json as _json
        from local_auth import motd

        full_body = _json.dumps({
            'schema': 1,
            'origin': 'motd.imaginary.network',
            'latest': {'client': '0.8.1'},
            'broadcast': 'Server update tonight.',
            'motd': {'title': 'Maintenance', 'body': 'Restarting soon.', 'level': 'warn'},
            'alerts': [{'level': 'warn', 'label': 'Maintenance', 'time': '2m ago', 'text': 'Restarting soon.'}],
            'release': {
                'version': '0.8.1',
                'title': 'Live Updates',
                'date': '2026-12-21',
                'lead': 'Notes update automatically.',
                'bullets': [{'head': 'Fixes', 'text': 'Improved lobby stability.'}],
            },
            'previous': [{'ver': 'r1xo 0.8.0', 'date': '2026-12-17', 'note': 'Killstreaks and weapons.'}],
            'services': [{'name': 'Master Server', 'sub': 'Browser', 'state': 'ok', 'label': 'Online'}],
            'servers': [{'name': 'EU #1', 'addr': 'eu1.example:28960', 'map': 'mp_crash', 'mode': 'TDM', 'players': 12, 'max': 18}],
        }).encode('utf-8')
        server, thread, url = self._serve_notice(
            lambda _path: (200, {'Content-Type': 'application/json', 'Content-Length': str(len(full_body))}, full_body)
        )
        with tempfile.TemporaryDirectory() as tmp:
            cache_file = Path(tmp) / 'motd_cache.json'
            cache = motd.RemoteNoticeCache(fetcher=motd.fetch_remote_motd, max_bytes=motd.MAX_REMOTE_MOTD_BYTES,
                                           ttl=300, cache_path=cache_file)
            try:
                self.assertIsNone(cache.get(url))
                self.assertTrue(cache.wait(3.0))
                warm = cache.get(url)
                self.assertTrue(warm['online'])
                self.assertEqual(warm['release']['version'], '0.8.1')
                self.assertEqual(len(warm['servers']), 1)
                self.assertTrue(cache_file.is_file())
            finally:
                server.shutdown()
                server.server_close()
                thread.join(3)

            # New cold instance with dead URL restores saved disk copy marked offline.
            offline_cache = motd.RemoteNoticeCache(
                fetcher=lambda *a, **kw: (_ for _ in ()).throw(OSError('offline')),
                max_bytes=motd.MAX_REMOTE_MOTD_BYTES,
                ttl=300,
                cache_path=cache_file,
            )
            offline_cache.get(url)
            self.assertTrue(offline_cache.wait(2.0))
            restored = offline_cache.get(url)
            self.assertFalse(restored['online'])
            self.assertEqual(restored['release']['version'], '0.8.1')
            html = motd.welcome_page(name='tester', version='v', release='0.8.0', remote_feed=restored)
            rendered = WebNoticeTests._extract_payload(html)
            self.assertFalse(rendered['online'])
            self.assertEqual(rendered['latest']['client'], '0.8.1')
            self.assertEqual(rendered['servers'][0]['addr'], 'eu1.example:28960')

    def test_release_version_prefers_newer_changelog_over_stale_installed_json(self):
        import json as _json
        from local_auth import motd

        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            inst = root / 'installed.json'
            cl = root / 'CHANGELOG.md'
            inst.write_text(_json.dumps({'client': {'version': '0.7.4'}}), encoding='utf-8')
            cl.write_text('## 0.9.0 - 2026-12-21\n\n- Release 0.9.0.\n', encoding='utf-8')
            # Simulate staged runtime (no src/common/version.h): newer CHANGELOG.md beats stale installed.json.
            from unittest import mock
            with mock.patch.object(motd, 'VERSION_H', root / 'missing_version.h'):
                self.assertEqual(
                    motd.release_version(motd.VERSION_H, installed_json=inst, changelog=cl),
                    '0.9.0',
                )
            # Remote feed advertising an older version than installed never triggers an Update badge.
            html = motd.welcome_page(
                name='pwny', version='v', release='0.9.0',
                remote_feed={'online': True, 'latest': {'client': '0.8.0'}},
            )
            payload = WebNoticeTests._extract_payload(html)
            self.assertEqual(payload['installed']['client'], '0.9.0')
            self.assertEqual(payload['latest']['client'], '0.9.0')

    def test_changelog_version_does_not_inherit_stale_installed_version_and_strips_backticks(self):
        from local_auth import motd

        with tempfile.TemporaryDirectory() as tmp:
            cl = Path(tmp) / 'CHANGELOG.md'
            cl.write_text(
                '## 0.8.0 - 2026-12-17\n\n'
                '- Fixed (`mp_killhouse_sh`): Resolved `cx_endgame` crash.\n\n'
                '## 0.7.4 - 2026-12-13\n\n'
                '- Restored `r1_english_319.txt` localization across releases. '
                'Plus a very long second sentence with extra packaging notes that should not flood the sidebar.\n',
                encoding='utf-8',
            )
            cards = motd.changelog_news(cl, limit=5)
            self.assertEqual(cards[0]['version'], '0.8.0')
            self.assertNotIn('`', cards[0]['bullets'][0])
            html = motd.welcome_page(name='pwny', version='v', release='0.7.4', news=cards)
            payload = WebNoticeTests._extract_payload(html)
            self.assertEqual(payload['installed']['client'], '0.7.4')
            self.assertEqual(payload['release']['version'], '0.8.0')
            self.assertNotIn('`', payload['previous'][0]['note'])
            self.assertLessEqual(len(payload['previous'][0]['note']), 190)
            svc_map = {s['name']: s['label'] for s in payload['services']}
            self.assertEqual(svc_map['Updates & Notices'], 'Local')

    def test_fetch_master_servers_populates_table_when_motd_feed_unavailable(self):
        import json as _json
        from local_auth import motd

        body = _json.dumps({
            'servers': [{
                'hostname': '^5EU #1 — Killhouse',
                'address': 'eu1.example:28960',
                'mapname': 'mp_killhouse_sh',
                'gametype': 'war',
                'humans': 9,
                'maxclients': 18,
            }],
        }).encode('utf-8')
        server, thread, url = self._serve_notice(
            lambda _path: (200, {'Content-Type': 'application/json', 'Content-Length': str(len(body))}, body)
        )
        try:
            res = motd.fetch_master_servers(url, timeout=1.0)
            self.assertTrue(res['online'])
            self.assertEqual(res['servers'][0]['name'], 'EU #1 — Killhouse')
            self.assertEqual(res['servers'][0]['mode'], 'TDM')
            self.assertEqual(res['servers'][0]['players'], 9)
            html = motd.welcome_page(name='pwny', version='v', live_servers=res)
            payload = WebNoticeTests._extract_payload(html)
            self.assertEqual(len(payload['servers']), 1)
            self.assertEqual(payload['servers'][0]['addr'], 'eu1.example:28960')
        finally:
            server.shutdown()
            server.server_close()
            thread.join(3)

        # Oversize (both via Content-Length and via body > 8192 bytes) and malformed JSON rejected over HTTP.
        oversize = b'{"broadcast": "' + (b'a' * 9000) + b'"}'
        routes = {
            '/oversize-cl': (200, {'Content-Type': 'application/json', 'Content-Length': str(len(oversize))}, oversize),
            '/oversize-stream': (200, {'Content-Type': 'application/json'}, oversize),
            '/malformed': (200, {'Content-Type': 'application/json'}, b'{not-json'),
            '/non-object': (200, {'Content-Type': 'application/json'}, b'["list"]'),
            '/bad-types': (200, {'Content-Type': 'application/json'}, b'{"broadcast": 123}'),
        }
        server, thread, base_url = self._serve_notice(lambda path: routes[path])
        origin = base_url.rsplit('/', 1)[0]
        try:
            for path in routes:
                with self.subTest(path=path):
                    url = origin + path
                    with self.assertRaises(ValueError):
                        motd.fetch_remote_notices(url, timeout=1.0)
                    cache = motd.RemoteNoticeCache(timeout=1.0)
                    motd.debug_broadcast(now=1800000000, notice_url=url, remote_cache=cache)
                    self.assertTrue(cache.wait(2.0))
                    self.assertEqual(
                        motd.debug_broadcast(now=1800000000, notice_url=url, remote_cache=cache),
                        motd.build_broadcast(motd.BROADCAST_TEXT, now=1800000000),
                    )
        finally:
            server.shutdown()
            server.server_close()
            thread.join(3)
