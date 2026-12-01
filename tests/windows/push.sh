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
# research/ stays here, but for the long-thread check's history builder
ssh 102windev "mkdir ycode\\research\\bench\\history 2>nul & exit 0"; scp -q research/bench/history/*.py 102windev:ycode/research/bench/history/
[ "${1:-}" = --no-build ] || ssh 102windev "cd ycode && cmake --build build --config Debug -j 8" | grep -E " error |error C|LNK" || true
