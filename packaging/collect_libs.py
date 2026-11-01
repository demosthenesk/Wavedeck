#!/usr/bin/env python3
"""Copy the shared-library closure of the given ELF files into an AppDir lib folder.

usage: collect_libs.py <dest_lib_dir> <excludelist> <elf-or-lib> [...]
Libraries listed in the AppImage excludelist (glibc, GL, X11, fontconfig...) are left to the host.
"""
import os
import re
import shutil
import subprocess
import sys

STD_DIRS = ['/usr/lib/x86_64-linux-gnu', '/lib/x86_64-linux-gnu', '/usr/lib', '/lib']


def load_excludes(path):
    ex = set()
    with open(path) as f:
        for line in f:
            line = line.split('#', 1)[0].strip()
            if line:
                ex.add(line)
    return ex


def resolve_std(name):
    for d in STD_DIRS:
        p = os.path.join(d, name)
        if os.path.exists(p):
            return p
    return None


def deps(path):
    try:
        out = subprocess.run(['ldd', path], capture_output=True, text=True, env={'LC_ALL': 'C', 'PATH': os.environ['PATH']}).stdout
    except OSError:
        return []
    res = []
    for line in out.splitlines():
        m = re.match(r'\s*(\S+)\s+=>\s+(\S+)', line)
        if m:
            name, target = m.group(1), m.group(2)
            if target == 'not':
                print('WARNING: %s needs %s (not found)' % (path, name), file=sys.stderr)
                continue
            if target.startswith('/usr/local/'):
                target = resolve_std(name) or target   # never ship build-host custom libs
            res.append((name, target))
    return res


def main():
    dest, exfile, roots = sys.argv[1], sys.argv[2], sys.argv[3:]
    excludes = load_excludes(exfile)
    os.makedirs(dest, exist_ok=True)
    seen = set()
    todo = list(roots)
    copied = 0
    while todo:
        p = todo.pop()
        for name, target in deps(p):
            if name in excludes or name in seen or name.startswith('ld-linux'):
                continue
            seen.add(name)
            out = os.path.join(dest, name)
            if not os.path.exists(out):
                shutil.copy2(os.path.realpath(target), out)
                os.chmod(out, 0o755)
                copied += 1
            todo.append(target)
    print('collected %d libraries into %s' % (copied, dest))


if __name__ == '__main__':
    main()
