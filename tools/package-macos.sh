#!/bin/sh
# Builds a Release YCode.app (build-release/dist/YCode.app: the executable inside is still ycode); with --dmg also the
# disk image people install it from (build-release/ycode-<version>-macos-<arch>.dmg: the app and a link to /Applications);
# with --zip the app alone, zipped (build-release/ycode-<version>-macos-<arch>.zip: what the in-app update downloads and
# puts in place of the app; ditto keeps the signature). <version> is tools/version.sh's (0.3.0-beta.1 for a preview).
#
# Signs the app with this Mac's own "ycode dev" certificate when tools/make-dev-cert.sh made one (the same
# signature every build, so macOS keeps the permissions given to the app), else ad hoc (the system forgets them
# with each build; Gatekeeper blocks either on other Macs). With
#   YCODE_SIGN_ID="Developer ID Application: ..."  it signs the app (hardened runtime) and the disk image,
#   YCODE_NOTARY_PROFILE=<keychain profile>        it also notarizes and staples (xcrun notarytool): the disk image
#                                                  with --dmg, else the app.
set -eu
DMG=0
ZIP=0
for a in "$@"; do
    case $a in
        --dmg) DMG=1 ;;
        --zip) ZIP=1 ;;
        *) echo "usage: $0 [--dmg] [--zip]" >&2; exit 2 ;;
    esac
done
ROOT=$(cd "$(dirname "$0")/.." && pwd)
B="$ROOT/build-release"
# T5: people's build has no self tests in it; YCODE_PACKAGE_SELFTEST=1 packages one that has, in a folder of its own
# (build-release-test/dist/YCode.app: tools/test-update.sh drives the app itself)
TESTS=OFF
[ -z "${YCODE_PACKAGE_SELFTEST:-}" ] || { TESTS=ON; B="$ROOT/build-release-test"; }
cmake -S "$ROOT" -B "$B" -DCMAKE_BUILD_TYPE=Release -DYCODE_MACOS_BUNDLE=ON -DYCODE_SELFTEST=$TESTS >/dev/null
cmake --build "$B" -j8
BUILT="$B/ycode.app"   # what CMake makes (its bundle is named after the target)
rm -rf "$BUILT/Contents/Frameworks/grammars"   # left by builds from before the grammars went (tree-sitter)
rm -f "$BUILT/Contents/MacOS/ycode-tray"   # left by builds from before batch 11 (the tray is `ycode --core` now)
# the app people see is YCode.app (its name, 2026-12-10); copied into a folder of its own, not renamed beside the
# build: on a case-insensitive disk (most Macs) ycode.app and YCode.app are the same path
APP="$B/dist/YCode.app"
rm -rf "$B/dist" && mkdir -p "$B/dist"
ditto "$BUILT" "$APP"
# the host build an SSH host gets (docs/remote.md "主机的构建"): not in the app (a window downloads the one its host needs from
# the release, checked against the signed SHA256SUMS); this Mac's ycoded stripped, signed and packed as
# build-release/ycoded-macos-<arch>.xz (tools/pack-hostbuild.sh: xz -9e), a release asset as the Linux ones are. Without
# xz 5.4 here none is made (said): a local package does not need it
MARCH=$(uname -m); [ "$MARCH" = x86_64 ] && MARCH=x64
HOSTBUILD="$B/hostbuild/ycoded"
rm -rf "$B/hostbuild" "$B/ycoded-macos-$MARCH" "$B/ycoded-macos-$MARCH.xz"
if [ -x "$B/ycoded" ]; then
    mkdir -p "$B/hostbuild" && cp "$B/ycoded" "$HOSTBUILD" && strip "$HOSTBUILD"
    if [ -n "${YCODE_SIGN_ID:-}" ]; then codesign --force --options runtime --timestamp --sign "$YCODE_SIGN_ID" "$HOSTBUILD"
    else codesign --force --sign - "$HOSTBUILD"; fi
    if "$ROOT/tools/pack-hostbuild.sh" "$HOSTBUILD" "macos-$MARCH"; then mv "$B/hostbuild/ycoded-macos-$MARCH.xz" "$B/"
    elif [ -n "${CI:-}" ]; then echo "the host build could not be packed" >&2; exit 1
    else echo "no host build packed (tools/pack-hostbuild.sh needs xz 5.4)" >&2; fi
    rm -rf "$B/hostbuild"
fi
notarize() {   # <file to submit>
    xcrun notarytool submit "$1" --keychain-profile "$YCODE_NOTARY_PROFILE" --wait
}
if [ -n "${YCODE_SIGN_ID:-}" ]; then
    codesign --force --options runtime --timestamp --sign "$YCODE_SIGN_ID" "$APP"
    if [ -n "${YCODE_NOTARY_PROFILE:-}" ] && [ $DMG = 0 ]; then
        ditto -c -k --keepParent "$APP" "$B/dist/YCode.zip"
        notarize "$B/dist/YCode.zip"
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
VERSION=$("$ROOT/tools/version.sh")
ARCH=$(lipo -archs "$APP/Contents/MacOS/ycode" | tr ' ' '-')
zip_app() {   # the update's zip, of the app as it is now (stapled when it was notarized)
    Z="$B/ycode-$VERSION-macos-$ARCH.zip"
    rm -f "$Z"
    ditto -c -k --keepParent "$APP" "$Z"
    echo "$Z"
}
if [ $DMG = 0 ]; then
    [ $ZIP = 0 ] || zip_app
    exit 0
fi

# the disk image: a read-only, compressed (UDZO) HFS+ volume named YCode with the app and an Applications link
OUT="$B/ycode-$VERSION-macos-$ARCH.dmg"
STAGE="$B/dmg"
rm -rf "$STAGE" "$OUT"
mkdir -p "$STAGE"
ditto "$APP" "$STAGE/YCode.app"   # ditto keeps the signature's extended attributes and symlinks
ln -s /Applications "$STAGE/Applications"
cp "$ROOT/packaging/icons/macos/AppIcon.icns" "$STAGE/.VolumeIcon.icns"
# the volume's own icon: a read-write image to set the folder flag on, then converted (SetFile ships with the
# command line tools; without it the image just has the generic disk icon)
RW="$B/ycode-rw.dmg"
rm -f "$RW"
hdiutil create -quiet -volname YCode -srcfolder "$STAGE" -fs HFS+ -format UDRW -ov "$RW"
if command -v SetFile >/dev/null 2>&1; then
    MNT=$(mktemp -d "${TMPDIR:-/tmp}/ycode-dmg.XXXXXX")
    hdiutil attach -quiet -nobrowse -noautoopen -mountpoint "$MNT" "$RW"
    SetFile -a C "$MNT" || true
    hdiutil detach -quiet "$MNT"
    rmdir "$MNT" 2>/dev/null || true
fi
hdiutil convert -quiet "$RW" -format UDZO -imagekey zlib-level=9 -o "$OUT"
rm -f "$RW"
rm -rf "$STAGE"
if [ -n "${YCODE_SIGN_ID:-}" ]; then
    codesign --force --timestamp --sign "$YCODE_SIGN_ID" "$OUT"
    if [ -n "${YCODE_NOTARY_PROFILE:-}" ]; then
        notarize "$OUT"
        xcrun stapler staple "$OUT"   # the ticket covers the app inside too
        xcrun stapler staple "$APP" || true   # (and the app's own copy, for the zip: the image's notarization made its ticket)
    fi
fi
hdiutil verify -quiet "$OUT"
echo "$OUT"
[ $ZIP = 0 ] || zip_app
