"""HTTP/JSON internal API exposing EconomyService for game servers and future external hosting.

Auth:
  - When `secret` is non-empty, every request (except GET /health) must carry either:
      * `X-R1-Token: <secret>` (constant-time compare), OR
      * `X-R1-Timestamp: <unix_s>` + `X-R1-Signature: <hex hmac-sha256(secret, ts + "." + body)>`
        (rejected if timestamp skew > 300 s).
  - When `secret` is empty, only loopback clients (127.0.0.1 / ::1) are allowed.
"""
import hashlib
import hmac
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import re
import time
from typing import Callable, Optional
from urllib.parse import parse_qs, urlparse

from .models import EconomyError
from .service import EconomyService

MAX_BODY = 262144  # 256 KiB
MAX_SIG_SKEW_S = 300

_RE_PLAYER = re.compile(r'^/v1/players/(\d+)/(wallet|ledger|entitlements|boosts|challenges)$')


def sign_request(secret: str, timestamp: int, body: bytes) -> str:
    msg = f'{int(timestamp)}.'.encode('ascii') + body
    return hmac.new(secret.encode('utf-8'), msg, hashlib.sha256).hexdigest()


class _EconomyHTTPHandler(BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'

    def log_message(self, *args):
        pass

    def _send_json(self, status: int, payload: dict) -> None:
        raw = json.dumps(payload, separators=(',', ':')).encode('utf-8')
        self.send_response(status)
        self.send_header('Content-Type', 'application/json')
        self.send_header('Content-Length', str(len(raw)))
        self.send_header('Connection', 'close')
        self.end_headers()
        self.wfile.write(raw)
        self.close_connection = True

    def _authorized(self, body: bytes) -> bool:
        secret = self.server.secret
        if not secret:
            return self.client_address[0] in ('127.0.0.1', '::1')
        token = self.headers.get('X-R1-Token', '')
        if token and hmac.compare_digest(token, secret):
            return True
        ts_hdr = self.headers.get('X-R1-Timestamp', '')
        sig_hdr = self.headers.get('X-R1-Signature', '')
        if ts_hdr and sig_hdr:
            try:
                ts = int(ts_hdr)
            except ValueError:
                return False
            if abs(int(time.time()) - ts) > MAX_SIG_SKEW_S:
                return False
            expected = sign_request(secret, ts, body)
            return hmac.compare_digest(sig_hdr.lower(), expected.lower())
        return False

    def _read_body(self) -> Optional[bytes]:
        raw_len = self.headers.get('Content-Length', '0')
        try:
            length = int(raw_len)
        except ValueError:
            self._send_json(400, {'error': 'invalid_content_length'})
            return None
        if length < 0 or length > MAX_BODY:
            self._send_json(413, {'error': 'body_too_large'})
            return None
        if length == 0:
            return b''
        data = self.rfile.read(length)
        if len(data) != length:
            self._send_json(400, {'error': 'truncated_body'})
            return None
        return data

    def do_GET(self):
        parsed = urlparse(self.path)
        if parsed.path == '/health':
            return self._send_json(200, {
                'ok': True,
                'service': 'r1xo-economy-api',
                'mode': self.server.service.mode,
                'supply_drops_enabled': self.server.service.supply_drops_enabled,
            })
        if not self._authorized(b''):
            return self._send_json(401, {'error': 'unauthorized'})
        m = _RE_PLAYER.match(parsed.path)
        if not m:
            return self._send_json(404, {'error': 'not_found'})
        uid = int(m.group(1))
        resource = m.group(2)
        svc = self.server.service
        qs = parse_qs(parsed.query)
        try:
            if resource == 'wallet':
                rows = svc.get_wallet(uid)
                return self._send_json(200, {
                    'user_id': uid,
                    'balances': [{'currency_id': c, 'balance': b} for c, b in rows],
                })
            if resource == 'ledger':
                cur = int(qs['currency_id'][0]) if 'currency_id' in qs else None
                limit = int(qs['limit'][0]) if 'limit' in qs else 50
                return self._send_json(200, {
                    'user_id': uid,
                    'entries': svc.get_ledger(uid, currency_id=cur, limit=limit),
                })
            if resource == 'entitlements':
                rows = svc.get_inventory(uid)
                return self._send_json(200, {
                    'user_id': uid,
                    'mode': svc.mode,
                    'items': [
                        {'item_id': r.item_id, 'quantity': r.quantity, 'xp': r.xp, 'expires_at': r.expires_at}
                        for r in rows
                    ],
                })
            if resource == 'boosts':
                return self._send_json(200, {'user_id': uid, 'boosts': svc.get_boosts(uid).to_dict()})
            if resource == 'challenges':
                return self._send_json(200, {'user_id': uid, **svc.get_daily_challenges(uid)})
        except (ValueError, EconomyError) as exc:
            code = getattr(exc, 'code', 400)
            return self._send_json(400, {'error': code, 'reason': str(exc)})
        return self._send_json(404, {'error': 'not_found'})

    def do_POST(self):
        parsed = urlparse(self.path)
        body = self._read_body()
        if body is None:
            return
        if not self._authorized(body):
            return self._send_json(401, {'error': 'unauthorized'})
        try:
            payload = json.loads(body.decode('utf-8')) if body else {}
        except ValueError:
            return self._send_json(400, {'error': 'invalid_json'})
        if not isinstance(payload, dict):
            return self._send_json(400, {'error': 'expected_object'})

        svc = self.server.service
        try:
            if parsed.path == '/v1/consumables/consume':
                res = svc.consume_item(
                    int(payload['user_id']),
                    int(payload['item_id']),
                    int(payload.get('qty', 1)),
                    tx_key=str(payload.get('tx_key', '')),
                    match_id=str(payload.get('match_id', '')),
                    reason=str(payload.get('reason', 'in_match_consume')),
                )
                return self._send_json(200, res)
            if parsed.path == '/v1/consumables/refund':
                res = svc.refund_item(
                    int(payload['user_id']),
                    tx_key=str(payload.get('tx_key', '')),
                    reason=str(payload.get('reason', 'in_match_refund')),
                )
                return self._send_json(200, res)
            if parsed.path == '/v1/match-reports':
                res = svc.ingest_match_report(
                    payload.get('report', payload),
                    report_id=payload.get('report_id'),
                    source='http_api',
                )
                return self._send_json(200, res)
            if parsed.path == '/v1/purchases':
                err, note = svc.purchase(
                    int(payload['user_id']),
                    int(payload['sku']),
                    int(payload.get('quantity', 1)),
                    client_tx=payload.get('client_tx'),
                )
                if err:
                    return self._send_json(409, {'error': err, **note})
                return self._send_json(200, {'ok': True, **note})
            if parsed.path == '/v1/supply-drops/open':
                res = svc.consume_supply_drop(
                    int(payload['user_id']),
                    int(payload['drop_id']),
                    client_tx=str(payload.get('client_tx', '')),
                )
                return self._send_json(200, res)
            if parsed.path == '/v1/supply-drops/exchange-dust':
                res = svc.exchange_dust(
                    int(payload['user_id']),
                    int(payload.get('drop_id', 60217)),
                    tx_key=str(payload.get('tx_key', '')),
                )
                return self._send_json(200, res)
            if parsed.path == '/v1/inventory/set':
                res = svc.set_item_quantity(
                    int(payload['user_id']),
                    int(payload['item_id']),
                    int(payload['quantity']),
                    reason=str(payload.get('reason', 'http_inventory_set')),
                    tx_key=payload.get('tx_key'),
                )
                return self._send_json(200, res)
            if parsed.path == '/v1/inventory/adjust':
                res = svc.adjust_item_quantity(
                    int(payload['user_id']),
                    int(payload['item_id']),
                    int(payload['delta']),
                    reason=str(payload.get('reason', 'http_inventory_adjust')),
                    tx_key=payload.get('tx_key'),
                )
                return self._send_json(200, res)
            return self._send_json(404, {'error': 'not_found'})
        except KeyError as exc:
            return self._send_json(400, {'error': 'missing_field', 'field': str(exc)})
        except EconomyError as exc:
            status = 404 if exc.code == 8001 else 409
            return self._send_json(status, {'error': exc.code, 'reason': exc.reason, **exc.details})
        except (ValueError, TypeError) as exc:
            return self._send_json(400, {'error': 'bad_request', 'reason': str(exc)})


def make_economy_http_server(service: EconomyService, *, bind: str = '127.0.0.1',
                             port: int = 0, secret: str = '',
                             event: Optional[Callable] = None) -> ThreadingHTTPServer:
    server = ThreadingHTTPServer((bind, int(port)), _EconomyHTTPHandler)
    server.service = service
    server.secret = str(secret or '')
    server.event = event or (lambda *a, **k: None)
    return server
