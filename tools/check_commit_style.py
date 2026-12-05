"""Check commit messages and CHANGELOG.md against CONTRIBUTING.md.

    python tools/check_commit_style.py --message .git/COMMIT_EDITMSG
    python tools/check_commit_style.py --range origin/main..HEAD
    python tools/check_commit_style.py --changelog [--repo <checkout>]

The commit-msg hook runs the first form (install with install-git-hooks.ps1 in the
workspace root); CI runs the second over the pushed range.

Errors exit 1. Warnings print and still exit 0: subject length over 72 is a nudge,
over 120 is refused, and the changelog/release checks must not be waived.
"""
import argparse
import datetime
import os
import re
import subprocess
import sys
from pathlib import Path

SUBJECT_WARN = 100
SUBJECT_MAX = 120

# Version headings: SemVer 2.0.0 (the client's scheme since 1.0.0) and the dated
# headings of the older changelogs, kept valid for their history.
SEMVER = re.compile(r'^(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)'
                    r'(?:-([0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*))?'
                    r'(?:\+[0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*)?$')
SEMVER_TEXT = (r'(?:0|[1-9]\d*)\.(?:0|[1-9]\d*)\.(?:0|[1-9]\d*)'
               r'(?:-[0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*)?'
               r'(?:\+[0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*)?')
DATE_TEXT = r'\d{4}\.\d{2}\.\d{2}(?:\.\d+)?'
DATE = re.compile(r'^' + DATE_TEXT + r'$')
RELEASE = re.compile(r'^Release v?(' + SEMVER_TEXT + r'|' + DATE_TEXT + r')(?:\s|$)')
HEADING_DATE = re.compile(r'\s+-\s+\d{4}-\d{2}-\d{2}$')
AUTOMATIC = re.compile(r'^(Merge|Revert) ')


def heading_version(title):
    """'1.2.0 - 2026-12-03' -> '1.2.0'; a bare heading is returned unchanged."""
    return HEADING_DATE.sub('', title)


def semver_key(version):
    """SemVer precedence key: build metadata is ignored, a pre-release sorts below its release."""
    match = SEMVER.match(version)
    if not match:
        raise ValueError(version)
    key = tuple(int(match.group(i)) for i in (1, 2, 3))
    pre = match.group(4)
    if pre is None:
        return key + (1, ())
    ids = tuple((0, int(part)) if part.isdigit() else (1, part) for part in pre.split('.'))
    return key + (0, ids)


def say(stream, kind, where, text):
    stream.write('%s: %s: %s\n' % (kind, where, text))


def git(repo, *args):
    result = subprocess.run(('git', '-C', str(repo)) + args, stdout=subprocess.PIPE,
                            stderr=subprocess.PIPE, text=True, encoding='utf-8', errors='replace')
    if result.returncode != 0:
        raise RuntimeError(result.stderr.strip() or 'git %s failed' % ' '.join(args))
    return result.stdout


def era_headings(text):
    """Headings of the current era: SemVer or dated sections and Unreleased, top down.

    Stops at the first legacy heading (the server changelog keeps CoD4x sections below).
    """
    found = []
    for line in text.splitlines():
        if not line.startswith('## '):
            continue
        title = line[3:].strip()
        version = heading_version(title)
        if title == 'Unreleased' or SEMVER.match(version) or DATE.match(version):
            found.append(title)
        else:
            break
    return found


def heading_key(title):
    version = heading_version(title)
    if DATE.match(version):
        # 2026.11.11 is a legacy dated section (the old date scheme), never SemVer 2026.11.11
        year, month, day = (int(part) for part in version.split('.')[:3])
        datetime.date(year, month, day)  # ValueError on 2026.13.40
        tail = version.split('.')[3:]
        return (1, year, month, day, int(tail[0]) if tail else 0)
    if SEMVER.match(version):
        return (2,) + semver_key(version)
    raise ValueError(version)


