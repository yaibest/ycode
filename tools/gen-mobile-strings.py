#!/usr/bin/env python3
"""Generate the phone apps' text (plan 17; docs/mobile.md "文字") from the same Fluent files as the window's:
src/ui/lang/locales/<tag>/mobile.ftl (the apps' own), core.ftl (the ids the core sends, YC_T) and the few of chat.ftl
the tool rows use (the window's words for them, client/toolrow.h; CHAT_IDS below), read with
tools/gen-i18n.py's parser, so the subset and its checks are the same.

    tools/gen-mobile-strings.py            write the files below
    tools/gen-mobile-strings.py --check    fail when they are not what the .ftl files make (tests/run.sh)

Out: one JSON the apps read at start, the same for both:

    apps/ios/YCode/Resources/strings.json
    apps/android/app/src/main/assets/strings.json   (when apps/android is there)

    {"source": "en-US", "locales": {"<tag>": {"<id>": [part, ...]}}}

A part is a string (text as it is), {"v": name} (a variable) or {"s": name, "c": [[key, default, [part, ...]], ...]}
(a select on a variable: a key is a number, a plural category or a word; one is the default). The apps' small
runtimes (Strings.swift, Strings.kt) put the variables in and pick the variant; an id a locale lacks falls back to
the source's, and an id none has shows as it is (a program's own words pass through so).
"""
import importlib.util
import json
import os
import sys

sys.dont_write_bytecode = True   # (importing gen-i18n.py leaves no __pycache__ in tools/)

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
spec = importlib.util.spec_from_file_location("gen_i18n", os.path.join(ROOT, "tools", "gen-i18n.py"))
gi = importlib.util.module_from_spec(spec)
spec.loader.exec_module(gi)

FILES = ("core.ftl", "mobile.ftl", "chat.ftl", "composer.ftl", "views.ftl", "settings.ftl", "spaces.ftl", "dialogs.ftl")
# the window's own files: only these of each (client/toolrow.c's ids, the rows' extras; the worktree's words, plan 17 D6)
WINDOW_IDS = {
    "composer.ftl": ("composer-wt-",),
    "views.ftl": ("threads-delete-", "threads-delete-title"),
    "settings.ftl": ("usage-window-", "usage-balance", "usage-balance-", "usage-expires", "usage-quota-", "usage-resets-",
                     "usage-group-waiting", "usage-waiting", "usage-waiting-note", "usage-no-agents", "usage-about"),
    "spaces.ftl": ("group-own-folder",),
    # what a bot waits for its owner with (batch 21)
    "dialogs.ftl": ("bot-ask-", "bot-card-resume", "bot-card-stopped", "bot-card-stopped-watch", "bot-card-changed", "bot-card-success", "bot-when-", "bot-day-", "bot-every-hour",
                    "bot-sun", "bot-mon", "bot-tue", "bot-wed", "bot-thu", "bot-fri", "bot-sat", "botmem-take", "botmem-drop", "bothome-memory-from",
                    "botskill-from", "botskill-would-learn", "botskill-would-change", "botskill-refuse", "botskill-phone",
                    "bothome-more", "bothome-open"),
}
CHAT_IDS = ("chat-tool-", "chat-tools-", "chat-tool", "chat-thinking", "chat-thought", "chat-agent-steps", "chat-read-lines",
            "chat-search-found", "chat-turn-worked", "chat-background", "chat-background-", "chat-agents-", "chat-sub-", "chat-translate", "chat-translate-",
            "chat-translation-head", "chat-sent-", "chat-question", "chat-question-", "chat-worktree-", "chat-own-", "chat-card-")


def wanted(name, key):
    ids = CHAT_IDS if name == "chat.ftl" else WINDOW_IDS.get(name)
    if ids is None:
        return True
    return any(key == p or (p.endswith("-") and key.startswith(p)) for p in ids)
OUTS = [os.path.join(ROOT, "apps", "ios", "YCode", "Resources", "strings.json"),
        os.path.join(ROOT, "apps", "android", "app", "src", "main", "assets", "strings.json")]


