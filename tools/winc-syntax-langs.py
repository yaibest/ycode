#!/usr/bin/env python3
"""Generates src/syntax/lang_table.c from Winc's language tables.

Reads crates/winc-syntax/src/lang.rs and lang/*.rs of Winc
(https://github.com/DEEIX-AI/Winc, Apache-2.0), evaluates the small part of
Rust they use (string, char and bool literals, lists, struct literals with
`..BASE` spreads, `concat_keywords`, references to other tables and their
fields, `Some`/`None`, enum paths) and writes every language fully expanded as
a C initializer, in the order of Winc's ALL list.

Usage: tools/winc-syntax-langs.py [path/to/Winc] > src/syntax/lang_table.c
"""
import os
import re
import sys

WINC = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), "..", "sources", "Winc")
SRC = os.path.join(WINC, "crates", "winc-syntax", "src")

# ---- tokens ----

TOKEN = re.compile(r"""
    (?P<ws>\s+) |
    (?P<comment>//[^\n]*) |
    (?P<str>"(?:\\.|[^"\\])*") |
    (?P<char>'(?:\\u\{[0-9a-fA-F]+\}|\\.|[^'\\])') |
    (?P<life>'[A-Za-z_][A-Za-z0-9_]*) |
    (?P<num>\d+(?:\.\d+)?) |
    (?P<ident>[A-Za-z_][A-Za-z0-9_]*) |
    (?P<dots>\.\.) |
    (?P<path>::) |
    (?P<punct>\S)
""", re.X)


def unescape(body):
    out, i = [], 0
    while i < len(body):
        c = body[i]
        if c == "\\":
            n = body[i + 1]
            if n == "u":
                j = body.index("}", i)
                out.append(chr(int(body[i + 3:j], 16)))
                i = j + 1
                continue
            out.append({"n": "\n", "t": "\t", "r": "\r", "0": "\0", "\\": "\\", "'": "'", '"': '"'}[n])
            i += 2
            continue
        out.append(c)
        i += 1
    return "".join(out)


def tokens(text):
    out, pos = [], 0
    while pos < len(text):
        m = TOKEN.match(text, pos)
        if not m:
            raise SystemExit("cannot read at: %r" % text[pos:pos + 40])
        pos = m.end()
        kind = m.lastgroup
        if kind in ("ws", "comment", "life"):
            continue
        val = m.group(kind)
        if kind == "str":
            val = unescape(val[1:-1])
        elif kind == "char":
            val = unescape(val[1:-1])
        out.append((kind, val))
    return out


# ---- parser ----

class Ref:
    def __init__(self, name, field=None):
        self.name, self.field = name, field


class Struct:
    def __init__(self, kind, fields, spread):
        self.kind, self.fields, self.spread = kind, fields, spread


class Concat:
    def __init__(self, a, b):
        self.a, self.b = a, b


class Enum:
    def __init__(self, path):
        self.path = path


class P:
    def __init__(self, toks):
        self.t, self.i = toks, 0

    def peek(self, k=0):
        return self.t[self.i + k] if self.i + k < len(self.t) else (None, None)

    def take(self, val=None):
        tok = self.t[self.i]
        if val is not None and tok[1] != val:
            raise SystemExit("expected %r, got %r at %d" % (val, tok, self.i))
        self.i += 1
        return tok

    def skip_attr(self):
        while self.peek()[1] == "#":
            self.take("#")
            if self.peek()[1] == "!":
                self.take()
            depth = 0
            while True:
                v = self.take()[1]
                if v == "[":
                    depth += 1
                elif v == "]":
                    depth -= 1
                    if depth == 0:
                        break

    def skip_type(self):
        depth = 0
        while True:
            v = self.peek()[1]
            if depth == 0 and v == "=":
                return
            if v in "[(<":
                depth += 1
            elif v in "])>":
                depth -= 1
            self.take()

    def value(self):
        kind, v = self.peek()
        if kind == "str":
            self.take()
            return v
        if kind == "char":
            self.take()
            return ("char", v)
        if kind == "num":
            self.take()
            return float(v) if "." in v else int(v)
        if v == "&":
            self.take()
            return self.value()
        if v == "[":
            self.take()
            items = []
            while self.peek()[1] != "]":
                items.append(self.value())
                if self.peek()[1] == ",":
                    self.take()
            self.take("]")
            return items
        if v == "(":
            self.take()
            items = []
            while self.peek()[1] != ")":
                items.append(self.value())
                if self.peek()[1] == ",":
                    self.take()
            self.take(")")
            return tuple(items)
        if kind == "ident":
            self.take()
            if v in ("true", "false"):
                return v == "true"
            if v == "None":
                return None
            if v == "Some":
                self.take("(")
                x = self.value()
                self.take(")")
                return x
            if v == "concat_keywords":
                self.take("(")
                a = self.value()
                self.take(",")
                b = self.value()
                self.take(")")
                return Concat(a, b)
            if self.peek()[1] == "::":
                self.take()
                return Enum(v + "::" + self.take()[1])
            if self.peek()[1] == "{":
                self.take()
                fields, spread = {}, None
                while self.peek()[1] != "}":
                    if self.peek()[1] == "..":
                        self.take()
                        spread = self.take()[1]
                    else:
                        name = self.take()[1]
                        self.take(":")
                        fields[name] = self.value()
                    if self.peek()[1] == ",":
                        self.take()
                self.take("}")
                return Struct(v, fields, spread)
            if self.peek()[1] == "." and self.peek(1)[0] == "ident":
                self.take()
                return Ref(v, self.take()[1])
            return Ref(v)
        raise SystemExit("cannot parse value at %r" % (self.peek(),))

    def items(self):
        out = {}
        while self.i < len(self.t):
            self.skip_attr()
            kind, v = self.peek()
            if v == "pub":
                self.take()
                if self.peek()[1] == "(":
                    while self.take()[1] != ")":
                        pass
                continue
            if v in ("static", "const") and self.peek(1)[0] == "ident" and self.peek(2)[1] == ":":
                self.take()
                name = self.take()[1]
                self.take(":")
                self.skip_type()
                self.take("=")
                out[name] = self.value()
                self.take(";")
                continue
            if v in ("use", "mod"):
                while self.take()[1] != ";":
                    pass
                continue
            if v in ("fn", "impl", "enum", "struct"):
                # skip an item with a body
                while self.peek()[1] != "{":
                    self.take()
                depth = 0
                while True:
                    x = self.take()[1]
                    if x == "{":
                        depth += 1
                    elif x == "}":
                        depth -= 1
                        if depth == 0:
                            break
                continue
            if v == "#":
                self.skip_attr()
                continue
            self.take()   # anything else at the top: skip
        return out


