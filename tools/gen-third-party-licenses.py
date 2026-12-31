#!/usr/bin/env python3
"""Writes THIRD-PARTY-LICENSES.txt: the license text of everything built into the ycode executable, gathered from
the vendored copies. The packages install it next to NOTICE (packaging/packaging.cmake, tools/package-macos.sh).

    tools/gen-third-party-licenses.py           rewrite the file
    tools/gen-third-party-licenses.py --check   exit 1 if it is out of date (tests/run.sh)

Adding a library to the build: add it to PARTS, with the files of its license as vendored."""
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "THIRD-PARTY-LICENSES.txt"

# (name, what of it is in ycode, [license files relative to ROOT])
PARTS = [
    ("CUI", "the UI library (third_party/cui, modified)", ["third_party/cui/LICENSE"]),
    ("Inter", "font embedded by CUI (a subset)", ["third_party/cui/assets/fonts/LICENSE-Inter.txt"]),
    ("Geist and Geist Mono", "fonts embedded by CUI (subsets)", ["third_party/cui/assets/fonts/LICENSE-Geist.txt"]),
    ("Lucide", "icon font embedded by CUI", ["third_party/cui/assets/fonts/LICENSE-Lucide.txt"]),
    ("Unicode data", "tables generated from the Unicode Character Database (CUI, uucode)",
     ["third_party/cui/third_party/LICENSE-Unicode.txt"]),
    ("stb_truetype, stb_image, stb_image_write, stb_rect_pack", "used by CUI", ["@stb"]),
    ("ybase", "the headless base (third_party/ybase, ycode's own, Apache-2.0); its NOTICE lists what it translated from Winc",
     ["third_party/ybase/NOTICE"]),
    ("YAgent", "the agent core (third_party/yagent, ycode's own, Apache-2.0)", ["third_party/yagent/NOTICE"]),
    ("libyremote", "the remote desktop's engine and control page (third_party/libyremote, YRemote's, Apache-2.0: the same "
     "text as ycode's LICENSE)", ["LICENSE"]),
    ("Opus", "the remote desktop's sound (third_party/libyremote/third_party/opus)",
     ["third_party/libyremote/third_party/opus/COPYING"]),
    ("libuv", "event loop, processes, pipes", ["third_party/libuv/LICENSE", "third_party/libuv/LICENSE-extra"]),
    ("yyjson", "JSON", ["third_party/yyjson/LICENSE"]),
    ("Monocypher", "Ed25519 and BLAKE2b, to check update signatures; used under the BSD-2-Clause license of its dual license",
     ["third_party/monocypher/LICENCE.md"]),
    ("qrcodegen", "QR codes (the share code's, on the settings page)", ["third_party/qrcodegen/LICENSE"]),
    ("Zstandard (zstd)", "decompression only, for Codex's compressed session files; used under the BSD license of its dual license",
     ["third_party/zstd/LICENSE"]),
    ("XZ Embedded", "the .xz decoder, for the SSH hosts' builds downloaded from a release", ["third_party/xz-embedded/LICENSE"]),
    ("SQLite", "database", ["@sqlite"]),
    ("libghostty-vt", "terminal emulation (Ghostty)", ["third_party/libghostty-vt/LICENSE"]),
    ("Zig standard library and compiler_rt", "compiled into libghostty-vt",
     ["third_party/libghostty-vt/licenses/LICENSE-zig"]),
    ("uucode", "compiled into libghostty-vt", ["third_party/libghostty-vt/licenses/LICENSE-uucode.md"]),
    ("UTF-8 decoder by Bjoern Hoehrmann", "in uucode, compiled into libghostty-vt",
     ["third_party/libghostty-vt/licenses/LICENSE-Bjoern_Hoehrmann"]),
    ("Wuffs", "image decoding (in libghostty-vt); used under the MIT license of its dual license",
     ["third_party/wuffs/LICENSE-MIT"]),
    ("libnpf", "P2P sessions for the remote environments: direct, relayed, hole punching (third_party/libnpf, patched)",
     ["third_party/libnpf/LICENSE"]),
    ("AnLiu", "the encrypted UDP transport in libnpf", ["third_party/libnpf/third_party/anliu/LICENSE"]),
    ("Mbed TLS", "TLS for libnpf's WebSocket relay and HTTPS (third_party/libnpf/third_party/mbedtls)",
     ["third_party/libnpf/third_party/mbedtls/LICENSE"]),
    ("lobe-icons", "agent and model makers' marks (src/ui/look/brandicons_table.c)", ["third_party/lobe-icons/LICENSE"]),
    ("Theme palettes", "colors of the built-in themes (src/ui/look/themes_builtin.c; NOTICE lists them)",
     [f"third_party/theme-palettes/LICENSE-{k}" for k in ("vscode", "intellij", "github", "atom-one", "dracula",
      "solarized", "nord", "gruvbox", "tokyonight-nvim", "tokyo-night-vscode", "catppuccin")]),
    ("Winc", "code translated into C; NOTICE lists the files. Apache-2.0, the same text as ycode's LICENSE",
     ["LICENSE"]),
]


