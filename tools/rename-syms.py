#!/usr/bin/env python3
"""Rename identifiers from a map, whole words only, in one pass (batch 18, docs/design/libs/libs.md LB6).

    python3 -I tools/rename-syms.py MAP PATH... [--dry]

MAP: one "old new" pair per line ('#' comments). Every PATH (a file or a directory, walked) has each old name
replaced by its new one where it stands as a whole identifier (\\b...\\b), all names in one regex so a rename never
chains into another (a -> b, b -> c leaves the a's as b). Only text sources and docs are touched (EXTS); generated
tables are left alone: change their generators and regenerate. Prints the count per file and the total.
"""
import pathlib
import re
import sys

EXTS = {'.c', '.h', '.m', '.inc', '.in', '.py', '.sh', '.md', '.txt', '.cmake', '.swift', '.kt', '.ftl'}
SKIP_DIRS = {'.git', 'build', 'corpus', 'node_modules'}
GENERATED = {'lang_table.c', 'filekinds_table.c', 'brandicons_table.c', 'tr_table.c', 'tr_ids.h'}


def files(paths):
    for p in map(pathlib.Path, paths):
        if p.is_file():
            yield p
            continue
        for f in p.rglob('*'):
            if f.is_file() and not (set(f.parts) & SKIP_DIRS) and not f.name.startswith('build') and \
                    (f.suffix in EXTS or f.name == 'CMakeLists.txt'):
                yield f


def main(argv):
    dry = '--dry' in argv
    argv = [a for a in argv if a != '--dry']
    if len(argv) < 2:
        sys.exit(__doc__)
    pairs = {}
    for line in open(argv[0], encoding='utf-8'):
        line = line.split('#', 1)[0].split()
        if len(line) == 2:
            pairs[line[0]] = line[1]
    rx = re.compile(r'\b(' + '|'.join(sorted(map(re.escape, pairs), key=len, reverse=True)) + r')\b')
    total = 0
    for f in sorted(set(files(argv[1:]))):
        if f.name in GENERATED:
            continue
        try:
            text = f.read_text(encoding='utf-8')
        except UnicodeDecodeError:
            continue
        out, n = rx.subn(lambda m: pairs[m.group(1)], text)
        if n:
            total += n
            print(f'{n:6} {f}')
            if not dry:
                f.write_text(out, encoding='utf-8')
    print(f'{total} replaced{" (dry run)" if dry else ""}')


if __name__ == '__main__':
    main(sys.argv[1:])