# ---- evaluation ----

def load():
    defs = {}
    files = [os.path.join(SRC, "lang.rs")] + [os.path.join(SRC, "lang", f) for f in sorted(os.listdir(os.path.join(SRC, "lang"))) if f.endswith(".rs") and f != "tests.rs"]
    order = None
    for f in files:
        text = open(f, encoding="utf-8").read()
        text = re.sub(r"#\[cfg\(test\)\]\s*mod tests;", "", text)
        defs.update(P(tokens(text)).items())
        m = re.search(r"static ALL: &\[&Language\] = &\[(.*?)\];", text, re.S)
        if m:
            order = re.findall(r"&([A-Z_0-9]+)", m.group(1))
    return defs, order


def resolve(defs, v, memo):
    if isinstance(v, Ref):
        base = resolve(defs, defs[v.name], memo) if v.name not in memo else memo[v.name]
        memo[v.name] = base
        return base[v.field] if v.field else base
    if isinstance(v, Concat):
        return list(resolve(defs, v.a, memo)) + list(resolve(defs, v.b, memo))
    if isinstance(v, Struct):
        out = dict(resolve(defs, Ref(v.spread), memo)) if v.spread else {}
        for k, x in v.fields.items():
            out[k] = resolve(defs, x, memo)
        out["__kind"] = v.kind
        return out
    if isinstance(v, list):
        return [resolve(defs, x, memo) for x in v]
    if isinstance(v, tuple):
        return tuple(resolve(defs, x, memo) for x in v)
    return v


# ---- C ----

def cstr(s):
    out = '"'
    for b in s.encode("utf-8"):
        c = chr(b)
        if c == '"' or c == "\\":
            out += "\\" + c
        elif 32 <= b < 127:
            out += c
        else:
            out += "\\%03o" % b
    return out + '"'


def cchar(c):
    return "0x%X" % ord(c[1] if isinstance(c, tuple) else c)


def strs(lst):
    if not lst:
        return "YC_NONE_S"
    return "(const char *const[]){ " + ", ".join(cstr(s) for s in lst) + ", NULL }"


def chars(lst):
    if not lst:
        return "YC_NONE_C"
    return "(const uint32_t[]){ " + ", ".join(cchar(c) for c in lst) + ", 0 }"


ENUMS = {
    "RawStrings::None": "YC_RAW_NONE", "RawStrings::Rust": "YC_RAW_RUST", "RawStrings::Cpp": "YC_RAW_CPP", "RawStrings::Swift": "YC_RAW_SWIFT",
    "Heredocs::None": "YC_HEREDOC_NONE", "Heredocs::Shell": "YC_HEREDOC_SHELL", "Heredocs::Compact": "YC_HEREDOC_COMPACT", "Heredocs::Php": "YC_HEREDOC_PHP",
    "Markup::None": "YC_MARKUP_NONE", "Markup::Xml": "YC_MARKUP_XML", "Markup::Html": "YC_MARKUP_HTML",
    "Variables::None": "YC_VARS_NONE", "Variables::Shell": "YC_VARS_SHELL", "Variables::Make": "YC_VARS_MAKE", "Variables::Dollar": "YC_VARS_DOLLAR",
    "Variables::InStrings": "YC_VARS_IN_STRINGS", "Variables::Ruby": "YC_VARS_RUBY", "Variables::Batch": "YC_VARS_BATCH",
}

