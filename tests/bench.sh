#!/bin/bash
# The performance budgets of the design (research/ycode-ade-设计.html, 15), measured
# in a Release build driven like the self tests (src/ui/test/bench.c), with the window
# hidden. Each line: ok or OVER, the measure, the budget. Exit 1 when one is over.
#   tests/bench.sh            all of them
#   tests/bench.sh scroll     some of them: start restore memory scroll type chat open size maxterm maxpanel
#   T6 (recorded, no budget yet; not in the default set): tree mention mention-group quickopen difftab gitlist threads mdpreview
#   type-src checkpoint wtcreate contention busy unfocused codeblock tools. The 50,000 file repository they use is made once (about 20 s)
# The 1 GB file is made once in the bench's work folder (about 5 s) and removed after.
set -u
export YCODE_HIDDEN=${YCODE_HIDDEN:-1}   # nothing on this computer's screen (tests/run.sh, tests/offscreen.sh)
ROOT=$(cd "$(dirname "$0")/.." && pwd)
B="$ROOT/build-bench"
WORK=$(mktemp -d "${TMPDIR:-/tmp}/ycode-bench.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
if [ -n "${YCODE_BENCH_BIN:-}" ]; then BIN=$YCODE_BENCH_BIN   # another build measured as it is (a Debug one: what a developer runs); not built here
else
    cmake -S "$ROOT" -B "$B" -DCMAKE_BUILD_TYPE=Release >/dev/null && cmake --build "$B" -j8 --target ycode >/dev/null || { echo "build failed"; exit 1; }
    BIN="$B/ycode"
fi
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

record() {   # record name output: a measure with no budget yet (T6), its lines as they came
    sed 's/^bench: /rec   /' <<<"$2"
    [ -n "$2" ] || { echo "FAIL  $1: no measure"; over=1; }
}

bigrepo() {   # a repository of 50,000 files (500 folders of 100), and a data folder knowing the mock agent; made once
    [ -d "$WORK/bigrepo/.git" ] && return
    mkdir -p "$WORK/bigrepo" "$WORK/data-big"
    python3 -I -c "
import os, sys
r = sys.argv[1]
for d in range(500):
    os.makedirs('%s/m%d' % (r, d), exist_ok=True)
    for f in range(100): open('%s/m%d/f%d.c' % (r, d, f), 'w').write('int f%d_%d(void) { return %d; }\n' % (d, f, f))
open(r + '/README.md', 'w').write('# big\n')" "$WORK/bigrepo"
    (cd "$WORK/bigrepo" && git init -q && git add . && git -c user.email=b@b -c user.name=b commit -qm big)
    cp "$WORK/data/agents.json" "$WORK/data-big/"
    env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/bigrepo" YCODE_DATA_DIR="$WORK/data-big" YCODE_SHOT_DIR="$WORK/shots" "$BIN" >/dev/null 2>&1
}

# a first run: the thread, then five file tabs for the start to restore
env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" "$BIN" >/dev/null 2>&1
for i in 1 2 3 4 5; do run YCODE_SELFTEST_FILE=src/tab$i.c >/dev/null; done

for w in "${WANT[@]}"; do
    case $w in
    start)   # K11: ycode's own part (all but AppKit's window and its first events) has the budget, 40 ms; the whole is recorded.
             # The first events (start-wait) are AppKit's and the window server's: a program of 20 lines with one window and no
             # ycode in it waits as long (12-23: 69-97 ms). The median of three
        own=() all=()
        for k in 1 2 3; do
            o=$(run YCODE_BENCH=start)
            all+=("$(value_of start "$o")")
            own+=("$(awk -v t="$(value_of start "$o")" -v w="$(value_of start-window "$o")" -v e="$(value_of start-wait "$o")" 'BEGIN { printf "%d", t - w - e }')")
            last=$o
        done
        check start-own "$(printf '%s\n' "${own[@]}" | sort -n | sed -n 2p)" 40 "ms (without the window AppKit makes and its first events)"
        printf "rec   start %s ms (the whole, median of three)\n" "$(printf '%s\n' "${all[@]}" | sort -n | sed -n 2p)"
        sed -n 's/^bench: start-\([a-z]*\) \([0-9]*\) ms/      \1 \2 ms/p' <<<"$last" ;;
    restore)   # a restart: what the restored window shows (tree, file, chat, git, agents) in after its first frame
        out=$(run YCODE_BENCH=restore); check restore "$(value_of restore-late "$out")" 50 "ms after the first frame"
        sed -n 's/^bench: restore-\([a-z-]*\) \([0-9]*\) ms (.*frame \([0-9]*\))/      \1 \2 ms, frame \3/p' <<<"$out" ;;
    maxterm|maxpanel)   # maximized and restored 16 times, a terminal with 40,000 lines in it: the time between frames
        out=$(run YCODE_BENCH=$w YCODE_BENCH_TERM=1 YCODE_SELFTEST_TIMEOUT=120 YCODE_SELFTEST_FILE=src/sqlite3.c)
        # SC24: the budget by the screen: its refresh period and a fifth, 1 ms for the measure (60 Hz: 21 ms, 50 Hz: 25 ms)
        hz=$(osascript -l JavaScript -e 'ObjC.import("AppKit"); $.NSScreen.mainScreen.maximumFramesPerSecond' 2>/dev/null)
        [ "${hz:-0}" -gt 0 ] 2>/dev/null || hz=60
        check "$w" "$(value_of "$w-gap" "$out")" "$(awk "BEGIN { printf \"%.1f\", 1000 / $hz * 1.2 + 1 }")" "ms between frames, p95, at $hz Hz"; sed 's/^bench: /      /' <<<"$out" ;;
    memory) out=$(run YCODE_BENCH=memory YCODE_SELFTEST_FILE=src/lines.txt); check memory "$(value_of memory "$out")" 150 MB ;;
    scroll) out=$(run YCODE_BENCH=scroll YCODE_SELFTEST_FILE=src/sqlite3.c); check scroll "$(value_of scroll "$out")" 2 "ms p95"; sed 's/^bench: /      /' <<<"$out" ;;
    type)   out=$(run YCODE_BENCH=type YCODE_SELFTEST_FILE=src/sqlite3.c); check type "$(value_of type "$out")" 4 "ms p95"; sed 's/^bench: /      /' <<<"$out" ;;
    typefind) out=$(run YCODE_BENCH=typefind YCODE_SELFTEST_FILE=src/sqlite3.c); check typefind "$(value_of typefind "$out")" 4 "ms p95 (the find bar open)"; sed 's/^bench: /      /' <<<"$out" ;;
    chat)   # a thread of 10,000 items (design 15, step 5), in a copy of the data dir: opened, then scrolled
        rm -rf "$WORK/data-chat" && cp -R "$WORK/data" "$WORK/data-chat"
        python3 -I "$ROOT/tests/inflate_history.py" "$WORK/data-chat/state.sqlite" 1 10000
        out=$(run YCODE_DATA_DIR="$WORK/data-chat" YCODE_SELFTEST_TIMEOUT=300 YCODE_BENCH=thread YCODE_SELFTEST_FILE=src/tab1.c)
        check chat "$(value_of thread-scroll "$out")" 4 "ms p95"
        check chat-open "$(value_of thread-open "$out")" 50 ms
        sed 's/^bench: /      /' <<<"$out" ;;
    codeblock|tools)   # SC22: a block of 3,000 lines; 200 tool calls, each with its detail opened: scrolled
        rm -rf "$WORK/data-$w" && cp -R "$WORK/data" "$WORK/data-$w"
        if [ "$w" = tools ]; then python3 -I "$ROOT/tests/inflate_history.py" "$WORK/data-$w/state.sqlite" 1 200 tools; v="YCODE_BENCH_TOOLS=1 YCODE_BENCH_STEP=60"
        else python3 -I "$ROOT/tests/inflate_history.py" "$WORK/data-$w/state.sqlite" 1 8 code; v="YCODE_BENCH_STEP=300"; fi
        out=$(run YCODE_DATA_DIR="$WORK/data-$w" YCODE_SELFTEST_TIMEOUT=100 YCODE_BENCH=thread $v YCODE_SELFTEST_FILE=src/tab1.c)
        check "$w" "$(value_of thread-scroll "$out")" 1 "ms p95"
        sed 's/^bench: /      /' <<<"$out" ;;
    open)
        python3 -I -c "
