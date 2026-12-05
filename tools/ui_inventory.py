"""List the pages of a decompiled codo.gfx (FFDec "export script" folder) with what each one depends on.

For every page in codo/constants/CodoPageViewDB.as: its id, layer, the view classes it shows, the controllers and
services those views reach (following imports through the movie's own view/component classes, a few levels deep),
and the engine bindings (AS_* / CPP_*) called along the way. Controllers are listed with their own bindings too.

    python -I tools/ui_inventory.py <scripts dir> [<scripts dir> ...] --json out.json

The scripts dir is the folder that holds codo/, fsg/ and the top-level symbol classes. Nothing is read from the game.
"""
import argparse
import json
import os
import re
import sys

BIND_RE = re.compile(r'\b((?:AS|CPP)_[A-Za-z0-9_]+)\b')
IMPORT_RE = re.compile(r'^\s*import\s+([\w.$]+)\s*;', re.M)
EXTENDS_RE = re.compile(r'class\s+\w+\s+extends\s+([\w.]+)')
VIEW_RE = re.compile(r'static const (VIEW_\w+):CodoViewObj = new CodoViewObj\(\{"src":([\w$]+)')
PAGE_RE = re.compile(r'static const (PAGE_\w+):CodoPageObj = new CodoPageObj\(\{(.*?)\}\);', re.S)
NOT_BINDINGS = {'CPP_TYPE'}
DEPTH = 3


class Movie:
    def __init__(self, root):
        self.root = root
        self.files = {}  # simple class name and dotted name -> path
        for dirpath, _, names in os.walk(root):
            for n in names:
                if not n.endswith('.as'):
                    continue
                path = os.path.join(dirpath, n)
                rel = os.path.relpath(path, root)[:-3].replace(os.sep, '.')
                self.files[rel] = path
                self.files.setdefault(n[:-3], path)
        self._text = {}

    def text(self, cls):
        path = self.files.get(cls) or self.files.get(cls.split('.')[-1])
        if not path:
            return None
        if path not in self._text:
            with open(path, encoding='utf-8', errors='replace') as f:
                self._text[path] = f.read()
        return self._text[path]

    def deps(self, cls):
        t = self.text(cls)
        if t is None:
            return []
        out = IMPORT_RE.findall(t)
        m = EXTENDS_RE.search(t)
        if m:
            out.append(m.group(1))
        return out

    def bindings(self, cls):
        t = self.text(cls) or ''
        return sorted(set(BIND_RE.findall(t)) - NOT_BINDINGS)


def short(cls):
    return cls.split('.')[-1]


def is_backend(cls):
    s = short(cls)
    return cls.startswith('codo.controllers.') or cls.startswith('codo.services.') or \
        s.endswith('Controller') or s.endswith('Service')


def walk_view(movie, src):
    """-> (controllers/services reached, bindings called in the view's own classes)"""
    seen, backends, binds = set(), set(), set()
    frontier = [src]
    for _ in range(DEPTH + 1):
        nxt = []
        for c in frontier:
            if c in seen or movie.text(c) is None:
                continue
            seen.add(c)
            if is_backend(c):
                backends.add(short(c))
                continue  # a controller's own calls are listed with the controller
            binds.update(movie.bindings(c))
            for d in movie.deps(c):
                if d.startswith(('flash.', 'fl.', 'scaleform.', 'mx.', 'com.greensock')):
                    continue
                if movie.text(d) is not None:
                    nxt.append(d)
        frontier = nxt
    return sorted(backends), sorted(binds)


def inventory(root):
    movie = Movie(root)
    db = movie.text('codo.constants.CodoPageViewDB')
    if db is None:
        sys.exit(f'{root}: no codo/constants/CodoPageViewDB.as')
    views = dict(VIEW_RE.findall(db))
    pages = []
    for name, body in PAGE_RE.findall(db):
        pid = re.search(r'"id":PageID\.(\w+)', body)
        owner = re.search(r'"owner":(\w+)', body)
        vlist = re.findall(r'VIEW_\w+', re.search(r'"views":\[(.*?)\]', body, re.S).group(1)) \
            if '"views"' in body else []
        tut = re.search(r'"tutorialView":(VIEW_\w+)', body)
        backends, binds, srcs = set(), set(), []
        for v in vlist:
            src = views.get(v)
            if not src:
                continue
            srcs.append(src)
            b, a = walk_view(movie, src)
            backends.update(b)
            binds.update(a)
        pages.append({'const': name, 'id': pid.group(1) if pid else None,
                      'layer': owner.group(1).replace('PAGE_LAYER_', '') if owner else None,
                      'views': srcs, 'tutorial': views.get(tut.group(1)) if tut else None,
                      'controllers': sorted(backends), 'bindings': sorted(binds)})
    controllers = {}
    for key, path in movie.files.items():
        if '.' in key and (key.startswith('codo.controllers.') or key.startswith('codo.services.')):
            controllers[short(key)] = movie.bindings(key)
    return {'root': root, 'pages': pages, 'controllers': controllers}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('roots', nargs='+')
    ap.add_argument('--json', required=True)
    args = ap.parse_args()
    out = [inventory(r) for r in args.roots]
    with open(args.json, 'w', encoding='utf-8') as f:
        json.dump(out, f, indent=1)
    for inv in out:
        print(f"{inv['root']}: {len(inv['pages'])} pages, {len(inv['controllers'])} controllers/services")


if __name__ == '__main__':
    main()
