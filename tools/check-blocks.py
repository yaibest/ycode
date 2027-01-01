#!/usr/bin/env python3
"""A block macro (kit_dialog, cui_row, kit_section, ...: a `for` that ends what it began) must not be left by a return or a
goto: its end is not run. 2027-01-02: two returns in kit_dialog took the padding from every dialog of the window after it.
Usage: check-blocks.py <the .c files>; the macros are read from the headers of CUI, YKit and src/ui, and from the files."""
import glob
import os
import re
import sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
HEADERS = ["third_party/cui/include/cui/*.h", "third_party/ykit/include/ykit/*.h", "src/ui/**/*.h"]
DEFINE = re.compile(r"^[ \t]*#[ \t]*define[ \t]+(\w+)\([^)\n]*\)[ \t]*(?:\\\n[ \t]*)?(?:for[ \t]*\(|(?:kit|cui|CUI)_\w+\()", re.M)
SKIP = re.compile(r'/\*.*?\*/|//[^\n]*|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])+\'|^[ \t]*#[^\n]*(?:\\\n[^\n]*)*', re.S | re.M)


def read(path):
    with open(path, encoding="utf-8", errors="replace") as f:
        return f.read()


def close(s, i):
    """the end of the bracket opened at i"""
    a, b, depth = s[i], {"(": ")", "{": "}"}[s[i]], 0
    for k in range(i, len(s)):
        if s[k] == a:
            depth += 1
        elif s[k] == b:
            depth -= 1
            if not depth:
                return k
    return len(s)


def statement(s, i):
    """the end of the statement at i: a block, or up to its `;` (a block in it is its end too: `if (x) { ... }`)"""
    while i < len(s):
        if s[i] == "{":
            return close(s, i)
        if s[i] == "(":
            i = close(s, i)
        elif s[i] == ";":
            return i
        i += 1
    return len(s)


def main(files):
    texts = {f: read(f) for f in files}
    macros = set()
    for pattern in HEADERS:
        for h in glob.glob(os.path.join(ROOT, pattern), recursive=True):
            macros.update(DEFINE.findall(read(h)))
    for t in texts.values():
        macros.update(DEFINE.findall(t))
    use = re.compile(r"\b(" + "|".join(sorted(m for m in macros if not m.startswith("yyjson"))) + r")\s*\(")
    bad = 0
    for f, t in texts.items():
        s = SKIP.sub(lambda m: re.sub(r"[^\n]", " ", m.group()), t)
        said = set()
        for m in use.finditer(s):
            body = close(s, m.end() - 1) + 1
            first = re.compile(r"\S").search(s, body)
            if not first or first.group() in ";,)":
                continue
            for r in re.compile(r"\b(return|goto)\b").finditer(s, body, statement(s, body)):
                line = s.count("\n", 0, r.start()) + 1
                if line not in said:
                    said.add(line)
                    bad = 1
                    print(f"{f}:{line}: {r.group()} leaves a {m.group(1)} block: its end is not run")
    return bad


sys.exit(main(sys.argv[1:]))