import sys
line = 'x' * 79 + '\n'
with open(sys.argv[1], 'w') as f:
    for _ in range(1 << 10): f.write(line * (1 << 14))" "$WORK/proj/huge.log"
        # the disk's own part said beside it: the file read once through (just written, it may be out of the cache on a
        # machine short of memory), then opened with what the cache keeps
        t=$(python3 -I -c "
import sys, time
t = time.time(); f = open(sys.argv[1], 'rb', buffering=0); b = bytearray(1 << 20)
while f.readinto(b): pass
print('%.0f' % ((time.time() - t) * 1000))" "$WORK/proj/huge.log")
        out=$(run YCODE_BENCH=open YCODE_SELFTEST_FILE=huge.log); check open "$(value_of open "$out")" 300 "ms (reading it through just before took $t ms)"
        rm -f "$WORK/proj/huge.log" ;;
    size)
        "$ROOT/tools/package-macos.sh" >/dev/null 2>&1 || true
        if [ -d "$ROOT/build-release/dist/YCode.app" ]; then
            kb=$(du -sk "$ROOT/build-release/dist/YCode.app" | cut -f1)
            check size "$(awk "BEGIN { printf \"%.1f\", $kb / 1024 }")" 14 MB   # (the user, 12-28; 12 from 12-23 on)
        else echo "FAIL  size: no app (tools/package-macos.sh)"; over=1; fi ;;
    tree)   # 300 folders of 10 files, every one open: 3,300 rows
        mkdir -p "$WORK/proj/big"
        for d in $(seq 0 299); do mkdir -p "$WORK/proj/big/d$d"; for f in $(seq 0 9); do : > "$WORK/proj/big/d$d/f$f.c"; done; done
        out=$(run YCODE_BENCH=tree YCODE_BENCH_DIRS=300 YCODE_SELFTEST_FILE=README.md)
        record tree "$out"; rm -rf "$WORK/proj/big" ;;
    mention|quickopen|checkpoint|wtcreate)   # the 50,000 file repository
        bigrepo
        out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/bigrepo" YCODE_DATA_DIR="$WORK/data-big" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
              YCODE_WORKTREES_DIR="$WORK/worktrees" YCODE_SELFTEST_TIMEOUT=300 YCODE_BENCH=$w YCODE_SELFTEST_FILE=README.md "$BIN" 2>&1 | grep "^bench: ")
        record "$w" "$out" ;;
    mention-group)   # plan 26: the @ list in a project group of 32 members of 2,000 files each
        list=
        for n in $(seq 1 32); do
            r=$WORK/member-$n; list="$list${list:+$'\n'}$r"
            [ -d "$r/.git" ] && continue
            mkdir -p "$r"
            python3 -I -c "
