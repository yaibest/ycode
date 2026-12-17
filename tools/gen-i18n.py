#!/usr/bin/env python3
"""Generate the interface text tables (src/ui/lang/tr_ids.h, tr_table.c) from the Fluent files in
src/ui/lang/locales/<tag>/*.ftl.

    tools/gen-i18n.py            write the two files
    tools/gen-i18n.py --check    fail when they are not what the .ftl files make (tests/run.sh)

The subset of Fluent (https://projectfluent.org/fluent/guide/) ycode uses, the way Winc writes its
locales (crates/winc-i18n/locales, Apache-2.0):

    # a comment, ## a section
    id = text with { $name } in it
    id =
        a text over
        several lines
    id = { $n ->
        [one] one file
       *[other] { $n } files
    }

Placeables are a variable ({ $name }), a quoted literal ({ "{" }) or a select on a variable, whose
keys are a number, a plural category (one, other: English's; Chinese has only other) or any word
(the built-in $platform is macos, windows or linux); one key, starred, is the default. No terms,
attributes or functions.

en-US is the source: every message is there. Another locale may leave one out (the English text
is used) but may not have one English lacks or use a variable English's does not.

A pattern goes into C as a string: text as it is, then for a placeable \\x01name\\x02 (a variable)
or \\x03name\\x02 (a select), each variant \\x04key\\x02 ... \\x05, the select closed by \\x06.
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LANG = os.path.join(ROOT, "src", "ui", "lang")
LOCALES = ["en-US", "zh-CN"]   # the order of yc_tr_locale (en first: the source)
SOURCE = "en-US"

ID_RE = re.compile(r"^([a-z][a-z0-9-]*)\s*=\s?(.*)$")


class FtlError(Exception):
    pass


def parse_file(path):
    """{id: pattern source text (joined lines)} for one .ftl file, in order"""
    out = {}
    cur = None
    lines = []
    with open(path, encoding="utf-8") as f:
        raw = f.read().split("\n")

    def finish():
        if cur is None:
            return
        if not lines[0].strip() and not any(l.strip() for l in lines[1:]):
            raise FtlError(f"{path}: {cur} has no text")
        # Fluent: a multiline value drops the common indent; trailing blank lines go
        while lines and not lines[-1].strip():
            lines.pop()
        first, rest = lines[0], lines[1:]
        indent = min((len(l) - len(l.lstrip(" ")) for l in rest if l.strip()), default=0)
        rest = [l[indent:] for l in rest]
        text = "\n".join(([first] if first.strip() else []) + rest)
        out[cur] = text

    for n, line in enumerate(raw, 1):
        if line.startswith("#"):
            finish()
            cur, lines = None, []
            continue
        m = ID_RE.match(line)
        if m:
            finish()
            cur = m.group(1)
            if cur in out:
                raise FtlError(f"{path}:{n}: {cur} twice")
            lines = [m.group(2)]
            continue
        if cur is None:
            if line.strip():
                raise FtlError(f"{path}:{n}: cannot read: {line!r}")
            continue
        if line.strip() and not line.startswith(" ") and not line.startswith("}"):
            raise FtlError(f"{path}:{n}: cannot read: {line!r}")
        lines.append(line)
    finish()
    return out


class Pattern:
    """a parsed pattern: list of parts; a part is str, ("var", name) or ("sel", name, [(key, default, parts)])"""

    def __init__(self, src, where):
        self.src, self.i, self.where = src, 0, where
        self.parts = self.parse(top=True)
        self.vars = set()
        self.collect(self.parts)

    def err(self, msg):
        raise FtlError(f"{self.where}: {msg} at {self.src[self.i:self.i + 20]!r}")

    def parse(self, top=False):
        parts, text = [], ""
        while self.i < len(self.src):
            c = self.src[self.i]
            if c == "{":
                if text:
                    parts.append(text)
                    text = ""
                self.i += 1
                parts.append(self.placeable())
            elif c == "}":
                if top:
                    self.err("a } with no {")
                break
            elif not top and c == "\n":
                # a variant's text ends at its line's end, unless the next line is indented more
                # than the variant keys (Fluent's multiline variant)
                rest = self.src[self.i + 1:]
                if re.match(r"\s*(\*?\[|})", rest):
                    break
                text += "\n"
                self.i += 1
                while self.i < len(self.src) and self.src[self.i] == " ":
                    self.i += 1
            else:
                if c in "\x01\x02\x03\x04\x05\x06":
                    self.err("a control character")
                text += c
                self.i += 1
        if text:
            parts.append(text)
        return parts

    def skip_space(self):
        while self.i < len(self.src) and self.src[self.i] in " \n":
            self.i += 1

    def placeable(self):
        self.skip_space()
        if self.src.startswith('"', self.i):
            j = self.src.index('"', self.i + 1)
            lit = self.src[self.i + 1:j]
            self.i = j + 1
            self.skip_space()
            self.expect("}")
            return lit
        m = re.compile(r"\$([a-z][a-z0-9_]*)").match(self.src, self.i)
        if not m:
            self.err("expected $name or a literal")
        name = m.group(1)
        self.i = m.end()
        self.skip_space()
        if self.src.startswith("}", self.i):
            self.i += 1
            return ("var", name)
        if not self.src.startswith("->", self.i):
            self.err("expected } or ->")
        self.i += 2
        variants = []
        while True:
            self.skip_space()
            if self.src.startswith("}", self.i):
                self.i += 1
                break
            default = False
            if self.src.startswith("*", self.i):
                default = True
                self.i += 1
            m = re.compile(r"\[\s*([A-Za-z0-9_-]+)\s*\]").match(self.src, self.i)
            if not m:
                self.err("expected [key]")
            self.i = m.end()
            while self.i < len(self.src) and self.src[self.i] == " ":
                self.i += 1
            variants.append((m.group(1), default, self.parse()))
        if sum(1 for v in variants if v[1]) != 1:
            self.err("a select needs one default (*[key])")
        return ("sel", name, variants)

    def expect(self, s):
        if not self.src.startswith(s, self.i):
            self.err(f"expected {s}")
        self.i += len(s)

    def collect(self, parts):
        for p in parts:
            if isinstance(p, tuple):
                self.vars.add(p[1])
                if p[0] == "sel":
                    for _, _, sub in p[2]:
                        self.collect(sub)

    def encode(self, parts=None):
        parts = self.parts if parts is None else parts
        out = ""
        for p in parts:
            if isinstance(p, str):
                out += p
            elif p[0] == "var":
                out += "\x01" + p[1] + "\x02"
            else:
                out += "\x03" + p[1] + "\x02"
                for key, default, sub in p[2]:
                    out += "\x04" + ("*" if default else "") + key + "\x02" + self.encode(sub) + "\x05"
                out += "\x06"
        return out


def c_string(s):
    out = '"'
    for ch in s.encode("utf-8"):
        c = chr(ch)
        if c == '"':
            out += '\\"'
        elif c == "\\":
            out += "\\\\"
        elif c == "\n":
            out += "\\n"
        elif ch < 0x20 or ch >= 0x7f:
            out += "\\%03o" % ch
        else:
            out += c
    return out + '"'


def load():
    locales = {}
    for tag in LOCALES:
        d = os.path.join(LANG, "locales", tag)
        msgs = {}
        for name in sorted(os.listdir(d)):
            if not name.endswith(".ftl") or name == "mobile.ftl":   # (the phone apps': tools/gen-mobile-strings.py)
                continue
            for k, v in parse_file(os.path.join(d, name)).items():
                if k in msgs:
                    raise FtlError(f"{tag}/{name}: {k} is in another file too")
                msgs[k] = Pattern(v, f"{tag}/{name}: {k}")
        locales[tag] = msgs
    src = locales[SOURCE]
    for tag, msgs in locales.items():
        for k, p in msgs.items():
            if k not in src:
                raise FtlError(f"{tag}: {k} is not in {SOURCE}")
            extra = p.vars - src[k].vars - {"platform"}
            if extra:
                raise FtlError(f"{tag}: {k} uses {sorted(extra)}, which {SOURCE} does not")
    return locales


def generate():
    locales = load()
    ids = sorted(locales[SOURCE])
    h = ["/* Generated by tools/gen-i18n.py from src/ui/lang/locales: do not edit. */",
         "#ifndef YC_TR_IDS_H", "#define YC_TR_IDS_H", "", "enum {"]
    for k in ids:
        h.append(f"    TR_{k.replace('-', '_')},")
    h += ["    TR_COUNT", "};", "", "#endif", ""]
    c = ["/* Generated by tools/gen-i18n.py from src/ui/lang/locales: do not edit. */",
         '#include "ui/lang/tr.h"', "",
         "/* the ids in order (sorted: yc_tr_find searches them) */",
         "const char *const yc_tr_names[TR_COUNT] = {"]
    c += [f"    {c_string(k)}," for k in ids]
    c += ["};", "",
          "/* 0 plain text, 1 only $platform in it, 2 other variables */",
          "const unsigned char yc_tr_kinds[TR_COUNT] = {"]
    src = locales[SOURCE]
    kinds = []
    for k in ids:
        vs = set(src[k].vars)
        for tag in LOCALES:
            if k in locales[tag]:
                vs |= locales[tag][k].vars
        kinds.append(0 if not vs else 1 if vs == {"platform"} else 2)
    c += ["    " + ", ".join(str(x) for x in kinds[i:i + 32]) + "," for i in range(0, len(kinds), 32)]
    c += ["};", ""]
    missing = {}
    for tag in LOCALES:
        sym = "yc_tr_" + tag.replace("-", "_")
        c.append(f"/* {tag}{'' if tag == SOURCE else ': NULL where it has none (the English text is used)'} */")
        c.append(f"const char *const {sym}[TR_COUNT] = {{")
        for k in ids:
            p = locales[tag].get(k)
            if p is None:
                missing.setdefault(tag, []).append(k)
                c.append("    NULL,")
            else:
                c.append(f"    {c_string(p.encode())},")
        c += ["};", ""]
    c.append("const char *const *const yc_tr_tables[YC_TR_LOCALES] = { " + ", ".join("yc_tr_" + t.replace("-", "_") for t in LOCALES) + " };")
    c.append("")
    return "\n".join(h), "\n".join(c), missing


def main():
    try:
        h, c, missing = generate()
    except FtlError as e:
        print(f"gen-i18n: {e}", file=sys.stderr)
        return 1
    paths = {os.path.join(LANG, "tr_ids.h"): h, os.path.join(LANG, "tr_table.c"): c}
    if "--check" in sys.argv:
        stale = [p for p, text in paths.items() if not os.path.exists(p) or open(p, encoding="utf-8").read() != text]
        if stale:
            print("gen-i18n: out of date, run tools/gen-i18n.py: " + ", ".join(os.path.relpath(p, ROOT) for p in stale), file=sys.stderr)
            return 1
        for tag, ks in missing.items():
            print(f"gen-i18n: {tag} has no text for {len(ks)}: {', '.join(ks[:8])}{' ...' if len(ks) > 8 else ''}", file=sys.stderr)
        return 0
    for p, text in paths.items():
        with open(p, "w", encoding="utf-8") as f:
            f.write(text)
    for tag, ks in missing.items():
        print(f"gen-i18n: {tag} has no text for {len(ks)}: {', '.join(ks[:8])}{' ...' if len(ks) > 8 else ''}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