def stb_license():
    text = (ROOT / "third_party/cui/third_party/stb_truetype.h").read_text(encoding="utf-8", errors="replace")
    start = text.rfind("This software is available under 2 licenses")
    if start < 0:
        sys.exit("stb_truetype.h: license block not found")
    block = text[start:].rstrip().rstrip("*/").rstrip()
    return "\n".join(line.rstrip() for line in block.splitlines())


SQLITE = """The author disclaims copyright to this source code. In place of a legal notice, here is a blessing:

    May you do good and not evil.
    May you find forgiveness for yourself and forgive others.
    May you share freely, never taking more than you give.

(SQLite is in the public domain: https://sqlite.org/copyright.html)"""


def build():
    out = ["Third-party software in ycode",
           "",
           "ycode is licensed under the Apache License 2.0 (LICENSE). It includes the works below; their",
           "licenses apply to those parts. Generated by tools/gen-third-party-licenses.py; do not edit.",
           ""]
    out += [f"  - {name}: {what}" for name, what, _ in PARTS]
    for name, what, files in PARTS:
        out += ["", "=" * 78, name, "=" * 78, ""]
        for f in files:
            if f == "@stb":
                body = stb_license()
            elif f == "@sqlite":
                body = SQLITE
            else:
                body = (ROOT / f).read_text(encoding="utf-8").rstrip()
            out += [body, ""]
    return "\n".join(out).rstrip() + "\n"


# The iOS app (plan 17, apps/ios): the C library's parts (ycode_client) and the Swift packages Package.resolved names,
# their license texts kept in apps/ios/licenses (copied from the packages at the pinned versions)
IOS_OUT = ROOT / "apps/ios/YCode/Resources/THIRD-PARTY-LICENSES.txt"
# (phones only: what third_party/yremote-kit puts beside libyremote; the kit has no text of its own to add, it is Apache-2.0)
KIT = ("yremote-kit", "a remote computer's screen and files on the phone (third_party/yremote-kit, YRemote's, Apache-2.0: the same "
       "text as ycode's LICENSE)", ["LICENSE"])
IOS_C = ("libyremote", "Opus", "ybase", "YAgent", "libuv", "yyjson", "Monocypher", "Zstandard (zstd)", "libnpf", "AnLiu", "Mbed TLS", "Winc")
IOS_SWIFT = [
    ("MarkdownView", "Markdown in the conversation (LiYanan2004/MarkdownView 3.0.0)", ["apps/ios/licenses/MarkdownView.txt"]),
    ("swift-markdown", "Markdown parsing, used by MarkdownView", ["apps/ios/licenses/swift-markdown.txt"]),
    ("swift-cmark (cmark-gfm)", "Markdown parsing, used by swift-markdown", ["apps/ios/licenses/swift-cmark.txt"]),
    ("Highlightr", "used by MarkdownView", ["apps/ios/licenses/Highlightr.txt"]),
    ("highlight.js", "in Highlightr", ["apps/ios/licenses/highlight.js.txt"]),
    ("SwiftMath", "used by MarkdownView", ["apps/ios/licenses/SwiftMath.txt"]),
    ("RichText", "used by MarkdownView", ["apps/ios/licenses/RichText.txt"]),
    ("SwiftTerm", "the terminal (migueldeicaza/SwiftTerm 1.99.6)", ["apps/ios/licenses/SwiftTerm.txt"]),
    ("swift-argument-parser, swift-png, h", "SwiftTerm's packages (its tools and other platforms)",
     ["apps/ios/licenses/swift-argument-parser.txt", "apps/ios/licenses/swift-png.txt", "apps/ios/licenses/h.txt", "apps/ios/licenses/h-NOTICE.txt"]),
]


def build_ios():
    parts = [p for p in PARTS if p[0] in IOS_C] + [KIT] + IOS_SWIFT
    out = ["Third-party software in YCode for iOS",
           "",
           "YCode is licensed under the Apache License 2.0. It includes the works below; their licenses apply to those",
           "parts. Generated by tools/gen-third-party-licenses.py; do not edit.",
           ""]
    out += [f"  - {name}: {what}" for name, what, _ in parts]
    out += ["", "=" * 78, "YCode's NOTICE", "=" * 78, "", (ROOT / "NOTICE").read_text(encoding="utf-8").rstrip(), ""]
    for name, what, files in parts:
        out += ["", "=" * 78, name, "=" * 78, ""]
        for f in files:
            out += [(ROOT / f).read_text(encoding="utf-8").rstrip(), ""]
    return "\n".join(out).rstrip() + "\n"


