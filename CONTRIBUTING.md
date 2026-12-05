# Contributing

Please keep changes within the project's scope (see [NOTICE.md](NOTICE.md)): a client mod and launcher, with no
game files and no tools to decrypt, unpack, or circumvent the protection of any game.

Pull requests that add such tooling, or that include game assets, keys, or other copyrighted content, will be
declined. Research is welcome as code and comments; game-derived data is regenerated from your own client by the
scripts in `tools/data`, never committed.

## Commits, changelogs and documentation

In the r1xo development workspace the full guide is [`../../CONTRIBUTING.md`](../../CONTRIBUTING.md); that file is
not part of this repository. In short: an imperative subject with an optional `area:` prefix, a body that carries
addresses and verification state, `CHANGELOG.md` as newest-first version sections (`X.Y.Z - date`, `Unreleased`
above), a changelog bullet for anything a player or host can observe, and engine internals confined to commit
bodies or `docs/`. The mechanical rules are
enforced by `tools/check_commit_style.py` from a `commit-msg` hook and in CI; fix the message instead of bypassing.

Code style and ABI rules are in [AGENTS.md](AGENTS.md); branch, staging, tag and revert rules are in
[AGENTS.md §9](AGENTS.md#9-commits-changelogs--documentation) and the workspace guide's `§6` (Git & Version
Control Conventions).
