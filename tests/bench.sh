#!/bin/bash
# The performance budgets of the design (research/ycode-ade-设计.html, 15), measured
# in a Release build driven like the self tests (src/ui/test/bench.c), with the window
# hidden. Each line: ok or OVER, the measure, the budget. Exit 1 when one is over.
#   tests/bench.sh            all of them
#   tests/bench.sh scroll     some of them: start restore memory scroll type chat open size maxterm maxpanel
# The 1 GB file is made once in the bench's work folder (about 5 s) and removed after.
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd)
B="$ROOT/build-bench"
WORK=$(mktemp -d "${TMPDIR:-/tmp}/ycode-bench.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
cmake -S "$ROOT" -B "$B" -DCMAKE_BUILD_TYPE=Release >/dev/null && cmake --build "$B" -j8 --target ycode >/dev/null || { echo "build failed"; exit 1; }
BIN="$B/ycode"
WANT=("$@")
[ ${#WANT[@]} -eq 0 ] && WANT=(start restore memory scroll type chat open size maxterm maxpanel)
over=0

mkdir -p "$WORK/proj/src" "$WORK/data" "$WORK/shots"
(cd "$WORK/proj" && printf '# bench\n' > README.md && cp "$ROOT/third_party/sqlite/sqlite3.c" src/sqlite3.c &&
    python3 -I -c "import sys; open(sys.argv[1], 'w').write(''.join('line %d of a file of a hundred thousand lines\n' % (i + 1) for i in range(100000)))" src/lines.txt &&
    for i in 1 2 3 4 5; do printf 'int f%d(void) { return %d; }\n' $i $i > src/tab$i.c; done &&
    git init -q && git add . && git -c user.email=b@b -c user.name=b commit -qm bench)
printf '[{"id":"mock","name":"Mock agent","command":"python3","args":["-I","%s/tests/mock_acp.py"]}]' "$ROOT" > "$WORK/data/agents.json"

run() {   # run VAR=value ...: the bench's line for it
    env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 "$@" "$BIN" 2>&1 | grep "^bench: "
}

check() {   # check name value budget unit
    local name=$1 value=$2 budget=$3 unit=$4
    if [ -z "$value" ]; then echo "FAIL  $name: no measure"; over=1; return; fi
    if awk "BEGIN { exit !($value <= $budget) }"; then printf "ok    %-8s %8s %s  (budget %s)\n" "$name" "$value" "$unit" "$budget"
    else printf "OVER  %-8s %8s %s  (budget %s)\n" "$name" "$value" "$unit" "$budget"; over=1; fi
}

value_of() { sed -n "s/^bench: $1 \([0-9.]*\) .*/\1/p" <<<"$2" | head -1; }

# a first run: the thread, then five file tabs for the start to restore
env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" "$BIN" >/dev/null 2>&1
for i in 1 2 3 4 5; do run YCODE_SELFTEST_FILE=src/tab$i.c >/dev/null; done

for w in "${WANT[@]}"; do
    case $w in
    start)   # the median of three: the window's creation (AppKit, the GL context) varies by tens of ms
        vals=$(for k in 1 2 3; do value_of start "$(run YCODE_BENCH=start)"; done | sort -n)
        check start "$(sed -n 2p <<<"$vals")" 200 ms
        out=$(run YCODE_BENCH=start); sed -n 's/^bench: start-\([a-z]*\) \([0-9]*\) ms/      \1 \2 ms/p' <<<"$out" ;;
    restore)   # a restart: what the restored window shows (tree, file, chat, git, agents) in after its first frame
        out=$(run YCODE_BENCH=restore); check restore "$(value_of restore-late "$out")" 50 "ms after the first frame"
        sed -n 's/^bench: restore-\([a-z-]*\) \([0-9]*\) ms (.*frame \([0-9]*\))/      \1 \2 ms, frame \3/p' <<<"$out" ;;
    maxterm|maxpanel)   # maximized and restored 16 times, a terminal with 40,000 lines in it: the time between frames
        out=$(run YCODE_BENCH=$w YCODE_BENCH_TERM=1 YCODE_SELFTEST_TIMEOUT=120 YCODE_SELFTEST_FILE=src/sqlite3.c)
        check "$w" "$(value_of "$w-gap" "$out")" 20 "ms between frames, p95"; sed 's/^bench: /      /' <<<"$out" ;;
    memory) out=$(run YCODE_BENCH=memory YCODE_SELFTEST_FILE=src/lines.txt); check memory "$(value_of memory "$out")" 150 MB ;;
    scroll) out=$(run YCODE_BENCH=scroll YCODE_SELFTEST_FILE=src/sqlite3.c); check scroll "$(value_of scroll "$out")" 2 "ms p95"; sed 's/^bench: /      /' <<<"$out" ;;
    type)   out=$(run YCODE_BENCH=type YCODE_SELFTEST_FILE=src/sqlite3.c); check type "$(value_of type "$out")" 4 "ms p95"; sed 's/^bench: /      /' <<<"$out" ;;
    chat)   # a thread of 10,000 items (design 15, step 5), in a copy of the data dir: opened, then scrolled
        rm -rf "$WORK/data-chat" && cp -R "$WORK/data" "$WORK/data-chat"
        python3 -I "$ROOT/research/bench/history/inflate.py" "$WORK/data-chat/state.sqlite" 1 10000
        out=$(run YCODE_DATA_DIR="$WORK/data-chat" YCODE_SELFTEST_TIMEOUT=300 YCODE_BENCH=thread YCODE_SELFTEST_FILE=src/tab1.c)
        check chat "$(value_of thread-scroll "$out")" 4 "ms p95"
        check chat-open "$(value_of thread-open "$out")" 50 ms
        sed 's/^bench: /      /' <<<"$out" ;;
    open)
        python3 -I -c "
import sys
line = 'x' * 79 + '\n'
with open(sys.argv[1], 'w') as f:
    for _ in range(1 << 10): f.write(line * (1 << 14))" "$WORK/proj/huge.log"
        out=$(run YCODE_BENCH=open YCODE_SELFTEST_FILE=huge.log); check open "$(value_of open "$out")" 300 ms
        rm -f "$WORK/proj/huge.log" ;;
    size)
        "$ROOT/tools/package-macos.sh" >/dev/null 2>&1 || true
        if [ -d "$ROOT/build-release/ycode.app" ]; then
            kb=$(du -sk "$ROOT/build-release/ycode.app" | cut -f1)
            check size "$(awk "BEGIN { printf \"%.1f\", $kb / 1024 }")" 6 MB
        else echo "FAIL  size: no app (tools/package-macos.sh)"; over=1; fi ;;
    *) echo "unknown: $w"; over=1 ;;
    esac
done
exit $over