class Changelog:
    def __init__(self, path):
        self.path = path
        self.headings = era_headings(path.read_text(encoding='utf-8')) if path.is_file() else None

    def check(self, errors, warnings):
        where = self.path.name
        if self.headings is None:
            errors.append('%s: not found; release commits need a changelog' % where)
            return
        if not self.headings:
            errors.append('%s: no "## X.Y.Z [- YYYY-MM-DD]" or "## Unreleased" section' % where)
            return
        seen = set()
        for title in self.headings:
            if title in seen:
                errors.append('%s: duplicate section "## %s"' % (where, title))
            seen.add(title)
        keys, ordered = [], set()
        for title in self.headings:
            if title == 'Unreleased' or title in ordered:
                continue
            ordered.add(title)
            try:
                keys.append((heading_key(title), title))
            except ValueError:
                errors.append('%s: "## %s" is not a SemVer or date' % (where, title))
        for (older, older_title), (newer, newer_title) in zip(keys, keys[1:]):
            if older <= newer:
                errors.append('%s: "## %s" must come after "## %s"' % (where, older_title, newer_title))

    def has(self, version):
        return self.headings is not None and any(heading_version(title) == version for title in self.headings)


def check_message(text, changelog, errors, warnings, where='commit'):
    lines = text.splitlines()
    while lines and not lines[0].strip():
        lines.pop(0)
    if not lines:
        errors.append('%s: empty message' % where)
        return
    subject = lines[0].rstrip()
    if len(lines) > 1 and lines[1].strip():
        errors.append('%s: blank line required between subject and body' % where)
    if AUTOMATIC.match(subject):
        return
    if subject.endswith('.'):
        errors.append('%s: subject must not end with a period' % where)
    if len(subject) > SUBJECT_MAX:
        errors.append('%s: subject is %d chars, limit %d' % (where, len(subject), SUBJECT_MAX))
    elif len(subject) > SUBJECT_WARN:
        warnings.append('%s: subject is %d chars, aim for %d' % (where, len(subject), SUBJECT_WARN))
    release = RELEASE.match(subject)
    if release:
        version = release.group(1)
        if not changelog.has(version):
            errors.append('%s: release %s has no "## %s" section in %s'
                          % (where, version, version, changelog.path.name))
    for line in lines[1:]:
        if line.startswith('Signed-off-by:'):
            warnings.append('%s: project does not use Signed-off-by' % where)


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument('--message', type=Path, help='commit message file (commit-msg hook)')
    group.add_argument('--range', help='git revision range to check, e.g. origin/main..HEAD')
    group.add_argument('--changelog', action='store_true', help='check CHANGELOG.md only')
    parser.add_argument('--repo', type=Path, default=None, help='checkout to check (default: cwd)')
    args = parser.parse_args()

    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(encoding='utf-8', errors='replace')

    errors, warnings = [], []
    try:
        repo = Path(git(args.repo or os.getcwd(), 'rev-parse', '--show-toplevel').strip())
    except (RuntimeError, OSError) as exc:
        say(sys.stdout, 'error', 'repo', str(exc))
        return 1
    changelog = Changelog(repo / 'CHANGELOG.md')

    if args.message:
        try:
            text = args.message.read_text(encoding='utf-8', errors='replace')
        except OSError as exc:
            say(sys.stdout, 'error', 'message', str(exc))
            return 1
        check_message(text, changelog, errors, warnings)
    elif args.range:
        try:
            shas = git(repo, 'rev-list', '--reverse', args.range).split()
        except RuntimeError as exc:
            say(sys.stdout, 'error', 'range', str(exc))
            return 1
        if not shas:
            warnings.append('range %s holds no commits' % args.range)
        for sha in shas:
            text = git(repo, 'log', '-1', '--format=%B', sha)
            check_message(text, changelog, errors, warnings, where=sha[:7])
        changelog.check(errors, warnings)
    else:
        changelog.check(errors, warnings)

    for text in warnings:
        say(sys.stdout, 'warning', 'style', text)
    for text in errors:
        say(sys.stdout, 'error', 'style', text)
    if errors:
        say(sys.stdout, 'style', 'see', 'CONTRIBUTING.md for the commit and changelog rules')
        return 1
    if args.message:
        ok = 'message ok'
    elif args.range:
        ok = '%d commit(s), changelog clean' % len(shas)
    else:
        ok = 'changelog clean'
    say(sys.stdout, 'style', 'ok', ok)
    return 0


if __name__ == '__main__':
    sys.exit(main())