import os, sys
r = sys.argv[1]
for d in range(40):
    os.makedirs('%s/src/part%d' % (r, d), exist_ok=True)
    for f in range(50): open('%s/src/part%d/f%d.c' % (r, d, f), 'w').close()" "$r"
            (cd "$r" && git init -q && git add . && git -c user.email=b@b -c user.name=b commit -qm many)
        done
        rm -rf "$WORK/data-many" && cp -R "$WORK/data" "$WORK/data-many"
        out=$(run YCODE_DATA_DIR="$WORK/data-many" YCODE_BENCH=mention YCODE_BENCH_MEMBERS="$list" YCODE_SELFTEST_TIMEOUT=120 YCODE_SELFTEST_FILE=README.md)
        record mention-group "$(sed "s/^bench: mention/bench: mention-group/" <<<"$out")" ;;
    busy)   # frames while 0, 2, 4 agents stream (a chunk every 30 ms each), the files view's folder opened and closed (recorded)
        for n in 0 2 4; do
            rm -rf "$WORK/data-busy" && cp -R "$WORK/data" "$WORK/data-busy"
            out=$(run YCODE_DATA_DIR="$WORK/data-busy" YCODE_SELFTEST_TIMEOUT=120 YCODE_BENCH=busy YCODE_BENCH_AGENTS=$n YCODE_SELFTEST_FILE=src/tab1.c)
            record "busy-$n" "$(sed "s/^bench: busy/bench: busy$n/" <<<"$out")"
        done ;;
    unfocused)   # SC18: a window left alone while 4 agents stream: frames a second, CPU: nobody seeing it; seen beside the one in use; as if it had the focus; at rest
        rm -rf "$WORK/data-unf" && cp -R "$WORK/data" "$WORK/data-unf"
        out=$(run YCODE_DATA_DIR="$WORK/data-unf" YCODE_SELFTEST_TIMEOUT=60 YCODE_BENCH=unfocused YCODE_BENCH_AGENTS=4 YCODE_BENCH_UNSEEN=1 YCODE_SELFTEST_FILE=src/tab1.c)
        check unseen "$(value_of unfocused "$out")" 2 "frames/s"
        record unseen "$(sed "s/^bench: unfocused/bench: unfocused agents 4, unseen:/" <<<"$out")"
        for v in "4 0" "4 1" "0 0"; do
            rm -rf "$WORK/data-unf" && cp -R "$WORK/data" "$WORK/data-unf"
            out=$(run YCODE_DATA_DIR="$WORK/data-unf" YCODE_SELFTEST_TIMEOUT=60 YCODE_BENCH=unfocused YCODE_BENCH_AGENTS=${v% *} YCODE_BENCH_FOCUS=${v#* } YCODE_SELFTEST_FILE=src/tab1.c)
            [ "$v" = "4 0" ] && check unfocused "$(value_of unfocused "$out")" 20 "frames/s"
            record "unfocused-${v/ /-}" "$(sed "s/^bench: unfocused/bench: unfocused agents ${v% *} focus ${v#* }:/" <<<"$out")"
        done
        rm -rf "$WORK/data-unf" && cp -R "$WORK/data" "$WORK/data-unf"   # one of them in view: its text goes on showing as it comes
        out=$(run YCODE_DATA_DIR="$WORK/data-unf" YCODE_SELFTEST_TIMEOUT=60 YCODE_BENCH=unfocused YCODE_BENCH_AGENTS=4 YCODE_BENCH_SHOW=1 YCODE_SELFTEST_FILE=src/tab1.c)
        record unfocused-show "$(sed "s/^bench: unfocused/bench: unfocused agents 4, one in view:/" <<<"$out")" ;;
    contention)   # V3: data asked for afresh, quiet then while an agent works turn after turn in the 50,000 file repository, with
        # a thread of 3,000 items for its pages (recorded; docs/design/performance/resource-layer.md). YCODE_TRACE_RES=1 for the slow ones
        bigrepo
        rm -rf "$WORK/data-cont" && cp -R "$WORK/data-big" "$WORK/data-cont"
        python3 -I "$ROOT/tests/inflate_history.py" "$WORK/data-cont/state.sqlite" 1 3000
        out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/bigrepo" YCODE_DATA_DIR="$WORK/data-cont" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
              YCODE_SELFTEST_TIMEOUT=600 YCODE_BENCH=contention YCODE_SELFTEST_FILE=README.md "$BIN" 2>&1 | grep "^bench: \|^ycode trace: ")
        rm -f "$WORK"/bigrepo/bench-load-*.txt
        record contention "$out" ;;
    difftab)   # one file of 480 KB (under the core's 512 KB a side), a line in ten changed
        python3 -I -c "import sys; open(sys.argv[1], 'w').write(''.join('line %d of a long file for the diff tab, its text\n' % i for i in range(9000)))" "$WORK/proj/diffbig.c"
        git -C "$WORK/proj" add diffbig.c && git -C "$WORK/proj" -c user.email=b@b -c user.name=b commit -qm diffbig
        python3 -I -c "
