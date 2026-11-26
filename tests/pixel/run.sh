#!/bin/bash
# Pixel alignment with Winc (research/ycode-ade-设计.html, section 8): ycode is
# driven into the state of one of Winc's offscreen snapshots (same 1280x820 at
# 2x, same sample folder), shot, and compared with tools/pixdiff region by
# region: L1 geometry and L2 color exact, L3 edges within bounds.
#
#   tests/pixel/run.sh [scene ...]     scenes: tabs (default: all)
#
# References: tests/pixel/ref/<scene>-<dark|light>.png, from Winc's
#   WINC_SNAPSHOT_DIR=<dir> cargo test -p winc-app --lib snapshot::shots -- --ignored
# (Winc: https://github.com/DEEIX-AI/Winc, Apache-2.0). Diff images go to
# $YCODE_PIXEL_OUT (default build/pixel): blue L1, red L2, yellow L3.
# Each run starts one hidden ycode with the mock agent; no model is used.
set -u
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
BIN=${YCODE_BIN:-$ROOT/build/ycode}
PIXDIFF=${PIXDIFF:-$ROOT/build/pixdiff}
OUT=${YCODE_PIXEL_OUT:-$ROOT/build/pixel}
REF=$ROOT/tests/pixel/ref
SCENES=("$@")
[ ${#SCENES[@]} -eq 0 ] && SCENES=(tabs)
mkdir -p "$OUT"
fail=0

# Winc's sample_folder (snapshot/mod.rs), then what the scene adds
sample() {
    local dir=$1
    rm -rf "$dir"; mkdir -p "$dir/src"
    local code=$'fn main() {\n    println!("hello");\n}\n'
    for f in a.txt img_CubLwUlc3Adg-NoCRm7Qz2Kp.txt img_WNoiTOenBOrb4lcV1xYt8.json short.rs Cargo.toml Dockerfile src/main.rs; do
        printf '%s' "$code" > "$dir/$f"
    done
    printf '\x01\x00\x02\x03' > "$dir/data.bin"
}

scene_tabs() {
    local dir=$1
    sample "$dir"
    for f in .gitignore AGENTS.md 00d8067972d4c1e0a6b3f2e987157b5e-a patch.js src/editor/mod.rs src/render/mod.rs; do
        mkdir -p "$dir/$(dirname "$f")"; printf 'x\n' > "$dir/$f"
    done
}

# regions in pixels (2x): name:x,y,w,h
regions_tabs() {
    echo "frame-top:0,0,2560,12 frame-left:0,0,12,1640 frame-gap:594,0,12,1588 frame-right:2548,0,12,1640"
    echo "sidebar-topbar:12,12,582,80 sidebar-context:12,92,582,64 tree:12,156,582,960"
    echo "main-topbar:606,12,1942,80 editor:606,92,1942,1484 status:0,1588,2560,52"
}

for scene in "${SCENES[@]}"; do
    for theme in dark light; do
        ref=$REF/$scene-$theme.png
        [ -f "$ref" ] || { echo "skip  $scene-$theme (no reference at $ref)"; continue; }
        work=$(mktemp -d "${TMPDIR:-/tmp}/ycode-pixel.XXXXXX")
        proj=$work/$( [ "$scene" = tabs ] && echo tabs-shot || echo "$scene" )
        "scene_$scene" "$proj"
        mkdir -p "$work/data" "$work/shots"
        printf '[{"id":"mock","name":"Mock agent","command":"python3","args":["-I","%s/tests/mock_acp.py"]}]' "$ROOT" > "$work/data/agents.json"
        dark=(); [ $theme = dark ] && dark=(YCODE_DARK=1)
        out=$(env ${dark[@]+"${dark[@]}"} YCODE_AGENT=mock YCODE_SELFTEST="$proj" YCODE_DATA_DIR="$work/data" YCODE_SHOT_DIR="$work/shots" \
              YCODE_WINDOW=1280x820 YCODE_SELFTEST_PIXEL=$scene "$BIN" 2>&1)
        shot=$work/shots/pixel-$scene.png
        if [ ! -f "$shot" ]; then echo "FAIL  $scene-$theme: no shot"; grep "selftest" <<<"$out" | tail -3; fail=1; rm -rf "$work"; continue; fi
        cp "$shot" "$OUT/$scene-$theme.png"
        args=(); for r in $("regions_$scene"); do args+=(-r "$r"); done
        echo "== $scene-$theme"
        "$PIXDIFF" "$ref" "$shot" -o "$OUT/$scene-$theme-diff.png" "${args[@]}" || fail=1
        rm -rf "$work"
    done
done
exit $fail
