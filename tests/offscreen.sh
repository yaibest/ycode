#!/bin/bash
# Runs a command and says whether anything of it was seen on this computer's screen while it ran (macOS; ycode_winwatch,
# tests/winwatch.m): a window, an icon in the Dock, an item in the menu bar, the keyboard's focus. tests/run.sh watches
# itself; this is for what is run on its own: tools/shot-diff.sh, tests/bench.sh, tools/test-update.sh ...
# Exit: the command's own; 90 when that was 0 and something was seen. Elsewhere than on macOS: the command alone.
# Usage: tests/offscreen.sh <command> [arguments]          WINWATCH=<the program; default build/ycode_winwatch>
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd)
WW=${WINWATCH:-$ROOT/build/ycode_winwatch}
[ -x "$WW" ] || { [ "$(uname)" = Darwin ] && { echo "offscreen: no $WW (cmake --build build --target ycode_winwatch)" >&2; exit 91; }; exec "$@"; }
export YCODE_HIDDEN=${YCODE_HIDDEN:-1}
log=$(mktemp "${TMPDIR:-/tmp}/ycode-winwatch.XXXXXX")
"$WW" "$ROOT/build" "${TMPDIR:-/tmp}" > "$log" 2>&1 & WP=$!
"$@"; rc=$?
kill $WP 2>/dev/null; wait $WP 2>/dev/null
if grep -q "^seen " "$log"; then echo "offscreen: seen on the screen:"; grep "^seen " "$log" | cut -c1-600; [ $rc = 0 ] && rc=90
elif grep -q "^looked [1-9]" "$log"; then echo "offscreen: nothing was seen ($(sed -n 's/^looked \([0-9]* times\).*/\1/p' "$log"))"
else echo "offscreen: the watch did not run"; [ $rc = 0 ] && rc=91; fi
rm -f "$log"
exit $rc
