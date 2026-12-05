#!/usr/bin/env python3
"""Offline check of the ported retropack scripts against the stock 3.19 server scripts (no server start).

usage: retropack_check.py <mod dir>      (folder holding scripts/ and maps/)

Reports (1) path::function references whose file or function does not exist in any script root, and
(2) unqualified calls that are neither defined in the file / its #includes nor used as a builtin by a stock script.
"""
import os
import re
import sys

ROOTS = [
    r'D:\r1-server-319\scripts\overlay319',
    r'D:\r1-server-319\scripts\r1',
    r'D:\CODOL-1.1.1.13-Setup\CODOL_Server\dedicated\bin\home\codol_rawfiles',
]
FUNC_DEF = re.compile(r'^([A-Za-z_][A-Za-z0-9_]*)\s*\(', re.M)
CALL = re.compile(r'(?<![A-Za-z0-9_\.:])([A-Za-z_][A-Za-z0-9_]*)\s*\(')
QUAL = re.compile(r'([A-Za-z_][A-Za-z0-9_\\/]*)::([A-Za-z_][A-Za-z0-9_]*)')
INCL = re.compile(r'^\s*#include\s+([^;]+);', re.M)
KW = {'if', 'for', 'while', 'switch', 'foreach', 'return', 'wait', 'thread', 'case', 'else', 'waittill', 'endon'}


def strip(src):
    src = re.sub(r'/\*.*?\*/', '', src, flags=re.S)
    src = re.sub(r'//[^\n]*', '', src)
    return re.sub(r'"(\\.|[^"\\])*"', '""', src)


def find(path, mod):
    rel = path.replace('\\', '/').lower() + '.gsc'
    for root in [mod] + ROOTS:
        for dp, _, fs in os.walk(root):
            pass
        p = os.path.join(root, rel)
        if os.path.exists(p):
            return p
        # case-insensitive walk on the first path component set
        parts = rel.split('/')
        cur = root
        ok = True
        for part in parts:
            try:
                names = {n.lower(): n for n in os.listdir(cur)}
            except OSError:
                ok = False
                break
            if part not in names:
                ok = False
                break
            cur = os.path.join(cur, names[part])
        if ok:
            return cur
    return None


_cache = {}


def defs(path):
    if path not in _cache:
        with open(path, encoding='utf-8', errors='replace') as f:
            s = strip(f.read())
        _cache[path] = ({m.lower() for m in FUNC_DEF.findall(s)}, [i.strip() for i in INCL.findall(s)])
    return _cache[path]


def main():
    mod = sys.argv[1]
    builtins = set()
    # builtins = names called in stock scripts that no stock script defines
    alldefs = set()
    calls = set()
    for root in ROOTS:
        for dp, _, fs in os.walk(root):
            if 'animscripts' in dp or 'createfx' in dp:
                continue
            for fn in fs:
                if fn.endswith('.gsc'):
                    with open(os.path.join(dp, fn), encoding='utf-8', errors='replace') as f:
                        s = strip(f.read())
                    alldefs |= {m.lower() for m in FUNC_DEF.findall(s)}
                    calls |= {m.lower() for m in CALL.findall(s)}
    # builtins: identifiers stored in the server exe (its function and method tables)
    exe = open(r'D:\r1-server-319\bin\codoMP_319.exe', 'rb').read()
    builtins = {m.group(1).decode().lower() for m in re.finditer(rb'(?<![A-Za-z0-9_])([A-Za-z_][A-Za-z0-9_]{2,40})\x00', exe)}

    bad_q, bad_u = {}, {}
    for dp, _, fs in os.walk(mod):
        for fn in fs:
            if not fn.endswith('.gsc'):
                continue
            path = os.path.join(dp, fn)
            with open(path, encoding='utf-8', errors='replace') as f:
                raw = f.read()
            s = strip(raw)
            own, incl = defs(path)
            visible = set(own)
            for inc in incl:
                p = find(inc, mod)
                if p:
                    visible |= defs(p)[0]
            for ln, line in enumerate(s.split('\n'), 1):
                for m in QUAL.finditer(line):
                    pth, name = m.group(1), m.group(2)
                    if not pth:
                        continue
                    p = find(pth, mod)
                    if p is None:
                        bad_q.setdefault((pth, name), []).append((fn, ln))
                    elif name.lower() not in defs(p)[0]:
                        bad_q.setdefault((pth, name), []).append((fn, ln))
                for m in CALL.finditer(line):
                    name = m.group(1).lower()
                    if name in KW or name in visible or name in builtins:
                        continue
                    # a method call target is also written name( ; function pointers ::name handled by QUAL
                    bad_u.setdefault(name, []).append((fn, ln))
    print('== duplicate function names across a file and its #includes (compile error)')
    for dp, _, fs in os.walk(mod):
        for fn in fs:
            if not fn.endswith('.gsc'):
                continue
            path = os.path.join(dp, fn)
            own, incl = defs(path)
            seen = {}
            for inc in incl:
                ip = find(inc, mod)
                if ip:
                    for d in defs(ip)[0]:
                        seen.setdefault(d, []).append(inc)
            for d, srcs in sorted(seen.items()):
                if d in own:
                    print('  %s: %s defined here and in %s' % (fn, d, srcs[0]))
                elif len(srcs) > 1:
                    print('  %s: %s in both %s and %s' % (fn, d, srcs[0], srcs[1]))
    print('== missing path::function')
    for (p, n), where in sorted(bad_q.items()):
        print('  %s::%s   %s' % (p, n, ', '.join('%s:%d' % w for w in where[:3])))
    print('== unknown unqualified calls')
    for n, where in sorted(bad_u.items()):
        print('  %s (%d)   %s' % (n, len(where), ', '.join('%s:%d' % w for w in where[:2])))


if __name__ == '__main__':
    main()
