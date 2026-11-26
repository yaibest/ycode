#!/bin/sh
# Builds a Release ycode.app. Signs it ad hoc by default; with
#   YCODE_SIGN_ID="Developer ID Application: ..."  it signs with hardened runtime,
#   YCODE_NOTARY_PROFILE=<keychain profile>        it also notarizes and staples (xcrun notarytool).
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
B="$ROOT/build-release"
cmake -S "$ROOT" -B "$B" -DCMAKE_BUILD_TYPE=Release -DYCODE_MACOS_BUNDLE=ON >/dev/null
cmake --build "$B" -j8
APP="$B/ycode.app"
rm -rf "$APP/Contents/Frameworks/grammars"   # left by builds from before the grammars went (tree-sitter)
if [ -n "${YCODE_SIGN_ID:-}" ]; then
    codesign --force --options runtime --timestamp --sign "$YCODE_SIGN_ID" "$APP"
    if [ -n "${YCODE_NOTARY_PROFILE:-}" ]; then
        ditto -c -k --keepParent "$APP" "$B/ycode.zip"
        xcrun notarytool submit "$B/ycode.zip" --keychain-profile "$YCODE_NOTARY_PROFILE" --wait
        xcrun stapler staple "$APP"
    fi
else
    codesign --force --sign - "$APP"   # ad hoc: runs here, Gatekeeper blocks it elsewhere
fi
echo "$APP"