import sys
p = sys.argv[1]; lines = open(p).read().split('\n')
open(p, 'w').write('\n'.join(l + ' changed' if i % 10 == 0 else l for i, l in enumerate(lines)))" "$WORK/proj/diffbig.c"
        out=$(run YCODE_BENCH=difftab YCODE_SELFTEST_FILE=diffbig.c)
        record difftab "$out"; git -C "$WORK/proj" checkout -q -- diffbig.c ;;
    gitlist)   # 300 untracked files
        mkdir -p "$WORK/proj/untracked"; for i in $(seq 0 299); do echo "$i" > "$WORK/proj/untracked/u$i.txt"; done
        out=$(run YCODE_BENCH=gitlist YCODE_SELFTEST_FILE=README.md)
        record gitlist "$out"; rm -rf "$WORK/proj/untracked" ;;
    threads)   # 500 threads of 10 items, all found by the search
        rm -rf "$WORK/data-threads" && cp -R "$WORK/data" "$WORK/data-threads"
        python3 -I "$ROOT/tests/inflate_history.py" "$WORK/data-threads/state.sqlite" 500 10
        out=$(run YCODE_DATA_DIR="$WORK/data-threads" YCODE_BENCH=threads YCODE_SELFTEST_FILE=README.md)
        record threads "$out" ;;
    threadlist)   # batch 23: 40 projects, 250 threads: the thread page's list with no space, then with three
        for spaces in 0 3; do
            rm -rf "$WORK/data-list" && cp -R "$WORK/data" "$WORK/data-list"
            python3 -I "$ROOT/tests/inflate_history.py" "$WORK/data-list/state.sqlite" 250 2
            python3 -I -c "
