#!/bin/bash
# Compile-checks ycode's own sources for Windows and Linux with tools/zig (no linking).
# Every .c under src/ is checked; the per-platform ones (src/os/*_win.c, *_posix.c, ...) only
# for their own platform.
cd "$(dirname "$0")/.."
Z=$(ls -d tools/zig-*-0.17.*/zig | head -1)
INC=(-Isrc -Ithird_party/libuv/include -Ithird_party/yyjson/src -Ithird_party/sqlite -Ithird_party/zstd -Ithird_party/monocypher -Ithird_party/cui/include -Ithird_party/libghostty-vt/include
     -Ithird_party/wuffs -Ithird_party/cui/third_party -DGHOSTTY_STATIC)
COMMON=()
while IFS= read -r f; do
    case $f in src/os/*_posix.c|src/os/*_win.c|src/os/*_mac.c|src/os/*_x11.c|src/os/*_fc.c|src/os/*_other.c|src/os/win32.c) ;; *) COMMON+=("$f") ;; esac
done < <(find src -name '*.c' | sort)
status=0
check() {   # 8 files at a time (T4: the quick check in about a minute); zig's own notes left out
    local target=$1; shift
    local out
    out=$(printf '%s\n' "$@" | xargs -P 8 -n 1 "$Z" cc -target "$target" -std=c99 -D_GNU_SOURCE -fsyntax-only -Wall -Wno-unused-parameter "${INC[@]}" 2>&1 \
          | grep -E "error|warning:" | grep -v "unused during compilation\|failed to rename")
    if [ -n "$out" ]; then echo "$out"; status=1; fi
}
echo "== windows"; check x86_64-windows-gnu "${COMMON[@]}" src/os/*_win.c src/os/win32.c
# wake_x11.c is left out: Zig has no X11 headers
echo "== linux";   check x86_64-linux-gnu "${COMMON[@]}" src/os/*_posix.c src/os/*_fc.c src/os/*_other.c
exit $status
