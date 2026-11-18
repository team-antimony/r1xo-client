"""Loopback HTTP server for pages the 3.19 client opens in its own browser.

A MOTD notice with format=2 makes the client's notice panel a web view that loads the notice's message as a URL
(seen in the game 2026-11-17: the address bar showed the message URL-encoded). This server answers those URLs, so a
notice can be a styled page, e.g. the coloured r1-mod debug page (motd.py).

    GET /r1-mod/debug/<user id>   the debug page last built for that player's MOTD request
    GET /r1-mod/probe             a page that tests what the web view supports (PROBE_PAGE)
    GET /r1-mod/probe/report?...  where the probe page reports its results (logged as web_probe_report)

Serves only on 127.0.0.1, and only pages published through publish() (no file system access).
"""
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qsl

PAGES = {}            # path -> (content type, bytes)
_LOCK = threading.Lock()
PROBE_PATH = '/r1-mod/probe'
REPORT_PATH = '/r1-mod/probe/report'
# 1x1 transparent GIF, the reply to a probe report sent through an Image
PIXEL = bytes.fromhex('47494638396101000100800000000000ffffff21f90401000000002c00000000010001000002024401003b')


def publish(path, body, content_type='text/html; charset=utf-8'):
    with _LOCK:
        PAGES[path] = (content_type, body if isinstance(body, bytes) else body.encode('utf-8'))


def page(path):
    with _LOCK:
        return PAGES.get(path)


