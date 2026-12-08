#!/bin/sh
# Builds libghostty-vt as a static library and vendors it into third_party/libghostty-vt.
# Needs only this script's Zig (tools/zig-*); the app build itself never runs Zig.
# Ghostty tag vt-1.0.1 needs Zig 0.17; SIMD is off so no C++ runtime is linked (see CLAUDE.md).
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
ZIG=${ZIG:-$(ls -d "$ROOT"/tools/zig-*-0.17.*/zig 2>/dev/null | head -1)}
SRC=${GHOSTTY_SRC:-$ROOT/tools/ghostty}
TAG=vt-1.0.1
[ -x "$ZIG" ] || { echo "Zig 0.17 not found under tools/ (set ZIG=)"; exit 1; }
if [ ! -d "$SRC/.git" ]; then git clone --filter=blob:none https://github.com/ghostty-org/ghostty.git "$SRC"; fi
git -C "$SRC" fetch --depth=1 origin tag "$TAG"
git -C "$SRC" checkout -q "$TAG"
# usage: build-libghostty-vt.sh [platform]   platform: macos-arm64 macos-x64 linux-x64 linux-arm64 windows-x64
PLAT=${1:-}
if [ -z "$PLAT" ]; then
  case "$(uname -s)-$(uname -m)" in
    Darwin-arm64) PLAT=macos-arm64 ;;
    Darwin-x86_64) PLAT=macos-x64 ;;
    Linux-x86_64) PLAT=linux-x64 ;;
    Linux-aarch64) PLAT=linux-arm64 ;;
    *) echo "unsupported host"; exit 1 ;;
  esac
fi
case "$PLAT" in
  macos-arm64) TARGET=aarch64-macos ;;
  macos-x64) TARGET=x86_64-macos ;;
  linux-x64) TARGET=x86_64-linux-gnu ;;
  linux-arm64) TARGET=aarch64-linux-gnu ;;
  windows-x64) TARGET=x86_64-windows-msvc ;;   # MSVC's ABI: a -gnu build calls MinGW's ___chkstk_ms and its compiler_rt
                                                 # object is one MSVC's linker rejects (LNK1143). Needs the Windows SDK's
                                                 # headers: run it on Windows (Git Bash, Zig for Windows in ZIG=), see docs/platform.md
  *) echo "unknown platform $PLAT"; exit 1 ;;
esac
(cd "$SRC" && rm -rf zig-out && "$ZIG" build -Demit-lib-vt -Doptimize=ReleaseFast -Dsimd=false -Dtarget="$TARGET")
mkdir -p "$ROOT/third_party/libghostty-vt/lib/$PLAT"
rm -rf "$ROOT/third_party/libghostty-vt/include"
cp -R "$SRC/zig-out/include" "$ROOT/third_party/libghostty-vt/include"
cp "$SRC"/zig-out/lib/*ghostty-vt*.a "$SRC"/zig-out/lib/*ghostty-vt*.lib "$ROOT/third_party/libghostty-vt/lib/$PLAT/" 2>/dev/null || true
# Linux: the library is built without libc, so Wuffs' glue (pkg/wuffs/src/main.zig) exports weak stand-ins for
# calloc (always NULL) and free (does nothing) for its *_alloc() helpers. In a static link a weak definition in the
# executable beats glibc's, so every calloc in ycode returned NULL (it aborted at start) and free leaked. Renamed,
# the stand-ins stay with the Wuffs helpers that use them (ycode never calls those) and the rest gets glibc's.
case "$PLAT" in
  linux-*)
    OBJCOPY=$(command -v llvm-objcopy || command -v /opt/homebrew/opt/llvm/bin/llvm-objcopy || command -v objcopy || true)
    [ -n "$OBJCOPY" ] || { echo "needs llvm-objcopy or objcopy (brew install llvm) for linux libraries"; exit 1; }
    "$OBJCOPY" --redefine-sym calloc=ghostty_wuffs_calloc_stub --redefine-sym free=ghostty_wuffs_free_stub \
        "$ROOT/third_party/libghostty-vt/lib/$PLAT/libghostty-vt.a" ;;
esac
cp "$SRC/LICENSE" "$ROOT/third_party/libghostty-vt/LICENSE"
# what the static library also holds (THIRD-PARTY-LICENSES.txt lists them): Zig's compiler_rt and standard library,
# uucode (grapheme and width tables) with the UTF-8 decoder it took from Bjoern Hoehrmann. Wuffs is vendored on its own.
mkdir -p "$ROOT/third_party/libghostty-vt/licenses"
cp "$(dirname "$ZIG")/LICENSE" "$ROOT/third_party/libghostty-vt/licenses/LICENSE-zig"
UU=$(ls -d "$SRC"/zig-pkg/uucode-* 2>/dev/null | head -1)
[ -n "$UU" ] && cp "$UU/LICENSE.md" "$ROOT/third_party/libghostty-vt/licenses/LICENSE-uucode.md"
echo "$TAG $(git -C "$SRC" rev-parse HEAD)" > "$ROOT/third_party/libghostty-vt/VERSION"
echo "vendored libghostty-vt $TAG for $PLAT"
