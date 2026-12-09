#!/usr/bin/env bash
# Records a video of ycode for the website (src/ui/test/record.c, docs/site-media.md):
#
#   tools/site/record.sh <out base> [--fps 30] [--master] -- <command that starts ycode, with its VAR=value arguments>
#   e.g. tools/site/record.sh tmp/v/dock -- tmp/demo-env/run build-rel/ycode YCODE_SCENE=dock-video ...
#
# The app writes raw RGBA frames into a FIFO; ffmpeg encodes them as they come, at half the window's pixels (1440 x 900
# from a 2880 x 1800 window), into <out base>.av1.mp4 (AV1, screen content tools: what the site serves) and
# <out base>.mp4 (H.264, for browsers without AV1), then takes the last frame as <out base>.avif and .jpg (posters).
# --master also keeps <out base>.mov (ProRes HQ, full size) for re-encoding without recording again.
# YCODE_RECORD and YCODE_RECORD_FPS are added to the command's arguments, so a launcher that starts from an empty
# environment (tmp/demo-env/run) still gets them.
set -euo pipefail
[ $# -ge 3 ] || { sed -n 2,13p "$0"; exit 2; }
OUT=$1; shift
FPS=30
MASTER=0
while [ $# -gt 0 ] && [ "$1" != "--" ]; do
    case $1 in --fps) FPS=$2; shift 2 ;; --master) MASTER=1; shift ;; *) echo "record: unknown argument $1" >&2; exit 2 ;; esac
done
shift   # --
command -v ffmpeg >/dev/null || { echo "record: needs ffmpeg (brew install ffmpeg)" >&2; exit 1; }
mkdir -p "$(dirname "$OUT")"
WORK=$(mktemp -d "${TMPDIR:-/tmp}/ycode-rec.XXXXXX")
FIFO="$WORK/frames"
mkfifo "$FIFO"
APP_PID=""
cleanup() { [ -n "$APP_PID" ] && kill "$APP_PID" 2>/dev/null; rm -rf "$WORK"; }
trap cleanup EXIT

"$@" YCODE_RECORD="$FIFO" YCODE_RECORD_FPS="$FPS" > "$WORK/app.log" 2>&1 &
APP_PID=$!
for _ in $(seq 1 600); do   # the app writes the frame size before its first frame (60 s at most)
    [ -s "$FIFO.size" ] && break
    kill -0 "$APP_PID" 2>/dev/null || { echo "record: the app ended before its first frame:" >&2; tail -20 "$WORK/app.log" >&2; exit 1; }
    sleep 0.1
done
[ -s "$FIFO.size" ] || { echo "record: no frame size after 60 s" >&2; exit 1; }
read -r W H RATE < "$FIFO.size"
W2=$(( W / 2 / 2 * 2 )); H2=$(( H / 2 / 2 * 2 ))
half="scale=$W2:$H2:flags=lanczos,format=yuv420p"
maps=(-map "[a]" -c:v libsvtav1 -crf 44 -preset 6 -svtav1-params scm=1 -movflags +faststart "$OUT.av1.mp4"
      -map "[b]" -c:v libx264 -crf 28 -preset slow -tune animation -movflags +faststart "$OUT.mp4")
if [ $MASTER = 1 ]; then   # the master at full size, 4:2:2
    filter="[0]split=3[a0][b0][m0];[a0]$half[a];[b0]$half[b];[m0]format=p210le[m]"
    maps+=(-map "[m]" -c:v prores_videotoolbox -profile:v hq "$OUT.mov")
else
    filter="[0]split=2[a0][b0];[a0]$half[a];[b0]$half[b]"
fi
SVT_LOG=1 ffmpeg -hide_banner -loglevel error -y -f rawvideo -pix_fmt rgba -s "${W}x${H}" -r "$RATE" -i "$FIFO" \
    -filter_complex "$filter" "${maps[@]}"
wait "$APP_PID" || true
APP_PID=""
# posters: the last frame
SVT_LOG=1 ffmpeg -v error -y -sseof -0.1 -i "$OUT.mp4" -frames:v 1 -c:v libsvtav1 -crf 30 -preset 6 "$OUT.avif"
ffmpeg -v error -y -sseof -0.1 -i "$OUT.mp4" -frames:v 1 -q:v 3 "$OUT.jpg"
grep -E "^record:|selftest: (passed|failed)|timeout at step|^scene: (still|no|the)" "$WORK/app.log" || true
