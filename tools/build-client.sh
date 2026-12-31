#!/bin/bash
# Builds the phone apps' library (plan 17 step 3, docs/mobile.md "交叉构建"): ycode_client and the remote desktop's and the
# files' engine (third_party/yremote-kit over libyremote), with what both link (libnpf with its mbedTLS and AnLiu, libuv,
# yyjson, ybase, zstd, Monocypher), in one build and merged into one static library for each system: every library is in
# the app once. The work is yremote-kit's tools/build-engine.sh, which stops when a symbol is in it twice.
#
#   tools/build-client.sh [ios] [android] [--debug]     (none: both)
#
#   build-client/out/YcodeClient.xcframework    iOS 17+, the device (arm64) and the simulator (arm64); two Swift modules:
#                                               `import YcodeClient` (include/ycode_client.h), `import YRemoteEngine`
#   build-client/out/android/<abi>/libyremote_engine.a   arm64-v8a and x86_64, API 26: both, by the name the kit looks for
#
# The NDK: $ANDROID_NDK_HOME, else the newest under $ANDROID_HOME/ndk or Homebrew's android-commandlinetools.
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
B=$ROOT/build-client
KIT=$ROOT/third_party/yremote-kit
for a in "$@"; do
    case $a in
    ios|android|--debug) ;;
    *) echo "usage: tools/build-client.sh [ios] [android] [--debug]" >&2; exit 2 ;;
    esac
done
[ -f "$KIT/tools/build-engine.sh" ] || { echo "build-client: no third_party/yremote-kit (git submodule update --init)" >&2; exit 1; }
# (what this script made before the engine was in it: it would be merged in again)
rm -f "$B"/*/libycode_client_all.a "$B"/out/android/*/libycode_client.a
"$KIT/tools/build-engine.sh" --source "$ROOT" --target ycode_client --target yremote_kit --out "$B" \
    --name YcodeClient --module YcodeClient="$ROOT/include/ycode_client.h" "$@"
echo "build-client: done ($B/out)"
