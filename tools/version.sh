#!/bin/sh
# Prints ycode's version as the packages, tags and update manifests name it: CMakeLists.txt's project(... VERSION X.Y.Z)
# and, for a preview, its YCODE_PRERELEASE ("beta.1": 0.3.0-beta.1). --number: X.Y.Z alone (what a platform's own
# version fields take: Info.plist, the Windows version resource). --pkg: as Linux packages want it (0.3.0~beta.1, so
# that a preview sorts before its release in dpkg and rpm).
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
NUM=$(sed -n 's/^project(ycode VERSION \([0-9.]*\).*/\1/p' "$ROOT/CMakeLists.txt")
PRE=$(sed -n 's/^set(YCODE_PRERELEASE "\([0-9A-Za-z.-]*\)").*/\1/p' "$ROOT/CMakeLists.txt")
[ -n "$NUM" ] || { echo "version.sh: no version in CMakeLists.txt" >&2; exit 1; }
case "${1:-}" in
    --number) echo "$NUM" ;;
    --pkg) if [ -n "$PRE" ]; then echo "$NUM~$PRE"; else echo "$NUM"; fi ;;
    "") if [ -n "$PRE" ]; then echo "$NUM-$PRE"; else echo "$NUM"; fi ;;
    *) echo "usage: $0 [--number | --pkg]" >&2; exit 2 ;;
esac