# ES3-only script (old IE engines included): every test in try/catch, results shown on the page and sent back to
# REPORT_PATH through an Image request in chunks, so they reach the backend log even without XHR.
PROBE_PAGE = r'''<!DOCTYPE html>
<html><head><meta charset="utf-8"><title>r1-mod web engine probe</title>
<style>
body{margin:0;padding:12px 16px;background:#0d1a24;color:#fff;font:14px Consolas,"Courier New",monospace}
h1{margin:0 0 8px;font-size:18px;color:#FFC64A}
table{border-collapse:collapse}td{padding:2px 12px 2px 0;vertical-align:top}
.k{color:#A0A0A0}.y{color:#7CFC7C}.n{color:#FF6B6B}
#nojs{color:#FF6B6B}
</style></head><body>
<h1>r1-mod web engine probe</h1>
<div id="nojs">JavaScript did not run.</div>
<table id="t"></table>
<script>
(function () {
  var results = [];
  function add(name, value) { results.push([name, String(value)]); }
  function test(name, fn) {
    var v;
    try { v = fn(); } catch (e) { v = 'error: ' + (e && e.message ? e.message : e); }
    add(name, v);
  }
  document.getElementById('nojs').style.display = 'none';
  test('userAgent', function () { return navigator.userAgent; });
  test('appVersion', function () { return navigator.appVersion; });
  test('platform', function () { return navigator.platform; });
  test('language', function () { return navigator.language || navigator.userLanguage; });
  test('documentMode (IE)', function () { return document.documentMode; });
  test('compatMode', function () { return document.compatMode; });
  test('ActiveXObject', function () { return typeof window.ActiveXObject !== 'undefined' || 'ActiveXObject' in window; });
  test('screen', function () { return screen.width + 'x' + screen.height + ' depth ' + screen.colorDepth; });
  test('viewport', function () {
    return (window.innerWidth || document.documentElement.clientWidth) + 'x' +
           (window.innerHeight || document.documentElement.clientHeight);
  });
  test('devicePixelRatio', function () { return window.devicePixelRatio; });
  test('location', function () { return location.href; });
  test('JSON', function () { return typeof JSON !== 'undefined' && typeof JSON.parse === 'function'; });
  test('ES5 Array.prototype.map', function () { return typeof [].map === 'function'; });
  test('ES5 Object.defineProperty', function () { return typeof Object.defineProperty === 'function'; });
  test('ES6 Promise', function () { return typeof Promise !== 'undefined'; });
  test('ES6 arrow functions', function () { return (new Function('return (() => 1)()'))() === 1; });
  test('ES6 let/const', function () { return (new Function('let a = 1; const b = 2; return a + b'))() === 3; });
  test('ES2017 async', function () { new Function('return async function () {}'); return true; });
  test('WebAssembly', function () { return typeof WebAssembly !== 'undefined'; });
  test('XMLHttpRequest', function () { return typeof XMLHttpRequest !== 'undefined'; });
  test('fetch', function () { return typeof fetch === 'function'; });
  test('WebSocket', function () { return typeof WebSocket !== 'undefined'; });
  test('localStorage', function () { localStorage.setItem('r1probe', '1'); return localStorage.getItem('r1probe') === '1'; });
  test('sessionStorage', function () { return typeof sessionStorage !== 'undefined'; });
  test('indexedDB', function () { return typeof indexedDB !== 'undefined'; });
  test('cookies', function () { document.cookie = 'r1probe=1'; return document.cookie.indexOf('r1probe=1') >= 0; });
  test('canvas 2d', function () { var c = document.createElement('canvas'); return !!(c.getContext && c.getContext('2d')); });
  test('WebGL', function () {
    var c = document.createElement('canvas');
    var g = c.getContext && (c.getContext('webgl') || c.getContext('experimental-webgl'));
    if (!g) return false;
    var d = g.getExtension('WEBGL_debug_renderer_info');
    return d ? g.getParameter(d.UNMASKED_RENDERER_WEBGL) : g.getParameter(g.RENDERER);
  });
  test('SVG', function () { return !!(document.createElementNS && document.createElementNS('http://www.w3.org/2000/svg', 'svg').createSVGRect); });
  test('CSS flex', function () { var d = document.createElement('div'); d.style.display = 'flex'; return d.style.display === 'flex'; });
  test('CSS grid', function () { var d = document.createElement('div'); d.style.display = 'grid'; return d.style.display === 'grid'; });
  test('CSS transform', function () { var s = document.createElement('div').style; return 'transform' in s || 'msTransform' in s || 'webkitTransform' in s; });
  test('CSS animation', function () { var s = document.createElement('div').style; return 'animation' in s || 'webkitAnimation' in s; });
  test('video (h264/webm)', function () {
    var v = document.createElement('video');
    return v.canPlayType ? ('mp4:' + v.canPlayType('video/mp4; codecs="avc1.42E01E"') + ' webm:' + v.canPlayType('video/webm')) : false;
  });
  test('audio (mp3/ogg)', function () {
    var a = document.createElement('audio');
    return a.canPlayType ? ('mp3:' + a.canPlayType('audio/mpeg') + ' ogg:' + a.canPlayType('audio/ogg')) : false;
  });
  test('Notification', function () { return typeof Notification !== 'undefined'; });
  test('window.external', function () {
    var e = window.external;
    if (e === undefined || e === null) return 'none';
    var names = [];
    try { for (var k in e) names.push(k); } catch (x) {}
    return typeof e + (names.length ? ' [' + names.join(',') + ']' : '');
  });
  test('window.chrome', function () { return typeof window.chrome; });
  test('window.cefQuery (CEF)', function () { return typeof window.cefQuery; });
  test('non-standard globals', function () {
    var std = ' window self document location navigator screen history frames parent top opener ';
    var odd = [];
    for (var k in window) {
      if (/^(on|webkit|moz|ms)/.test(k)) continue;
      try { if (typeof window[k] === 'object' && window[k] && std.indexOf(' ' + k + ' ') < 0 &&
                /^[a-z]/.test(k) && odd.length < 40) odd.push(k); } catch (x) {}
    }
    return odd.join(',');
  });

  var t = document.getElementById('t');
  for (var i = 0; i < results.length; i++) {
    var row = t.insertRow(-1);
    var a = row.insertCell(-1), b = row.insertCell(-1);
    a.className = 'k';
    a.appendChild(document.createTextNode(results[i][0]));
    var v = results[i][1];
    b.className = v === 'true' ? 'y' : (v === 'false' || v === 'undefined' || v.indexOf('error') === 0) ? 'n' : '';
    b.appendChild(document.createTextNode(v));
  }

  var keep = [];
  function send(part, total, data) {
    var img = new Image();
    keep.push(img);
    img.src = '/r1-mod/probe/report?part=' + part + '&of=' + total + '&data=' + encodeURIComponent(data);
  }
  var lines = [];
  for (var j = 0; j < results.length; j++) lines.push(results[j][0] + '=' + results[j][1]);
  var chunks = [], cur = '';
  for (var m = 0; m < lines.length; m++) {
    if (cur.length + lines[m].length > 1200) { chunks.push(cur); cur = ''; }
    cur += (cur ? '\n' : '') + lines[m];
  }
  if (cur) chunks.push(cur);
  for (var c = 0; c < chunks.length; c++) send(c + 1, chunks.length, chunks[c]);
})();
</script>
</body></html>
'''


class ContentHandler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_GET(self):
        path, _, query = self.path.partition('?')
        log = getattr(self.server, 'event', None)
        if path == REPORT_PATH:
            fields = dict(parse_qsl(query))
            if log:
                log('web_probe_report', part=fields.get('part'), of=fields.get('of'),
                    user_agent=self.headers.get('User-Agent', ''),
                    results=dict(line.split('=', 1) for line in fields.get('data', '').split('\n') if '=' in line))
            found = ('image/gif', PIXEL)
        else:
            found = page(path)
        if found is None:
            body, status, kind = b'not found\n', 404, 'text/plain; charset=utf-8'
        else:
            (kind, body), status = found, 200
        self.send_response(status)
        self.send_header('Content-Type', kind)
        self.send_header('Content-Length', str(len(body)))
        self.send_header('Cache-Control', 'no-store')
        self.end_headers()
        self.wfile.write(body)
        if log and path != REPORT_PATH:
            log('content_served', path=path, status=status, bytes=len(body),
                user_agent=self.headers.get('User-Agent', ''))


def make_content_server(port, *, event=None):
    server = ThreadingHTTPServer(('127.0.0.1', port), ContentHandler)
    server.daemon_threads = True
    server.event = event
    publish(PROBE_PATH, PROBE_PAGE)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    return server