def parts_json(parts):
    out = []
    for p in parts:
        if isinstance(p, str):
            if out and isinstance(out[-1], str):
                out[-1] += p
            else:
                out.append(p)
        elif p[0] == "var":
            out.append({"v": p[1]})
        else:
            out.append({"s": p[1], "c": [[k, bool(d), parts_json(ps)] for k, d, ps in p[2]]})
    return out


def build():
    locales = {}
    for tag in gi.LOCALES:
        msgs = {}
        for name in FILES:
            path = os.path.join(gi.LANG, "locales", tag, name)
            if not os.path.exists(path):
                continue
            for k, v in gi.parse_file(path).items():
                if not wanted(name, k):
                    continue
                if k in msgs:
                    raise gi.FtlError(f"{tag}/{name}: {k} is in another file too")
                msgs[k] = gi.Pattern(v, f"{tag}/{name}: {k}")
        locales[tag] = msgs
    src = locales[gi.SOURCE]
    for tag, msgs in locales.items():
        for k, p in msgs.items():
            if k not in src:
                raise gi.FtlError(f"{tag}: {k} is not in {gi.SOURCE}")
            extra = p.vars - src[k].vars - {"platform"}
            if extra:
                raise gi.FtlError(f"{tag}: {k} uses {sorted(extra)}, which {gi.SOURCE} does not")
    doc = {"source": gi.SOURCE, "locales": {tag: {k: parts_json(msgs[k].parts) for k in sorted(msgs)} for tag, msgs in locales.items()}}
    return json.dumps(doc, ensure_ascii=False, sort_keys=True, separators=(",", ":")) + "\n"


PLIST = {"NSLocalNetworkUsageDescription": "mobile-plist-local-network", "NSCameraUsageDescription": "mobile-plist-camera",
         "NSPhotoLibraryUsageDescription": "mobile-plist-photos"}
LPROJ = {"en-US": "en", "zh-CN": "zh-Hans"}


def plist_strings():
    """{path: text}: the system's permission prompts in each language (apps/ios/YCode/<lproj>.lproj/InfoPlist.strings)"""
    out = {}
    doc = json.loads(build())
    for tag, lp in LPROJ.items():
        msgs = doc["locales"].get(tag, {})
        lines = ["/* Generated by tools/gen-mobile-strings.py from mobile.ftl: do not edit. */"]
        for key, mid in PLIST.items():
            parts = msgs.get(mid) or doc["locales"][doc["source"]][mid]
            value = "".join(p for p in parts if isinstance(p, str)).replace("\\", "\\\\").replace('"', '\\"')
            lines.append(f'"{key}" = "{value}";')
        out[os.path.join(ROOT, "apps", "ios", "YCode", f"{lp}.lproj", "InfoPlist.strings")] = "\n".join(lines) + "\n"
    return out


def main():
    check = "--check" in sys.argv[1:]
    text = build()
    bad = []
    for path, body in plist_strings().items():
        if check:
            try:
                same = open(path, encoding="utf-8").read() == body
            except FileNotFoundError:
                same = False
            if not same:
                bad.append(os.path.relpath(path, ROOT))
        else:
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "w", encoding="utf-8") as f:
                f.write(body)
    for out in OUTS:
        if not os.path.isdir(os.path.dirname(os.path.dirname(out))) and "android" in out:
            continue   # (no Android app yet)
        if check:
            try:
                same = open(out, encoding="utf-8").read() == text
            except FileNotFoundError:
                same = False
            if not same:
                bad.append(os.path.relpath(out, ROOT))
        else:
            os.makedirs(os.path.dirname(out), exist_ok=True)
            with open(out, "w", encoding="utf-8") as f:
                f.write(text)
    if bad:
        print("gen-mobile-strings: out of date (run tools/gen-mobile-strings.py): " + ", ".join(bad), file=sys.stderr)
        sys.exit(1)


if __name__ == "__main__":
    try:
        main()
    except gi.FtlError as e:
        print(f"gen-mobile-strings: {e}", file=sys.stderr)
        sys.exit(1)
