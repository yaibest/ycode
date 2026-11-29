#!/bin/sh
# Builds a Release ycode.app. Signs it with this Mac's own "ycode dev" certificate when tools/make-dev-cert.sh
# made one (the same signature every build, so macOS keeps the permissions given to the app), else ad hoc
# (the system forgets them with each build); with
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
    KC="$HOME/Library/Keychains/ycode-dev.keychain-db"
    DEV=""
    if [ -e "$KC" ]; then
        security unlock-keychain -p ycode-dev "$KC" 2>/dev/null || true   # tools/make-dev-cert.sh's keychain (after a restart it is locked)
        DEV=$(security find-identity -p codesigning "$KC" 2>/dev/null | awk 'index($0, "\"ycode dev\"") { print $2; exit }')
    fi
    if [ -n "$DEV" ]; then
        codesign --force --sign "$DEV" "$APP"   # self-signed: runs here, keeps its permissions across builds
        echo "signed with ycode dev ($DEV)"
    else
        codesign --force --sign - "$APP"   # ad hoc: runs here, Gatekeeper blocks it elsewhere; permissions asked again each build
        echo "signed ad hoc (tools/make-dev-cert.sh: a certificate that keeps permissions across builds)"
    fi
fi
echo "$APP"
