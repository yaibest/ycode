#!/bin/bash
# Batch 18 step 4 (docs/plans/18-libs.md): a part of the window moved into YKit must draw byte for byte the same. This
# runs self-test scenes with one build and another and compares every picture they take.
#
#   tools/scene-shots.sh <scenes> <out> <ycode A> <ycode B>
#
# <scenes>: one scene a line, "name | VAR=value VAR=value | setup | ignore" (setup: a shell line run in the scene's
# project folder before it starts, may be empty; ignore: "picture:x0,y0,x1,y1 ..." boxes of a picture that change from
# run to run, a turn's seconds, compared outside them (needs Python's PIL); "picture@1100x600:..." a box for that
# window only; # comments). Each scene runs from a fresh project and data folder with the mock
# agent (as tests/run.sh's fresh), once per build, at YCODE_WINDOW (default 1400x900). The pictures go in
# <out>/A/<scene>/ and <out>/B/<scene>/; the exit status is 0 when every picture of A is in B with the same bytes.
set -u
export YCODE_HIDDEN=${YCODE_HIDDEN:-1}   # nothing on this computer's screen (tests/run.sh, tests/offscreen.sh)
ROOT=$(cd "$(dirname "$0")/.." && pwd)
PY=${YCODE_TEST_PYTHON:-python3}
SCENES=$1 OUT=$2 A=$3 B=$4
rm -rf "$OUT" && mkdir -p "$OUT"
run_scene() {   # run_scene <bin> <shots> <env> <setup>
    local bin=$1 shots=$2 envs=$3 setup=$4 work
    work=${TMPDIR:-/tmp}/ycode-scene-work   # (one fixed folder: its path shows in the window, so A and B see the same)
    rm -rf "$work"
    mkdir -p "$work/proj/src" "$work/data" "$work/trash" "$shots"
    (cd "$work/proj" && printf '# demo\n' > README.md && printf 'int main(void) { return 0; }\n' > src/main.c &&
        git init -q && git add . && git -c user.email=t@t -c user.name=t commit -qm init && git config user.email t@t && git config user.name t)
    # (tests/run.sh's mock agents: mock ACP, and mock Claude, Codex and pi through their drivers)
    printf '[{"id":"mock","name":"Mock agent","command":"%s","args":["-I","%s/tests/mock_acp.py"]},{"id":"mock-claude","name":"Mock Claude","command":"%s","args":["-I","%s/tests/mock_claude.py"],"driver":"claude"},{"id":"mock-codex","name":"Mock Codex","command":"%s","args":["-I","%s/tests/mock_codex.py"],"driver":"codex"},{"id":"mock-pi","name":"Mock pi","command":"%s","args":["-I","%s/tests/mock_pi.py"],"driver":"pi"}]' \
        "$PY" "$ROOT" "$PY" "$ROOT" "$PY" "$ROOT" "$PY" "$ROOT" > "$work/data/agents.json"
    export WORK=$work   # (a scene's variables and setup may name it: YCODE_SELFTEST_DOCK=$WORK/dockdirs)
    [ -n "$setup" ] && (cd "$work/proj" && bash -c "$setup")
    # shellcheck disable=SC2086
    env YCODE_AGENT=mock YCODE_SELFTEST="$work/proj" YCODE_DATA_DIR="$work/data" YCODE_SHOT_DIR="$shots" YCODE_TRASH_DIR="$work/trash" \
        YCODE_WORKTREES_DIR="$work/worktrees" YCODE_NO_TRAY=1 YCODE_SELFTEST_TIMEOUT=180 YCODE_WINDOW="${YCODE_WINDOW:-1400x900}" \
        $(eval "echo $envs") "$bin" > "$shots.log" 2>&1
    grep -q "selftest: passed" "$shots.log" || echo "  ($bin: the scene did not pass, see $shots.log)"
    rm -rf "$work"
}
status=0
same_outside() {   # same_outside <a.png> <b.png> <boxes>: the pixels outside the boxes the same
    "$PY" -I - "$1" "$2" "$3" <<'PYEOF'
import sys
from PIL import Image, ImageChops, ImageDraw
a, b = Image.open(sys.argv[1]).convert('RGB'), Image.open(sys.argv[2]).convert('RGB')
if a.size != b.size: sys.exit(1)
d = ImageChops.difference(a, b)
draw = ImageDraw.Draw(d)
for box in sys.argv[3].split():
    draw.rectangle([int(v) for v in box.split(',')], fill=(0, 0, 0))
sys.exit(1 if d.getbbox() else 0)
PYEOF
}
while IFS='|' read -r name envs setup ignore; do
    [[ "$name" =~ ^[[:space:]]*(#|$) ]] && continue   # (comments, before xargs: their quotes are not shell's)
    name=$(echo "$name" | xargs); [ -z "$name" ] && continue
    envs=$(echo "$envs" | xargs); setup=$(echo "$setup" | sed 's/^ *//'); ignore=$(echo "${ignore:-}" | xargs)
    run_scene "$A" "$OUT/A/$name" "$envs" "$setup"
    run_scene "$B" "$OUT/B/$name" "$envs" "$setup"
    n=0; bad=0
    for f in "$OUT/A/$name"/*.png; do
        [ -e "$f" ] || continue
        n=$((n + 1)); g="$OUT/B/$name/$(basename "$f")"
        if [ ! -e "$g" ]; then echo "MISSING $name/$(basename "$f")"; bad=1
        elif ! cmp -s "$f" "$g"; then
            pic=$(basename "$f" .png) boxes=""
            for i in $ignore; do   # "picture:box", or "picture@WxH:box" for that window only
                k=${i%%:*}
                [ "$k" = "$pic" ] || [ "$k" = "$pic@${YCODE_WINDOW:-1400x900}" ] && boxes="$boxes ${i#*:}"
            done
            if [ -n "$boxes" ] && same_outside "$f" "$g" "$boxes"; then echo "same    $name/$pic outside$boxes"
            else echo "DIFFERS $name/$(basename "$f")"; bad=1; fi
        fi
    done
    [ "$bad" = 0 ] && echo "same    $name ($n pictures)" || status=1
done < "$SCENES"
exit $status