STR_LISTS = {"extensions", "file_names", "name_prefixes", "interpreters", "keywords", "builtins", "line_comments", "raw_prefixes", "script_tags"}
CHAR_LISTS = {"surround", "key_separators", "name_chars", "name_sigils", "name_suffixes", "indent_after"}


def field(name, v):
    if name in STR_LISTS:
        return strs(v)
    if name in CHAR_LISTS:
        return chars(v)
    if name == "escape_char":
        return cchar(v)
    if name == "block_comments":
        if not v:
            return "YC_NONE_PAIRS"
        return "(const yc_comment_pair[]){ " + ", ".join("{ %s, %s }" % (cstr(a), cstr(b)) for a, b in v) + ", { NULL, NULL } }"
    if name == "block_strings":
        if not v:
            return "YC_NONE_BLOCKS"
        return "(const yc_block_string[]){ " + ", ".join("{ %s, %s, %s }" % (cstr(b["open"]), cstr(b["close"]), "true" if b["interpolate"] else "false") for b in v) + ", { NULL, NULL, false } }"
    if name == "interpolation":
        if v is None:
            return "NULL"
        return "&(const yc_interpolation){ %s, %s, %s, %s }" % (cstr(v["open"]), cchar(v["close"]), strs(v["prefixes"]), "true" if v["single_quotes"] else "false")
    if name in ("long_brackets", "line_string"):
        return "NULL" if v is None else cstr(v)
    if isinstance(v, bool):
        return "true" if v else "false"
    if isinstance(v, Enum):
        return ENUMS[v.path]
    if isinstance(v, str):
        return cstr(v)
    raise SystemExit("field %s: cannot write %r" % (name, v))


FIELDS = ["id", "name", "extensions", "file_names", "name_prefixes", "interpreters", "keywords", "builtins", "ignore_case",
          "line_comments", "comment_needs_space", "block_comments", "nested_comments", "line_start_comments", "double_quote_string",
          "triple_quotes", "multiline_strings", "single_quote_string", "single_quote_escapes", "escape_char", "doubled_quotes",
          "apostrophes", "backtick_string", "backtick_escapes", "template_interpolation", "interpolation", "raw_prefixes",
          "block_strings", "long_brackets", "line_string", "regex_literals", "markdown", "code_tokens", "surround", "raw_strings",
          "code_escapes", "variables", "heredocs", "decorators", "hash_attributes", "hash_lines", "diff_lines", "log_lines",
          "key_separators", "section_headers", "quoted_keys", "quoted_identifiers", "markup", "script_tags", "stylesheet",
          "colon_symbols", "block_scalars", "prose_quotes", "name_chars", "name_sigils", "name_suffixes", "percent_literals",
          "backslash_commands", "capitalized_types", "macros", "indent_after", "tag_indent", "indent_unit"]


def main():
    defs, order = load()
    memo = {}
    print("/* Generated by tools/winc-syntax-langs.py from Winc (https://github.com/DEEIX-AI/Winc),")
    print(" * crates/winc-syntax/src/lang.rs and the files in lang/, Apache-2.0. Do not edit: run the script again. */")
    print('#include "syntax/syntax.h"\n')
    print("#define YC_NONE_S ((const char *const[]){ NULL })")
    print("#define YC_NONE_C ((const uint32_t[]){ 0 })")
    print("#define YC_NONE_PAIRS ((const yc_comment_pair[]){ { NULL, NULL } })")
    print("#define YC_NONE_BLOCKS ((const yc_block_string[]){ { NULL, NULL, false } })\n")
    names = []
    for name in order:
        lang = resolve(defs, Ref(name), memo)
        missing = [f for f in FIELDS if f not in lang]
        extra = [f for f in lang if f not in FIELDS and f != "__kind"]
        if missing or extra:
            raise SystemExit("%s: missing %s, unknown %s" % (name, missing, extra))
        print("static const yc_language L_%s = {" % name)
        for f in FIELDS:
            print("    .%s = %s," % (f, field(f, lang[f])))
        print("};\n")
        names.append(name)
    print("const yc_language *const YC_SYN_LANGUAGES[] = {")
    for n in names:
        print("    &L_%s," % n)
    print("};")
    print("const int YC_SYN_LANGUAGE_COUNT = %d;" % len(names))
    print("const yc_language *const YC_SYN_PLAIN = &L_PLAIN_TEXT;" if "PLAIN_TEXT" in names else "")
    # plain text is BASE under its own name
    base = resolve(defs, Ref("BASE"), memo)
    print("\nstatic const yc_language L_BASE_PLAIN = {")
    for f in FIELDS:
        print("    .%s = %s," % (f, field(f, base[f])))
    print("};")
    print("const yc_language *const YC_SYN_PLAIN_LANGUAGE = &L_BASE_PLAIN;")


main()
