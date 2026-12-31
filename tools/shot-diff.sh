#!/bin/bash
# Batch 14 (docs/plans/14-layout-dock.md): the window's frame in A and C, pictured at rest by the self test
# LAYOUTSHOTS at three window sizes, compared byte for byte before and after a layout refactor.
#
#   tools/shot-diff.sh capture <dir> [path/to/ycode]   pictures into <dir>/<size>/*.png (a mock agent, a fresh data dir)
#   tools/shot-diff.sh compare <a> <b>                 every picture of <a> the same in <b>; a difference image per
#                                                      differing one in <b>/diff/ (when Python has PIL)
# The exit status is 0 when nothing differs (compare) or every picture was written (capture).
set -u
export YCODE_HIDDEN=${YCODE_HIDDEN:-1}   # nothing on this computer's screen (tests/run.sh, tests/offscreen.sh)
ROOT=$(cd "$(dirname "$0")/.." && pwd)
PY=${YCODE_TEST_PYTHON:-python3}
SIZES=${YCODE_SHOT_SIZES:-"1400x900 1100x600 900x700"}
WANT=11   # LAYOUTSHOTS' pictures

capture() {
    local out=$1 bin=${2:-$ROOT/build/ycode} work size log
    work=$(mktemp -d "${TMPDIR:-/tmp}/ycode-shots.XXXXXX")
    for size in $SIZES; do
        rm -rf "$work/proj" "$work/data" && mkdir -p "$work/proj/src" "$work/data" "$out/$size"
        (cd "$work/proj" && printf '# demo\n' > README.md && printf 'int main(void) { return 0; }\n' > src/main.c &&
            git init -q && git add . && git -c user.email=t@t -c user.name=t commit -qm init)
        printf '[{"id":"mock","name":"Mock agent","command":"%s","args":["-I","%s/tests/mock_acp.py"]}]' "$PY" "$ROOT" > "$work/data/agents.json"
        log=$(env YCODE_AGENT=mock YCODE_SELFTEST="$work/proj" YCODE_DATA_DIR="$work/data" YCODE_SHOT_DIR="$out/$size" \
              YCODE_WORKTREES_DIR="$work/worktrees" YCODE_TRASH_DIR="$work/trash" YCODE_NO_TRAY=1 YCODE_SELFTEST_TIMEOUT=180 \
              YCODE_WINDOW="$size" YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_LAYOUTSHOTS=1 "$bin" 2>&1)
        if ! grep -q "selftest: layoutshots shots=$WANT" <<<"$log" || ! grep -q "selftest: passed" <<<"$log"; then
            echo "FAIL  capture at $size"; grep "selftest\|Sanitizer\|ERROR" <<<"$log" | tail -5; rm -rf "$work"; return 1
        fi
        echo "ok    $size: $(ls "$out/$size"/ls-*.png | wc -l | tr -d ' ') pictures"
    done
    rm -rf "$work"
}

compare() {
    local a=$1 b=$2 bad=0 n=0 f rel
    while IFS= read -r f; do
        rel=${f#"$a"/}
        n=$((n + 1))
        if [ ! -f "$b/$rel" ]; then echo "MISSING $rel"; bad=1; continue; fi
        if ! cmp -s "$f" "$b/$rel"; then
            echo "DIFFERS $rel"; bad=1
            mkdir -p "$b/diff"
            "$PY" -I - "$f" "$b/$rel" "$b/diff/$(tr / _ <<<"$rel")" <<'EOF' 2>/dev/null || true
import sys
from PIL import Image, ImageChops
a, b = Image.open(sys.argv[1]).convert("RGB"), Image.open(sys.argv[2]).convert("RGB")
if a.size != b.size:
    print("        sizes", a.size, b.size); sys.exit()
d = ImageChops.difference(a, b)
box = d.getbbox()
print("        differs in", box)
d.point(lambda v: 255 if v else 0).save(sys.argv[3])
EOF
        fi
    done < <(find "$a" -name 'ls-*.png' -not -path '*/diff/*' | sort)
    [ "$n" -gt 0 ] || { echo "no pictures in $a"; return 1; }
    [ $bad = 0 ] && echo "ok    $n pictures the same"
    return $bad
}

case "${1:-}" in
capture) [ $# -ge 2 ] || { echo "usage: $0 capture <dir> [ycode]"; exit 2; }; capture "$2" "${3:-}" ;;
compare) [ $# -eq 3 ] || { echo "usage: $0 compare <a> <b>"; exit 2; }; compare "$2" "$3" ;;
*) sed -n '2,9p' "$0"; exit 2 ;;
esac
