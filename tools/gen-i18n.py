#!/usr/bin/env python3
"""Generate the interface text tables (src/ui/lang/tr_ids.h, tr_table.c: the catalog kit_tr_yc) from the Fluent
files in src/ui/lang/locales/<tag>/*.ftl, with YKit's generator (third_party/ykit/tools/gen-i18n.py: the subset of
Fluent, its checks, the languages' plural rules; read its help for the format).

    tools/gen-i18n.py            write the two files
    tools/gen-i18n.py --check    fail when they are not what the .ftl files make (tests/run.sh)

The languages are ycode's: the folders of src/ui/lang/locales (and YC_TR_* in src/ui/lang/tr.h). mobile.ftl is the
phone apps' (tools/gen-mobile-strings.py, which imports this file for the parser: parse_file, Pattern, FtlError,
SOURCE, LANG, LOCALES). No id may be YKit's too (--also its catalog).
"""
import importlib.util
import os
import sys

sys.dont_write_bytecode = True
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
KIT = os.path.join(ROOT, "third_party", "ykit")
LANG = os.path.join(ROOT, "src", "ui", "lang")

_spec = importlib.util.spec_from_file_location("ykit_gen_i18n", os.path.join(KIT, "tools", "gen-i18n.py"))
_kit = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(_kit)
parse_file, Pattern, FtlError, SOURCE = _kit.parse_file, _kit.Pattern, _kit.FtlError, _kit.SOURCE
LOCALES = _kit.languages(os.path.join(LANG, "locales"))   # en-US first

ARGS = ["--src", os.path.join(LANG, "locales"), "--ids", os.path.join(LANG, "tr_ids.h"),
        "--table", os.path.join(LANG, "tr_table.c"), "--include", "ui/lang/tr_ids.h", "--name", "yc", "--prefix", "TR_",
        "--skip", "mobile.ftl", "--also", os.path.join(KIT, "src", "i18n", "locales")]


def main():
    sys.argv = [sys.argv[0]] + ARGS + (["--check"] if "--check" in sys.argv[1:] else [])
    cwd = os.getcwd()
    os.chdir(ROOT)   # (the tables' first line names the source relative to here)
    try:
        return _kit.main()
    finally:
        os.chdir(cwd)


if __name__ == "__main__":
    sys.exit(main())
