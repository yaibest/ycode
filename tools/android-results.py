#!/usr/bin/env python3
"""Did the Android tests that should run really run? (tools/android-test.sh, after gradle; docs/mobile.md "CI 和发布".) Gradle
says BUILD SUCCESSFUL when its test process never reached the device and ran none, so what it wrote is read: every @Test of the
sources must be in the XML and passed. Exit 1, and why, if not.

  tools/android-results.py <androidTest-results folder> <sources folder> [--only name | --class Name | --not-class Name]
                           [--may-skip name[,name]]

--only: the run was of that test alone; nothing else is asked for, and it may not be skipped. --class, --not-class: of that file
alone, of all but that one. --may-skip: these may be
skipped (they want a host of another kind), no others."""
import argparse, pathlib, re, sys
import xml.etree.ElementTree as ET

a = argparse.ArgumentParser()
a.add_argument("results", type=pathlib.Path)
a.add_argument("sources", type=pathlib.Path)
a.add_argument("--only")
a.add_argument("--class", dest="cls")
a.add_argument("--not-class")
a.add_argument("--may-skip", default="")
a = a.parse_args()
may_skip = set(filter(None, a.may_skip.split(",")))

want = set()
for f in a.sources.rglob("*.kt"):
    if (a.cls and f.stem != a.cls) or (a.not_class and f.stem == a.not_class):
        continue
    want |= set(re.findall(r"@Test\b[^\n]*?\bfun\s+(\w+)", f.read_text(encoding="utf-8")))
    if len(re.findall(r"^\s*@Test\b", f.read_text(encoding="utf-8"), re.M)) != len(re.findall(r"@Test\b[^\n]*?\bfun\s+\w+", f.read_text(encoding="utf-8"))):
        sys.exit("android-results: a @Test in %s without its fun on the same line: this script would not ask for it" % f)
wrong = sorted((may_skip | ({a.only} if a.only else set())) - want)
if wrong or not want:
    sys.exit("android-results: no such test in the sources: %s" % (", ".join(wrong) or "(none at all)"))
if a.only:
    want = {a.only}

got, bad = {}, []
files = sorted(a.results.rglob("TEST-*.xml")) if a.results.is_dir() else []
for f in files:
    try:
        root = ET.parse(f).getroot()
    except ET.ParseError as e:
        bad.append("%s cannot be read: %s" % (f.name, e))
        continue
    for c in root.iter("testcase"):
        how = "failed" if c.find("failure") is not None or c.find("error") is not None else "skipped" if c.find("skipped") is not None else "passed"
        got.setdefault(c.get("name"), []).append(how)
if not files:
    bad.append("no TEST-*.xml in %s: no test ran" % a.results)
for n in sorted(want):
    how = got.get(n)
    if not how:
        bad.append("%s did not run" % n)
    elif "failed" in how:
        bad.append("%s failed" % n)
    elif "skipped" in how and n not in may_skip:
        bad.append("%s was skipped" % n)
said = ["%d %s" % (sum(h == k for v in got.values() for h in v), k) for k in ("passed", "failed", "skipped")]
print("android-results: %s, of %d asked for" % (", ".join(said), len(want)))
for b in bad:
    print("android-results: FAIL " + b)
sys.exit(bool(bad))
