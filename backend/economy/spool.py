"""Atomic spool consumer for match_report.q.*.json (and legacy match_report.json) written by r1xo-server.

Preserves single-writer ownership: the backend is the sole writer to mpdata_s.<uid> when applying
match-report deltas.
"""
import json
from pathlib import Path
from typing import Callable, List, Optional

from .models import EconomyError
from .service import EconomyService


def discover_reports(directory: Path) -> List[Path]:
    """Return pending match report files ordered oldest-first."""
    if not directory or not directory.is_dir():
        return []
    queued = sorted(directory.glob('match_report.q.*.json'))
    legacy = directory / 'match_report.json'
    if legacy.is_file():
        queued.append(legacy)
    return queued


def consume_spool(directory: Path, service: EconomyService, *,
                  event: Optional[Callable] = None, now: Optional[int] = None) -> List[dict]:
    """Fold every pending report in `directory` atomically. Corrupt files move to .bad."""
    results: List[dict] = []
    for path in discover_reports(Path(directory)):
        processing = path.with_suffix(path.suffix + '.processing')
        try:
            path.replace(processing)
        except OSError:
            continue
        try:
            raw = processing.read_text(encoding='utf-8')
            report = json.loads(raw)
            res = service.ingest_match_report(
                report,
                report_id=f'spool:{path.name}',
                source=path.name,
                now=now,
            )
            results.append(res)
            processing.unlink(missing_ok=True)
            if event:
                event('match_report_ingested', file=path.name, report_id=res['report_id'],
                      players=len(res['players']), idempotent=res['idempotent'])
        except (OSError, ValueError, EconomyError) as exc:
            bad = path.with_suffix(path.suffix + '.bad')
            try:
                processing.replace(bad)
            except OSError:
                pass
            if event:
                event('match_report_rejected', file=path.name, reason=str(exc))
    return results
