"""Reference HTTP/JSON client adapter matching the EconomyService contract for remote hosting."""
import json
import time
import urllib.error
import urllib.request
from typing import Dict, List, Optional

from .http_api import sign_request
from .models import EconomyError


class RemoteEconomyClient:
    """Thin stdlib HTTP client allowing local_auth or tools to talk to an external r1xo economy service."""

    def __init__(self, base_url: str, *, secret: str = '', timeout_s: float = 3.0):
        self.base_url = base_url.rstrip('/')
        self.secret = str(secret or '')
        self.timeout_s = float(timeout_s)

    def _headers(self, body: bytes) -> Dict[str, str]:
        headers = {'Content-Type': 'application/json'}
        if self.secret:
            ts = int(time.time())
            headers['X-R1-Timestamp'] = str(ts)
            headers['X-R1-Signature'] = sign_request(self.secret, ts, body)
        return headers

    def _request(self, method: str, path: str, payload: Optional[dict] = None) -> dict:
        body = b'' if payload is None else json.dumps(payload, separators=(',', ':')).encode('utf-8')
        req = urllib.request.Request(
            f'{self.base_url}{path}',
            data=body if method == 'POST' else None,
            headers=self._headers(body),
            method=method,
        )
        try:
            with urllib.request.urlopen(req, timeout=self.timeout_s) as resp:
                return json.loads(resp.read().decode('utf-8'))
        except urllib.error.HTTPError as exc:
            try:
                data = json.loads(exc.read().decode('utf-8'))
            except ValueError:
                data = {'reason': str(exc)}
            raise EconomyError(int(data.get('error', exc.code)) if str(data.get('error', '')).isdigit() else exc.code,
                               str(data.get('reason', exc.reason)), details=data) from exc

    def health(self) -> dict:
        return self._request('GET', '/health')

    def get_wallet(self, user_id: int) -> List[dict]:
        return self._request('GET', f'/v1/players/{int(user_id)}/wallet').get('balances', [])

    def get_entitlements(self, user_id: int) -> List[dict]:
        return self._request('GET', f'/v1/players/{int(user_id)}/entitlements').get('items', [])

    def get_boosts(self, user_id: int) -> dict:
        return self._request('GET', f'/v1/players/{int(user_id)}/boosts').get('boosts', {})

    def consume_item(self, user_id: int, item_id: int, qty: int = 1, *,
                     tx_key: str, match_id: str = '') -> dict:
        return self._request('POST', '/v1/consumables/consume', {
            'user_id': int(user_id), 'item_id': int(item_id), 'qty': int(qty),
            'tx_key': tx_key, 'match_id': match_id,
        })

    def refund_item(self, user_id: int, *, tx_key: str) -> dict:
        return self._request('POST', '/v1/consumables/refund', {
            'user_id': int(user_id), 'tx_key': tx_key,
        })

    def ingest_match_report(self, report: dict, *, report_id: Optional[str] = None) -> dict:
        return self._request('POST', '/v1/match-reports', {
            'report': report, 'report_id': report_id,
        })

    def open_supply_drop(self, user_id: int, drop_id: int, *, client_tx: str) -> dict:
        return self._request('POST', '/v1/supply-drops/open', {
            'user_id': int(user_id), 'drop_id': int(drop_id), 'client_tx': client_tx,
        })
