#!/bin/bash
# Builds the phone apps' library (plan 17 step 3, docs/mobile.md "交叉构建"): ycode_client and what it links (libnpf
# with its mbedTLS and AnLiu, libuv, yyjson, zstd, Monocypher) for iOS and Android, each merged into one static library.
#
#   tools/build-client.sh [ios] [android] [--debug]     (none: both)
#
#   build-client/out/YcodeClient.xcframework    iOS 17+, the device (arm64) and the simulator (arm64); the header and a
#                                                module map (Swift: `import YcodeClient`)
#   build-client/out/android/<abi>/libycode_client.a   arm64-v8a and x86_64, API 26; the header in out/android/include
#
# The NDK: $ANDROID_NDK_HOME, else the newest under $ANDROID_HOME/ndk or Homebrew's android-commandlinetools.
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
B=$ROOT/build-client
OUT=$B/out
TYPE=Release
WANT=()
for a in "$@"; do
    case $a in
    ios|android) WANT+=("$a") ;;
    --debug) TYPE=Debug ;;
    *) echo "usage: tools/build-client.sh [ios] [android] [--debug]" >&2; exit 2 ;;
    esac
done
[ ${#WANT[@]} -eq 0 ] && WANT=(ios android)
mkdir -p "$OUT"

# one build: cmake configured for a platform, only ycode_client built, its static libraries merged into one
build_one() {   # build_one <dir> <merge: libtool, or the path of an llvm-ar> <cmake args...>
    local dir=$1 merge=$2; shift 2
    cmake -S "$ROOT" -B "$dir" -DYCODE_CLIENT_ONLY=ON -DCMAKE_BUILD_TYPE=$TYPE "$@" >"$dir.configure.log" 2>&1 \
        || { echo "build-client: configure failed ($dir.configure.log)" >&2; tail -20 "$dir.configure.log" >&2; exit 1; }
    cmake --build "$dir" -j8 --target ycode_client >"$dir.build.log" 2>&1 \
        || { echo "build-client: build failed ($dir.build.log)" >&2; grep -E "error" "$dir.build.log" | head -20 >&2; exit 1; }
    local libs
    libs=$(find "$dir" -name '*.a' -not -name 'libycode_client_all.a' | sort)
    rm -f "$dir/libycode_client_all.a"
    if [ "$merge" = libtool ]; then
        xcrun libtool -static -no_warning_for_no_symbols -o "$dir/libycode_client_all.a" $libs
    else
        # an MRI script's addlib keeps each member whole: objects of one name from two folders do not overwrite each other
        { echo "create $dir/libycode_client_all.a"; for l in $libs; do echo "addlib $l"; done; echo save; echo end; } | "$merge" -M
    fi
}

if [[ " ${WANT[*]} " == *" ios "* ]]; then
    IOS=(-DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_DEPLOYMENT_TARGET=17.0 -DCMAKE_OSX_ARCHITECTURES=arm64)
    for sdk in iphoneos iphonesimulator; do
        echo "== ios $sdk"
        build_one "$B/ios-$sdk" libtool "${IOS[@]}" -DCMAKE_OSX_SYSROOT=$sdk
    done
    HDR=$B/ios-headers && rm -rf "$HDR" && mkdir -p "$HDR"
    cp "$ROOT/include/ycode_client.h" "$HDR/"
    printf 'module YcodeClient {\n    header "ycode_client.h"\n    export *\n}\n' > "$HDR/module.modulemap"
    rm -rf "$OUT/YcodeClient.xcframework"
    xcodebuild -create-xcframework \
        -library "$B/ios-iphoneos/libycode_client_all.a" -headers "$HDR" \
        -library "$B/ios-iphonesimulator/libycode_client_all.a" -headers "$HDR" \
        -output "$OUT/YcodeClient.xcframework" >/dev/null
    for sdk in iphoneos iphonesimulator; do
        printf '   %-16s %s bytes\n' "$sdk" "$(stat -f %z "$B/ios-$sdk/libycode_client_all.a")"
    done
fi

if [[ " ${WANT[*]} " == *" android "* ]]; then
    NDK=${ANDROID_NDK_HOME:-}
    if [ -z "$NDK" ]; then
        for d in "${ANDROID_HOME:-/nonexistent}"/ndk /opt/homebrew/share/android-commandlinetools/ndk "$HOME/Library/Android/sdk/ndk"; do
            [ -d "$d" ] && NDK=$(ls -d "$d"/*/ 2>/dev/null | sort -V | tail -1) && [ -n "$NDK" ] && break
        done
    fi
    NDK=${NDK%/}
    [ -f "$NDK/build/cmake/android.toolchain.cmake" ] || { echo "build-client: no Android NDK (set ANDROID_NDK_HOME)" >&2; exit 1; }
    AR=$(ls "$NDK"/toolchains/llvm/prebuilt/*/bin/llvm-ar | head -1)
    mkdir -p "$OUT/android/include"
    cp "$ROOT/include/ycode_client.h" "$OUT/android/include/"
    for abi in arm64-v8a x86_64; do
        echo "== android $abi"
        build_one "$B/android-$abi" "$AR" -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" -DANDROID_ABI=$abi -DANDROID_PLATFORM=android-26
        mkdir -p "$OUT/android/$abi"
        cp "$B/android-$abi/libycode_client_all.a" "$OUT/android/$abi/libycode_client.a"
        printf '   %-16s %s bytes\n' "$abi" "$(stat -f %z "$OUT/android/$abi/libycode_client.a" 2>/dev/null || stat -c %s "$OUT/android/$abi/libycode_client.a")"
    done
fi
echo "build-client: done ($OUT)"
