#!/usr/bin/env bash
# Copies what the website prototype shows (research/site-prototype/index.html, local) from tools/site/media.sh's output:
# the videos as made (H.264, AV1, poster), the pictures as 1600-wide JPEG.
#
#   tools/site/prototype-assets.sh [--lang zh] [--media tmp/site-media] [--to research/site-prototype/media/<lang>]
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
LANG_P=zh
MEDIA="$ROOT/tmp/site-media"
TO=""
while [ $# -gt 0 ]; do
    case $1 in --lang) LANG_P=$2; shift 2 ;; --media) MEDIA=$2; shift 2 ;; --to) TO=$2; shift 2 ;; *) exit 2 ;; esac
done
D="$MEDIA/$LANG_P/dark"; L="$MEDIA/$LANG_P/light"; TO=${TO:-$ROOT/research/site-prototype/media/$LANG_P}
mkdir -p "$TO"
for v in turn-video dock-video dock-bottom-video checkpoint-video annotate-video layouts-video long-scroll; do
    for ext in mp4 av1.mp4 jpg; do [ -f "$D/$v.$ext" ] && cp "$D/$v.$ext" "$TO/"; done
done
pic() { [ -f "$1" ] && sips -s format jpeg -s formatOptions 84 -Z 1600 "$1" --out "$TO/$2.jpg" > /dev/null; }
for p in layout-a layout-c layout-bench worktree-thread editor-markdown editor-split terminal git-view bot usage palette turn-diff annotate; do
    pic "$D/$p.png" "$p"
done
pic "$L/layout-c.png" layout-c-light
pic "$D/themes-wall.png" themes-wall
du -sh "$TO" | sed 's/^/prototype-assets: /'