import sqlite3, sys, os
con = sqlite3.connect(sys.argv[1]); spaces = int(sys.argv[2]); dirs = sys.argv[3]
ids = []
for i in range(40):
    p = '%s/p%02d' % (dirs, i); os.makedirs(p, exist_ok=True)
    ids.append(con.execute('INSERT INTO projects(name, path, created, sort_order) VALUES(?, ?, 1, ?)', ('project-%02d' % i, p, 100 + i)).lastrowid)
for k, (t,) in enumerate(con.execute(\"SELECT id FROM threads WHERE title LIKE 'Synthetic%'\").fetchall()): con.execute('UPDATE threads SET project_id = ? WHERE id = ?', (ids[k % 40], t))
for s in range(spaces):
    con.execute('INSERT INTO spaces(name, sort_order, created) VALUES(?, ?, 1)', ('Space %d' % s, s))
    sid = con.execute('SELECT max(id) FROM spaces').fetchone()[0]
    for p in ids[s * 12:s * 12 + 12]: con.execute('UPDATE projects SET space_id = ? WHERE id = ?', (sid, p))
con.commit()" "$WORK/data-list/state.sqlite" $spaces "$WORK/listdirs"
            out=$(run YCODE_DATA_DIR="$WORK/data-list" YCODE_BENCH=threadlist YCODE_SELFTEST_FILE=README.md)
            record "threadlist, $spaces spaces" "$out"
        done ;;
    mdpreview)   # 300 KB of Markdown in preview, scrolled
        python3 -I -c "
import sys
out = []
for i in range(1500):
    out.append('## Section %d\n\nSome text of section %d with **bold**, %scode%s and a [link](https://example.com).\n\n- one\n- two\n\n' % (i, i, chr(96), chr(96)))
open(sys.argv[1], 'w').write(''.join(out))" "$WORK/proj/doc.md"
        out=$(run YCODE_BENCH=mdpreview YCODE_SELFTEST_FILE=doc.md)
        record mdpreview "$out"; rm -f "$WORK/proj/doc.md" ;;
    mdlive)   # plan 24: a letter a frame typed in the preview: 1 MB with headings, 100 KB and 1 MB without any
        for kind in ${MDLIVE_KINDS:-headed1k headed flat100k flat}; do
            python3 -I -c "
import sys
kind, out, n = sys.argv[2], [], 0
while n < (100000 if kind == 'flat100k' else 1000000):
    s = ('## Section %d\n\n' % n if kind == 'headed' or kind == 'headed1k' and n // 1000 > (n - 200) // 1000 else '') + 'Some text of part %d with **bold**, %scode%s and a [link](https://example.com), then more words so the line wraps once or twice in the view, 再写一些中文。\n\n- one\n- two\n\n' % (n, chr(96), chr(96))
    out.append(s); n += len(s.encode())
open(sys.argv[1], 'w').write(''.join(out))" "$WORK/proj/$kind.md" $kind
            out=$(run YCODE_BENCH=mdlive YCODE_SELFTEST_FILE=$kind.md)
            echo "      $kind"; record mdlive "$out"
            rm -f "$WORK/proj/$kind.md"   # (a name each: the unsaved text of one is kept for it)
        done ;;
    type-src)   # a 1.5 MB source file (sqlite3.c's first part): folding blocks still worked out
        head -c 1500000 "$ROOT/third_party/sqlite/sqlite3.c" > "$WORK/proj/src/big.c"
        out=$(run YCODE_BENCH=type YCODE_SELFTEST_FILE=src/big.c)
        record type-src "$out"; rm -f "$WORK/proj/src/big.c" ;;
    *) echo "unknown: $w"; over=1 ;;
    esac
done
exit $over