# The Android app (plan 17 step 6, apps/android): the same C library's parts and the Gradle dependencies of its release
# build (gradle :app:dependencies --configuration releaseRuntimeClasspath; every one's license read from its POM, all
# Apache-2.0, MIT or BSD-3-Clause, 2026-12-18), the texts kept in apps/android/licenses (from the pinned versions)
ANDROID_OUT = ROOT / "apps/android/app/src/main/assets/THIRD-PARTY-LICENSES.txt"
ANDROID_LIBS = [
    ("AndroidX (Jetpack Compose, Material 3, Activity, Lifecycle, Navigation 3, Core, CameraX, AppCompat and the libraries"
     " they use)", "the screens and the system's interfaces (Apache-2.0)", ["apps/android/licenses/apache-2.0.txt"]),
    ("CameraX core", "the camera for pairing by QR code (Apache-2.0 and BSD-3-Clause parts)", ["apps/android/licenses/camera-core.txt"]),
    ("Kotlin, kotlinx.coroutines, kotlinx.collections.immutable, JetBrains Compose Multiplatform, JetBrains markdown",
     "the language's libraries and Markdown parsing (Apache-2.0)", ["apps/android/licenses/apache-2.0.txt"]),
    ("multiplatform-markdown-renderer", "Markdown in the conversation (mikepenz, 0.46.0)", ["apps/android/licenses/markdown-renderer.txt"]),
    ("termlib", "the terminal (connectbot/termlib 0.4.0)", ["apps/android/licenses/termlib.txt"]),
    ("libvterm", "in termlib", ["apps/android/licenses/libvterm.txt"]),
    ("ZXing", "reading the QR code (zxing core 3.5.4)", ["apps/android/licenses/zxing.txt"]),
    ("Guava, Dagger, Error Prone annotations, AutoValue annotations, J2ObjC annotations, JSpecify, javax.inject",
     "used by CameraX and termlib (Apache-2.0)", ["apps/android/licenses/apache-2.0.txt"]),
    ("SLF4J API", "used by termlib (2.0.20)", ["apps/android/licenses/slf4j.txt"]),
    ("Checker Framework qualifiers", "used by Guava (checker-qual 3.43.0)", ["apps/android/licenses/checker-qual.txt"]),
]


def build_android():
    parts = [p for p in PARTS if p[0] in IOS_C] + [KIT] + ANDROID_LIBS
    out = ["Third-party software in YCode for Android",
           "",
           "YCode is licensed under the Apache License 2.0. It includes the works below; their licenses apply to those",
           "parts. Generated by tools/gen-third-party-licenses.py; do not edit.",
           ""]
    out += [f"  - {name}: {what}" for name, what, _ in parts]
    out += ["", "=" * 78, "YCode's NOTICE", "=" * 78, "", (ROOT / "NOTICE").read_text(encoding="utf-8").rstrip(), ""]
    seen = set()
    for name, what, files in parts:
        out += ["", "=" * 78, name, "=" * 78, ""]
        for f in files:
            if f in seen:   # (the Apache License once; later parts under it point back)
                out += ["(The Apache License 2.0, as above.)", ""]
                continue
            if f.endswith("apache-2.0.txt"):
                seen.add(f)
            out += [(ROOT / f).read_text(encoding="utf-8").rstrip(), ""]
    return "\n".join(out).rstrip() + "\n"


def main():
    if (ROOT / "apps/ios").is_dir():
        ios = build_ios()
        if "--check" in sys.argv:
            if not IOS_OUT.exists() or IOS_OUT.read_text(encoding="utf-8") != ios:
                print("apps/ios's THIRD-PARTY-LICENSES.txt is out of date: run tools/gen-third-party-licenses.py")
                return 1
        else:
            IOS_OUT.write_text(ios, encoding="utf-8")
    if (ROOT / "apps/android").is_dir():
        android = build_android()
        if "--check" in sys.argv:
            if not ANDROID_OUT.exists() or ANDROID_OUT.read_text(encoding="utf-8") != android:
                print("apps/android's THIRD-PARTY-LICENSES.txt is out of date: run tools/gen-third-party-licenses.py")
                return 1
        else:
            ANDROID_OUT.write_text(android, encoding="utf-8")
    text = build()
    if "--check" in sys.argv:
        if not OUT.exists() or OUT.read_text(encoding="utf-8") != text:
            print("THIRD-PARTY-LICENSES.txt is out of date: run tools/gen-third-party-licenses.py")
            return 1
        return 0
    OUT.write_text(text, encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main())
