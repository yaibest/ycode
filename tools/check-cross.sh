#!/bin/bash
# Compile-checks ycode's own sources for Windows and Linux with tools/zig (no linking).
# Every .c under src/ is checked (ybase's own, third_party/ybase/src, by its tools/check-cross.sh). The unit tests (tests/unit/) too, for errors only (their warnings are not kept to): they are
# built on Windows as well, and a POSIX call there (setenv; 2026-12-10) broke the MSVC build unseen.
cd "$(dirname "$0")/.."
Z=$(ls -d tools/zig-*-0.17.*/zig | head -1)
[ -x "$Z" ] || { echo "no Zig in tools/zig-*-0.17.*: nothing was checked (a worktree: link the main checkout's there)"; exit 1; }
INC=(-Isrc -Ithird_party/ybase/src -Ithird_party/yagent/src -Iinclude -Ithird_party/libuv/include -Ithird_party/yyjson/src -Ithird_party/sqlite -Ithird_party/zstd -Ithird_party/xz-embedded/src -Ithird_party/monocypher -Ithird_party/qrcodegen -Ithird_party/cui/include -Ithird_party/ykit/include -Ithird_party/libghostty-vt/include
     -Ithird_party/wuffs -Ithird_party/cui/third_party -Ithird_party/libnpf/include -Ithird_party/libyremote/src -Ithird_party/libyremote/third_party/opus/include -DYC_HAVE_DESK -DYCODE_NPF -DGHOSTTY_STATIC -Itests/unit -DYCODE_SOURCE_DIR='"."' -DYCODE_VERSION_TEXT='"0.0.0"' -DYCODE_COMMIT_TEXT='"0"')   # (the version: CMake's defines)
COMMON=()
while IFS= read -r f; do
    case $f in src/os/*_posix.c|src/os/*_win.c|src/os/*_mac.c|src/os/*_x11.c|src/os/*_fc.c|src/os/*_other.c|src/os/win32.c) ;; *) COMMON+=("$f") ;; esac
done < <(find src third_party/ykit/src/editor -name '*.c' | sort)   # (and YKit's editor, ycode's own until batch 18 step 4.5)
status=0
UNIT=($(find tests/unit -maxdepth 1 -name '*.c' | sort))   # (not tests/unit/data's samples)
check() {   # 8 files at a time (T4: the quick check in about a minute); zig's own notes left out. ONLY_ERRORS=1: no warnings
    local target=$1; shift
    local out want="error|warning:"
    [ -n "${ONLY_ERRORS:-}" ] && want="error"
    out=$(printf '%s\n' "$@" | xargs -P 8 -n 1 "$Z" cc -target "$target" -std=c99 -D_GNU_SOURCE -fsyntax-only -Wall -Wno-unused-parameter "${INC[@]}" 2>&1 \
          | grep -E "$want" | grep -v "unused during compilation\|failed to rename")
    if [ -n "$out" ]; then echo "$out"; status=1; fi
}
echo "== windows"; check x86_64-windows-gnu "${COMMON[@]}"
ONLY_ERRORS=1 check x86_64-windows-gnu "${UNIT[@]}"
# wake_x11.c is left out: Zig has no X11 headers
echo "== linux";   check x86_64-linux-gnu "${COMMON[@]}"
ONLY_ERRORS=1 check x86_64-linux-gnu "${UNIT[@]}"
exit $status
