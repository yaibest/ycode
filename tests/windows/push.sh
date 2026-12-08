#!/bin/bash
# On the Mac: the source tree to 102windev's ~/ycode (its build folder kept), then built there (docs/platform.md).
# COPYFILE_DISABLE: no AppleDouble "._*" files (macOS tar adds them; the unit tests' glob would take ._main.c).
set -e
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
OUT=${TMPDIR:-/tmp}/ycode-win.tgz
cd "$ROOT"
COPYFILE_DISABLE=1 tar czf "$OUT" --exclude='./build' --exclude='./build-*' --exclude='./build_*' --exclude='./tmp' --exclude='./sources' \
    --exclude='./.git' --exclude='./research' --exclude='./.codegraph' --exclude='./.worktrees' --exclude='./tools/ghostty' --exclude='./tools/zig-*' .
scp -q "$OUT" 102windev:yc.tgz
ssh 102windev "tar xzf yc.tgz -C ycode"
# tar keeps the Mac's times: a file changed after the last build there but older than its object (built from the copy
# before) would not be compiled again (MSBuild compares times). The files changed since the last push are touched there.
STAMP="$ROOT/tmp/.win-pushed"
if [ -f "$STAMP" ]; then
    # (the list goes as a file: hundreds of names overflow cmd's 8 KB command line)
    find src tests third_party packaging tools CMakeLists.txt -type f -newer "$STAMP" 2>/dev/null | grep -v '/\._' > "$OUT.changed" || true
    if [ -s "$OUT.changed" ]; then
        scp -q "$OUT.changed" 102windev:ycode/.win-changed
        ssh 102windev "\"C:\\Program Files\\Git\\usr\\bin\\bash.exe\" -lc \"cd ~/ycode && xargs -d '\\n' touch < .win-changed && rm .win-changed\""
    fi
fi
mkdir -p "$ROOT/tmp" && touch "$STAMP"
# research/ stays here, but for the long-thread check's history builder
ssh 102windev "mkdir ycode\\research\\bench\\history 2>nul & exit 0"; scp -q research/bench/history/*.py 102windev:ycode/research/bench/history/
[ "${1:-}" = --no-build ] || ssh 102windev "cd ycode && cmake --build build --config Debug -j 8" | grep -E " error |error C|LNK" || true
