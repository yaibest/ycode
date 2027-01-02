#!/bin/bash
# Regression run: every self-test scenario against the scripted mock agent
# (tests/mock_acp.py), so no model is used. Usage: tests/run.sh [path/to/ycode]
set -u
{   # (the whole script read before any of it runs: bash reads a script as it goes, and one edited meanwhile would break the run)
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BIN=${1:-$ROOT/build/ycode}
PY=${YCODE_TEST_PYTHON:-python3}   # Windows: python3 is the Store's stub there (docs/testing.md)
ROOTW=$ROOT; command -v cygpath >/dev/null 2>&1 && ROOTW=$(cygpath -m "$ROOT")   # (paths a native program reads)
WINDOWS=; command -v cygpath >/dev/null 2>&1 && WINDOWS=1   # Git for Windows' bash (tests/windows/run-on-windows.sh)
WORK=$(mktemp -d "${TMPDIR:-/tmp}/ycode-tests.XXXXXX")
mkdir -p "$ROOT/tmp/logs"   # (a failing check leaves its whole output there)
fail=0
export YCODE_SELFTEST_TIMEOUT=180   # a scenario that waits forever fails in 3 minutes, saying at which step
export YCODE_WORKTREES_DIR="$WORK/worktrees"   # new worktrees here (a set root), not in the project's .worktrees
export YCODE_TRASH_DIR="$WORK/trash"; mkdir -p "$WORK/trash"   # what the tests delete goes here, never the user's trash (os/trash_test.c)
export YCODE_HIDDEN="$ROOT/tmp/logs/kept-back.txt"; : > "$YCODE_HIDDEN"   # nothing on this computer's screen: every ycode started here, also one that is no self test (ui/ui_internal.h ui_off_screen); what would have come out is in that file
export YCODE_NO_TRAY=1   # cores started here (`ycode --core`) put nothing in the menu bar; the tray tests set YCODE_TRAY_TEST

keep_out() {   # keep_out <line>: a failed check's whole output, in tmp/logs/fail-<group>-<line>.txt (the line in its group's file)
    local gn=${g:-top}; gn=${gn##*/}; gn=${gn%.sh}
    printf '%s\n' "${out:-}" "${out2:-}" > "$ROOT/tmp/logs/fail-$gn-$1.txt" 2>/dev/null || true
}
fresh() {   # a git repository and a data dir that knows the mock agent (the worktrees of the one before gone too: threads count from 1 again, theirs would be in the way)
    rm -rf "$WORK/proj" "$WORK/data" "$WORK/trash" "$WORK/worktrees" && mkdir -p "$WORK/proj/src" "$WORK/data" "$WORK/shots" "$WORK/trash"
    (cd "$WORK/proj" && printf '# demo\n' > README.md && printf 'int main(void) { return 0; }\n' > src/main.c &&
        git init -q && git add . && git -c user.email=t@t -c user.name=t commit -qm init)
    git -C "$WORK/proj" config user.email t@t && git -C "$WORK/proj" config user.name t
    printf '[{"id":"mock","name":"Mock agent","command":"'"$PY"'","args":["-I","%s/tests/mock_acp.py"]},{"id":"mock-claude","name":"Mock Claude","command":"'"$PY"'","args":["-I","%s/tests/mock_claude.py"],"driver":"claude"},{"id":"mock-codex","name":"Mock Codex","command":"'"$PY"'","args":["-I","%s/tests/mock_codex.py"],"driver":"codex"},{"id":"mock-pi","name":"Mock pi","command":"'"$PY"'","args":["-I","%s/tests/mock_pi.py"],"driver":"pi"}]' "$ROOTW" "$ROOTW" "$ROOTW" "$ROOTW" > "$WORK/data/agents.json"
}

run() {     # run <name> [VAR=value ...]
    local name=$1; shift
    local out
    out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" "$@" "$BIN" 2>&1)
    LAST=$out
    if grep -q "selftest: passed" <<<"$out" && ! grep -q "Sanitizer" <<<"$out"; then echo "ok    $name"
    else echo "FAIL  $name"; grep "selftest\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
}

# whoever uses this computer meanwhile is not disturbed: what of all this is seen on the screen, in the Dock or in the menu bar, or takes the focus, is watched for and fails at the end
WW="$(dirname "$BIN")/ycode_winwatch"
[ -x "$WW" ] && { WINWATCH_ROOT=$$ "$WW" "$(dirname "$BIN")" "$WORK" > "$WORK/seen.out" 2>&1 & ww_pid=$!; }

# the unit tests run beside the groups (their result said at the end): two minutes of their own, the lint gate's most of it
( "$(dirname "$BIN")/ycode_unit" > "$WORK/unit.out" 2>&1; echo $? > "$WORK/unit.rc" ) &
unit_pid=$!
# the tests of what needs all of the core linked (tests/core/), no loop and no agent
KU="$(dirname "$BIN")/ycode_core_unit"
if [ ! -x "$KU" ]; then echo "skip  core unit tests (ycode_core_unit not built)"
elif out=$("$KU" 2>&1) && grep -q "^core unit: .* 0 failed$" <<<"$out" && ! grep -q "Sanitizer" <<<"$out"; then echo "ok    core unit tests"
else echo "FAIL  core unit tests"; grep "FAIL\|^core unit:\|Sanitizer" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the views use the kit (ykit: third_party/ykit/include/ykit/kit.h), not CUI's widgets: kit.h names what they may use directly
bad=$(grep -nE '\bcui_(text|button|icon_button|menu_item|menu_separator|menu|menu_begin|context_menu|context_menu_begin|dialog|dialog_begin|dialog_footer|dialog_footer_begin|tooltip|tooltip_rect|separator|toast|spinner|checkbox|badge|input|textarea|empty_state|popover|popover_begin|modal|modal_begin|switch|segmented|select|slider|number|sheet|sheet_begin|alert|menu_label|shimmer_text|card|card_begin|nav_item|response_actions|image_viewer|json_view|file_browser|file_picker)(_ex)?\(' $(find "$ROOT/src/ui" -name '*.c' -not -path '*/kit/*'))
if [ -z "$bad" ]; then echo "ok    views use the kit, not CUI's widgets"
else echo "FAIL  views call CUI widgets (use the kit)"; head -5 <<<"$bad"; keep_out $LINENO; fail=1; fi
# the layers of src/ include only the layers below them, and the UI does not open the project's files
# the interface's text: tr_table.c and tr_ids.h as the .ftl files make them (tools/gen-i18n.py)
# the phone apps' text: strings.json and InfoPlist.strings as mobile.ftl and core.ftl make them (tools/gen-mobile-strings.py)
if "$PY" -I "$ROOT/tools/gen-mobile-strings.py" --check; then echo "ok    phone apps' text up to date"
else echo "FAIL  phone apps' text (run tools/gen-mobile-strings.py)"; keep_out $LINENO; fail=1; fi
if "$PY" -I "$ROOT/tools/gen-brand-icons.py" --check; then echo "ok    agent marks table up to date"
else echo "FAIL  agent marks table (run tools/gen-brand-icons.py)"; keep_out $LINENO; fail=1; fi
if "$PY" -I "$ROOT/tools/gen-i18n.py" --check; then echo "ok    interface text tables up to date"
else echo "FAIL  interface text tables (run tools/gen-i18n.py)"; keep_out $LINENO; fail=1; fi
if "$PY" -I "$ROOT/tools/gen-third-party-licenses.py" --check; then echo "ok    third-party licenses up to date"
else echo "FAIL  third-party licenses (run tools/gen-third-party-licenses.py)"; keep_out $LINENO; fail=1; fi
# rename() does not replace a file on Windows: yb_fs_rename (os/fs.c, libuv's) instead; only POSIX-only files may use it
bad=$(grep -rnE '(^|[^_a-zA-Z>.])rename\(' "$ROOT/src" | grep -v '_posix\.c:\|yc_rename\|uv_fs_rename' || true)
if [ -z "$bad" ]; then echo "ok    no rename() that would not replace a file on Windows"
else echo "FAIL  rename() used (yb_fs_rename replaces on Windows too)"; head -5 <<<"$bad"; keep_out $LINENO; fail=1; fi
# SC15: placeholders' start is the moment the wait began, not each frame's (they would neither fade in nor breathe)
bad=$(cd "$ROOT" && grep -rnE 'KIT_AT_ONCE\(cui_time' src/ui --include='*.c' | grep -vE 'since = KIT_AT_ONCE\(cui_time')
if [ -z "$bad" ]; then echo "ok    placeholders fade in from when the wait began"
else echo "FAIL  KIT_AT_ONCE(cui_time(ui)) each frame"; head -5 <<<"$bad"; keep_out $LINENO; fail=1; fi
# T2: every self-test option (YCODE_SELFTEST_<NAME> in selftest.c, bottests.c, spacetests.c) is run here, by its whole name or as sock's <scenario>;
# the ones only for looking by hand are listed with why
manual="NPFBENCH CLAIM DIRECTREAL REMOTEBENCH UPDATE SYNTAXES_MANY SNAPONLY STARTFRAMES LAYOUTSHOTS KITSHOTS STILL MCP_REAL STICKY_Y REALDISPATCH REALBG REALBGAGENT REALPROBE REALG7 REALKEEP REALUSAGE REALMCPHTTP TERMDUMP REALPI REALREVIEW REALSTEER DESK DESKHOST DESK_LAYOUT DESK_HOLD DESK_NO_TERM DESK_DROP BOTREAL BOTWATCH BOTMEET BOTLEARN BOTLOOKREAL OWNREAL WTREAL LOOKREAL TASKREAL INTROREAL GROUPREAL LEADREAL KNOWSREAL RTOOLS"   # RTOOLS: tests/rtools-ui-check.sh runs it (group 29); KNOWSREAL: a role changed while a real agent's session sleeps, costs four turns (docs/testing.md); LEADREAL: a real agent keeps the project's list of work, and does its items (docs/testing.md); GROUPREAL: a real agent works across a project group; INTROREAL: a real agent writes the introductions of the folders in YCODE_INTRO_DIRS (docs/testing.md); OWNREAL, WTREAL, LOOKREAL: a real agent calls ycode's own tools, makes a worktree with one, costs turns (docs/testing.md); BOTREAL, BOTWATCH, BOTMEET, BOTLEARN: a bot on a real agent, costs turns (docs/bots.md); DESK_DROP: tests/desk-account-check.sh; DESK, DESKHOST, DESK_LAYOUT: tests/desk-ui-check.sh and desk-host-check.sh run them (below: "desk"); DESK_HOLD, DESK_NO_TERM: another machine as the host, by hand (docs/remote.md);    # CLAIM: a claim code from a platform's page, by hand (docs/remote.md); DIRECTREAL: a real endpoint asked directly (docs/testing.md); REALPI: the real pi, REALREVIEW the real agy, REALSTEER the real omp (docs/testing.md); UPDATE: tools/test-update.sh runs it (a packaged app, by hand when releasing: docs/release-runbook.md); SYNTAXES_MANY: SYNTAXES with 70 files, for a small window's shot of the list; TERMDUMP: TERMATTACH prints the terminal when it gives up (debugging); REALDISPATCH: real agents dispatch a named role, costs turns (docs/testing.md); STICKY_Y: the tree scrolled that far for STICKY's shot (a long list looked at by hand); MCP_REAL: a real agent, costs a turn; SNAPONLY: a copied data folder's restore, looked at; STARTFRAMES: the first frames' shots; LAYOUTSHOTS: tools/shot-diff.sh's pictures (batch 14: the layout refactor compared byte for byte); KITSHOTS: tools/scene-shots.sh's (batch 18 step 4: the parts moved into YKit); STILL: animations off for a scene of tools/kit.scenes
unrun=""
for n in $(grep -ohE 'YCODE_SELFTEST_[A-Z0-9_]+' "$ROOT/src/ui/test/selftest.c" "$ROOT/src/ui/test/bottests.c" "$ROOT/src/ui/test/spacetests.c" "$ROOT/src/ui/test/owntests.c" "$ROOT/src/ui/test/treetests.c" "$ROOT/src/ui/test/looktests.c" "$ROOT/src/ui/test/introtests.c" "$ROOT/src/ui/test/leadtests.c" "$ROOT/src/ui/test/leadpaneltests.c" "$ROOT/src/ui/test/listtests.c" | sort -u | sed 's/^YCODE_SELFTEST_//'); do
    grep -qE "^[^#]*YCODE_SELFTEST_$n\b|^sock \"[^\"]*\" $n |^ *spaces $n " "$0" || [[ " $manual " == *" $n "* ]] || unrun="$unrun $n"
done
if [ -z "$unrun" ]; then echo "ok    every self-test option is run here"
else echo "FAIL  self-test options never run by tests/run.sh:$unrun"; keep_out $LINENO; fail=1; fi
deps=$("$ROOT/tools/check-deps.sh")
if [ -z "$deps" ]; then echo "ok    layers: core and ui meet only in proto/"
else echo "FAIL  layers (tools/check-deps.sh)"; head -5 <<<"$deps"; keep_out $LINENO; fail=1; fi
# a core's pid (from its run/core.pid) alive, ended: under Git for Windows' bash kill only knows bash's own children
pid_alive() { if [ -n "${MSYSTEM:-}" ]; then [ -n "$1" ] && tasklist //FI "PID eq $1" 2>/dev/null | grep -q " $1 "; else kill -0 "$1" 2>/dev/null; fi; }
pid_kill() { if [ -n "${MSYSTEM:-}" ]; then taskkill //F //PID "$1" >/dev/null 2>&1; else kill "$1" 2>/dev/null; fi; }
link_dir() {   # link_dir <folder> <link>: a symlink; on Windows a junction (MSYS' ln -s copies the folder)
    if [ -n "$WINDOWS" ]; then cmd //c mklink //J "$(cygpath -w "$2")" "$(cygpath -w "$1")" >/dev/null; else ln -s "$1" "$2"; fi
}
fake_home() {   # the CLIs' and ycode's skills looked for in HOME (never the person's): $WORK/home, FH
    FH="$WORK/home"; rm -rf "$FH"; mkdir -p "$FH/.agents/skills/pdf" "$FH/.claude/skills" "$FH/.codex/skills/own"
    printf -- '---\nname: pdf\ndescription: Read and write PDF files\n---\n' > "$FH/.agents/skills/pdf/SKILL.md"
    link_dir "$FH/.agents/skills/pdf" "$FH/.claude/skills/pdf"   # (a junction on Windows: MSYS' ln -s copies)
    printf -- '---\nname: own\ndescription: Only for Codex\n---\n' > "$FH/.codex/skills/own/SKILL.md"
    rm -rf "$WORK/srcskill"; mkdir -p "$WORK/srcskill"; printf -- '---\nname: newone\ndescription: Added from a folder\n---\n' > "$WORK/srcskill/SKILL.md"
    printf '#!/bin/sh\necho hi\n' > "$WORK/srcskill/run.sh"; chmod +x "$WORK/srcskill/run.sh"
    link_dir "$WORK/elsewhere/newone" "$FH/.claude/skills/newone"   # a link of that name pointing elsewhere: asked about, replaced when ticked
}
TRUE_EXE=/usr/bin/true; [ -n "${MSYSTEM:-}" ] && TRUE_EXE=$(cygpath -m /usr/bin/true.exe)   # (native programs start it; "command -v true" is the builtin)

# A window that a test needs on a core of its own process gets this long for it to answer: on a busy computer one takes longer
# than the 2 s after which the window runs the core itself (ui/link_socket.c CONNECT_WAIT), and what the test then kills,
# counts or looks for is not the window's. The two tests of that fallback leave it out (group 9).
CORE_WAIT_ENV=YCODE_CORE_WAIT=60
own_core() {   # own_core <output> <name>: false, with the reason said, when the window ran the core itself
    ! grep -q "the core runs in this one" <<<"$1" && return 0
    echo "FAIL  $2: not on a core of its own: $(grep "the core runs in this one" <<<"$1" | head -1)"; return 1
}
# The core of the window before stays while it has work (a turn, a report still to give), LINGER=0 or not, and the next window
# connects to it: what that one is started with for its core (YCODE_BOT_TICK, YCODE_CORE_EXE, YCODE_BUILD_ID) is then not that
# core's. Before a test that needs its own variables in the core: until it is gone (up to 60 s, then ended).
core_gone() {
    local p; p=$(cat "$WORK/data/run/core.pid" 2>/dev/null)
    [ -n "$p" ] || return 0
    for _ in $(seq 1 300); do pid_alive "$p" || return 0; sleep 0.2; done
    [ -z "${MSYSTEM:-}" ] && [[ "$(ps -p "$p" -o command=)" != *"--core"* ]] && return 0   # (the file outlives its core: another program's by now)
    echo "note  the core before (pid $p) still works after 60 s: ended"; pid_kill "$p"; sleep 0.5
}
sock() {   # sock <name> <scenario> <its result line, a grep -E pattern> [VAR=value ...]
    local name=$1 sc=$2 want=$3; shift 3
    local out
    out=$(env YCODE_LINK=socket $CORE_WAIT_ENV YCODE_CORE_LINGER=0 YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" \
          YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md "YCODE_SELFTEST_$sc=1" "$@" "$BIN" 2>&1)
    if ! own_core "$out" "socket: $name"; then keep_out $LINENO; fail=1
    elif grep -Eq "$want" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q "Sanitizer" <<<"$out"
    then echo "ok    socket: $name"
    else echo "FAIL  socket: $name"; grep "selftest: \|Sanitizer\|ERROR\|timeout at step" <<<"$out" | grep -v "selftest: \(thread\|tabs\|fonts\|queues\|wrote\) " | head -5; keep_out $LINENO; fail=1; fi
}

# T3: the groups below ("#@ group <number> [serial]"), each from a "fresh" data folder of its own, JOBS (6) at a time,
# the longest first (the seconds of each one's last run, in tmp/logs/group-times.txt; one never timed counts two seconds
# a line); a group marked serial runs alone after the others (its checks time frames). A group's output is printed when
# it ends, the failures again at the end. A group still running after GROUP_TIMEOUT seconds is stopped and fails.
JOBS=${JOBS:-6}
GROUP_TIMEOUT=${GROUP_TIMEOUT:-1500}   # (the longest groups take 450-600 s; a tool that waits forever must not hold the run)
TIMES="$ROOT/tmp/logs/group-times.txt"   # "<group> <seconds>" lines, the last run of each group
GDIR="$WORK/groups"
mkdir -p "$GDIR"
awk -v d="$GDIR" '/^#@@ groups$/ {on = 1; next} on && /^#@ group / {n++; f = sprintf("%s/g%03d.sh", d, n); print > f; next} on && n {print > f}' "$0"
group_no() { head -1 "$1" | awk '{print $3}'; }
kill_tree() {   # kill_tree <pid>: it and what it started (no pgrep, as in Git for Windows' bash: it alone)
    local c
    for c in $(pgrep -P "$1" 2>/dev/null); do kill_tree "$c"; done
    kill "$1" 2>/dev/null
}
run_group() {   # run_group <file>: in a subshell, its own WORK; its status in <file>.rc, its seconds in <file>.time; then printed
    local g=$1 t0=$SECONDS n p rc over=
    n=$(group_no "$g")
    ( WORK=$(mktemp -d "${TMPDIR:-/tmp}/ycode-tests.XXXXXX"); export YCODE_WORKTREES_DIR="$WORK/worktrees"; fail=0; LAST=
      . "$g"; rm -rf "$WORK"; exit $fail ) > "$g.out" 2>&1 &
    p=$!
    while kill -0 "$p" 2>/dev/null; do
        if [ $((SECONDS - t0)) -ge "$GROUP_TIMEOUT" ]; then over=1; kill_tree "$p"; break; fi
        sleep 1
    done
    { wait "$p"; } 2>/dev/null; rc=$?   # (no "Terminated" line for a group stopped)
    if [ -n "$over" ]; then echo "FAIL  group $n still running after $GROUP_TIMEOUT s: stopped (GROUP_TIMEOUT)" >> "$g.out"; rc=1; fi
    echo $rc > "$g.rc"
    echo "$((SECONDS - t0)) $n" > "$g.time"
    until mkdir "$GDIR/print.lock" 2>/dev/null; do sleep 0.1; done   # (one group's output at a time)
    cat "$g.out"; rmdir "$GDIR/print.lock"
}
longest_first() {   # the group files, the longest first
    local g n t
    for g in "$GDIR"/g*.sh; do
        n=$(group_no "$g")
        t=$(awk -v n="$n" '$1 == n {print $2; exit}' "$TIMES" 2>/dev/null)
        echo "${t:-$((2 * $(wc -l < "$g")))} $g"
    done | sort -rn | cut -d' ' -f2-
}
pids=()
wanted() { [ -z "${ONLY:-}" ] && return 0; local n; n=$(group_no "$1"); [[ ",$ONLY," == *",$n,"* ]]; }   # ONLY=3,6: only those groups (not GROUPS: bash's own)
for g in $(longest_first); do
    wanted "$g" || continue
    head -1 "$g" | grep -q serial && continue
    while :; do   # bash 3.2 (macOS): no wait -n; a slot is looked for every 200 ms
        running=0
        for p in ${pids[@]+"${pids[@]}"}; do kill -0 "$p" 2>/dev/null && running=$((running + 1)); done
        [ $running -lt "$JOBS" ] && break
        sleep 0.2
    done
    run_group "$g" &
    pids+=($!)
done
for p in ${pids[@]+"${pids[@]}"}; do wait "$p"; done
for g in "$GDIR"/g*.sh; do wanted "$g" && head -1 "$g" | grep -q serial && run_group "$g"; done
wait "$unit_pid"
if [ "$(cat "$WORK/unit.rc" 2>/dev/null)" = 0 ] && grep -q "^unit: .* 0 failed$" "$WORK/unit.out"; then echo "ok    unit tests"
else echo "FAIL  unit tests (the whole output in tmp/logs/fail-unit.txt)"; grep "FAIL\|^unit:" "$WORK/unit.out" | head -5; cp "$WORK/unit.out" "$ROOT/tmp/logs/fail-unit.txt"; fail=1; fi
# the phone apps' library (plan 17, docs/mobile.md): its own unit tests, no host (built where libnpf is: not Windows)
CU="$(dirname "$BIN")/ycode_client_unit"
if [ ! -x "$CU" ]; then echo "skip  client unit tests (ycode_client_unit not built)"
elif out=$("$CU" 2>&1) && grep -q "^client unit: .* 0 failed$" <<<"$out" && ! grep -q "Sanitizer" <<<"$out"; then echo "ok    client unit tests"
else echo "FAIL  client unit tests"; grep "FAIL\|^client unit:\|Sanitizer" <<<"$out" | head -5; fail=1; fi
for g in "$GDIR"/g*.sh; do
    wanted "$g" || continue
    [ "$(cat "$g.rc" 2>/dev/null)" = 0 ] || fail=1
done
if [ ! -x "$WW" ]; then echo "skip  nothing of the tests on the screen (ycode_winwatch: macOS)"
else
    kill "$ww_pid" 2>/dev/null; wait "$ww_pid" 2>/dev/null
    if grep -q "^looked [1-9].* 0 seen$" "$WORK/seen.out"; then echo "ok    nothing of the tests on the screen, in the Dock or the menu bar, no focus taken ($(sed -n 's/^looked \([0-9]* times\).*/\1/p' "$WORK/seen.out"))"
    else echo "FAIL  something of the tests was on the screen (the whole list in tmp/logs/fail-seen.txt)"; grep "^seen" "$WORK/seen.out" | head -8 | cut -c1-400; cp "$WORK/seen.out" "$ROOT/tmp/logs/fail-seen.txt"; fail=1; fi
fi
# ... and in the code: what leaves the window goes by ui_kept_back, which a test's stops at
bad=$(cd "$ROOT" && grep -rnE 'cui_app_(activate|open_url|file_dialog)\(|yb_notify_init\(' src/ui --include='*.c' | grep -v 'ui_kept_back(\|ui_off_screen()\|src/ui/tray/tray.c\|filepick.c')
if [ -z "$bad" ]; then echo "ok    what leaves the window is kept back in a test"
else echo "FAIL  what leaves the window without ui_kept_back"; head -5 <<<"$bad"; fail=1; fi
failed=$(cat "$GDIR"/g*.out 2>/dev/null | grep "^FAIL")
[ -n "$failed" ] && printf 'failed:\n%s\n' "$failed"
echo "slowest groups: $(cat "$GDIR"/g*.time 2>/dev/null | sort -rn | head -5 | awk '{printf "%s%s (%d s)", (NR > 1 ? ", " : ""), $2, $1}')"
# each group's seconds kept for the next run's order (a group not run this time keeps its old line)
{ cat "$GDIR"/g*.time 2>/dev/null | awk '{print $2, $1}'; cat "$TIMES" 2>/dev/null; } | awk '!seen[$1]++' > "$TIMES.new" && mv "$TIMES.new" "$TIMES"
rm -rf "$WORK"
exit $fail
}

#@@ groups
#@ group 36
# batch 23, spaces (spacetests.c; docs/design/product/spaces.md): a scenario a variable, its value a folder for its projects
spaces() {   # spaces <NAME> <size> <the line it must say>
    rm -rf "$WORK/spacedirs"; mkdir -p "$WORK/spacedirs"
    fresh
    out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" \
          YCODE_WINDOW=$2 YCODE_SELFTEST_FILE=README.md "YCODE_SELFTEST_$1=$WORK/spacedirs" "$BIN" 2>&1)
    if grep -q "$3" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
    then echo "ok    spaces: $1 at $2"
    else echo "FAIL  spaces: $1 at $2"; grep "selftest: \|gave up\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
    rm -rf "$WORK/spacedirs"
}
# PROJJUMP (SP8): "#" finds one of 40 projects; a plain query lists projects after the files; back to the last project
spaces PROJJUMP 1100x600 "selftest: projjump found=1 went=1 back=1 again=1 after=1 order=1 ms=1"
# SPACEDOCK (SP3, SP4): 67 projects, a space of 56, one of 6: the Dock's panel, its filter, folding; off, one strip; the rail
# DOCKLIVE (SP9): what goes on, said by the handle and the live row: a project group's threads counted, a done one's ring
# SPACELIST (SP7): the thread list with spaces and the activity at its foot
# SPACEMENU (SP7): the IDE's project button: by space, a search
# PICKPROJ: the one part projects are chosen with (projpick.h), several for a group and one to go to
# SPACEDRAG (SP5): each row of the table by the pointer; SPACETIDY (SP6): the hint, by folder, a new one's space
for size in 1100x600 900x700; do
    spaces SPACEDOCK $size "selftest: spacedock bottom=1 more=1 fold=1 cell=1 key=1 found=1 esc=1 off=1 rail=1 wide=1 narrow=1 dialogs=1 undone=1"
    spaces DOCKLIVE $size "selftest: docklive quiet=1 counted=1 green=1 asked=1 order=1 still=1 wrapped=1 many=1 list=1 went=1 gone=1 dot=1 over=1 strip=1"
    spaces SPACELIST $size "selftest: spacelist acts=1 once=1 see=1 least=1 in=1 lower=1 stays=1 named=1 held=1 still=1 fold=1 alone=1 more=1 found=1 chosen=1 answered=1"
    spaces SPACEMENU $size "selftest: spacemenu listed=1 some=1 found=1 went=1"
    spaces PICKPROJ $size "selftest: pickproj few=1 found=1 group=1 some=1 esc=1 side=1 full=1 once=1 went=1"
    spaces SPACEDRAG $size "selftest: spacedrag into=1 placed=1 out=1 made=1 named=1 unmade=1 spaces=1 esc=1 box=1 rail=1 strip=1"
done
spaces SPACETIDY 1100x600 "selftest: spacetidy hint=1 groups=1 made=1 gone=1 beside=1 in=1"
# PANEDRAG (plan 27): every edge between the sidebar's sections dragged, in the three layouts
for size in 1400x900 1100x600; do
    spaces PANEDRAG $size "selftest: panedrag moved=9 kept=9 back=9 of 9"
done
#@ group 38
# plan 27 step 4: a project group (group 23's GROUP) in the thread page and the workbench, whose sidebars and panels are others
for one in "C 900x700" "B 1100x600"; do
    set -- $one
    fresh
    out=$(env YCODE_WINDOW=$2 YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" \
          YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_GROUP=$1 "$BIN" 2>&1)
    if grep -q "selftest: group made=1 full=1 told=1 reach=1 acp=1 strip=1 views=1 tabs=1 at_file=1 term=1 placed=1 fit=1 member=1 changed=1 gone=1 deleted=1 listed=1 dock=1 roots=1 idle=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
    then echo "ok    a project group, layout $1 at $2"
    else echo "FAIL  a project group, layout $1 at $2"; grep "selftest: group\|gave up\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out" | head -8; keep_out $LINENO; fail=1; fi
    rm -rf "$WORK/data" "$WORK"/proj-api "$WORK"/proj-web "$WORK"/proj-part-*
done
#@ group 37
# plan 25, the worktrees agents make (treetests.c; docs/design/worktree/agent-made.md): the first run, then each scenario
fresh
run "worktrees agents make: the folder's first run"
trees() {   # trees <name> <the line it must say> VAR=value ...
    local name=$1 want=$2; shift 2
    out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 YCODE_CORE_LINGER=0 \
          YCODE_SELFTEST_FILE=README.md "$@" "$BIN" 2>&1)
    if grep -q "$want" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
    then echo "ok    worktrees agents make: $name"
    else echo "FAIL  worktrees agents make: $name"; grep "selftest: wt\|gave up\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out" | head -6; keep_out $LINENO; fail=1; fi
}
# made with git by two agents at once: each its own, not ycode's to clean up; a detached one and one in the temporary folder
# are nobody's, one made by hand while nobody works too. Its card: changes, a terminal; made ycode's and deleted; another
# gone by git's own command. Shots wtfound-card, -menu, -changes, -gone
trees "found, each its conversation's" "selftest: wtfound mine=1 his=1 quiet=1 card=1 changes=1 term=1 adopted=1 deleted=1 kept=1 unowned=1 gone=1" YCODE_WINDOW=1100x600 YCODE_SELFTEST_WTFOUND=1
# the agent goes into one and leaves it, the composer says where; the core started again: still said, then left. Shot wtenter
trees "gone into and left" "selftest: wtenter in=1 left=1 back=1 chip=1 trees=1" YCODE_WINDOW=900x700 YCODE_SELFTEST_WTENTER=1
trees "gone into, after a restart" "selftest: wtenter again stays=1 resumed=1 left=1" YCODE_SELFTEST_WTENTER=again
# one under .worktrees/ nobody registered: external, handed to ycode, deleted, restored. Shots wtowner-external, wtowner-delete
trees "one nobody registered handed to ycode" "selftest: wtowner outside=1 taken=1 asked=1 gone=1 back=1" YCODE_SELFTEST_WTOWNER=1
# made with create_worktree: asked once, its card while it is made, the changes taken along, going into it asks nothing;
# another conversation sent into it; the project's setup only once agreed to. Shots wttool-making, wttool
trees "made with ycode's tool" "selftest: wttool making=1 made=1 card=1 carried=1 own=1 entered=1 listed=1 sent=1 refused=1 again=1 waits=1 ran=1" YCODE_WINDOW=1100x600 YCODE_WT_SLOW=2 YCODE_SELFTEST_WTTOOL=1
trees "made with ycode's tool, stopped by its card and by the turn" "selftest: wtnever linked=1 stopped=1" YCODE_WT_SLOW=30 YCODE_SELFTEST_WTTOOL=cancel
trees "made with ycode's tool, the core gone meanwhile" "selftest: wtleft making=1" YCODE_WT_SLOW=30 YCODE_SELFTEST_WTTOOL=left
trees "made with ycode's tool, rolled back by the next core" "selftest: wtleft rolled=1" YCODE_SELFTEST_WTTOOL=after
trees "what cannot be made says why" "selftest: wtfail start=1 bare=1 reads=1 many=1 left=1" YCODE_SELFTEST_WTTOOLFAIL=1
# its conversation deleted: what goes too, what stays. Shot wtkids
trees "a conversation deleted, with its worktrees" "selftest: wtkids asked=1 gone=1 kept=1 shared=1 found=1" YCODE_WINDOW=900x700 YCODE_SELFTEST_WTKIDS=1
# plan 30, the list of work (leadtests.c; docs/design/lead/): its first item started, back, returned, passed, merged and found; the second's
# report to the main conversation. Shot worklist. Then the core gone in the middle of an item: the next one goes on with it
lists() {   # lists <name> <the line it must say> VAR=value ...
    local name=$1 want=$2; shift 2
    out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 YCODE_CORE_LINGER=0 \
          YCODE_SELFTEST_FILE=README.md "$@" "$BIN" 2>&1)
    if grep -q "$want" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
    then echo "ok    the list of work: $name"
    else echo "FAIL  the list of work: $name"; grep "selftest: worklist\|selftest: worksaid\|selftest: leadswap\|gave up\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out" | head -6; keep_out "${BASH_LINENO[0]}"; fail=1; fi
}
fresh
run "the list of work: the folder's first run"
lists "started, back, returned, passed, merged; a report" "selftest: worklist added=1 started=1 order=1 back=1 files=1 called=1 returned=1 since=1 passed=1 merged=1 freed=1 told=1 dropped=1 log=1 counts=1" YCODE_WINDOW=1100x600 YCODE_SELFTEST_WORKLIST=1
fresh
run "the list of work: another folder's first run"
lists "the core gone in the middle of an item" "selftest: worklist left=1" YCODE_SELFTEST_WORKLIST=left
lists "gone on with by the next core" "selftest: worklist again on=1 back=1 over=1" YCODE_SELFTEST_WORKLIST=after
# done and merged, and more is said of it, in the list and in its conversation: the same one goes on, and what comes back is what it changed since
fresh
run "the list of work: more is said, the folder's first run"
lists "more is said of one that is merged" "selftest: worklist more merged=2 again=1 own=1 direct=1 one=1" YCODE_SELFTEST_WORKLIST=more
# its connection lost in the middle of it: said so, gone on with by itself; not held up, nobody woken. Shot worklist-net
fresh
run "the list of work: a lost connection, the folder's first run"
lists "a lost connection" "selftest: worklist net waited=1 line=1 back=1 clean=1" YCODE_NET_WAIT=4 YCODE_SELFTEST_WORKLIST=net
# by its agent's own hand: the main conversation adds and starts with set_work, is told what is other than when it last looked, passes, stops, goes on;
# another conversation of the project only adds
fresh
run "the list of work: the tools, the folder's first run"
lists "the main conversation by its agent" "selftest: worklist tools began=1 did=1 unasked=1 came=1 row=1 silent=1 quiet=1 news=1 passed=1 looked=1 stopped=1 goes_on=1 beside=1 less=1 pushes=1" YCODE_SELFTEST_WORKLIST=tools GIT_CONFIG_PARAMETERS=   # (its agents push to a repository of the test: run by one that does an item, that is kept from it by what stands there)
# two conversations of the person's handed over to the main one: one goes on in its worktree, another takes over from the one in the project's folder,
# once what that wrote is committed. Shots handed, takeover
fresh
run "the list of work: conversations handed over, the folder's first run"
lists "conversations handed over" "selftest: worklist hand refused=1 goes_on=1 told=1 back=1 asked=1 moved=1 knows=1 note=1 once=1 held=1" YCODE_WINDOW=1100x600 YCODE_SELFTEST_WORKLIST=hand
# what the person said is checked against what they did say, also what they said in the middle of the turn; started again, the list is whole
fresh
run "the list of work: what was said, the folder's first run"
lists "what the person said" "selftest: worksaid theirs=1 refused=1 agreed=1 steered=1 reported=1" YCODE_SELFTEST_WORKSAID=1
lists "what the person said, the core started again" "selftest: worksaid again told=1 whole=1 found=1" YCODE_SELFTEST_WORKSAID=after
# another conversation made the main one, its agent changed for one of ACP's, a command of the CLI's own, a compaction
fresh
run "the list of work: handed over, the folder's first run"
lists "handed over" "selftest: leadswap first=1 moved=1 told=1 left=1 acp=1 forgot=1 bare=1 compacted=1" YCODE_SELFTEST_LEADSWAP=1
#@ group 39
# plan 30, the list of work as the person sees it (leadpaneltests.c; docs/design/lead/lead.md LD8): the panel beside the conversation, an item's own
# conversation, the turns the main one was woken for, the menus; on the lists tests/seed_lead.py puts in the data folder. Shots lead-*, few-*, bare-*, stood-*, empty-*, group-*
panels() {   # panels <the list> <layout> <window> <the line it must say> [an argument of the program]
    local kind=$1 lay=$2 win=$3 want=$4 how=$1; shift 4
    [ "$kind" = whole ] && how=1
    fresh
    run "the list of work seen: $kind, the folder's first run"
    if ! "$PY" -I "$ROOT/tests/seed_lead.py" "$WORK/data" "$kind" > "$WORK/seed.out" 2>&1
    then echo "FAIL  the list of work seen: $kind, its data"; tail -3 "$WORK/seed.out"; fail=1; return; fi
    out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 YCODE_CORE_LINGER=0 \
          YCODE_SELFTEST_TIMEOUT=400 YCODE_SELFTEST_FILE=README.md YCODE_WINDOW="$win" YCODE_LEAD_LAYOUT="$lay" YCODE_SELFTEST_LEADPANEL="$how" "$BIN" "$@" 2>&1)
    if grep -q "$want" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q "Sanitizer\|share id" <<<"$out"
    then echo "ok    the list of work seen: $kind"
    else echo "FAIL  the list of work seen: $kind"; grep "selftest: leadpanel\|gave up\|share id\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out" | head -8; keep_out "${BASH_LINENO[0]}"; fail=1; fi
}
# a hundred that are not over, five hundred that are: what is built stays what is in view; an item's conversation says how far it is; the pointer opens one and puts one in another place
panels whole C 1100x600 "selftest: leadpanel came=1 few=1 over=1 talks=1 steps=1 log=1 draft=1 named=1 folds=1 put=1 menus=1 lit=1 sought=1 opened=1 moved=1 dropped=1 stopped=1"
# what waits holds up what comes after it: the cards' buttons
panels few B 900x700 "selftest: leadpanel few shown=1 lit=1 allowed=1 freed=1 begun=1"
# no main conversation: a page of its own, by hand; come to as the menu bar starts the window; what no word came back about is in its field again, and nothing half done is
# kept for another computer's lists
panels bare C 1100x700 "selftest: leadpanel bare page=1 number=1111 passed=1 begun=1 again=1 added=1 lost=1 forgot=1" --open-list=1
# it stopped by itself: said at the list's top; what one asks in a small window; gone on with, a turn the main conversation is woken for while that runs
panels stood C 900x500 "selftest: leadpanel stood shown=1 small=1 went=1 now=1 active=1"
# none yet: its first item, its first main conversation, a project group's
panels empty A 900x700 "selftest: leadpanel empty none=1 first=1 draft=1 keeper=1 member=1 group=1"
#@ group 41
# what is in which list, and what stays put (listtests.c, 12-30), in the three layouts, the last in a small window; on the projects, the group and its list
# tests/seed_lists.py makes. Then started again: the panels are as wide as they were dragged. Shots lists-*
lists_seen() {   # lists_seen <layout> <window> <what it says when it is started again>
    local lay=$1 win=$2 again=$3 how want
    fresh
    run "the lists seen, $lay: the folder's first run"
    rm -rf "$WORK/listed" && mkdir -p "$WORK/listed"
    if ! "$PY" -I "$ROOT/tests/seed_lists.py" "$WORK/data" "$WORK/listed" > "$WORK/seed.out" 2>&1
    then echo "FAIL  the lists seen, $lay: their data"; tail -3 "$WORK/seed.out"; fail=1; return; fi
    for how in 1 again; do
        want="selftest: lists listed=1 where=1 member=1 orphan=1 over=1 main=1 stays=1 lead=1 preview=1 bot=1 plus=1 file=1"
        [ $how = again ] && want=$again
        out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 YCODE_CORE_LINGER=0 \
              YCODE_SELFTEST_TIMEOUT=300 YCODE_SELFTEST_FILE=README.md YCODE_WINDOW="$win" YCODE_LISTS_LAYOUT="$lay" YCODE_SELFTEST_LISTS="$how" "$BIN" 2>&1)
        if grep -q "$want" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q "Sanitizer\|share id" <<<"$out"
        then echo "ok    the lists seen, $lay ($how)"
        else echo "FAIL  the lists seen, $lay ($how)"; grep "selftest: lists\|gave up\|share id\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out" | head -8; keep_out "${BASH_LINENO[0]}"; fail=1; fi
    done
}
lists_seen C 1280x760 "selftest: lists again lead=1 bot=1 preview=1"
lists_seen B 1280x760 "selftest: lists again lead=1 bot=1 preview=1"
lists_seen A 900x700 "selftest: lists again lead=0 bot=0 preview=1"   # (too narrow for two: the panel covers the conversation, and has no edge)
#@ group 1
fresh
run "turn, permission, plan, diff"
grep -q "selftest: git view files=[1-9][0-9]* diff_tab=1" <<<"$LAST" && echo "ok    Git view and the diff tab" || { echo "FAIL  Git view"; grep "git view" <<<"$LAST"; fail=1; }
grep -q "code_colored=[1-9]" <<<"$LAST" && echo "ok    syntax colors in the answer's code block" || { echo "FAIL  code block colors"; grep "code_colored" <<<"$LAST"; fail=1; }
run "restart, resume, cancel"            YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_CANCEL=2 YCODE_PROMPT="slow please"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_TERM=1 "$BIN" 2>&1)
if grep -q "selftest: preview kind=0 .* spans=[1-9]" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"; then
    echo "ok    files panel (syntax colors) and terminal"
else echo "FAIL  files panel and terminal"; grep "selftest\|Sanitizer" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# every message written out and read back (proto/wire.h, CLAUDE.md R2/R3): a turn, the files panel, the terminal
run "every message through the wire"     YCODE_SELFTEST_REUSE=1 YCODE_WIRE=1 YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_TERM=1
#@ group 2 serial
fresh
run "a base for this group"
# a program prints 30 MB in the terminal: all of it arrives, the core stops reading the shell while the UI
# is behind (CMD_TERM_ACK's credit), so the queue to the UI and the frames stay small
flood_cmd="yes 0123456789abcdefghijklmnopqrstuvwxyz0123456789abcdefghijklmnopqrstuv | head -c 30000000"
# Windows: the terminal's shell is PowerShell; ConPTY sends each line as 68 + CRLF bytes: 43 x 10,000 lines, 30.1 MB
[ -n "$WINDOWS" ] && \
    flood_cmd='$s=("0123456789abcdefghijklmnopqrstuvwxyz0123456789abcdefghijklmnopqrstuv"+"`n")*10000; 1..43|%{[Console]::Out.Write($s)}'
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_TERM=1 YCODE_SELFTEST_TERM_FLOOD=30000000 YCODE_SELFTEST_TERM_CMD="$flood_cmd"$'\r' "$BIN" 2>&1)
peak=$(sed -n 's/.*selftest: flood fed=1 .*queue_peak_kb=\([0-9]*\).*/\1/p' <<<"$out")
slow=$(sed -n 's/.*selftest: flood fed=1 .*slowest_frame_ms=\([0-9]*\).*/\1/p' <<<"$out")
if [ -n "$peak" ] && [ "$peak" -lt 4096 ] && [ "$slow" -lt 50 ] && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    terminal flood: 30 MB through, queue ${peak} KB at most, slowest frame ${slow} ms"
else echo "FAIL  terminal flood (queue_peak_kb=$peak slowest_frame_ms=$slow)"; grep "selftest: flood\|selftest: queues\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
#@ group 3
fresh
run "a base for this group"
# the editor: type at the end of a line, save, and the file on disk has it
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_EDIT=" /* edited */" "$BIN" 2>&1)
if grep -q "selftest: saved=1 dirty=0" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"; then echo "ok    editor: type and save"
else echo "FAIL  editor: type and save"; grep "selftest: saved\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# find and replace: every "return" becomes "yield" in one step, and one undo takes them all back
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_FIND="return=yield" "$BIN" 2>&1)
if grep -q "selftest: find found=1 left=0 replaced=1" <<<"$out" && grep -q "selftest: find undone=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" \
   && ! grep -q Sanitizer <<<"$out"; then echo "ok    editor: find and replace"
else echo "FAIL  editor: find and replace"; grep "selftest: find\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# find with a regular expression: a group put back in the replacement
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_FIND_REGEX=1 'YCODE_SELFTEST_FIND=(\w+)\(void\)=$1(int argc)' \
      'YCODE_SELFTEST_FIND_MADE=main(int argc)' 'YCODE_SELFTEST_FIND_TOOK=main(void)' "$BIN" 2>&1)
if grep -q "selftest: find found=1 left=0 replaced=1" <<<"$out" && grep -q "selftest: find undone=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" \
   && ! grep -q Sanitizer <<<"$out"; then echo "ok    editor: find with a regular expression"
else echo "FAIL  editor: find with a regular expression"; grep "selftest: find\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# Replace all: every match of every file the search covers, written back to the disk
printf 'alpha beta alpha\n' > "$WORK/proj/rep1.txt"; printf 'x Alpha\n' > "$WORK/proj/rep2.txt"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_REPLACE=alpha "$BIN" 2>&1)
r1=$(cat "$WORK/proj/rep1.txt"); r2=$(cat "$WORK/proj/rep2.txt")
rm -f "$WORK/proj/rep1.txt" "$WORK/proj/rep2.txt"
if grep -q "selftest: replace replaced=3" <<<"$out" && [ "$r1" = "omega beta omega" ] && [ "$r2" = "x omega" ] && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    search: replace all"
else echo "FAIL  search: replace all (r1=$r1 r2=$r2)"; grep "selftest: replace\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# staging one hunk: a committed file changed in two places; the first goes to the staging area, the second stays
seq 1 20 | sed 's/^/line /' > "$WORK/proj/stage.txt"
git -C "$WORK/proj" add stage.txt && git -C "$WORK/proj" commit -qm "stage test" stage.txt
sed -i.bak 's/^line 2$/line two/; s/^line 19$/line nineteen/' "$WORK/proj/stage.txt" && rm -f "$WORK/proj/stage.txt.bak"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_STAGE=stage.txt "$BIN" 2>&1)
staged=$(git -C "$WORK/proj" diff --cached -U0 -- stage.txt | grep -c '^+line')
unstaged=$(git -C "$WORK/proj" diff -U0 -- stage.txt | grep -c '^+line')
first=$(git -C "$WORK/proj" diff --cached -U0 -- stage.txt | grep '^+line')
git -C "$WORK/proj" reset -q -- stage.txt; git -C "$WORK/proj" rm -qf stage.txt; git -C "$WORK/proj" commit -qm "stage test done"
if grep -q "selftest: stage clicked=1" <<<"$out" && grep -q "selftest: stage picked faded=1" <<<"$out" && grep -q "selftest: stage reloaded=1" <<<"$out" && [ "$staged" = 1 ] && [ "$unstaged" = 1 ] \
   && [ "$first" = "+line two" ] && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    git: stage one hunk"
else echo "FAIL  git: stage one hunk (staged=$staged unstaged=$unstaged first=$first)"; grep "selftest: stage\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the command palette: ">" and part of a command's name, Enter runs it; quick open again, closed by a press outside it
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_PALETTE=">show search" "$BIN" 2>&1)
if grep -q "selftest: palette search=1 closed=1 away=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    command palette"
else echo "FAIL  command palette"; grep "selftest: palette\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the settings window: pages, a change kept across a restart (the core stores it), Chinese, search
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_SETTINGS=1 "$BIN" 2>&1)
out2=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_SETTINGS=1 "$BIN" 2>&1)
if grep -q "selftest: settings stored=13 rows=19 found=4 sticky=0 lang=en-US shown=1 mouse=1" <<<"$out" && grep -q "selftest: settings stored=15 " <<<"$out2" \
   && grep -q "selftest: passed" <<<"$out$out2" && ! grep -q Sanitizer <<<"$out$out2"
then echo "ok    settings window"
else echo "FAIL  settings window"; grep "selftest: settings\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out$out2" | head -5; keep_out $LINENO; fail=1; fi
# "What's new" (views/whatsnew.c): an older version run before is told once in a toast, the panel shows this build's
# changelog (all its versions marked new) in a small window, the version is remembered; the same one again: nothing told
# (shots whatsnew-toast, whatsnew)
out=$(env YCODE_WINDOW=900x700 YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_WHATSNEW=1 "$BIN" 2>&1)
if grep -q "selftest: whatsnew told=1 shown=1 allnew=1 remembered=1 again=0" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    what's new: told once after an update, the changelog's panel"
else echo "FAIL  what's new"; grep "selftest: whatsnew\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# "Devices & remote" › "Connections" (views/envview.c): 40 environments in a small window, the direct one shown
# without its key, one renamed and one removed, kept by the core (shots envs-page, envs-rename, envs-remove)
out=$(env YCODE_WINDOW=900x700 YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_ENVMANAGE=1 "$BIN" 2>&1)
if grep -q "selftest: envmanage direct kind=Direct addr=192.168.1.20:47391$" <<<"$out" && grep -q "selftest: envmanage listed=40 leaked=0" <<<"$out" \
   && grep -q "selftest: envmanage renamed=1 removed=1 left=39" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    settings: the environments managed (renamed, removed; a direct key not shown)"
else echo "FAIL  settings: the environments managed"; grep "selftest: envmanage\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the interface's size (PREF_UI_ZOOM): 110 % (fewer points, more pixels a point, the pointer divided), a key's step
# to 120 %, 150 % in a small window (it grows to the zoomed minimum), back to 100 % (shots zoom-*)
out=$(env YCODE_WINDOW=900x620 YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_ZOOM=1 "$BIN" 2>&1)
if grep -q "selftest: zoom w110=1 pointer=1 label=1 w120=1 grew=1 back=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    interface zoom"
else echo "FAIL  interface zoom"; grep "selftest: zoom\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the editor's and the terminal's fonts: the families installed here listed (a scan of the font folders), one picked
# for each, the menu searched (rows in view only), back to the default; a font kept across a restart (shots
# settings-font-menu, settings-font-search)
out=$(env YCODE_WINDOW=1100x700 YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_FONTS=1 "$BIN" 2>&1)
out2=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_FONTS=2 "$BIN" 2>&1)
if grep -Eq "selftest: fonts families=[1-9][0-9]* mono=[1-9][0-9]* code=1 term=1 menu_rows=([1-9]|1[0-6]) search_rows=[1-9][0-9]* reset=1" <<<"$out" \
   && grep -q "selftest: fonts restart family=.* ok=1" <<<"$out2" && grep -q "selftest: passed" <<<"$out$out2" && ! grep -q "Sanitizer\|share id" <<<"$out$out2"
then echo "ok    settings: editor and terminal fonts"
else echo "FAIL  settings: editor and terminal fonts"; grep "selftest: fonts\|share id\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out$out2" | head -5; keep_out $LINENO; fail=1; fi
# the settings' Permissions page: whose permissions they are, Full Disk Access, Screen Recording and Accessibility read (no prompt of the system's); scrolled to
# its rows (at the bottom of General), the body no wider than its view (wide=0: a Chinese description once pushed it)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" \
      YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_PERMS=1 "$BIN" 2>&1)
want="shown=1 full_known=1 screen_known=1 access_known=1"
[ "$(uname)" = Darwin ] || want="shown=1 full_known=0 screen_known=0 access_known=0"   # elsewhere: nothing to ask for (the page says so)
if grep -q "selftest: perms $want" <<<"$out" && grep -q "selftest: perms .* wide=0" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q "Sanitizer\|share id" <<<"$out"
then echo "ok    settings: permissions"
else echo "FAIL  settings: permissions"; grep "selftest: perms\|share id\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the editor's "Ask the agent about this": the selection with its path and line goes into the thread's composer
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_ASK=1 "$BIN" 2>&1)
if grep -q "selftest: ask thread=1 draft=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    editor: ask the agent about a selection"
else echo "FAIL  editor: ask the agent about a selection"; grep "selftest: ask\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
#@ group 21
fresh
run "a base for this group"
# more tabs than the strip holds: the last opened (shown) stays in sight, the rest behind a menu and the wheel, which
# scrolls the strip smoothly while the menu (and the ＋ after it) stay put
for i in $(seq 1 20); do echo "many $i" > "$WORK/proj/src/many$i.txt"; done
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_MANYTABS=1 "$BIN" 2>&1)
rm -f "$WORK/proj/src"/many*.txt
if grep -q "selftest: manytabs visible=1 moved=1 still=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    tabs: more than the strip holds"
else echo "FAIL  tabs: more than the strip holds"; grep "selftest: manytabs\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# unsaved edits backed up: a crash with them unsaved, then the next start has them back (and the file on disk untouched)
cp "$WORK/proj/src/main.c" "$WORK/main.before"
env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
    YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_BACKUP=crash "$BIN" >/dev/null 2>&1
backups=$(ls "$WORK/data/backups"/*.txt 2>/dev/null | wc -l | tr -d ' ')
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_BACKUP=restore "$BIN" 2>&1)
left=$(ls "$WORK/data/backups"/*.txt 2>/dev/null | wc -l | tr -d ' ')
if [ "$backups" = 1 ] && [ "$left" = 0 ] && cmp -s "$WORK/main.before" "$WORK/proj/src/main.c" && grep -q "selftest: backup restored=1 dirty=1" <<<"$out" \
   && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    unsaved edits back after a crash"
else echo "FAIL  unsaved edits back after a crash (backups=$backups left=$left)"; grep "selftest: backup\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
rm -f "$WORK/main.before"
# the file changed on disk after the backup: the old edits are not laid over it silently, the bar offers the disk's
# (a backup with the disk text's hash, and one from before the hash where the times decide)
cp "$WORK/proj/src/main.c" "$WORK/main.before"
for kind in hash old; do
  env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_BACKUP=crash "$BIN" >/dev/null 2>&1
  if [ $kind = old ]; then for b in "$WORK/data/backups"/*.txt; do perl -0pi -e 's/^([^\n]*)\t[0-9a-f]{8}\n/$1\n/' "$b"; done; fi
  sleep 1; printf '/*disk*/\n' >>"$WORK/proj/src/main.c"
  out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
        YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_BACKUP=moved "$BIN" 2>&1)
  left=$(ls "$WORK/data/backups"/*.txt 2>/dev/null | wc -l | tr -d ' ')
  if [ "$left" = 0 ] && grep -q "selftest: backup restored=1 dirty=1 disk_bar=1" <<<"$out" && grep -q "selftest: backup took_disk=1 dirty=0" <<<"$out" \
     && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
  then echo "ok    a backup older than the file on disk offers both ($kind)"
  else echo "FAIL  a backup older than the file on disk offers both ($kind, left=$left)"; grep "selftest: backup\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
  cp "$WORK/main.before" "$WORK/proj/src/main.c"
done
rm -f "$WORK/main.before"
# each project keeps its own tabs: a second project, a file browsed in it, back and forth
mkdir -p "$WORK/proj2" && echo "notes" > "$WORK/proj2/notes.txt"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_PROJECTS="$WORK/proj2" "$BIN" 2>&1)
rm -rf "$WORK/proj2"
if grep -q "selftest: projects fresh=0 back=1 again=1 restored=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    each project keeps its tabs"
else echo "FAIL  each project keeps its tabs"; grep "selftest: projects\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# 12-10: a project removed from the list keeps its threads (its thread running then); its folder added again brings them
# back, its tile's name too (shots dock-running-solid / -plain / -gradient: the running tile, named, in the bottom Dock)
mkdir -p "$WORK/proj-aside" && echo "hi" > "$WORK/proj-aside/a.txt"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_PROJASIDE="$WORK/proj-aside" "$BIN" 2>&1)
rm -rf "$WORK/proj-aside"
if grep -q "selftest: projaside gone=1 back=1 kept=1 named=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a project removed keeps its threads, back with its folder"
else echo "FAIL  a project removed keeps its threads"; grep "selftest: projaside\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# 12-10: a switch to a project goes to its thread to review first of all, else its running one (the Dock, its header); the
# thread page to the running one; once looked at, the running one, still so after the project's tabs came back. 12-11, the
# workbench: an error not seen > waiting > to review > running > what it last showed (its blank page, a thread)
mkdir -p "$WORK/proj-focus" && echo "hi" > "$WORK/proj-focus/a.txt" && (cd "$WORK/proj-focus" && git init -q && git add . && git -c user.email=t@t -c user.name=t commit -qm i)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_PROJFOCUS="$WORK/proj-focus" "$BIN" 2>&1)
rm -rf "$WORK/proj-focus"
if grep -q "selftest: projfocus dock=1 head=1 page=1 running=1 notified=1" <<<"$out" && grep -q "selftest: projfocus bench order=1 blank=1 last=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a project switched to: its thread to accept, else its running one"
else echo "FAIL  a project switched to: its thread to accept"; grep "selftest: projfocus\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# batch 14 D1: each project's summary (EV_PROJECT_SUMMARY): come at start; a request waiting counted and listed; the turn's
# changes to review, its end not seen while looked at from elsewhere, seen once looked at; marked unread (stays while shown), read,
# undone, seen when come back to (shot thread-unread); a second project moved first and back
mkdir -p "$WORK/proj3" && echo "x" > "$WORK/proj3/x.txt"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_PROJSUM="$WORK/proj3" "$BIN" 2>&1)
rm -rf "$WORK/proj3"
if grep -q "selftest: projsum arrived=1 waiting=1 listed=1 review=1 unseen=1 seen=1 moved=1 back=1" <<<"$out" && grep -q "selftest: projsum pinged=1 review_listed=1" <<<"$out" && grep -q "selftest: projsum marked=1 stays=1 reread=1 again=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    projects' summaries: waiting, review, not seen, seen; projects moved"
else echo "FAIL  projects' summaries"; grep "selftest: projsum\|gave up\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# batch 14 D2: the project tiles' states (shots tiles-light, tiles-dark), each change played once (tiles-playing), animations
# off: still, no frame asked for by them (tiles-still)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_TILES=1 "$BIN" 2>&1)
if grep -q "selftest: tiles playing=1 quiet_when_off=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    project tiles: states, a change played once, still with animations off"
else echo "FAIL  project tiles"; grep "selftest: tiles\|gave up\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# batch 14 B1, the workbench: A's sidebar, the page alone; a file opened: the editor beside the page (covering it in a
# narrow card), no drawer; the sidebar's views its own; the last tab closed: the panel closes; C and back; under 1000 the
# sidebar floats over the main card (shots bench-page, bench-file, bench-nosidebar)
for size in 1400x900 900x700; do
    out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
          YCODE_WINDOW=$size YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_LAYOUTBENCH=1 "$BIN" 2>&1)
    if grep -q "selftest: layoutbench page=1 file=1 views=1 closed=1 back=1 floats=1 order=1 drag=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
    then echo "ok    the workbench layout at $size"
    else echo "FAIL  the workbench layout at $size"; grep "selftest: layoutbench\|gave up\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
done
# batch 14 D4, the project Dock's rail: 60 projects; the workbench's rail, only the tiles in view prepared (shot dock-rail);
# resting on a tile, its card (dock-rail-card); the first tile dragged two rows down: the order in the core; C: no rail; A:
# none until turned on, then the rail (dock-rail-a); the bottom Dock: a tile's menu keeps it, the pointer away and after an
# item is picked (dock-bottom-menu); 12-14: a tile dragged to the third place (dock-bottom-drag), the window away with the
# pointer left on it (it goes), the handle on the message box (dock-composer, two tiles named, one wrapped), a folder
# opened as by the dialog (switched to); the 60 removed after
for size in 1100x600 900x700; do
    rm -rf "$WORK/dockdirs"; mkdir -p "$WORK/dockdirs"
    out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
          YCODE_WINDOW=$size YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_DOCK="$WORK/dockdirs" "$BIN" 2>&1)
    if grep -q "selftest: dock made=1 rail=1 virt=1 card=1 moved=1 c_none=1 a_off=1 a_on=1" <<<"$out" && grep -q "selftest: dock bottom open=1 all=1 kept=1 card=1 shut=1 auto=1" <<<"$out" \
       && grep -q "selftest: dock bottom menu open=1 away=1 picked=1" <<<"$out" \
       && grep -q "selftest: dock bottom drag=1 blur=1 notch=1 switch=1" <<<"$out" \
       && grep -q "selftest: dock pictures found=1 bytes=1 initials=1 again=1" <<<"$out" \
       && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
    then echo "ok    the project Dock's rail at $size"
    else echo "FAIL  the project Dock's rail at $size"; grep "selftest: dock\|gave up\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
done
rm -rf "$WORK/dockdirs"
# unsaved edits survive the pane showing another file, and come back with it
echo "other" > "$WORK/proj/src/park.txt"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_PARK=1 "$BIN" 2>&1)
rm -f "$WORK/proj/src/park.txt"
if grep -q "selftest: park kept=1 dirty=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    unsaved edits kept across tabs"
else echo "FAIL  unsaved edits kept across tabs"; grep "selftest: park\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# a project browsed with no thread selected: its tree lists, and a file opens
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_BROWSE=1 "$BIN" 2>&1)
if grep -q "selftest: browse thread=1 listed=1 editor=1 selected=0" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    browse a project without a thread"
else echo "FAIL  browse a project without a thread"; grep "selftest: browse\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the start page: every tab closed
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_START=1 "$BIN" 2>&1)
if grep -q "selftest: start tabs=0" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    start page"
else echo "FAIL  start page"; grep "selftest: start\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the threads panel at the sidebar's foot: open under the outline, closed to its header (shots threads-open, threads-closed)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_SESSIONS=1 "$BIN" 2>&1)
if grep -q "selftest: sessions threads=[1-9][0-9]* open_h=1 closed_h=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    threads panel"
else echo "FAIL  threads panel"; grep "selftest: sessions\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# folds kept across a restart (session.c "folds"): a project's group, the pinned and archived groups, the bots' panel,
# a Git view group and a branch card group, as the first run left them; the second run puts them back
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_FOLDS=1 "$BIN" 2>&1)
out2=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_FOLDS=2 "$BIN" 2>&1)
if grep -q "selftest: folds set project=1" <<<"$out" && grep -q "selftest: folds kept=1" <<<"$out2" && grep -q "selftest: passed" <<<"$out$out2" && ! grep -q Sanitizer <<<"$out$out2"
then echo "ok    folds kept across a restart"
else echo "FAIL  folds kept across a restart"; grep "selftest: folds\|Sanitizer\|ERROR\|timeout at step" <<<"$out$out2" | head -5; keep_out $LINENO; fail=1; fi
# a thread's composer kept across a restart (session.c "thread_drafts"): its text (16 KB, CJK), a quote and a file
# written in and not sent; the second run puts them back
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_THREADDRAFT=1 "$BIN" 2>&1)
out2=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_THREADDRAFT=2 "$BIN" 2>&1)
if grep -q "selftest: threaddraft set thread=[1-9]" <<<"$out" && grep -q "selftest: threaddraft kept=1" <<<"$out2" && grep -q "selftest: passed" <<<"$out$out2" && ! grep -q Sanitizer <<<"$out$out2"
then echo "ok    a thread's unsent message kept across a restart"
else echo "FAIL  a thread's unsent message kept across a restart"; grep "selftest: threaddraft\|Sanitizer\|ERROR\|timeout at step" <<<"$out$out2" | head -5; keep_out $LINENO; fail=1; fi
# panes: ⌘\\ splits, a click focuses the other pane, the divider drags, a tab dropped on a pane's edge splits it, an empty pane goes
for n in 1 2 3; do echo "tab $n" > "$WORK/proj/src/tab$n.txt"; done
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/tab1.txt YCODE_SELFTEST_PANES=1 "$BIN" 2>&1)
if grep -q "selftest: panes split=1 focus=1 divider=1 dropped=1 pruned=1 lifted=1 moved_back=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    panes: split, focus, divider, drop (the tab at the pointer), close"
else echo "FAIL  panes: split, focus, divider, drop, close"; grep "selftest: panes\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# someone else changes the files of two panes (one written in place, one renamed over) and adds a file:
# both editors take the new text, the tree shows the new file and the git letters (folder watches, RK_FILESTAT,
# RK_DIR, RK_GITSTATUS; nothing polled)
for n in 1 2; do echo "tab $n" > "$WORK/proj/src/tab$n.txt"; done
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/tab1.txt YCODE_SELFTEST_WATCH=1 "$BIN" 2>&1)
rm -f "$WORK/proj/src/fresh.txt"; git -C "$WORK/proj" checkout -q -- README.md
if grep -q "selftest: watch other_pane=1 focused=1 tree=1 letters=MU" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    files changed by someone else: both panes, the tree and its git letters follow"
else echo "FAIL  files changed by someone else"; grep "selftest: watch\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# tabs: a preview tab (its name lighter, shot tab-preview); a tab dragged past two others lands after them, drawn at
# the pointer on the way (shot tabs-lift); one dragged off its strip, Esc, let go: it stays
for n in 1 2 3; do echo "tab $n" > "$WORK/proj/src/tab$n.txt"; done
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/tab1.txt YCODE_SELFTEST_TABDRAG=1 "$BIN" 2>&1)
rm -f "$WORK/proj/src/tab1.txt" "$WORK/proj/src/tab2.txt" "$WORK/proj/src/tab3.txt"
before=$(sed -n 's/.*tabdrag before a=\([0-9]*\) c=\([0-9]*\) preview=1.*/\1 \2/p' <<<"$out")
after=$(sed -n 's/.*tabdrag after a=\([0-9]*\) c=\([0-9]*\).*/\1 \2/p' <<<"$out")
flipped=0   # tab 1 was on one side of tab 3 and is now on the other
if [ -n "$before" ] && [ -n "$after" ]; then
    if [ "${before% *}" -lt "${before#* }" ] && [ "${after% *}" -gt "${after#* }" ]; then flipped=1; fi
    if [ "${before% *}" -gt "${before#* }" ] && [ "${after% *}" -lt "${after#* }" ]; then flipped=1; fi
fi
if [ $flipped = 1 ] && grep -q "selftest: tabdrag lift follows=1 slot=1 escaped=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    tabs: preview tab, drag to reorder (the tab at the pointer, Esc)"
else echo "FAIL  tabs: preview tab, drag to reorder"; grep "selftest: tabdrag\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
#@ group 4
fresh
run "a base for this group"
# the caret slides (Gliding) to a new line and rests there
printf 'a\nb\nc\nd\ne\nf\ng\nh\ni\nj\n' > "$WORK/proj/src/slide.txt"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/slide.txt YCODE_SELFTEST_SLIDE=1 YCODE_SELFTEST_FOCUS=1 "$BIN" 2>&1)
rm -f "$WORK/proj/src/slide.txt"
if grep -q "selftest: slide between=1 rests=1 painted=1 typed=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    editor: caret slide"
else echo "FAIL  editor: caret slide"; grep "selftest: slide\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# folding: the block around the caret folds, the down arrow steps over it, a caret moved inside opens it;
# scrolled to the bottom, folding keeps the fold line anchored (temporary bottom slack, ratcheted down on scroll up)
{ echo "class A:"; echo "    def f(self):"; for i in $(seq 1 40); do echo "        x$i = $i"; done; echo "    def g(self):"; for i in $(seq 1 20); do echo "        g$i = $i"; done; echo "    def h(self):"; for i in $(seq 1 20); do echo "        h$i = $i"; done; echo "    def tail(self):"; echo "        pass"; } > "$WORK/proj/src/fold.py"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/fold.py YCODE_SELFTEST_FOLD=1 "$BIN" 2>&1)
rm -f "$WORK/proj/src/fold.py"
if grep -q "selftest: fold hidden=40 down=42 opened=1 clicked=40,0 bottom_hold=1 ratchet=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    editor: folding"
else echo "FAIL  editor: folding"; grep "selftest: fold\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the editor scrolls no further than its last line at the bottom, and sideways (wheel, caret) on a long line
{ for i in $(seq 1 200); do echo "int x$i = $i;"; done; printf 'char *s = "%0600d";\n' 0; echo "int y;"; echo "int z;"; } > "$WORK/proj/src/wide.c"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/wide.c YCODE_SELFTEST_HSCROLL=1 "$BIN" 2>&1)
rm -f "$WORK/proj/src/wide.c"
if grep -q "selftest: hscroll bottom=1 wheel=1 reveal=1 back=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    editor: scrolling (end, sideways)"
else echo "FAIL  editor: scrolling (end, sideways)"; grep "selftest: hscroll\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# sticky lines: scrolled into a nested block, the blocks' first lines stay at the top
{ echo "class A:"; echo "    def f(self):"; for i in $(seq 1 100); do echo "        x$i = $i"; done; } > "$WORK/proj/src/sticky.py"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/sticky.py YCODE_SELFTEST_STICKYLINES=1 "$BIN" 2>&1)
rm -f "$WORK/proj/src/sticky.py"
if grep -q "selftest: sticky lines=0,1$" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    editor: sticky lines"
else echo "FAIL  editor: sticky lines"; grep "selftest: sticky\|selftest: tree hover\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# many carets: three in a column type at once and undo as one step; ⌘D takes the next occurrence
printf 'a\nb\nc\nfoo bar foo\n' > "$WORK/proj/src/carets.txt"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/carets.txt YCODE_SELFTEST_CARETS=1 "$BIN" 2>&1)
rm -f "$WORK/proj/src/carets.txt"
if grep -q "selftest: carets n=3 typed=1 undone=1 selectnext=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    editor: many carets"
else echo "FAIL  editor: many carets"; grep "selftest: carets\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# toggling a line comment (⌘/) and back; the bracket next to the caret and its partner
printf 'int main(void) { return 0; }\n' > "$WORK/proj/src/ops.c"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/ops.c YCODE_SELFTEST_EDITOPS=1 "$BIN" 2>&1)
rm -f "$WORK/proj/src/ops.c"
if grep -q "selftest: editops commented=1 restored=1 bracket=8,13" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    editor: comment toggle and bracket matching"
else echo "FAIL  editor: comment toggle and bracket matching"; grep "selftest: editops\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# go to definition (F12) in another file of the project, then usages (shift F12) back
printf 'static int count(const char *s)\n{\n    return 0;\n}\n' > "$WORK/proj/src/defs.c"
printf '#include "defs.h"\nint main(void) {\n    return count("x"); // count here is a comment\n}\n' > "$WORK/proj/src/use.c"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/use.c YCODE_SELFTEST_GOTODEF=1 "$BIN" 2>&1)
rm -f "$WORK/proj/src/defs.c" "$WORK/proj/src/use.c"
if grep -q "selftest: gotodef opened=src/defs.c selected=1" <<<"$out" && grep -q "selftest: usages count=1 in_use=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" \
   && ! grep -q Sanitizer <<<"$out"; then echo "ok    go to definition and usages"
else echo "FAIL  go to definition and usages"; grep "selftest: gotodef\|selftest: usages\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the outline under the files tree: the symbols of the open C file
printf '#define LIMIT 3\n\nstatic int count(const char *s)\n{\n    return 0;\n}\n' > "$WORK/proj/src/outline.c"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/outline.c YCODE_SELFTEST_OUTLINE=1 "$BIN" 2>&1)
out2=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/outline.c YCODE_SELFTEST_GOTOSYM=@cou "$BIN" 2>&1)
if grep -q "selftest: gotosym line=2 selected=1" <<<"$out2" && grep -q "selftest: passed" <<<"$out2"; then echo "ok    quick open: @ goes to a symbol"
else echo "FAIL  quick open: @ goes to a symbol"; grep "selftest: gotosym\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out2" | head -5; keep_out $LINENO; fail=1; fi
rm -f "$WORK/proj/src/outline.c"
if grep -q "selftest: outline symbols=2 first=LIMIT" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"; then echo "ok    outline of the open file"
else echo "FAIL  outline of the open file"; grep "selftest: outline\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the file changes on disk while it is open (an agent writing it): taken in as one undoable step
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_DISK="/* written by an agent */" "$BIN" 2>&1)
if grep -q "selftest: disk_merged=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"; then echo "ok    editor: the file changes on disk"
else echo "FAIL  editor: the file changes on disk"; grep "selftest: disk\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# quick open: ⌘P, "main", Enter opens src/main.c
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_PICK=main "$BIN" 2>&1)
if grep -q "selftest: picked=src/main.c" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"; then echo "ok    quick open"
else echo "FAIL  quick open"; grep "selftest: picked\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the window comes back as it was: the file tab and the files view of the run above (VIEW_FILES is 0)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 "$BIN" 2>&1)
if grep -q "selftest: tabs=[2-9] file_tabs=1 sidebar_view=0" <<<"$out" && grep -q "selftest: passed" <<<"$out"; then echo "ok    tabs and sidebar restored"
else echo "FAIL  tabs and sidebar restored"; grep "selftest: tabs\|Sanitizer" <<<"$out" | head -3; keep_out $LINENO; fail=1; fi
# while the agent works, the file it wrote this turn is marked in the files view (from its checkpoint)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_PROMPT="slow please" YCODE_SELFTEST_AGENTMARK=1 "$BIN" 2>&1)
if grep -q "selftest: agent mark=1 untouched_marked=0" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"; then echo "ok    files the agent changed this turn"
else echo "FAIL  files the agent changed this turn"; grep "selftest: agent\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# a long folder scrolled in the files view: its row stays pinned at the top
mkdir -p "$WORK/proj/many" && for i in $(seq 1 40); do printf 'x\n' > "$WORK/proj/many/f$i.txt"; done
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_STICKY=many "$BIN" 2>&1)
if grep -q "selftest: sticky pinned=1 top=many" <<<"$out" && grep -q "selftest: tree hover rows=0 head=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"; then echo "ok    sticky folder in the tree"
else echo "FAIL  sticky folder in the tree"; grep "selftest: sticky\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
rm -rf "$WORK/proj/many"
# symbolic links in the tree: a folder's opens as one, a file's as a file, a broken one says so
mkdir -p "$WORK/proj/real" && printf 'x\n' > "$WORK/proj/real/inside.txt"
if [ -n "$WINDOWS" ]; then   # MSYS' ln -s copies: junctions for the folders (a broken one to a folder not there), the file's
    link_dir "$WORK/proj/real" "$WORK/proj/linkdir"
    link_dir "$WORK/proj/nowhere" "$WORK/proj/broken"   # (mklink /J makes it though the target is not there)
    cmd //c mklink "$(cygpath -w "$WORK/proj/linkfile")" README.md >/dev/null 2>&1   # a file's link: an elevated session or developer mode
else
    ln -sfn real "$WORK/proj/linkdir" && ln -sfn README.md "$WORK/proj/linkfile" && ln -sfn nowhere "$WORK/proj/broken"
fi
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_SYMLINK=1 "$BIN" 2>&1)
if grep -q "selftest: symlink dir=1/1 file=0/1 broken=0/2 folder_first=1" <<<"$out" && grep -q "selftest: symlink inside=inside.txt broken_error=.*link" <<<"$out" \
   && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"; then echo "ok    symbolic links in the tree"
else echo "FAIL  symbolic links in the tree"; grep "selftest: symlink\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
rm -rf "$WORK/proj/real" "$WORK/proj/linkdir" "$WORK/proj/linkfile" "$WORK/proj/broken"
# a new file from the files view: created (never over one), opened in a tab
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_NEWFILE=fresh.c YCODE_TRASH_DIR="$WORK/trash" "$BIN" 2>&1)
if grep -q "selftest: newfile exists=1 opened=1" <<<"$out" && grep -q "selftest: rename on_disk=1 tab_followed=1" <<<"$out" \
   && grep -q "selftest: trash gone=1 in_trash=1 tab_closed=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    new file, rename and trash from the tree"
else echo "FAIL  new file, rename and trash"; grep "selftest: newfile\|selftest: rename\|selftest: trash\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the tree's drag and drop: a row dragged onto a folder (moved), two picked with Cmd and copied, a copy beside itself
# ("a 2.txt"), a file from outside dropped on a folder (copied in, not attached to the message)
mkdir -p "$WORK/proj/docs" && printf 'a\n' > "$WORK/proj/a.txt" && printf 'b\n' > "$WORK/proj/b.txt" && printf 'keep\n' > "$WORK/proj/docs/keep.md"
printf 'from outside\n' > "$WORK/outside.txt"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_TREEDND="$WORK/outside.txt" "$BIN" 2>&1)
if grep -q "selftest: treednd moved=1 left=1 drops=1" <<<"$out" && grep -q "selftest: treednd selected=2" <<<"$out" \
   && grep -q "selftest: treednd copied=1 kept=1 reselected=2" <<<"$out" && grep -q "selftest: treednd dup=1 imported=1 attached=0" <<<"$out" \
   && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"; then echo "ok    drag and drop in the tree"
else echo "FAIL  drag and drop in the tree"; grep "selftest: treednd\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
rm -rf "$WORK/proj/docs" "$WORK/proj/a.txt" "$WORK/proj/b.txt" "$WORK/proj/src/b.txt" "$WORK/proj/src/README.md" "$WORK/proj/src/outside.txt" "$WORK/outside.txt"
# search across the folder: "return" in src/main.c (and nowhere else that git lists), opened with the match selected
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_SEARCH=return "$BIN" 2>&1)
if grep -q "selftest: search hits=[1-9]" <<<"$out" && grep -q "selftest: search opened=.* selected=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" \
   && ! grep -q Sanitizer <<<"$out"; then echo "ok    search across the folder"
else echo "FAIL  search across the folder"; grep "selftest: search\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
if [ -n "$WINDOWS" ]; then echo "skip  terminal Kitty image (Windows: no image comes through ConPTY)"; else
    "$PY" -I "$ROOT/tests/kitty_png.py" "$WORK/kitty.sh"
    out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
          YCODE_SELFTEST_TERM=1 YCODE_SELFTEST_TERM_CMD="sh $WORK/kitty.sh"$'\r' "$BIN" 2>&1)
    if grep -q "selftest: terminal images=1" <<<"$out" && grep -q "selftest: passed" <<<"$out"; then echo "ok    terminal Kitty image"
    else echo "FAIL  terminal Kitty image"; grep "selftest\|Sanitizer" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
fi
"$PY" -I -c "import sys; open(sys.argv[1], 'w').write(''.join('line %d of a large file\n' % (i + 1) for i in range(200000)))" "$WORK/proj/big.log"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=big.log YCODE_SELFTEST_FILE_LINE=150000 "$BIN" 2>&1)
first=$(sed -n 's/.*selftest: preview kind=3 lines=200000 shown=[1-9][0-9]* spans=[0-9]* first=line \([0-9]*\) .*/\1/p' <<<"$out")
if [ -n "$first" ] && [ "$first" -gt 149000 ] && [ "$first" -le 150000 ] && grep -q "selftest: passed" <<<"$out"; then echo "ok    large file, read by line"
else echo "FAIL  large file, read by line"; grep "selftest\|Sanitizer" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
#@ group 25
fresh
run "a base for this group"
"$PY" -I -c "import sys; open(sys.argv[1], 'w').write(''.join('line %d of a large file\n' % (i + 1) for i in range(200000)))" "$WORK/proj/big.log"
# written over in place while open: the editor's copy is its own, and it opens the new text
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=big.log YCODE_SELFTEST_FILE_LINE=150000 YCODE_SELFTEST_REWRITE=1 "$BIN" 2>&1)
if grep -q "selftest: rewrite after=rewritten 1 lines=60000" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    large file written over while open"
else echo "FAIL  large file written over while open"; grep "selftest: rewrite\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
rm -f "$WORK/proj/big.log"
mkdir -p "$WORK/proj/many"; for i in $(seq 1 20); do echo "$i" > "$WORK/proj/many/note-$i.txt"; done   # (more rows than the list shows)
run "@ mentions"                         YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_MENTION=mai
grep -qE "selftest: mention last=[1-9][0-9]+ seen=1" <<<"$LAST" || { echo "FAIL  @ mentions: the picked row scrolls into view"; fail=1; }
rm -rf "$WORK/proj/many"
grep -q "selftest: mention picked=1" <<<"$LAST" || { echo "FAIL  @ mentions: Return takes the match"; fail=1; }
grep -q "selftest: mention return-takes=1" <<<"$LAST" || { echo "FAIL  @ mentions: Return on the list takes the row, sends nothing"; fail=1; }
grep -q "selftest: mention click-takes=1" <<<"$LAST" || { echo "FAIL  @ mentions: a click on an agent row takes it, sends nothing"; fail=1; }
grep -q "selftest: mention bare who=[1-9]" <<<"$LAST" || { echo "FAIL  @ mentions: a bare @ lists the agents"; fail=1; }
grep -q "selftest: mention stale-who sends=1" <<<"$LAST" || { echo "FAIL  @ mentions: Return after \"@Name text\" sends, not the closed list's row"; fail=1; }
run "many scripts in chat and terminal"   YCODE_SELFTEST_REUSE=1 YCODE_PROMPT="中文 한국어 日本語かな Ελληνικά Русский ไทย ✓ → ∑ ⌘" \
    YCODE_SELFTEST_TERM=1 YCODE_SELFTEST_TERM_CMD="printf '中文终端 한글 Ελληνικά Русский ┌─┐ ✓\\n'"$'\r'
w=$(LC_ALL=C sed -n 's/.*selftest: chinese font=[^ -][^ ]* medium=[^ ]* width=\([0-9]*\) mono_width=\([0-9]*\).*/\1 \2/p' <<<"$LAST")
if [ -n "$w" ] && [ "${w% *}" -ge 20 ] && [ "${w#* }" -ge 20 ]; then echo "ok    system Chinese font as the fallback"
else echo "FAIL  system Chinese font"; grep "chinese" <<<"$LAST"; keep_out $LINENO; fail=1; fi
found=$(LC_ALL=C sed -n 's/.*selftest: fonts loaded=[0-9]* found=\([0-9]*\).*/\1/p' <<<"$LAST")
if [ -n "$found" ] && [ "$found" -ge 2 ]; then echo "ok    system fonts per character ($found loaded)"
else echo "FAIL  system fonts per character"; grep "fonts loaded" <<<"$LAST"; keep_out $LINENO; fail=1; fi
# the terminal's cursor on a wide character covers its two cells; an input method's composition is drawn at the cursor
run "terminal: wide cursor and IME composition"   YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FOCUS=1 YCODE_SELFTEST_TERM=1 YCODE_SELFTEST_TERM_IME=1 \
    YCODE_SELFTEST_TERM_CMD="clear; printf '\\033[48;5;60m> 现在 gitlab 的分支\\033[0m\\n\\033[4m下划线中文\\033[0m\\n中文\\b\\b'; sleep 20"$'\r'
grep -q "selftest: term ime cursor_cells=2" <<<"$LAST" || { echo "FAIL  terminal: the cursor on a wide character covers two cells"; grep "term ime" <<<"$LAST"; fail=1; }
grep -q "selftest: term ime preedit_cols=6 cursor_cells=0" <<<"$LAST" || { echo "FAIL  terminal: the composition drawn at the cursor"; grep "term ime" <<<"$LAST"; fail=1; }
# the shell chosen in the settings (terminal.shell) runs; a program's title (OSC 2) names the tab, its notification
# (OSC 9) goes to the system (the window is hidden: nobody looks), the bell is counted
if [ -n "$WINDOWS" ]; then   # no /bin/sh for a native program: Git for Windows' bash, whose $0 says /usr/bin/bash (MSYS would
    # turn that value into C:/Program Files/Git/usr/bin/bash on its way to ycode.exe: MSYS2_ENV_CONV_EXCL keeps it); its
    # prompt would set the title again (PS1 plain), and ConPTY handles OSC 2 itself, later than it passes OSC 9 on: a pause between
    run "terminal: chosen shell, title and notification"   YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FOCUS=1 YCODE_SELFTEST_TERM=1 YCODE_SELFTEST_TERM_TITLE=1 \
        YCODE_SELFTEST_TERM_SHELL="$(cygpath -m /usr/bin/bash.exe)" YCODE_SELFTEST_TERM_SHELL_SAYS=/usr/bin/bash \
        MSYS2_ENV_CONV_EXCL=YCODE_SELFTEST_TERM_SHELL_SAYS \
        YCODE_SELFTEST_TERM_CMD="PS1='\$ '; printf '\\033]2;build: ycode\\007\\007'; sleep 0.5; printf '\\033]9;tests done\\007'; printf 'S=%s\\n' \"\$0\""$'\r'
else
    run "terminal: chosen shell, title and notification"   YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FOCUS=1 YCODE_SELFTEST_TERM=1 YCODE_SELFTEST_TERM_TITLE=1 \
        YCODE_SELFTEST_TERM_SHELL=/bin/sh YCODE_SELFTEST_TERM_CMD="printf '\\033]2;build: ycode\\007\\007\\033]9;tests done\\007'; printf 'S=%s\\n' \"\$0\""$'\r'
fi
grep -q "selftest: term title=\[build: ycode\] titles=[1-9][0-9]* bells=[1-9][0-9]* notes=1 posted=1 post_id=term-.* post_title=\[build: ycode\] shell_ok=1" <<<"$LAST" \
    || { echo "FAIL  terminal: chosen shell, title, bell and notification"; grep "term title" <<<"$LAST"; fail=1; }
# the wheel over a program that handles scrolling goes to it (its tty echoes what came): wheel buttons to one that
# tracks the mouse, arrow keys to a full-screen one (alternate scroll); in the shell it scrolls the history (sent=0)
if [ -n "$WINDOWS" ]; then
    # the terminal's shell is PowerShell: the modes written by it ([Console]::Write; MSYS' printf.exe globs an argument
    # with [ and ? in it and loses the escapes). What came is not checked: conhost turns the input into INPUT_RECORDs,
    # no tty echoes it back (docs/platform.md), so only that ycode sent it
    run "terminal: the wheel to a mouse-tracking program"   YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FOCUS=1 YCODE_SELFTEST_TERM=1 YCODE_SELFTEST_TERM_WHEEL=1 \
        YCODE_SELFTEST_TERM_CMD='clear; [Console]::Write([char]27 + "[?1049h" + [char]27 + "[?1000h" + [char]27 + "[?1006h"); Start-Sleep 20'$'\r'
    grep -q "selftest: term wheel sent=3 " <<<"$LAST" || { echo "FAIL  terminal: wheel buttons to a mouse-tracking program"; grep "term wheel" <<<"$LAST"; fail=1; }
    run "terminal: the wheel to a full-screen program"   YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FOCUS=1 YCODE_SELFTEST_TERM=1 YCODE_SELFTEST_TERM_WHEEL=1 \
        YCODE_SELFTEST_TERM_CMD='clear; [Console]::Write([char]27 + "[?1049h"); Start-Sleep 20'$'\r'
    grep -q "selftest: term wheel sent=3 " <<<"$LAST" || { echo "FAIL  terminal: arrow keys to a full-screen program"; grep "term wheel" <<<"$LAST"; fail=1; }
    echo "skip  terminal: what the program got from the wheel (Windows: conhost echoes no input back)"
else
    run "terminal: the wheel to a mouse-tracking program"   YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FOCUS=1 YCODE_SELFTEST_TERM=1 YCODE_SELFTEST_TERM_WHEEL=1 \
        YCODE_SELFTEST_TERM_CMD="clear; printf '\\033[?1049h\\033[?1000h\\033[?1006h'; sleep 20"$'\r'
    grep -q "selftest: term wheel sent=3 mouse_up=1 mouse_down=1" <<<"$LAST" || { echo "FAIL  terminal: wheel buttons to a mouse-tracking program"; grep "term wheel" <<<"$LAST"; fail=1; }
    run "terminal: the wheel to a full-screen program"   YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FOCUS=1 YCODE_SELFTEST_TERM=1 YCODE_SELFTEST_TERM_WHEEL=1 \
        YCODE_SELFTEST_TERM_CMD="clear; printf '\\033[?1049h'; sleep 20"$'\r'
    grep -q "selftest: term wheel sent=3 .* arrow_up=1 arrow_down=1" <<<"$LAST" || { echo "FAIL  terminal: arrow keys to a full-screen program"; grep "term wheel" <<<"$LAST"; fail=1; }
fi
run "terminal: the wheel in the shell scrolls the history"   YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FOCUS=1 YCODE_SELFTEST_TERM=1 YCODE_SELFTEST_TERM_WHEEL=1 \
    YCODE_SELFTEST_TERM_CMD="clear; seq 200"$'\r'
grep -q "selftest: term wheel sent=0 " <<<"$LAST" || { echo "FAIL  terminal: the wheel in the shell went to it"; grep "term wheel" <<<"$LAST"; fail=1; }
# a paste into a prompt that did not ask for bracketed paste (a password's: no echo) is the bare text; one that asked gets
# it framed in ESC[200~ ... ESC[201~ (6 + 6 + 6 bytes). A click and a drag over a mouse-tracking program go to it
if [ -n "$WINDOWS" ]; then
    echo "skip  terminal: paste and clicks to a program (Windows: conhost echoes no input back)"
else
    run "terminal: a paste into a password prompt"   YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FOCUS=1 YCODE_SELFTEST_TERM=1 YCODE_SELFTEST_TERM_PASTE=secret YCODE_SELFTEST_TERM_PASTE_LEN=6 \
        YCODE_SELFTEST_TERM_CMD="clear; stty -echo; read -r P; stty echo; printf 'len=%d\\n' \"\${#P}\""$'\r'
    grep -q "selftest: term paste got=1" <<<"$LAST" || { echo "FAIL  terminal: a paste carried markers the program did not ask for"; grep "term paste\|paste:" <<<"$LAST"; fail=1; }
    run "terminal: a paste to a program that asked for bracketed paste"   YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FOCUS=1 YCODE_SELFTEST_TERM=1 YCODE_SELFTEST_TERM_PASTE=secret YCODE_SELFTEST_TERM_PASTE_LEN=18 \
        YCODE_SELFTEST_TERM_CMD="clear; printf '\\033[?2004h'; stty -echo; read -r P; stty echo; printf '\\033[?2004l'; printf 'len=%d\\n' \"\${#P}\""$'\r'
    grep -q "selftest: term paste got=1" <<<"$LAST" || { echo "FAIL  terminal: a bracketed paste"; grep "term paste\|paste:" <<<"$LAST"; fail=1; }
    run "terminal: clicks to a mouse-tracking program"   YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FOCUS=1 YCODE_SELFTEST_TERM=1 YCODE_SELFTEST_TERM_CLICK=1 \
        YCODE_SELFTEST_TERM_CMD="clear; printf '\\033[?1049h\\033[?1002h\\033[?1006h'; sleep 20"$'\r'
    grep -q "selftest: term click sent=3 press=1 drag=1 release=1 selected=0" <<<"$LAST" || { echo "FAIL  terminal: clicks to a mouse-tracking program"; grep "term click" <<<"$LAST"; fail=1; }
fi
# a right click on a tree row: the menu, drawn whole at once (Winc's sizes, no motion)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_MENU=1 "$BIN" 2>&1)
if grep -q "selftest: menu shown" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    context menu"
else echo "FAIL  context menu"; grep "selftest: menu\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the gap between the cards dragged: the sidebar's width, at least 260, the main card keeps 320
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_SPLIT=1 "$BIN" 2>&1)
if grep -q "selftest: split widened=80 narrowest=260 widest=[0-9]* room=320" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    sidebar width dragged, within bounds"
else echo "FAIL  sidebar width dragged"; grep "selftest: split\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# a long name in the tree, hovered: its row shown whole over the editor, growing in
printf 'x\n' > "$WORK/proj/a_really_long_file_name_that_does_not_fit_in_the_sidebar_at_all.txt"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_REVEAL=a_really_long_file_name_that_does_not_fit_in_the_sidebar_at_all.txt "$BIN" 2>&1)
rm -f "$WORK/proj/a_really_long_file_name_that_does_not_fit_in_the_sidebar_at_all.txt"
if grep -q "selftest: reveal shown=1 grew=1" <<<"$out" && grep -q "selftest: reveal gone=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a cut row shown whole while hovered"
else echo "FAIL  a cut row shown whole"; grep "selftest: reveal\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# a file's text: the editor's once it opens it (the copy in the registry keeps none); a change on disk
# arrives with its text and is merged in (RK_FILE)
printf 'int kept(void) { return 1; }\n' > "$WORK/proj/src/fileres.c"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/fileres.c YCODE_SELFTEST_FILERES=1 "$BIN" 2>&1)
rm -f "$WORK/proj/src/fileres.c"
if grep -q "selftest: fileres taken=1 held=0 merged=1 held_after=0 takes=[2-9]" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    file content as a resource: taken by the editor, changes merged"
else echo "FAIL  file content as a resource"; grep "selftest: fileres\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# step 6: a search's hits in batches (10000 lines match, 5000 kept); a new query lets go of the old one at
# once; the same query again comes from the copy held; quick open's file index takes a file made on disk
# and is let go of once quick open closes
mkdir -p "$WORK/proj/hay" && for i in $(seq 1 200); do for k in $(seq 1 50); do echo "needle $i $k in a line long enough to fill the batches up"; done > "$WORK/proj/hay/h$i.txt"; done
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_SEARCHRES=1 "$BIN" 2>&1)
rm -rf "$WORK/proj/hay" "$WORK/proj/src/index_new.c"
if grep -q "selftest: searchres hits=5000 deltas=[1-9][0-9]* let_go=1 cached=1 index=[1-9][0-9]* grew=1 kept=0" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    search and file index as resources"
else echo "FAIL  search and file index as resources"; grep "selftest: searchres\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the search view: Include and Exclude, the replacement and filter fields open, a hit dropped from the list
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_SEARCHUI=1 "$BIN" 2>&1)
if grep -q "selftest: searchui none=0 some=[1-9][0-9]* excluded=0 dropped=2" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    search: include, exclude, drop a hit"
else echo "FAIL  search: include, exclude, drop a hit"; grep "selftest: searchui\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the Git view: only the ticked files are committed; Discard puts a file back to HEAD
printf 'changed\n' >> "$WORK/proj/README.md"; printf 'x\n' > "$WORK/proj/extra.txt"; printf 'int y;\n' >> "$WORK/proj/src/main.c"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_GITUI=1 "$BIN" 2>&1)
committed=$(git -C "$WORK/proj" show --name-only --format= HEAD | sort | tr '\n' ' ')
main_back=$(grep -c 'int y;' "$WORK/proj/src/main.c")
rm -f "$WORK/proj/extra.txt"
if grep -q "selftest: gitui before=[0-9]* after=[0-9]*" <<<"$out" && grep -q "selftest: gitui discarded" <<<"$out" && [[ "$committed" != *extra.txt* ]] && [[ "$committed" != *main.c* ]] \
   && [[ "$committed" == *README.md* ]] && [ "$main_back" = 0 ] && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    git: commit the ticked files, discard"
else echo "FAIL  git: commit the ticked files, discard (committed: $committed main_back=$main_back)"; grep "selftest: gitui\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the tree greys what git ignores: a folder, a file in it, a file by pattern; a tracked file matching the pattern is
# not, nor the others; the self test writes them in the folder the tree shows and takes them away (shot tree-ignored)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_IGNORED=1 "$BIN" 2>&1)
if grep -q "selftest: ignored out=1 inner=1 log=1 tracked=0 readme=0 src=0" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    tree: what git ignores, greyed"
else echo "FAIL  tree: what git ignores, greyed"; grep "selftest: ignored\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the tree's name field: typed with a / in it, the folders are made too
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_NEWFIELD=deep/er/note.md "$BIN" 2>&1)
rm -rf "$WORK/proj/src/deep"
if grep -q "selftest: newfield made=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    tree: new file with folders in its name"
else echo "FAIL  tree: new file with folders in its name"; grep "selftest: newfield\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# ⌘P: the card grows in from 95%, and fades out once closed
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_PICKMOTION=1 "$BIN" 2>&1)
if grep -q "selftest: pickmotion grew=1 settled=1 keys=1" <<<"$out" && grep -q "selftest: pickmotion again keys=1" <<<"$out" && grep -q "selftest: pickmotion fading=1" <<<"$out" && grep -q "selftest: pickmotion gone=1" <<<"$out" \
   && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    quick open grows in and fades out"
else echo "FAIL  quick open motion"; grep "selftest: pickmotion\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the status bar's branch card: the branches listed, one checked out, one made
git -C "$WORK/proj" branch feature-x; git -C "$WORK/proj" tag v1
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_BRANCHES=1 "$BIN" 2>&1)
head_now=$(git -C "$WORK/proj" rev-parse --abbrev-ref HEAD)
git -C "$WORK/proj" switch -q main 2>/dev/null || git -C "$WORK/proj" switch -q master 2>/dev/null
if grep -q "selftest: branches listed=[3-9] switched=feature-x" <<<"$out" && grep -q "selftest: branches made=made-here" <<<"$out" && [ "$head_now" = made-here ] \
   && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    branch card: switch, make a branch"
else echo "FAIL  branch card (HEAD $head_now)"; grep "selftest: branches\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the sidebar's hide and show buttons, clicked (one id for both took one click twice: it hid and showed again)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_SIDEBARBTN=1 "$BIN" 2>&1)
if grep -q "selftest: sidebarbtn hid=1 shown=1" <<<"$out" && ! grep -q "share id" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    sidebar: hide and show buttons"
else echo "FAIL  sidebar: hide and show buttons"; grep "selftest: sidebarbtn\|share id\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the terminal panel: a second tab, the gap above it dragged 80 up, maximized and back (frames on the way both ways, its top moving on them), a tab closed
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_TERMTABS=1 "$BIN" 2>&1)
if grep -q "selftest: termtabs two=2 taller=80 left=1 running=1" <<<"$out" && grep -q "selftest: termtabs maximized=1" <<<"$out" && grep -Eq "selftest: termtabs max_frames grow=[1-9][0-9]* shrink=[1-9]" <<<"$out" && grep -q "selftest: termtabs max_moved grow=1 shrink=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    terminal panel: tabs, height"
else echo "FAIL  terminal panel: tabs, height"; grep "selftest: termtabs\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the terminal's selection: a drag, a double click on a word, ⌘C copies it (on Windows Ctrl+C too), typing clears it, ⌘V pastes (on Windows Ctrl+V), held past the top it
# scrolls, the wheel while held carries it on (shot terminal-select)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FOCUS=1 YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_TERMSELECT=1 "$BIN" 2>&1)
if grep -q "selftest: termselect drag=1 word=1 copied=1 ctrlc=1 cleared=1 pasted=1 autoscroll=1 wheel=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    terminal: select, copy, scroll while selecting"
else echo "FAIL  terminal: select, copy, scroll while selecting"; grep "selftest: termselect\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the Markdown preview: the outline opens on the pointer resting on its dashes, and pins beside the text
if [ -n "${YCODE_TEST_NARROW_SCREEN:-}" ]; then echo "skip  markdown preview: the outline (the screen is narrower than the window: no room for it)"; else
    printf '# One\n\ntext\n\n## Two\n\nmore\n\n## Three\n\nend\n' > "$WORK/proj/doc.md"
    out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
          YCODE_SELFTEST_FILE=doc.md YCODE_SELFTEST_MDTOC=1 "$BIN" 2>&1)
    rm -f "$WORK/proj/doc.md"
    if grep -q "selftest: mdtoc headings=3 opened=1 pinned=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
    then echo "ok    markdown preview: the outline"
    else echo "FAIL  markdown preview: the outline"; grep "selftest: mdtoc\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
fi
#@ group 5
fresh
run "a base for this group"
# the preview edited as it looks (docs/design/editor/markdown-live.md): clicks, arrows, typing, an input method, each case's text and caret after
printf '# One\n\ntext\n' > "$WORK/proj/live.md"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FOCUS=1 YCODE_SELFTEST_FILE=live.md YCODE_SELFTEST_MDLIVE=1 YCODE_SELFTEST_TIMEOUT=400 "$BIN" 2>&1)
rm -f "$WORK/proj/live.md"
if grep -q "selftest: mdlive cases=[0-9]* bad=0" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    markdown preview: edited as it looks"
else echo "FAIL  markdown preview: edited as it looks"; grep "selftest: mdlive\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out" | head -8; keep_out $LINENO; fail=1; fi
# the same over real documents: the caret put in, moved, a letter typed and undone; every other byte stays
printf '# One\n' > "$WORK/proj/live.md"
ls "$ROOTW"/docs/*.md > "$WORK/tour"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FOCUS=1 YCODE_SELFTEST_FILE=live.md YCODE_SELFTEST_MDLIVE=1 YCODE_MDLIVE_TOUR="$WORK/tour" "$BIN" 2>&1)
rm -f "$WORK/proj/live.md"
if grep -q "selftest: mdlive tour files=[1-9][0-9]* bad=0" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    markdown preview: real documents keep their bytes"
else echo "FAIL  markdown preview: real documents keep their bytes"; grep "tour FAIL\|tour files\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out" | head -8; keep_out $LINENO; fail=1; fi
# split view (source and preview): the preview shows what is typed before it is saved, and a change on
# disk merged in (the preview used to read the file's text after the editor had taken and freed it)
printf '# One\n\ntext\n\n## Two\n\nmore\n\n## Three\n\nend\n' > "$WORK/proj/doc.md"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=doc.md YCODE_SELFTEST_MDSPLIT=1 "$BIN" 2>&1)
rm -f "$WORK/proj/doc.md"
if grep -q "selftest: mdsplit live=1 disk=1 preview_disk=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    markdown split view: live text, a change on disk"
else echo "FAIL  markdown split view"; grep "selftest: mdsplit\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# a ```mermaid mind map in the preview is drawn (a map of 17 nodes), not shown as code; shot md-mindmap
printf '# Map\n\n```mermaid\nmindmap\n  root((mindmap))\n    Origins\n      Long history\n      ::icon(fa fa-book)\n      Popularisation\n        British popular psychology author Tony Buzan\n    Research\n      On effectiveness<br/>and features\n      On Automatic creation\n        Uses\n            Creative techniques\n            Strategic planning\n            Argument mapping\n    Tools\n      Pen and paper\n      Mermaid\n```\n' > "$WORK/proj/map.md"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=map.md YCODE_SELFTEST_MDMINDMAP=1 "$BIN" 2>&1)
rm -f "$WORK/proj/map.md"
if grep -q "selftest: mdmindmap maps=1 nodes=15" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    markdown preview: mind map"
else echo "FAIL  markdown preview: mind map"; grep "selftest: mdmindmap\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# every common kind of Mermaid diagram in one file (tests/unit/data/mermaid/all.md: flowchart, sequence, class, state,
# ER, gantt, pie, journey, timeline, git graph, mind map): all eleven drawn, none left as code
cp "$ROOT/tests/unit/data/mermaid/all.md" "$WORK/proj/kinds.md"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=kinds.md YCODE_SELFTEST_MDMINDMAP=1 "$BIN" 2>&1)
rm -f "$WORK/proj/kinds.md"
if grep -q "selftest: mdmindmap maps=11 " <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    markdown preview: every kind of Mermaid diagram"
else echo "FAIL  markdown preview: every kind of Mermaid diagram"; grep "selftest: mdmindmap\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# pictures in the preview: a PNG and a JPEG beside the file decoded by the core and drawn; a missing one, a GIF
# (not shown here) and a web picture keep their alt text
mkdir -p "$WORK/proj/docs/img"
cp "$ROOT/tests/unit/data/images/t.png" "$ROOT/tests/unit/data/images/r16.jpg" "$WORK/proj/docs/img/"
printf 'GIF89a' > "$WORK/proj/docs/img/x.gif"
printf '# Pictures\n\nA red square ![red](img/r16.jpg) in a sentence, a missing one ![nope](img/none.png) as its words.\n\n![tiny](img/t.png)\n\n![red](./img/r16.jpg "Red")\n\n![missing](img/none.png)\n\n![gif](img/x.gif)\n\n![web](https://example.com/a.png)\n' > "$WORK/proj/docs/pics.md"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=docs/pics.md YCODE_SELFTEST_MDIMAGE=1 "$BIN" 2>&1)
rm -rf "$WORK/proj/docs"
if grep -qE "selftest: mdimage pictures=[23] .* inline=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    markdown preview: pictures"
else echo "FAIL  markdown preview: pictures"; grep "selftest: mdimage\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# a README's HTML in the preview (tests/unit/data/markdown/html.md): pictures in <img> drawn, a <table> of cells, the
# headings in a centered <div> and in the cells starting no section (shots md-html, md-html-table)
mkdir -p "$WORK/proj/docs/img"
cp "$ROOT/tests/unit/data/images/t.png" "$ROOT/tests/unit/data/images/r16.jpg" "$WORK/proj/docs/img/"
cp "$ROOT/tests/unit/data/markdown/html.md" "$WORK/proj/docs/html.md"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=docs/html.md YCODE_SELFTEST_MDHTML=1 "$BIN" 2>&1)
rm -rf "$WORK/proj/docs"
if grep -qE "selftest: mdhtml pictures=[2-9] sections=3 headings=2" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    markdown preview: a README's HTML"
else echo "FAIL  markdown preview: a README's HTML"; grep "selftest: mdhtml\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# split view: the editor scrolled moves the preview to the same line, the preview moved moves the editor
for i in $(seq 1 60); do printf '## Section %d\n\nA paragraph of text\nthat goes on.\n\n```c\nint a = %d;\nint b;\n```\n\n' $i $i; done > "$WORK/proj/long.md"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=long.md YCODE_SELFTEST_MDSYNC=1 "$BIN" 2>&1)
rm -f "$WORK/proj/long.md"
if grep -q "selftest: mdsync editor_led=1 preview_led=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    markdown split view: scrolled together"
else echo "FAIL  markdown split view: scrolled together"; grep "selftest: mdsync\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# a folder opens over 160 ms and closes the same way (Winc's TREE_ANIMATION), not at once
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_FOLDANIM=1 "$BIN" 2>&1)
if grep -q "selftest: foldanim opening=1 open=1" <<<"$out" && grep -q "selftest: foldanim closing=1 closed=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" \
   && ! grep -q Sanitizer <<<"$out"
then echo "ok    tree folders open and close in motion"
else echo "FAIL  tree folder motion"; grep "selftest: foldanim\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# typed, the file is modified; undone back to what was opened, it is clean again
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_DIRTYUNDO=1 "$BIN" 2>&1)
if grep -q "selftest: dirtyundo typed=1 undone=0" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    editor: undone back to the file is clean"
else echo "FAIL  editor: undone back to the file"; grep "selftest: dirtyundo\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# a status bar button's tooltip: over the button (shot status-tooltip), not the bar's middle
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_TOOLTIP=1 "$BIN" 2>&1)
if grep -q "selftest: tooltip shot" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    status bar tooltip"
else echo "FAIL  status bar tooltip"; grep "selftest: tooltip\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# a project added with a slash after its folder ("…/proj/"): named "proj", not "proj/"
mkdir -p "$WORK/data-slash" && cp "$WORK/data/agents.json" "$WORK/data-slash/"
env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj/" YCODE_DATA_DIR="$WORK/data-slash" YCODE_SHOT_DIR="$WORK/shots" "$BIN" >/dev/null 2>&1
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj/" YCODE_DATA_DIR="$WORK/data-slash" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_PROJNAME=1 "$BIN" 2>&1)
if grep -q "selftest: projname proj$" <<<"$out" && ! grep -q "selftest: projname proj/" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    project name without a trailing slash"
else echo "FAIL  project name with a trailing slash"; grep "selftest: projname\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
rm -rf "$WORK/data-slash"
# light to dark and back: menus (the theme's menu look) and code's surfaces (the diff, code blocks, inline code) follow
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_THEMEMENU=1 "$BIN" 2>&1)
if grep -q "selftest: thememenu dark=1 light=1" <<<"$out" && grep -q "selftest: themecode dark=1 light=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    menus and code's surfaces follow the theme"
else echo "FAIL  menus and code's surfaces follow the theme"; grep "selftest: theme\(menu\|code\)\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the last terminal tab closed by its button, the panel opened again: a shell runs (the old one's exit is not taken for it)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_TERMREOPEN=1 "$BIN" 2>&1)
if grep -q "selftest: termreopen open=1 running=1 tabs=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    terminal: reopened after its last tab closed"
else echo "FAIL  terminal reopened"; grep "selftest: termreopen\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the tree: a click opens a preview tab, a double click a tab that stays
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_DBLCLICK=1 "$BIN" 2>&1)
if grep -q "selftest: dblclick single=1 double_kept=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    tree: double click keeps the tab"
else echo "FAIL  tree: double click"; grep "selftest: dblclick\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the window loses focus: popovers and menus close (one kept open stays)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_BLURCLOSE=1 "$BIN" 2>&1)
if grep -q "selftest: blurclose open=1 closed=1 kept=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    popovers close when the window loses focus"
else echo "FAIL  popovers on blur"; grep "selftest: blurclose\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# a selection over several lines: one joined block, spaces as dots (shot selection)
printf 'struct rpc {\n    int loop;\n    int in, out;\n};\n' > "$WORK/proj/src/s.c"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FOCUS=1 YCODE_SELFTEST_FILE=src/s.c YCODE_SELFTEST_SELSTYLE=1 "$BIN" 2>&1)
rm -f "$WORK/proj/src/s.c"
if grep -q "selftest: selstyle shot" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    editor: the selection's look"
else echo "FAIL  editor: the selection's look"; grep "selftest: selstyle\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# a tab closed by its button narrows away (150 ms) instead of vanishing
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_TABCLOSE=1 "$BIN" 2>&1)
if grep -q "selftest: tabclose closed=1 narrowing=1 gone=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    tabs: closing narrows away"
else echo "FAIL  tabs: closing"; grep "selftest: tabclose\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# hiding the sidebar and the terminal: they narrow and lower over 160 ms instead of vanishing
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_PANELANIM=1 "$BIN" 2>&1)
if grep -q "selftest: panelanim full=1 mid=1 gone=1 tfull=1 tmid=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    sidebar and terminal close with motion"
else echo "FAIL  sidebar/terminal motion"; grep "selftest: panelanim\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
#@ group 22
fresh
run "a base for this group"
# the editor's menu (Winc's groups), bookmarks that follow an edit, and formatting through the
# project's own formatter (a fake prettier that adds a line at the top); shots editor-menu, bookmarks
mkdir -p "$WORK/proj/node_modules/.bin"
printf '#!/bin/sh\nprintf "// formatted\\n"\ncat\n' > "$WORK/proj/node_modules/.bin/prettier"
chmod +x "$WORK/proj/node_modules/.bin/prettier"
if [ -n "$WINDOWS" ]; then   # there npm's .cmd shim and a script for node (L4: read, run without cmd.exe)
    printf '@ECHO off\r\n"%%dp0%%\\prettier.js" %%*\r\n' > "$WORK/proj/node_modules/.bin/prettier.cmd"
    printf 'process.stdout.write("// formatted\\n"); process.stdin.pipe(process.stdout);\n' > "$WORK/proj/node_modules/.bin/prettier.js"
fi
printf 'const a = 1;\nconst b = 2;\n\nfunction c() {\n  return a + b;\n}\n' > "$WORK/proj/src/a.ts"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FOCUS=1 YCODE_SELFTEST_FILE=src/a.ts YCODE_SELFTEST_EDITMENU=1 "$BIN" 2>&1)
rm -rf "$WORK/proj/node_modules" "$WORK/proj/src/a.ts"
if grep -q "selftest: editmenu menu=1 marked=1,1,1 formatted=1 moved=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    editor: its menu, bookmarks and formatting"
else echo "FAIL  editor: menu, bookmarks, formatting"; grep "selftest: editmenu\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the find bar's filter: only the 3 lines with "int" of 7 are rows, all of them again when it is off (shot find-filter)
printf 'int a;\nchar b;\nint c;\n\nvoid d(void) {\n    int e;\n}\n' > "$WORK/proj/src/f.c"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FOCUS=1 YCODE_SELFTEST_FILE=src/f.c YCODE_SELFTEST_FINDFILTER=1 "$BIN" 2>&1)
rm -f "$WORK/proj/src/f.c"
if grep -q "selftest: findfilter all=8 only=3 back=8" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    editor: find shows only the lines with a match"
else echo "FAIL  editor: find filter"; grep "selftest: findfilter\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the terminal: split in two; a run configuration from .ycode/run.json runs in its own tab after a
# yes, and does not ask again (shots term-split, term-run)
mkdir -p "$WORK/proj/.ycode"
printf '{ "configurations": [ { "name": "check", "command": "printf \\"run-ok\\\\n\\"; exit 3" } ] }\n' > "$WORK/proj/.ycode/run.json"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_TERMRUN=1 "$BIN" 2>&1)
rm -rf "$WORK/proj/.ycode"
if grep -q "selftest: termrun runs=1 split=2 unsplit=1 asked=1 status=3 again_asked=0" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    terminal: split, a pane closed, and a run configuration confirmed once"
else echo "FAIL  terminal: split and run"; grep "selftest: termrun\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# search results: a file's hits close over 160 ms, the file under it sliding up, not jumping
printf 'int a(void) { return 1; }\nint b(void) { return 2; }\nint c(void) { return 3; }\n' > "$WORK/proj/src/abc.c"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_SEARCHFOLD=1 "$BIN" 2>&1)
rm -f "$WORK/proj/src/abc.c"
if grep -q "selftest: searchfold moved=1 between=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    search: a file's hits close with motion"
else echo "FAIL  search: closing a file's hits"; grep "selftest: searchfold\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# a card taller than the window has room for (the branch card, every group open, in a short window):
# it stays on screen, its list shrinks and scrolls, nothing is drawn outside it (shot branch-card-fit)
(cd "$WORK/proj" && git branch fit-b1 && git branch fit-b2 && for i in $(seq 1 15); do git tag "fit-v$i"; done)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_WINDOW=1000x520 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_CARDFIT=1 "$BIN" 2>&1)
(cd "$WORK/proj" && git branch -q -D fit-b1 fit-b2 && for i in $(seq 1 15); do git tag -d "fit-v$i" >/dev/null; done)
if grep -q "selftest: cardfit on_screen=1 inside=1 list=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    popovers fit the window, nothing drawn outside"
else echo "FAIL  popover fit"; grep "selftest: cardfit\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the editor's menu closes when the editor itself is clicked (it was the menu's anchor)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FOCUS=1 YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_CTXCLOSE=1 "$BIN" 2>&1)
if grep -q "selftest: ctxclose opened=1 closed=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    editor: its menu closes on a click in the editor"
else echo "FAIL  editor: menu stays open on a click in it"; grep "selftest: ctxclose\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# ⌘P closed with Escape: the card is drawn on every frame of its fade, from nearly opaque down (no blink)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_PICKESC=1 "$BIN" 2>&1)
if grep -q "selftest: pickesc gaps=0 rises=0 starts_full=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    picker: Escape fades it out without a blink"
else echo "FAIL  picker: closing with Escape"; grep "selftest: pickesc\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# a new terminal's first frame, dark theme: the theme's background, never black (shot term-first-frame)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_DARK=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_TERMBG=1 "$BIN" 2>&1)
if grep -q "selftest: termbg shot" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    terminal: the theme's background from the first frame"
else echo "FAIL  terminal: first frame"; grep "selftest: termbg\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the project menu in the menu look, nothing highlighted when it opens (shot project-menu)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_DARK=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_PROJMENU=1 "$BIN" 2>&1)
if grep -q "selftest: projmenu shot" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    the project menu"
else echo "FAIL  the project menu"; grep "selftest: projmenu\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# a confirmation dialog in the kit's look (shot dialog)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_DARK=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_DIALOG=1 "$BIN" 2>&1)
if grep -q "selftest: dialog shot" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a dialog"
else echo "FAIL  a dialog"; grep "selftest: dialog\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# L7: the commands as macOS menus (File, Edit, View, Go, Thread), one picked from the menu runs (Go to file opens the
# picker); shot menubar. No system menu bar elsewhere: skipped
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_LANG=en-US YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_MENUBAR=1 "$BIN" 2>&1)
if grep -q "selftest: menubar menus=-1" <<<"$out"; then echo "skip  menu bar (no system menu bar here)"
elif grep -q "selftest: menubar menus=5 titles=File|Edit|View|Go|Thread picked=1 ran=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    menu bar: the commands in menus, one picked runs"
else echo "FAIL  menu bar"; grep "selftest: menubar\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the Git view with other repositories inside the folder (one with changes, one without) and a second
# worktree: this repository's changes under its row, the others after, the worktrees above the card;
# untracked files start unticked and the nested repositories are never among this one's files (shot git-repos)
(cd "$WORK/proj" && printf 'n\n' > new-file.txt && mkdir -p libs/sub libs/clean &&
 (cd libs/sub && git init -q && printf 'a\n' > a.txt && git add . && git -c user.email=t@t -c user.name=t commit -qm i && printf 'b\n' >> a.txt) &&
 (cd libs/clean && git init -q && printf 'a\n' > a.txt && git add . && git -c user.email=t@t -c user.name=t commit -qm i) &&
 git worktree add -q "$WORK/wt-one" -b wt-one)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_DARK=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_GITREPOS=1 "$BIN" 2>&1)
(cd "$WORK/proj" && git worktree remove --force "$WORK/wt-one" && git branch -q -D wt-one && rm -rf libs new-file.txt)
if grep -q "selftest: gitrepos changed=1 clean=1 trees=2 untracked_ticked=0 tracked_ticked=1 nested_ticked=0" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    Git view: other repositories, worktrees, untracked unticked"
else echo "FAIL  Git view: repositories and worktrees"; grep "selftest: gitrepos\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the diff tab side by side: HEAD on the left, the working tree on the right, the toolbar (shot diff-split)
printf 'int added_for_the_diff;\n' >> "$WORK/proj/src/main.c"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_DARK=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_DIFFSPLIT=1 "$BIN" 2>&1)
git -C "$WORK/proj" checkout -q -- src/main.c
if grep -q "selftest: diffsplit split=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    diff: side by side"
else echo "FAIL  diff: side by side"; grep "selftest: diffsplit\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# A1: no thread chosen, the folder's Git view lists its working tree's changes, as many as git status
printf 'int added_for_the_root;\n' >> "$WORK/proj/src/main.c"; printf 'x\n' > "$WORK/proj/root-new.txt"
want=$(git -C "$WORK/proj" status --porcelain --untracked-files=all | wc -l | tr -d ' ')
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_GITROOT=1 "$BIN" 2>&1)
git -C "$WORK/proj" checkout -q -- src/main.c; rm -f "$WORK/proj/root-new.txt"
if grep -q "selftest: gitroot files=$want loading=0" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    Git view of a folder, no thread chosen ($want files)"
else echo "FAIL  Git view of a folder, no thread chosen (want $want)"; grep "selftest: gitroot\|gave up\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# G1: a message sent and stopped at once (its checkpoint still being made, or its items not loaded yet: SC2): the agent never starts on it
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_STOPEARLY=1 "$BIN" 2>&1)
if grep -q "selftest: stopearly sent=1 answered=0 status=0" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    stopped while its checkpoint is made: the agent does not start"
else echo "FAIL  stopped while its checkpoint is made"; grep "selftest: stopearly\|gave up\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# G2: a stop with no turn running (the Codex mock's session idle), then a message: it is answered, not interrupted
run "a late stop, then a message"        YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_LATESTOP=1
grep -q "selftest: latestop agent=mock-codex answered=1" <<<"$LAST" && echo "ok    a late stop does not stop the next turn" || { echo "FAIL  a late stop stopped the next turn"; grep "latestop" <<<"$LAST"; fail=1; }
# A3: a park area of two and four unsaved documents: the ones pushed out keep their edits (in their backups). The core slow to say
# that there is no backup yet: that answer comes once the document is put away, and must not be the one it is opened again with
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_PARKFULL=1 YCODE_TEST_BACKUP_SLOW_MS=300 "$BIN" 2>&1)
rm -f "$WORK/proj"/park[0-3]-*.txt
if grep -q "selftest: parkfull kept=4 of 4 pushed_out=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    editor: a full park area loses no unsaved edits"
else echo "FAIL  editor: a full park area loses unsaved edits"; grep "selftest: parkfull\|gave up\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# folding moves: what is under the block slides up behind its first line, then the block is folded (shot fold-moving)
printf 'int main(void) {\n    int a = 1;\n    int b = 2;\n    return a + b;\n}\n\nint after(void) {\n    return 0;\n}\n' > "$WORK/proj/src/fm.c"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FOCUS=1 YCODE_SELFTEST_FILE=src/fm.c YCODE_SELFTEST_FOLDMOTION=1 "$BIN" 2>&1)
rm -f "$WORK/proj/src/fm.c"
if grep -q "selftest: foldmotion moving=1 mid_unfolded=1 folded=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    editor: folding moves, then folds"
else echo "FAIL  editor: fold motion"; grep "selftest: foldmotion\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
#@ group 6
fresh
run "a base for this group"
# a login shell that takes 1.5 s to start: the saved threads still show at once (the environment is
# captured beside the loading)
printf '#!/bin/sh\nsleep 1.5\nexec /bin/sh "$@"\n' > "$WORK/slow-shell"; chmod +x "$WORK/slow-shell"
printf 'a changed line\n' >> "$WORK/proj/README.md"
out=$(env -u TERM SHELL="$WORK/slow-shell" YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_HISTORY=1 "$BIN" 2>&1)
git -C "$WORK/proj" checkout -q -- README.md
if grep -q "selftest: history ms=[0-9]* fast=1" <<<"$out" && grep -q "selftest: history file_ms=[0-9]* file_fast=1" <<<"$out" \
   && grep -q "selftest: history marks=1 after_file=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    start: threads and the open file show without waiting for the login shell, git's marks after"
else echo "FAIL  start: threads wait for the shell"; grep "selftest: history\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# back to an editor tab: the file is drawn on its first frame, scrolled where it was (no empty frame while it is read)
"$PY" -I -c "import sys; open(sys.argv[1], 'w').write(''.join('int v%d = %d;\n' % (i, i) for i in range(300)))" "$WORK/proj/src/long.c"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FOCUS=1 YCODE_SELFTEST_FILE=src/long.c YCODE_SELFTEST_TABSWITCH=1 "$BIN" 2>&1)
rm -f "$WORK/proj/src/long.c"
if grep -q "selftest: tabswitch drew=1 kept=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    tabs: back to a file at once, where it was"
else echo "FAIL  tabs: switching back"; grep "selftest: tabswitch\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# a login shell that never answers (its profile waits): given up on after the timeout (800 ms here, 5 s for
# real), the agents still listed, the app never stuck behind it
if [ -n "$WINDOWS" ]; then echo "skip  start: a hung login shell (Windows captures no login shell)"; else
    printf '#!/bin/sh\nsleep 30\n' > "$WORK/hung-shell"; chmod +x "$WORK/hung-shell"
    out=$(env -u TERM SHELL="$WORK/hung-shell" YCODE_ENV_TIMEOUT=800 YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" \
          YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_ENVTIMEOUT=1 "$BIN" 2>&1)
    ms=$(LC_ALL=C sed -n 's/^selftest: envtimeout agents_ms=\([0-9]*\)$/\1/p' <<<"$out" | head -1)
    if [ -n "$ms" ] && [ "$ms" -lt 2500 ] && grep -q "did not answer in 800 ms" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
    then echo "ok    start: a login shell that hangs is given up on"
    else echo "FAIL  start: a hung login shell (agents after ${ms:-?} ms)"; grep "selftest: envtimeout\|did not answer\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
fi
# V11: the login shell's environment kept on disk: a shell that takes 3 s, started twice in a data folder of its own;
# the first start waits for it, the second has its agents at once (the kept environment), the shell asked meanwhile
# (the ms count from the window's first frame, the shell from before it: on a busy machine the first's are well under 3000)
if [ -n "$WINDOWS" ]; then echo "skip  start: the environment kept (Windows captures no login shell)"; else
    printf '#!/bin/sh\nsleep 3\nexec /bin/sh "$@"\n' > "$WORK/slow-shell"; chmod +x "$WORK/slow-shell"
    rm -rf "$WORK/data-env" && mkdir -p "$WORK/data-env" && cp "$WORK/data/agents.json" "$WORK/data-env/"
    envms=""
    for n in 1 2; do
        out=$(env -u TERM -u YCODE_NO_ENV_CACHE SHELL="$WORK/slow-shell" YCODE_ENV_TIMEOUT=10000 YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data-env" \
              YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_ENVTIMEOUT=1 "$BIN" 2>&1)
        envms="$envms $(LC_ALL=C sed -n 's/^selftest: envtimeout agents_ms=\([0-9]*\)$/\1/p' <<<"$out" | head -1)"
    done
    read -r first second <<<"$envms"
    if [ -n "$second" ] && [ "${first:-0}" -ge 1000 ] && [ "$second" -lt 500 ] && [ "$(stat -f %Lp "$WORK/data-env/env.cache" 2>/dev/null || stat -c %a "$WORK/data-env/env.cache")" = 600 ] && ! grep -q Sanitizer <<<"$out"
    then echo "ok    start: the environment kept on disk (agents after $first ms, then $second ms)"
    else echo "FAIL  start: the environment kept (agents after ${first:-?} ms, then ${second:-?} ms)"; grep "selftest: envtimeout\|Sanitizer\|ERROR" <<<"$out" | head -3; ls -l "$WORK/data-env/env.cache" 2>&1; keep_out $LINENO; fail=1; fi
fi
# another thread of the same project: the files tree keeps its open folders (it used to be listed afresh, and flashed)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_SWITCHTREE=1 "$BIN" 2>&1)
if grep -q "selftest: switchtree switched=1 open_before=1 open_after=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    tree kept across threads of a folder"
else echo "FAIL  tree kept across threads of a folder"; grep "selftest: switchtree\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the terminals are the folder's, not a thread's: another thread on the folder shows the same ones, the shell still running
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_TERMROOT=1 "$BIN" 2>&1)
if grep -q "selftest: termroot other=1 same_root=1 tabs=2/2 running=1 kept=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    terminals kept across threads of a folder"
else echo "FAIL  terminals kept across threads of a folder"; grep "selftest: termroot\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# a worktree has tabs of its own (the project's README tab is not among them); back and forward cross the roots
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_ROOTSWAP=1 "$BIN" 2>&1)
if grep -q "selftest: rootswap isolated=1 back_root=1 back_tab=1 fwd_root=1 fwd_tab=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a worktree's own tabs; back and forward across folders"
else echo "FAIL  a worktree's own tabs, back and forward"; grep "selftest: rootswap\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# "New thread" is a draft (research/ycode-root与会话草稿设计.html 2): A opens its tab and nothing is made; its
# first message makes the thread and goes as its prompt, the draft gone; C's page with no thread is the draft; a
# project's header opens its first thread running, else its blank page; folded, the header shimmers over its running
# thread. Shots draft, c-draft, threads-folded-running, threads-indent
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_DRAFT=1 "$BIN" 2>&1)
if grep -q "selftest: draft none=1 tab=1 created=1 prompted=1 gone=1 c_page=1 c_none=1 opened=1 idle=1 folded=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a new thread is a draft until its first message"
else echo "FAIL  a new thread is a draft until its first message"; grep "selftest: draft\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# a folder's files are its own, not a thread's (research/ycode-root与会话草稿设计.html 1): a backup kept by thread
# before (its old name) is found and goes once undone; a file opened from two threads of the folder is one tab;
# deleting one of them leaves the tab
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_ROOTTABS=1 "$BIN" 2>&1)
if grep -q "selftest: roottabs old_found=1 old_gone=1 one_tab=1 kept=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a folder's file tabs and backups are the folder's"
else echo "FAIL  a folder's file tabs and backups are the folder's"; grep "selftest: roottabs\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
#@ group 26
fresh
run "a base for this group"
# a turn that changed files waits for review: the core compares its two checkpoints (the summary's s4), the
# row says so with its +/-, a click on the row opens that turn's diff with the review bar over it (opening is
# not accepting; Undo only when the agent can rewind); Continue goes to the thread's tab, looking at it clears it;
# the next turn that changes files waits again. Shots review, review-bar
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_REVIEW=1 "$BIN" 2>&1)
if grep -q "selftest: review set=1 files=1 counted=1 diff=1 kept=1 bar=1 undo=1 continue=1 cleared=1 again=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a turn's changes wait for review"
else echo "FAIL  a turn's changes wait for review"; grep "selftest: review\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# C: the terminals a tab of the page's panel: shown, a command's output in, the status bar without the file's
# items while they are in front, kept when another thread of the folder is the page; a click on the file's tab
# brings the editor back; a press in the page puts its thread in the bar, one in the panel the file; the files a drawer beside it; the terminals at the bottom when set so; ⌘J hides
# them (ends back in A). Shots c-terminal, c-drawer, c-term-bottom
if [ -n "${YCODE_TEST_NARROW_SCREEN:-}" ]; then echo "skip  terminals in the thread page's panel (C): the screen is narrower than the window"; else
    out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
          YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_TERMC=1 "$BIN" 2>&1)
    if grep -q "selftest: termc shown=1 fed=1 kept=1 quiet_bar=1 tab_back=1 page_bar=1 drawer=1 bottom=1 hidden=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
    then echo "ok    terminals in the thread page's panel (C)"
    else echo "FAIL  terminals in the thread page's panel (C)"; grep "selftest: termc\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
fi
# C, the thread page (PREF_LAYOUT; ends back in A): the page alone, the panel's launcher, a file in the panel
# with the page's thread kept; another thread of the folder changes only the page; a worktree's thread brings
# its own tabs, its panel kept for it (back and forward); maximized and back (frames on the way both ways, the panel moving on them); A again with the tabs and the thread's tab.
# Shots c-page, c-launcher, c-file, c-other-root, c-max
if [ -n "${YCODE_TEST_NARROW_SCREEN:-}" ]; then echo "skip  thread page layout (C): the screen is narrower than the window (its panel maximized)"; else
    out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
          YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_LAYOUTC=1 "$BIN" 2>&1)
    if grep -q "selftest: layoutc page=1 launcher=1 file=1 same_kept=1 swapped=1 back=1 fwd=1 max=1 a_kept=1" <<<"$out" && grep -Eq "selftest: layoutc max_frames grow=[1-9][0-9]* shrink=[1-9]" <<<"$out" && grep -q "selftest: layoutc max_moved grow=1 shrink=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
    then echo "ok    thread page layout (C)"
    else echo "FAIL  thread page layout (C)"; grep "gave up\|selftest: layoutc\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
fi
# a request in the composer's place: Esc rejects it, Return allows it once (two prompts with "tools": five tool
# calls and the write before the request); each turn's run of six tools is one row, opened and closed again.
# Shots ask-card, tools-folded, tools-open
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_ASKCARD=1 "$BIN" 2>&1)
if grep -q "selftest: askcard card=1 esc=1 rejected=1 enter=1 allowed=1 runs=2 open=5 closed=1 label=Read 3 files, edited 1 file, ran 2 commands" <<<"$out" && grep -q "selftest: askcard running=Editing mock-output.txt" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    request card in the composer's place; tool calls folded"
else echo "FAIL  request card in the composer's place; tool calls folded"; grep "selftest: askcard\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# a request whose command is long (forty lines, paths with no break in them), its tool's row found and not (the card shows
# the title's command): in C beside the panel, at the page's least, in low windows, the card stays inside the page and
# the window, at most half the pane, its command scrolling in it; and stands out in no frame while the window changes size (out). Shots ask-long-0, ask-long-2, ask-long-4
for v in 1 2; do
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_ASKLONG=$v "$BIN" 2>&1)
if grep -q "selftest: asklong inside=1 scrolls=1 out=0" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a long request's card fits, its command scrolls ($v)"
else echo "FAIL  a long request's card fits ($v)"; grep "selftest: asklong\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -8; keep_out $LINENO; fail=1; fi
done
# a Codex command's output as it prints (item/commandExecution/outputDelta, yc_ev_tool_output): the opened row's output
# grows while it runs, its last lines shown; the whole output at its end. Shot live-out
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_LIVEOUT=1 "$BIN" 2>&1)
if grep -q "selftest: liveout grew=1 tail=1 whole=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a command's output shown as it prints (Codex)"
else echo "FAIL  a command's output shown as it prints"; grep "selftest: liveout\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# batch 15 AA ("allowed by YCode", docs/design/agent/auto-approve.md): a thread made with the draft's "_auto" has its write answered
# by YCode (card, count, the agent never sent "_auto"); a request waiting answered once the switch goes on (confirmed); the "still
# ask about" list kept asking; mock Claude not offered. Shots session-auto-menu, session-auto-confirm, session-auto-card (900x700)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 YCODE_WINDOW=900x700 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_SESSIONAUTO=1 "$BIN" 2>&1)
if grep -q "selftest: sessionauto drafted=1 counted=1 kept=1 menu=1 asked=1 at_once=1 still=1 claude_off=1 reviewed=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a thread's own \"allowed by YCode\": drafted, switched on, still asking, not for Claude"
else echo "FAIL  a thread's own \"allowed by YCode\""; grep "selftest: sessionauto\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# pi's driver (core/agent/drv_pi.c, tests/mock_pi.py; docs/design/agent/pi.md): a command's output as it prints, the model
# and level pickers, an extension's select as a form, a steer into a running turn, an unanswered confirm expiring, the
# model's error. Shots pi-live-out, pi-ask
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_PIAGENT=1 "$BIN" 2>&1)
if grep -q "selftest: pi grew=1 whole=1 configs=1 form=1 picked=1 steered=1 expired=1 failed=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    pi: output as it prints, pickers, extension dialogs, steer, errors"
else echo "FAIL  pi's driver"; grep "selftest: pi\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# a tool's detail (core/agent/tooldetail.c, views/toolview.c): the request card shows the write's diff; opened, the
# commands show whole and the write its diff, a command's row the agent's words for it; a read its file and line, a
# fetch its url, another tool its arguments as rows. Shots tool-ask, tool-view
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_TOOLVIEW=1 "$BIN" 2>&1)
if grep -q "selftest: toolview ask=1 cmds=1 diffs=1 stored=1 about=1 narrow=1" <<<"$out" && grep -q "selftest: toolview reads=1 fetches=1 inputs=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    tool calls drawn from their detail: a command whole, an edit's diff"
else echo "FAIL  tool calls drawn from their detail"; grep "selftest: toolview\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the agent's options (configOptions): the mock reports a thinking level and a speed beside its mode and model;
# the model and the level a joined pair of chips ("Mock Small | Low"), the speed a bolt; both changed, the agent says so.
# Shots config-composer, config-set
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_CONFIG=1 "$BIN" 2>&1)
if grep -q "selftest: config listed=1 label=1 level=1 fast=1 now=Mock Small | Medium" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    the agent's options: model and thinking level, speed"
else echo "FAIL  the agent's options: model and thinking level, speed"; grep "selftest: config\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out" | head -6; keep_out $LINENO; fail=1; fi
# the agent's background tasks (tests/mock_claude.py: a shell run in the background): listed over the composer once the
# turn is over, the thread still running in the list; gone when it ends. Shot background
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_BACKGROUND=1 "$BIN" 2>&1)
if grep -q "selftest: background listed=1 running=1 gone=1 timed=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    background tasks: listed past the turn, gone when they end"
else echo "FAIL  background tasks: listed past the turn, gone when they end"; grep "selftest: background\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# a background task's time limit (tests/mock_claude.py "with a timeout": its Bash call's timeout, killed at it): its row
# says "ran / limit"; its stop asks first; ended, a row says how for a while (the bar does not just go) and
# a note stays in the conversation; one running when going back ends with the agent's process, its note after the
# turns cut. Shots bg-limit, bg-stop-confirm, bg-ended
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_BGLIMIT=1 "$BIN" 2>&1)
if grep -q "selftest: bglimit limited=1 asking=1 ended=1 timeout_row=1 timeout_note=1 gone_row=1 gone_note=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    background tasks: their limit, a stop asked about, how they ended"
else echo "FAIL  background tasks: their limit, a stop asked about, how they ended"; grep "selftest: bglimit\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# a sub-agent (Claude Code's Agent tool, scripted by tests/mock_claude.py): one row, "Delegated look around · 2 tools",
# the sub-agent's tool calls under it, not rows of their own; its row in the tray opens its conversation beside (the card
# not opened in place), closed again in 160 ms. Shots agents-tray, subagent-conversation
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_SUBAGENT=1 "$BIN" 2>&1)
if grep -q "selftest: subagent one_row=1 steps=1 said=Delegated look around · 2 tools" <<<"$out" && grep -q "selftest: subagent listed=1 kept=1 tray=1 revealed=1 conversation=1 closed=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a sub-agent: one row, its steps under it"
else echo "FAIL  a sub-agent: one row, its steps under it"; grep "selftest: subagent\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# G11: a sub-agent left in the background (mock_claude, mock_codex "bgagent"): running past the turn's end, then the agent
# goes on by itself: the thread running while it speaks, the row done with its own time. Shots bgagent-*
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_BGAGENT=1 "$BIN" 2>&1)
if grep -q "selftest: bgagent claude ran_on=1 listed=1 unasked=1 done=1 said=1 secs_ok=1" <<<"$out" \
   && grep -q "selftest: bgagent codex ran_on=1 listed=1 unasked=1 done=1 said=1 secs_ok=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a sub-agent in the background: running past the turn, then a turn the agent began"
else echo "FAIL  a sub-agent in the background: running past the turn, then a turn the agent began"; grep "selftest: bgagent\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# Codex's sub-agents (tests/mock_codex.py: two spawned, their text and tool calls interleaved with the main reply,
# told apart by threadId): the reply one item, whole; a row each sub-agent with its step and report, done at its
# turn's end; the context the main thread's; the turn's working time on its message. Shot codex-subagents
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_CODEXSUB=1 "$BIN" 2>&1)
if grep -q "selftest: codexsub one_text=1 rows=1 usage=1 worked=1" <<<"$out" && grep -Eq "selftest: codexsub children=2 .*listed=2 folded=1 removed=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    Codex's sub-agents: on their rows, the reply whole"
else echo "FAIL  Codex's sub-agents: on their rows, the reply whole"; grep "selftest: codexsub\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
#@ group 7
fresh
run "a base for this group"
# a draft's options: its agent's last report (RK_AGENTOPTS) offers mode, model, level and speed before any session;
# a level and a model chosen there are the new thread's from its first turn. Shot draft-options
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_DRAFTOPTS=1 "$BIN" 2>&1)
if grep -q "selftest: draftopts offered=1 level=1 model=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a draft's options: chosen before the session, in effect from the first turn"
else echo "FAIL  a draft's options: chosen before the session, in effect from the first turn"; grep "selftest: draftopts\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# a thread with no session (an old one after a restart): its agent's last options offered, a choice made there
# kept by the core for the session's start; the context an earlier run reported back from the database. Shots
# old-options, old-options-set (the header's state and context)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_OLDOPTS=1 "$BIN" 2>&1)
if grep -q "selftest: oldopts usage=1 offered=1 mode=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    an old thread's options: offered before its session, a choice in effect at its start"
else echo "FAIL  an old thread's options: offered before its session, a choice in effect at its start"; grep "selftest: oldopts\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# "/" commands: the agent's list (mock_acp's available_commands_update) and ycode's own over the composer, "/rev"
# down to one, Return filling it in, "/rename" done by ycode, a draft of the agent with the list kept. Shot slash-menu
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_SLASH=1 "$BIN" 2>&1)
if grep -q "selftest: slash listed=1 all=8 rev=1 filled=1 renamed=1 cached=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    / commands: listed, filtered, filled in, ycode's own"
else echo "FAIL  / commands: listed, filtered, filled in, ycode's own"; grep "selftest: slash\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# an input method composing at the end of the composer's line, longer than the composer is wide: the composition wraps,
# the composer grows, and goes back when it is over, the draft as it was (it was drawn past the edge and cut off). Shot composer-ime
out=$(env YCODE_WINDOW=900x700 YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_COMPOSER_IME=1 "$BIN" 2>&1)
if grep -q "selftest: composer_ime grew=1 back=1 .* draft=\\[a short line,\\]" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    composer: a long composition at the end of the line wraps"
else echo "FAIL  composer: a long composition at the end of the line wraps"; grep "selftest: composer_ime\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# a tool's output wider than the conversation (mock_acp "wide output"): the block scrolls sideways with Shift and the wheel,
# not with the plain wheel (that one goes on to the conversation: cui's tests). Shot code-wide
out=$(env YCODE_WINDOW=900x700 YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_WIDECODE=1 "$BIN" 2>&1)
if grep -q "selftest: widecode wide=1 plain_kept=1 sideways=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    code blocks: a wide one scrolls sideways"
else echo "FAIL  code blocks: a wide one scrolls sideways"; grep "selftest: widecode\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# compaction (mock_claude: status compacting, compact_boundary; mock_codex: thread/compact/start, a contextCompaction
# item): a line with how and the tokens before and after; a local command's answer that came whole (/context); a
# Codex skill sent as its own input. Shots compact-claude, compact-codex
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_COMPACT=1 "$BIN" 2>&1)
if grep -q "selftest: compact local=1 claude=1 codex=1 skill=1 window=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    compaction lines, a local command's answer, a Codex skill"
else echo "FAIL  compaction lines, a local command's answer, a Codex skill"; grep "selftest: compact\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# messages while a turn runs (mock_acp "steady": 3 s): queued (the ACP agent cannot steer, so a steer is queued too),
# one removed, the other sent by itself after the turn; after a stop the queue is held until "go on"; the composer's running
# glow fades in while it runs. Shots queue (the glow on), queue-held
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_QUEUE=1 "$BIN" 2>&1)
if grep -q "selftest: queue queued=1 rows=2 removed=1 auto=1 held=1 resumed=1 glow=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    queued messages: sent after the turn, held after a stop"
else echo "FAIL  queued messages: sent after the turn, held after a stop"; grep "selftest: queue \|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# a message steered into a running turn (mock_claude: written while it runs, read by that turn; mock_codex: turn/steer):
# a "Steered in" row, one turn, the reply after both; mock ACP with mock-acp-steer as omp does (batch 15). Shots steer-claude, steer-codex, steer-acp
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_STEER=1 "$BIN" 2>&1)
if grep -q "selftest: steer claude=1 codex=1 acp=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    steering into a running turn (Claude, Codex, an ACP agent that says it takes one)"
else echo "FAIL  steering into a running turn (Claude, Codex, ACP)"; grep "selftest: steer\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# Claude Code stopped in a tool (mock_claude ends it as 2.1.319: error_during_execution, is_error, an [ede_diagnostic]
# line): stopped, no error item; full access taken while the session runs (--allow-dangerously-skip-permissions); a
# model switch the CLI refuses: the one before back in the menu, the reason a note. Shots clstop, clstop-refused
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_CLSTOP=1 "$BIN" 2>&1)
if grep -q "selftest: clstop stopped=1 bypass=1 refused=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    Claude Code: a stop, full access, a refused switch"
else echo "FAIL  Claude Code: a stop, full access, a refused switch"; grep "selftest: clstop\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# a stop the agent never takes (mock_acp "hang"): unresponsive past YCODE_STOP_GRACE (1 s here), stopped by force,
# the next message on the same session. Shot force-stop
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_STOP_GRACE=1 YCODE_SELFTEST_FORCESTOP=1 "$BIN" 2>&1)
if grep -q "selftest: forcestop unresponsive=1 stopped=1 again=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    force stop of an agent that does not stop"
else echo "FAIL  force stop of an agent that does not stop"; grep "selftest: forcestop\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# usage limits (mock_claude rate_limit_event, mock_codex account/rateLimits/updated) in the status bar; a turn that
# hit one (reset in 2 s, YCODE_LIMIT_MARGIN 0) goes on by itself (Claude: its message again), or not when called
# off (Codex). Shots limit-claude, limit-codex
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_LIMIT_MARGIN=0 YCODE_SELFTEST_LIMITS=1 "$BIN" 2>&1)
if grep -q "selftest: limits shown=1,1 marked=1,1 went_on=1 called_off=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    usage limits shown; going on after a limit resets"
else echo "FAIL  usage limits shown; going on after a limit resets"; grep "selftest: limits\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the app gone before the reset (the margin keeps this run's core from going on): the next core goes on, its items not in memory then
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 YCODE_CORE_LINGER=0 \
      YCODE_SELFTEST_FILE=README.md YCODE_LIMIT_MARGIN=100000 YCODE_SELFTEST_LIMITS=left "$BIN" 2>&1)
out2=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 YCODE_CORE_LINGER=0 \
      YCODE_SELFTEST_FILE=README.md YCODE_LIMIT_MARGIN=0 YCODE_SELFTEST_LIMITS=after "$BIN" 2>&1)
if grep -q "selftest: limits left=1" <<<"$out" && grep -q "selftest: limits after a restart went_on=1" <<<"$out2" && [ "$(grep -c "selftest: passed" <<<"$out$out2")" = 2 ] && ! grep -q Sanitizer <<<"$out$out2"
then echo "ok    going on after a limit resets, over a restart"
else echo "FAIL  going on after a limit resets, over a restart"; grep "selftest: limits\|Sanitizer\|ERROR\|gave up" <<<"$out$out2" | head -5; keep_out $LINENO; fail=1; fi
# F11: the settings' Usage page: the limits the mock Claude and Codex just reported (kept by the core), a row a window
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_USAGE=1 "$BIN" 2>&1)
if grep -q "selftest: usage agents=[2-9] windows=[3-9]" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    settings: the usage page lists each agent's limits"
else echo "FAIL  settings: usage page"; grep "selftest: usage\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# batch 13: the usage statistics over a home of session files (tests/usage_logs.py): the core's index of them, a week's
# figures, bars, calendar and ranking, then a year by project (forty, in a list that scrolls); nothing wider than the
# page, in a small window too; the last 30 days picked in the period's popover (shots usage-stats, usage-stats-bottom,
# usage-stats-year, usage-stats-period)
rm -rf "$WORK/usagehome" && "$PY" -I "$ROOT/tests/usage_logs.py" "$WORK/usagehome" > /dev/null
rm -f "$WORK/data"/usage.db*   # (only the test's home in it)
for win in "" 900x700; do
    out=$(env ${win:+YCODE_WINDOW=$win} YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots${win:+-$win}" YCODE_SELFTEST_REUSE=1 \
          YCODE_IMPORT_HOME="$WORK/usagehome" YCODE_USAGE_DELAY_MS=100 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_USAGESTATS=1 "$BIN" 2>&1)
    if grep -q "selftest: usagestats tiles=5 bars=7 rank=[1-9][0-9]* days=371 year_bars=5[23] projects=4[0-9] custom_bars=30 overflow=0 asked_once=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
    then echo "ok    usage statistics: figures, bars, calendar, ranking ${win:-(default window)}"
    else echo "FAIL  usage statistics ${win}"; grep "selftest: usagestats\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
done
# notifications (posted to the self test, the person looking elsewhere): a request with its buttons, answered from
# the notification as the card would; the turn's end
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_NOTIFY=1 "$BIN" 2>&1)
if grep -q "selftest: notify asked=1 answered=1 ended=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    notifications: a request answered on it, a turn's end"
else echo "FAIL  notifications: a request answered on it, a turn's end"; grep "selftest: notify\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# review notes on a turn's diff (the mock's write): written on the selected change, listed over the diff, sent to
# the thread as one message with the file and line, then gone. Shot notes
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_NOTES=1 "$BIN" 2>&1)
if grep -q "selftest: notes noted=1 sent=1 cleared=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    review notes on a diff, sent as one message"
else echo "FAIL  review notes on a diff, sent as one message"; grep "selftest: notes\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the thread list: pinned, archived (and undone), snoozed until a time the core clears, searched. Shot thread-marks
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_MARKS=1 "$BIN" 2>&1)
if grep -q "selftest: marks pinned=1 archived=1 undone=1 snoozed=1 back=1 found=1 none=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    thread list: pin, archive, undo, snooze, search"
else echo "FAIL  thread list: pin, archive, undo, snooze, search"; grep "selftest: marks\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# a commit message written by an agent (YCODE_TEXT_CMD stands for Claude Code's haiku), new files in what it reads;
# a commit a hook refused, kept for "Ask the agent to fix it"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_TEXT_CMD="printf 'Add a greeting line\n\nThe mock agent wrote it.'" YCODE_SELFTEST_TURN=1 YCODE_SELFTEST_GITGEN=1 "$BIN" 2>&1)
if grep -q "selftest: gitgen written=1 failed=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    commit message by an agent; a failed commit kept for it"
else echo "FAIL  commit message by an agent; a failed commit kept for it"; grep "selftest: gitgen\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
#@ group 23
fresh
run "a base for this group"
# back to before a message (mock-claude rewinds) with the files kept: one turn left, the message in the composer
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_EDITFROM=1 "$BIN" 2>&1)
if grep -q "selftest: editfrom back=1 composer=1 kept=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    edit from a message: the conversation back, the files kept, the message to edit"
else echo "FAIL  edit from a message: the conversation back, the files kept, the message to edit"; grep "selftest: editfrom\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# an idle agent that can resume (mock-claude) ended after YCODE_HIBERNATE_SECONDS; the next message starts it on --resume
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_HIBERNATE_SECONDS=2 YCODE_SELFTEST_HIBERNATE=1 "$BIN" 2>&1)
if grep -q "selftest: hibernate starts=1,2 resumed=1 turns=2" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    idle agent hibernated, resumed on the next message"
else echo "FAIL  idle agent hibernated, resumed on the next message"; grep "selftest: hibernate\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# a thread's name both ways with its agent (mock Claude, Codex): renamed in ycode told to it (at once, or when it starts
# again after sleeping, its old name then not taken); renamed by the agent itself taken
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_HIBERNATE_SECONDS=2 YCODE_SELFTEST_THREADNAME=1 "$BIN" 2>&1)
if grep -q "selftest: threadname claude=1,1,1 codex=1,1,1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    thread names shared with the agent both ways"
else echo "FAIL  thread names shared with the agent both ways"; grep "selftest: threadname\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the composer: Up / Down through the thread's messages, then the project's other conversations' (a new draft too), a selection quoted, drafts stashed and brought back,
# long pasted text sent as a .txt; the tool-call density (failed only, none) and back. Shots compose-*
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_COMPOSE=1 "$BIN" 2>&1)
if grep -q "selftest: compose history=1 quote=1 stash=1 big=1 density=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    composer: history, quote, stash, long paste; tool-call density"
else echo "FAIL  composer: history, quote, stash, long paste; tool-call density"; grep "selftest: compose\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# selecting a reply with every markdown block (mock "rich markdown"): all of it copied, tables and code blocks
# included; drags that start in a table and in a code block. Shots mdselect*
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_MDSELECT=1 "$BIN" 2>&1)
if grep -q "selftest: mdselect 12/12" <<<"$out" && grep -q "selftest: mdselect ok=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    selecting markdown: tables, code blocks, drags from inside them"
else echo "FAIL  selecting markdown: tables, code blocks, drags from inside them"; grep "selftest: mdselect\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# an answer's links clicked: a path with a line, a whole path with lines, a file's name as inline code (one file; two: a menu), a URL
# beside Chinese, a missing file said, one in a table's header; a preview's definitions and nested fence. Shots chatlinks*
mkdir -p "$WORK/proj/src/cl/one" "$WORK/proj/src/cl/a" "$WORK/proj/src/cl/b"
for i in $(seq 1 30); do echo "int v$i;"; done > "$WORK/proj/src/cl/one/only.c"
echo "int a;" > "$WORK/proj/src/cl/a/util.c"; echo "int b;" > "$WORK/proj/src/cl/b/util.c"
printf '# One\n\nSee [the site][s] and <me@example.com>.\n\n````md\n```c\nint x;\n```\n# Not a heading\n````\n\n- [ ] a task\n\n## Two\n\nA note[^n], &copy; 2026.\n\n[s]: https://example.com\n[^n]: Said here.\n' > "$WORK/proj/src/cl/doc.md"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_CHATLINKS=1 "$BIN" 2>&1)
rm -rf "$WORK/proj/src/cl"
if grep -q "selftest: chatlinks relative=1 whole=1 code=1 pick=1 url=1 missing=1 cell=1 heads=2 defs=2" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    an answer's links: files, lines, inline code, a URL beside Chinese"
else echo "FAIL  an answer's links"; grep "selftest: chatlinks\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# while a reply streams and the view follows it: one wheel step up, and a trackpad's tenth of a line, leave the end at once
# (the stick gives way the same frame) and stay; down to the end follows again
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_SCROLLFOLLOW=1 "$BIN" 2>&1)
if grep -q "selftest: scrollfollow tick=1 small=1 back=1 streaming=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    scrolling up while a reply streams: the first wheel step and a trackpad take"
else echo "FAIL  scrolling up while a reply streams"; grep "selftest: scrollfollow\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# a turn as a real agent paces it (a thought, a sentence, a tool call, five times; then a markdown answer), followed: the view
# never moves back down (cui_scroll_hold keeps what shrinks as room at the end; a new reply wraps at its width at once)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_SCROLLHOLD=1 "$BIN" 2>&1)
if grep -Eq "selftest: scrollhold frames=[1-9][0-9]* downs=0 worst=0 end=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a followed turn never moves back down"
else echo "FAIL  a followed turn never moves back down"; grep "selftest: scrollhold\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the composer at its tallest and the tray of background tasks opened: neither flips between two heights each frame (the
# composer's room was a part of the conversation's height, which its own height changes), the conversation keeps 160
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_TRAYLOOP=1 "$BIN" 2>&1)
if grep -q "selftest: trayloop composer_moves=0 view_moves=0 roomy=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a tall composer and an open tray hold still"
else echo "FAIL  a tall composer and an open tray hold still"; grep "selftest: trayloop\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# C7: a turn of 1200 tool calls, the run ended right after it: the flushes write 500 a step, shutdown the rest; all
# of them in the database after (sqlite3 counts them)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_FLUSH=1 "$BIN" 2>&1)
sleep 4   # (a core that lingers still writes 500 a second; one that quit wrote the rest)
saved=$(command -v sqlite3 >/dev/null && sqlite3 "$WORK/data/state.sqlite" "SELECT count(*) FROM items WHERE kind = 4 AND thread_id = (SELECT max(id) FROM threads WHERE title LIKE 'many tool calls%')" 2>/dev/null || echo 1200)
if grep -q "selftest: flush1 tools=1200" <<<"$out" && [ "${saved:-0}" -ge 1200 ] && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    1200 items at once: written a step at a time, all saved"
else echo "FAIL  1200 items at once (saved=$saved)"; grep "selftest: flush\|Sanitizer\|gave up" <<<"$out" | head -4; keep_out $LINENO; fail=1; fi
# Claude Code's and Codex's own session files (written by the test in a home of its own) listed, the newest
# imported as a thread with its conversation, then listed as imported. Shots import-*
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_IMPORT_HOME="$WORK/import-home" YCODE_SELFTEST_IMPORT=1 "$BIN" 2>&1)
if grep -q "selftest: import listed=2 made=1 marked=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    agents' own sessions listed and imported"
else echo "FAIL  agents' own sessions listed and imported"; grep "selftest: import\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# G41: a thread started by an agent that then ended its turn: the thread's end reported to it as a message of
# ycode's, which it answers in a turn of its own. Shot report
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_REPORT=1 "$BIN" 2>&1)
if grep -q "selftest: report reported=1 answered=1 waited=-1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    MCP: a started thread's end reported to the agent that started it"
else echo "FAIL  MCP: a started thread's end reported"; grep "selftest: report\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# G46: one agent at once (agents.startedAtOnce 1): the started thread waits in its queue while its starter works,
# then goes, and its end is reported as before
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_REPORT=cap "$BIN" 2>&1)
if grep -q "selftest: report reported=1 answered=1 waited=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    MCP: started threads wait for room (agents at once)"
else echo "FAIL  MCP: started threads wait for room"; grep "selftest: report\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# G44: a stop of a thread whose started thread still works: asked first, "stop them too" stops it
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_STOPKIDS=1 "$BIN" 2>&1)
if grep -q "selftest: stopkids asked=1 stopped=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    MCP: stopping a thread stops the threads it started (asked)"
else echo "FAIL  MCP: stopping a thread stops the threads it started"; grep "selftest: stopkids\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# G28: back to here on an agent that cannot rewind (the ACP mock): the later turn cut, its message back in the composer,
# the next message in a new session given the conversation up to there, worded as a restart
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_REVERTFRESH=1 "$BIN" 2>&1)
if grep -q "selftest: revertfresh kind=2 cut=1 fresh=1 handed=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    back to here in a new session (an agent that cannot rewind)"
else echo "FAIL  back to here in a new session"; grep "selftest: revertfresh\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# SC1: the agent ends, or never answers (30 s), when asked to go back: a new session instead, and going back works after
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_REVERTLOST=exit "$BIN" 2>&1)
if grep -q "selftest: revertlost fell_back=1 again=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    back to here: the agent ended instead of answering"
else echo "FAIL  back to here: the agent ended instead of answering"; grep "selftest: revertlost\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_REVERTLOST=never "$BIN" 2>&1)
if grep -q "selftest: revertlost fell_back=1 again=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    back to here: the agent never answered"
else echo "FAIL  back to here: the agent never answered"; grep "selftest: revertlost\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# SC2: stopped while its agent starts: the message is not sent when it is up
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_STOPSTART=1 "$BIN" 2>&1)
if grep -q "selftest: stopstart stopped=1 sent=0 status=0" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    stopped while its agent starts: nothing sent"
else echo "FAIL  stopped while its agent starts: nothing sent"; grep "selftest: stopstart\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# SC7: the disk full while a turn with 200 KB of tool output runs: said once, then said again once there is room, the output whole
# in the database. In a data folder of its own (as SC8's, whose database is damaged after)
SD="$WORK/dbfull" && rm -rf "$SD" && mkdir -p "$SD" && cp "$WORK/data/agents.json" "$SD/"
env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$SD" YCODE_SHOT_DIR="$WORK/shots" "$BIN" >/dev/null 2>&1
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$SD" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_TEST_DB_FULL="$SD/full" YCODE_SELFTEST_DBFULL=1 "$BIN" 2>&1)
whole=$(python3 -I -c 'import sqlite3,sys; print(sqlite3.connect(sys.argv[1]).execute("SELECT max(length(output)) FROM items WHERE output LIKE ?", ("%big line 012999%",)).fetchone()[0])' "$SD/state.sqlite")
if grep -q "selftest: dbfull told=1 works=1" <<<"$out" && [ "$whole" = 207999 ] && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    the disk full: said, kept, written once there is room"
else echo "FAIL  the disk full (output kept: $whole)"; grep "selftest: dbfull\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# SC8: the items' table damaged (its first page overwritten): a message to a thread that cannot be read waits in its queue, no turn
# on an empty conversation
python3 -I - "$SD/state.sqlite" <<'PY'
import sqlite3, sys
d = sqlite3.connect(sys.argv[1]); d.execute("PRAGMA wal_checkpoint(TRUNCATE)")
root = d.execute("SELECT rootpage FROM sqlite_master WHERE name = 'items'").fetchone()[0]; size = d.execute("PRAGMA page_size").fetchone()[0]; d.close()
with open(sys.argv[1], "r+b") as f: f.seek((root - 1) * size); f.write(b"\x5a" * size)
PY
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$SD" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_DBBAD=1 "$BIN" 2>&1)
if grep -q "selftest: dbbad told=1 page=1 queued=1 held=1 kept=1 busy=0 count=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a thread that cannot be read: its message kept in the queue"
else echo "FAIL  a thread that cannot be read"; grep "selftest: dbbad\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# a thread's agent switched (mock to mock-claude): a note, no rewinding before it, the next message carries the
# conversation so far (mock_claude writes down what it got), fenced (G27), the note keeping what went (G26, shot
# switch-sent), the one after it only itself. Shot switch-agent
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_SWITCH=1 "$BIN" 2>&1)
if grep -q "selftest: switch switched=1 handed=1 plain=1 sent=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    thread's agent switched, the conversation handed over"
else echo "FAIL  thread's agent switched, the conversation handed over"; grep "selftest: switch\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# ycode's MCP service: mock-claude calls it over HTTP with the token of its --mcp-config (none: 401), lists the
# tools (nine) and the threads, starts a child thread (the mock), waits for it (held until its turn ends), reads it.
# With real agents (costs a turn each): YCODE_SELFTEST_MCP_REAL=claude-code / codex-cli
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_MCP=1 "$BIN" 2>&1)
if grep -q "selftest: mcp used=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    MCP service: list, start, wait for and read a thread"
else echo "FAIL  MCP service: list, start, wait for and read a thread"; grep "selftest: mcp\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# plan 25: ycode's own tools in a conversation (docs/design/agent/own-tools.md): each call of a mock Claude says on its row
# which thread it was about (one whose call came before its row, one with no number, a sub-agent's in its own conversation);
# a command that prints "Started thread" is a command; threads sent out are cards in sight, four in a row one card; a click
# on a row shows the conversation beside, another's takes its place, the same one's closes it; list_threads and list_roles
# open as rows. Shots owntools-top, owntools-beside, owntools-lists
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_OWNTOOLS=1 "$BIN" 2>&1)
if grep -q "selftest: owntools told=1 late=1 unsaid=1 plain=1 words=1 cards=1 many=1 beside=1 swapped=1 shut=1 listed=1 sub=1 back=1 counted=1 gone=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    ycode's own tools: what each call was about, cards, the conversation beside"
else echo "FAIL  ycode's own tools: what each call was about, cards, the conversation beside"; grep "selftest: owntools\|gave up\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out" | head -8; keep_out $LINENO; fail=1; fi
# what cannot be taken back is asked about first: a role, an MCP server, a provider and an agent deleted on their settings pages,
# Cancel leaves each, the question's own button deletes it. Shots ask-role, ask-mcp, ask-provider, ask-agent
out=$(env YCODE_WINDOW=1100x600 YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_ASKS=1 "$BIN" 2>&1)
if grep -q "selftest: asks kept=4 gone=4" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q "Sanitizer\|share id" <<<"$out"
then echo "ok    deleting asks first"
else echo "FAIL  deleting asks first"; grep "selftest: asks\|gave up\|share id\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out" | head -8; keep_out $LINENO; fail=1; fi
# an automation on some days of a week: when it runs next, a schedule that is not one, saved and opened again, deleted once
# asked. Shots auto-bad, auto-weekly, auto-again, auto-delete
out=$(env YCODE_WINDOW=1100x600 YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_AUTOWHEN=1 "$BIN" 2>&1)
if grep -q "selftest: autowhen bad=1 next=1 words=1 kept=1 gone=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q "Sanitizer\|share id" <<<"$out"
then echo "ok    an automation on some days of a week"
else echo "FAIL  an automation on some days of a week"; grep "selftest: autowhen\|gave up\|share id\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out" | head -8; keep_out $LINENO; fail=1; fi
# names and values in a form: an MCP server's headers ("Name:value" kept, one twice not saved, a stored value unchanged, renamed
# asked for), an agent's variables (a key and a value of two lines kept). Shots pairs-new, pairs-twice, pairs-kept, pairs-agent
out=$(env YCODE_WINDOW=1100x600 YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_PAIRS=1 "$BIN" 2>&1)
if grep -q "selftest: pairs colon=1 twice=1 kept=1 renamed=1 agent=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q "Sanitizer\|share id" <<<"$out"
then echo "ok    names and values in a form"
else echo "FAIL  names and values in a form"; grep "selftest: pairs\|gave up\|share id\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out" | head -8; keep_out $LINENO; fail=1; fi
# fifty conversations listed in a small window: the list's rows scroll in their own room, only those in view built. Shot ownmany
out=$(env YCODE_WINDOW=900x700 YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_OWNMANY=1 "$BIN" 2>&1)
if grep -q "selftest: ownmany named=48 told=1 built=[0-9]* ok=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    fifty conversations listed: only the rows in view built"
else echo "FAIL  fifty conversations listed: only the rows in view built"; grep "selftest: ownmany\|gave up\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out" | head -8; keep_out $LINENO; fail=1; fi
# eight started in one turn, the ninth refused; once they are done and the person has spoken it starts more
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_OWNSTARTS=1 "$BIN" 2>&1)
if grep -q "selftest: ownstarts eight=1 refused=1 again=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    ycode's own tools: how many threads one may start"
else echo "FAIL  ycode's own tools: how many threads one may start"; grep "selftest: ownstarts\|gave up\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out" | head -8; keep_out $LINENO; fail=1; fi
# the request to call one of them (OT10): five of ycode's own in words, each argument of each said, one ycode does not know
# too, the task whole in room of its own; another server's by its server and tool; Codex's the same. Shots ownask-start,
# -send, -tree, -other, -codex ...
for size in 1100x600 900x700; do
    out=$(env YCODE_WINDOW=$size YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
          YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_OWNASK=1 "$BIN" 2>&1)
    if grep -q "selftest: ownask shown=8 said=8 rows=8 words=8 whole=8 fits=8 other=2 answered=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
    then echo "ok    ycode's own tools asked about, $size: every argument said"
    else echo "FAIL  ycode's own tools asked about, $size: every argument said"; grep "selftest: ownask\|gave up\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out" | head -8; keep_out $LINENO; fail=1; fi
done
# background tasks an agent starts (docs/design/agent/tasks.md): the command asked about, allowed for good, going on when the turn ends,
# its end waking the conversation; the same command not asked again; one stopped by the person; one that looks for a file goes on when
# the app is started again. Shots tasks-ask, -running, -ended, -inside,
# -failed, -opened, -looks, -again
rm -f "$WORK/data/over"
out=$(env YCODE_WINDOW=1100x600 YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_TASK_HOLD_SECS=0.6 YCODE_REPORT_THROTTLE_SECS=0 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_TASKS=1 "$BIN" 2>&1)
touch "$WORK/data/over"
out2=$(env YCODE_WINDOW=900x700 YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_REPORT_THROTTLE_SECS=0 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_TASKS=2 "$BIN" 2>&1)
if grep -q "selftest: tasks asked=1 fits=1 always=1 row=1 running=1 detail=1 woken=1 card=1 unasked=1 ran=1 stopped=1 inside=1 shut=1 tail=1 opened=1 looks=1" <<<"$out" && grep -q "selftest: tasksagain true=1 left=0" <<<"$out2" \
   && grep -q "selftest: passed" <<<"$out" && grep -q "selftest: passed" <<<"$out2" && ! grep -q Sanitizer <<<"$out$out2"
then echo "ok    background tasks an agent starts: asked, going on, waking it, over a restart"
else echo "FAIL  background tasks an agent starts"; grep "selftest: tasks\|gave up\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out$out2" | head -8; keep_out $LINENO; fail=1; fi
# plan 26 (docs/design/group/errand.md): agents sent to find something out (look_into). Three at once, then eight of which four
# run: a card with a row each, the bar over the composer, none in the list, nothing asked of the person; what they found,
# one late, one failed, one cut at 8 KB; the limits said; a row opens its conversation beside; the turn stopped ends them;
# one alone is a row; the thread deleted takes them along. Shots look-running, look-queue, look-card, look-beside, look-one.
# Then with Codex, by the setting, answered before they are back: what they found comes as a message. Shots look-settings,
# look-later-out, look-later. Each was started able to look only, with nothing of the person's: read from the mocks' notes
looks() {   # looks <name> <the line it must say> <cli> VAR=value ...
    local name=$1 want=$2 cli=$3; shift 3
    rm -f "$WORK/data/mock-errands"
    out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
          YCODE_SELFTEST_FILE=README.md "$@" "$BIN" 2>&1)
    if grep -q "$want" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out" && "$PY" -I "$ROOT/tests/errands_check.py" "$WORK/data/mock-errands" "$cli"
    then echo "ok    sent to find out: $name"
    else echo "FAIL  sent to find out: $name"; grep "selftest: look\|gave up\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out" | head -8; keep_out $LINENO; fail=1; fi
}
looks "cards, limits, stopping" "selftest: look went=1 unlisted=1 quiet=1 queued=1 back=1 ways=1 no=1 beside=1 counted=1 stopped=1 one=1 gone=1" claude \
      YCODE_WINDOW=1100x600 YCODE_ERRAND_SECS=6 YCODE_SELFTEST_LOOK=1
looks "back after the call was answered" "selftest: looklater chosen=1 told=1 went_on=1 card=1 counted=1" codex YCODE_ERRANDS_WAIT_SECS=1 YCODE_SELFTEST_LOOKLATER=1
# plan 26 (docs/design/group/intro.md): what a project is, kept by ycode: written from its files, a line of the person's kept,
# out of date once its README changes, why one was not written; a bot told of them and noting its owner's word; written when
# work goes to a project with none; back with the project. Shots intro-empty, -written, -fresh, -failed, -bot
# A data folder of its own: it ends on a bot's thread, and the later ones go on from the newest
kept_data=$WORK/data.kept; mv "$WORK/data" "$kept_data"; mkdir -p "$WORK/data"; cp "$kept_data/agents.json" "$WORK/data/"
rm -rf "$WORK/proj-two"
cp "$WORK/proj/README.md" "$WORK/readme.kept"
out=$(env YCODE_WINDOW=900x700 YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" \
      YCODE_SELFTEST_FILE=README.md YCODE_INTRO_LOOK_SECS=1 YCODE_SELFTEST_INTRO=1 "$BIN" 2>&1)
if grep -q "selftest: intro empty=1 wrote=1 stale=1 kept=1 again=1 back=1 failed=1 listed=1 noted=1 sent=1 returned=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    the projects' introductions"
else echo "FAIL  the projects' introductions"; grep "selftest: intro\|gave up\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out" | head -8; keep_out $LINENO; fail=1; fi
cp "$WORK/readme.kept" "$WORK/proj/README.md"; rm -rf "$WORK/data" "$WORK/proj-two"
# plan 26 (docs/design/group/group.md): a project group of two repositories beside the test's: made in the dialog (among sixteen
# projects), its thread told of the members and with full access; its tools reach the members' threads and no other project's; an
# ACP agent told too; the strip of members with changes, the file and Git views on a member, a member's tab kept; members
# changed: said before the next message; one gone from the list; the group deleted, its folder to the trash, the members left. Plan 27: its row in the sidebar's section opens it where it was left; not
# in the Dock, its members marked there; their rows in the files view; its blank page lists them.
# A data folder of its own (its projects would be in the later ones' lists). Shots group-new, -draft, -changes, -files, -terminal, -terminal-menu, -terminal-many, -edit, -many, -blank, -gone, -delete
mkdir -p "$WORK/data"; cp "$kept_data/agents.json" "$WORK/data/"
out=$(env YCODE_WINDOW=900x700 YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_GROUP=1 "$BIN" 2>&1)
if grep -q "selftest: group made=1 full=1 told=1 reach=1 acp=1 strip=1 views=1 tabs=1 at_file=1 term=1 placed=1 fit=1 member=1 changed=1 gone=1 deleted=1 listed=1 dock=1 roots=1 idle=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a project group"
else echo "FAIL  a project group"; grep "selftest: group\|gave up\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out" | head -8; keep_out $LINENO; fail=1; fi
rm -rf "$WORK/data" "$WORK"/proj-api "$WORK"/proj-web "$WORK"/proj-part-*
# plan 26 step 3b (docs/design/group/turn-folders.md): two turns of a group's thread change two members, a person one of the
# files between them: the turn's changes by folder; the revert dialog's counts; back to the start (the person's file left, said),
# undone; a member whose snapshot takes 7 s does not hold the message past 3; an attached worktree and the thread's own folder the
# same way. Shots groupback-dialog, -turn, -revert, -note, -undone, -missed, -tree
mkdir -p "$WORK/data"; cp "$kept_data/agents.json" "$WORK/data/"
out=$(env YCODE_WINDOW=1100x700 YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_GROUPBACK=1 "$BIN" 2>&1)
if grep -q "selftest: groupback where=1 dialog=1 back=1 note=1 undone=1 clean=1 slow=1 tree=1 tree_undone=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a project group's turns taken back in its members"
else echo "FAIL  a project group's turns taken back in its members"; grep "selftest: groupback\|gave up\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out" | head -8; keep_out $LINENO; fail=1; fi
rm -rf "$WORK/data" "$WORK"/proj-api "$WORK"/proj-web "$WORK"/proj-notes
# plan 26 step 3d (docs/design/group/group.md PG8): several members' changes committed at once: what the thread changed ticked,
# what was there before not; a message of its own, one an agent writes; a commit held up by its hook leaves the others made, stays
# with git's words, and is made once the hook is content. Shots groupcommit, groupcommit-failed, groupcommit-done
mkdir -p "$WORK/data"; cp "$kept_data/agents.json" "$WORK/data/"
out=$(env YCODE_WINDOW=1100x600 YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" \
      YCODE_TEXT_CMD="cat >/dev/null; echo Written for it" YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_GROUPCOMMIT=1 "$BIN" 2>&1)
if grep -q "selftest: groupcommit ticked=1 wrote=1 made=1 held=1 again=1 clean=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a project group's changes committed at once"
else echo "FAIL  a project group's changes committed at once"; grep "selftest: groupcommit\|gave up\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out" | head -8; keep_out $LINENO; fail=1; fi
rm -rf "$WORK/data" "$WORK"/proj-api "$WORK"/proj-web "$WORK"/proj-lib "$WORK"/proj-other; mv "$kept_data" "$WORK/data"
# a picture pasted into the composer: its bytes to the core (the UI writes no file), kept in the data folder,
# its path attached to the composer, sent with the message. Shot paste-attached
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_PASTE=1 "$BIN" 2>&1)
if grep -q "selftest: paste kept=1 attached=1 sent=1 thumb=1 preview=1 token=1 label=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a pasted picture: kept, attached, sent"
else echo "FAIL  a pasted picture: kept, attached, sent"; grep "selftest: paste\|Sanitizer\|ERROR\|timeout at step\|Assertion failed" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# a request answered from the thread list's row (a worktree thread's, while the project's folder shows): its
# summary carries the request, the row's allow answers it, nothing switches. Shot threads-ask
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_ASKROW=1 "$BIN" 2>&1)
if grep -q "selftest: askrow asked=1 settled=1 same_thread=1 same_root=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a request answered from the thread list"
else echo "FAIL  a request answered from the thread list"; grep "selftest: askrow\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# a long thread (3,000 items, tests/inflate_history.py; its own data dir): opened from its index,
# the items in view from their pages; in the middle every item built has its content; heights above the view
# forgotten (the space above changes) move nothing on screen (scroll anchoring); a tool's output that came
# cut is fetched whole (RK_TOOLOUT). Shots long-open, long-middle, long-anchored
#@ group 8
fresh
run "a thread to make long"              YCODE_SELFTEST_FILE=README.md
"$PY" -I "$ROOT/tests/inflate_history.py" "$WORK/data/state.sqlite" 1 3000
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_LONG=1 "$BIN" 2>&1)
if grep -Eq "selftest: long open items=3000 built=([0-9]+) loaded=\1 at_end=1" <<<"$out" && grep -Eq "selftest: long middle built=([0-9]+) loaded=\1 " <<<"$out" &&
   grep -Eq "selftest: long anchor forgot=[1-9][0-9]* same=20/20 moved=0\.[0-9] shift=[1-9]" <<<"$out" &&
   grep -Eq "selftest: long toolout cut=[0-9]+ whole=([0-9]+) want=\1$" <<<"$out" && grep -q "selftest: long to_end shown=1 back=1" <<<"$out" &&
   grep -Eq "selftest: long resync top=1 built=([0-9]+) loaded=\1 resyncs=[1-9]" <<<"$out" && grep -Eq "selftest: long stats db_tasks=[1-9][0-9]* answers=[1-9][0-9]* ui_first=[1-9]" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a long thread: pages, scroll anchoring, a tool's whole output, the button to its end, an index out of step, the core's measures"
else echo "FAIL  a long thread"; grep "selftest: long\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -6; keep_out $LINENO; fail=1; fi
# switching threads, each with its own scroll: the long one left in its middle, another thread (at its end), back soon at
# the same item; away for longer than CUI keeps the scroll state, back at its end. Shots switchscroll-other, switchscroll-back
run "switching threads keeps each one's place" YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_SWITCHSCROLL=1
grep -q "selftest: switchscroll kept=1 other_end=1 forgot_end=1" <<<"$LAST" && echo "ok    switching threads: each one's own scroll" \
  || { echo "FAIL  switching threads: each one's own scroll"; grep "switchscroll\|gave up" <<<"$LAST"; fail=1; }
# V6: the core's kept result: a key come back to answered from it, not computed again; changed while let go of (still
# watched), the kept one at once as old, then the new one
run "kept results" YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_KEPT=1
grep -Eq "selftest: kept fresh_computed=0 fresh_kept=1 fresh_ms=[0-9]+ stale_shown=1 updated=1 stale_computed=[1-9]" <<<"$LAST" && echo "ok    the core's kept results: answered at once, old ones shown while computed again" || { echo "FAIL  the core's kept results"; grep "selftest: kept\|gave up" <<<"$LAST"; fail=1; }
# what shows while data comes (h the last document or conversation held, s placeholders, c content; e an
# empty frame, which must not happen): a file never opened, then another thread never opened. And the Git
# view's dot shows the folder's changes though the Git view was never opened (RK_GITSTATUS, not the view's list)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_OPENFRAMES=1 YCODE_SELFTEST_SWITCHFRAMES=1 "$BIN" 2>&1)
rm -f "$WORK/proj/src/frames_a.c"
if grep -Eq "selftest: openframes shown=1 (h[0-9]+ )*(s[0-9]+ )*c" <<<"$out" && grep -Eq "selftest: switchframes (h[0-9]+ )*(s[0-9]+ )*c" <<<"$out" &&
   grep -q "selftest: gitdot shown=1 changes_subscribed=0" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    no empty frame opening a file or a thread; the Git dot without the Git view"
else echo "FAIL  first frames, or the Git dot"; grep "selftest: openframes\|selftest: switchframes\|selftest: gitdot\|Sanitizer\|ERROR\|timeout at step\|Assertion failed\|does not survive" <<<"$out" | head -6; keep_out $LINENO; fail=1; fi
# ---- the core as a process of its own (research/ycode-core拆分设计.html; YCODE_LINK=socket) ----
# a terminal's shell read on while its client is detached, what it lacks sent on attaching again (in process here)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_TERMATTACH=1 "$BIN" 2>&1)
if grep -q "selftest: termattach before=1 quiet=1 replayed=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    terminal: detached, read on, attached again from its offset"
else echo "FAIL  terminal: detached, read on, attached again from its offset"; grep "selftest: termattach\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# a root's shells, two clients (a remote window stood in for): the panel's tabs follow the core's list (RK_TERMS): the
# other's shell gets a tab, one it closes loses it (opened here or not), one that ends by itself keeps it
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_TERMLIST=1 "$BIN" 2>&1)
if grep -q "selftest: termlist added=1 fresh=1 dropped=1 closed=1 kept=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    terminal: two clients, one list of the root's shells"
else echo "FAIL  terminal: two clients, one list of the root's shells"; grep "selftest: termlist\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# one shell, two clients (a remote window stood in for): the PTY has the size of the one that typed, opened it or took focus
# last; the other's layout only noted; the one holding it gone, the other's size again; the other attaching again or
# answering the shell's queries in the background takes nothing, and its answers are dropped
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FOCUS=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_TERMSIZE=1 "$BIN" 2>&1)
if grep -q "selftest: termsize theirs=1 mine=1 noted=1 taken=1 fallback=1 kept=1 answered=1 claimed=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    terminal: two clients, the size of the one that acted last"
else echo "FAIL  terminal: two clients, the size of the one that acted last"; grep "selftest: termsize\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# batch 12 J60a: mock Claude starts three children on mock ACP ("report cards"); their reports, merged into one message, drawn
# as three cards (one body markdown; model, thinking, time; shot report-card); a child's task as a card from it (shot task-card)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_REPORTCARD=1 "$BIN" 2>&1)
if grep -q "selftest: reportcard cards=3 merged=1 md=1 head=1 task=1 drawn=1 tdrawn=1" <<<"$out" && grep -q "selftest: chaininfo turn=1 kids=1 facts=1 own=1" <<<"$out" &&
   grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    messages between threads as cards: a merged report, markdown, model and time; a task; what they spent (J54)"
else echo "FAIL  messages between threads as cards"; grep "selftest: reportcard\|selftest: chaininfo\|Sanitizer\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# batch 12 J52: a request in a thread another drives, nobody answering: refused in its time (3 s here), noted, the child goes on and
# reports; the person's own thread still waits
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_UNATTENDED_SECS=3 YCODE_SELFTEST_UNATTENDED=1 "$BIN" 2>&1)
if grep -q "selftest: unattended refused=1 noted=1 own_waits=1 reported=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a request nobody is there to answer: refused in time, the agent goes on; the person's own waits"
else echo "FAIL  a request nobody is there to answer"; grep "selftest: unattended\|Sanitizer\|gave up" <<<"$out" | head -4; keep_out $LINENO; fail=1; fi
# batch 12 J51: a bot's auto mode allows its run's child's request (said so); on its "still ask" list it is not, and is refused in
# time; a run whose agent sends work for each report stops at its cap of turns (shot auto-approved)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_BOT_TICK=1 YCODE_UNATTENDED_SECS=3 YCODE_REPORT_THROTTLE_SECS=1 YCODE_TRASH_DIR="$WORK/trash" YCODE_SELFTEST_AUTOMODE=1 YCODE_SELFTEST_RUNCAP=1 "$BIN" 2>&1)
if grep -q "selftest: automode approved=1 asked=1 refused=1" <<<"$out" && grep -q "selftest: runcap capped=1 children=3 stopped=1" <<<"$out" &&
   grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a bot's auto mode: allowed, still asked, a run capped"
else echo "FAIL  a bot's auto mode"; grep "selftest: automode\|selftest: runcap\|Sanitizer\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# batch 12 J53: the person talks to a thread another drives (heard; its driver told with its next report); taken over and given
# back (driven again, its driver told; shots driven-talk, taken-over)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_DRIVENTALK=1 "$BIN" 2>&1)
if grep -q "selftest: driventalk heard=1 passed=1 taken=1 back=1 restored=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    talking to a driven thread: heard, its driver told; taken over and given back"
else echo "FAIL  talking to a driven thread"; grep "selftest: driventalk\|Sanitizer\|gave up" <<<"$out" | head -4; keep_out $LINENO; fail=1; fi
# batch 12 J57, J58: a child tells its driver along the way and asks it (a ring refused, its place freed, reply_to); its report
# has its git facts, held a little after its driver's turn ended
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_REPORT_THROTTLE_SECS=4 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_TELLDRIVER=1 "$BIN" 2>&1)
if grep -q "selftest: telldriver ring=1 other=1 queued=1 bad=1 answered=1 child=1 progress=1 asked=1 git=1 throttled=1 capfree=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a driven thread tells and asks its driver; its report's git facts, held a little"
else echo "FAIL  a driven thread tells and asks its driver"; grep "selftest: telldriver\|Sanitizer\|gave up" <<<"$out" | head -4; keep_out $LINENO; fail=1; fi
# batch 12 J55: a bot's home works in another project once the person lists it (judged at each call); it is on the bot's page
# and not in that project's list (12-30)
far="$WORK/far"; rm -rf "$far"; mkdir -p "$far"
(cd "$far" && printf 'far\n' > README.md && git init -q && git add . && git -c user.email=t@t -c user.name=t commit -qm init)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_TRASH_DIR="$WORK/trash" YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_CROSSPROJECT="$far" "$BIN" 2>&1)
if grep -q "selftest: crossproject tool=1 refused=1 listed=1 started=1 threads=1 sent=1 named=1 again=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a bot sends work to another project as the person allows"
else echo "FAIL  a bot sends work to another project"; grep "selftest: crossproject\|Sanitizer\|gave up" <<<"$out" | head -4; keep_out $LINENO; fail=1; fi
# the same scenarios over a socket: each window starts `ycode --core` (it ends with the window: YCODE_CORE_LINGER=0)
#@ group 9
fresh
run "socket: a first turn" YCODE_LINK=socket $CORE_WAIT_ENV YCODE_CORE_LINGER=0
own_core "$LAST" "socket: a first turn" || fail=1
sock "terminal attach" TERMATTACH "selftest: termattach before=1 quiet=1 replayed=1"
sock "queued messages" QUEUE "selftest: queue queued=1 rows=2 removed=1 auto=1 held=1 resumed=1 glow=1"
sock "a core ended under the window: its tabs not doubled" RELINK "selftest: relink same=1 reconnected=1" YCODE_SELFTEST_FILE=README.md
sock "a pasted picture" PASTE "selftest: paste kept=1 attached=1 sent=1 thumb=1 preview=1 token=1 label=1"
sock "thread marks" MARKS "selftest: marks pinned=1 archived=1 undone=1 snoozed=1 back=1 found=1 none=1"
sock "a project's other threads in a popover" MORE "selftest: more listed=1 built=1 none=1 found=1 closed=1 on_top=1"
# SC17, 12-30: 40 threads at work here that a thread of another project sent: they are in that one's list, as many as it shows and the rest in the popover, and none here
rm -rf "$WORK/data-sent" "$WORK/far" && cp -R "$WORK/data" "$WORK/data-sent" && mkdir -p "$WORK/far"
"$PY" -I "$ROOT/tests/inflate_history.py" "$WORK/data-sent/state.sqlite" 40 10 && "$PY" -I "$ROOT/tests/sent_threads.py" "$WORK/data-sent/state.sqlite" 40 "$WORK/far"
sock "threads sent into another project: in the list of the one that sent them, the rest in the popover" SENTMANY "selftest: sentmany rows=[1-9][0-9]* listed=[1-9][0-9]* here=0 all=40" YCODE_DATA_DIR="$WORK/data-sent"
rm -rf "$WORK/data-sent" "$WORK/far"
sock "review notes" NOTES "selftest: notes noted=1 sent=1 cleared=1" YCODE_SELFTEST_TURN=1   # (as before 12-16: without the turn first its own one is left waiting and the core with it)
[ "$(grep -c ' pid ' "$WORK/data/core.log" 2>/dev/null)" -ge 6 ] && echo "ok    socket: a core process per window" || { echo "FAIL  socket: no core processes started"; fail=1; }
# two windows on one core: the second only watches; it gets the marks the first one changes (state, everyone's), not
# the first one's commit results (a command's, its client's). It starts the core, so the core has its environment
# (the commit message writer's stand-in among it): the core of the windows before gone first (one still finishing a turn
# they sent would be joined instead, without that environment)
for i in $(seq 1 100); do pid_alive "$(cat "$WORK/data/run/core.pid" 2>/dev/null)" || break; sleep 0.2; done
rm -f "$WORK/peer-ready"; core_gone
( env YCODE_LINK=socket $CORE_WAIT_ENV YCODE_CORE_LINGER=0 YCODE_TEXT_CMD="printf 'Add a greeting line\n\nThe mock agent wrote it.'" YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_TURN=1 YCODE_SELFTEST_PEER=1 YCODE_SELFTEST_PEER_SECONDS=60 YCODE_SELFTEST_PEER_READY="$WORK/peer-ready" "$BIN" > "$WORK/peer.out" 2>&1 ) &
for i in $(seq 1 150); do [ -f "$WORK/peer-ready" ] && break; sleep 0.2; done
sock "the other window's marks" MARKS "selftest: marks pinned=1"
sock "the other window's commit" GITGEN "selftest: gitgen written=1 failed=1" YCODE_SELFTEST_TURN=1
wait
if grep -Eq "selftest: peer marks=[1-9][0-9]* git_done=0 toasts=0 link=1" "$WORK/peer.out" && grep -q "selftest: passed" "$WORK/peer.out"
then echo "ok    socket: two windows, state to both, results to the one that asked"
else echo "FAIL  socket: two windows"; grep "selftest: peer\|Sanitizer\|timeout" "$WORK/peer.out" | head -3; keep_out $LINENO; fail=1; fi
# one core per data folder: a second one exits 3 (the lock); a window whose core cannot start runs it in process
core_gone
( env YCODE_DATA_DIR="$WORK/data" YCODE_CORE_LINGER=20 "$BIN" --core > /dev/null 2>&1 ) &
for i in $(seq 1 50); do [ -s "$WORK/data/run/core.pid" ] && [ "$(cat "$WORK/data/run/core.pid")" -gt 0 ] 2>/dev/null && pid_alive "$(cat "$WORK/data/run/core.pid")" && break; sleep 0.1; done
env YCODE_DATA_DIR="$WORK/data" "$BIN" --core > /dev/null 2>&1; second=$?
pid_kill "$(cat "$WORK/data/run/core.pid")"; wait
[ "$second" = 3 ] && echo "ok    socket: one core per data folder" || { echo "FAIL  socket: a second core ran ($second)"; fail=1; }
core_gone
run "socket: no core, in process instead" YCODE_LINK=socket YCODE_CORE_EXE=/nonexistent/ycode
grep -q "the core runs in this one" <<<"$LAST" && echo "ok    socket: the fallback said so" || { echo "FAIL  socket: no fallback"; fail=1; }
# a core that starts but never answers (it exits at once here; a real one could hang starting): in process after 2 s
core_gone
run "socket: a core that never answers, in process instead" YCODE_LINK=socket YCODE_CORE_EXE="$TRUE_EXE"
grep -q "the core process did not answer" <<<"$LAST" && echo "ok    socket: the late fallback said so" || { echo "FAIL  socket: no late fallback"; fail=1; }
if [ -z "${MSYSTEM:-}" ]; then   # (a sh script as the core: Windows starts only programs)
# a core slower to begin than the window waits (here: it begins when the window has said so): the window runs the core itself
# and holds the folder's lock, so the late one finds it taken and ends; never two cores on one folder
printf '#!/bin/sh\nfor _ in $(seq 1 600); do grep -q "the core runs in this one" "%s/late.out" && break; sleep 0.1; done\n"%s" "$@"; echo $? > "%s/late.rc"\n' "$WORK" "$BIN" "$WORK" > "$WORK/late.sh"
chmod +x "$WORK/late.sh"; rm -f "$WORK/late.rc"; core_gone
env YCODE_LINK=socket YCODE_CORE_LINGER=0 YCODE_CORE_EXE="$WORK/late.sh" YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" \
    YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_QUEUE=1 "$BIN" > "$WORK/late.out" 2>&1
for _ in $(seq 1 60); do [ -s "$WORK/late.rc" ] && break; sleep 0.5; done
if [ "$(cat "$WORK/late.rc" 2>/dev/null)" = 3 ] && grep -q "selftest: passed" "$WORK/late.out" && ! grep -q Sanitizer "$WORK/late.out"
then echo "ok    socket: a core that comes late finds the folder taken by the window's own and ends"
else echo "FAIL  socket: a late core beside the window's own (exit '$(cat "$WORK/late.rc" 2>/dev/null)')"; out=$(cat "$WORK/late.out"); grep "the core \|Sanitizer\|gave up\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
fi
# one that has the folder's lock and is slow to listen: the window waits for it, past its 2 s, and does not run a second core;
# after LINK_STUCK_AFTER (15 s) it says so, and it works with the first connection
core_gone
run "socket: a core that has the folder and listens after 20 s" YCODE_LINK=socket YCODE_CORE_LINGER=0 YCODE_TEST_CORE_SLOW_MS=20000
grep -q "a core has the data folder and does not answer yet" <<<"$LAST" && ! grep -q "the core runs in this one" <<<"$LAST" && echo "ok    socket: the slow core waited for" ||
    { echo "FAIL  socket: the slow core not waited for"; grep "the core \|a core " <<<"$LAST" | head -3; fail=1; }
# the core works on with the window closed: a turn started, the window goes, the core stays (it is busy); the next
# window finds the turn done and says so once; "Quit completely" ends the core too
#@ group 10
fresh
run "socket: base for the background" YCODE_LINK=socket $CORE_WAIT_ENV YCODE_CORE_LINGER=0
sock "a turn left running" BGSTART "selftest: bgstart running=1 link=1" YCODE_CORE_LINGER=30
bg_pid=$(cat "$WORK/data/run/core.pid" 2>/dev/null)
pid_alive "$bg_pid" && echo "ok    socket: the core stayed for the turn" || { echo "FAIL  socket: the core went with the window"; fail=1; }
sleep 3
sock "the turn done meanwhile" BGCHECK "selftest: bgcheck done=1 told=1" YCODE_CORE_LINGER=30
# (it closes the window at once: no "passed" line after it)
out=$(env YCODE_LINK=socket $CORE_WAIT_ENV YCODE_CORE_LINGER=30 YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_QUITALL=1 "$BIN" 2>&1)
grep -q "selftest: quitall link=1" <<<"$out" && ! grep -q Sanitizer <<<"$out" && echo "ok    socket: quit completely" || { echo "FAIL  socket: quit completely"; fail=1; }
sleep 1
pid_alive "$bg_pid" && { echo "FAIL  socket: quit completely left the core"; pid_kill "$bg_pid"; fail=1; } || echo "ok    socket: quit completely ended the core"
# the core killed under a window: the window shows it, a new core comes, it works
sock "the core killed and back" COREDIE "selftest: coredie down=1 back=1 works=1"
# batch 12 J59: the options a session runs with (Claude plan + small, Codex untrusted) kept through the core killed and, for
# Claude, its stored session lost then (started new, G3); an ACP session's first message after the options it was asked
# batch 12 J50, J56: a driven child and a thread of the person's own, both waiting for an approval, the core killed: each
# shows it was cut off (Continue), the driver is told, Continue resumes the session, the child's end is reported (shot interrupted-note)
sock "turns cut off by a killed core: said, told, gone on with" RESTARTCHAIN "selftest: restartchain noted=1 own_noted=1 expired=1 told=1 resumed=1 reported=1"
# batch 12 J50 (automations): runs cut off by a killed core: the bot that goes on after a restart goes on (done), the other's is cut off
core_gone
sock "automations' runs cut off by a killed core" RESTARTAUTO "selftest: restartauto went=1 done=1 stopped=1" YCODE_BOT_TICK=1 YCODE_TRASH_DIR="$WORK/trash" YCODE_SELFTEST_TIMEOUT=300   # (its waits together, on a busy computer)
sock "options kept through a killed core and a lost session" KEEPOPTS "selftest: keepopts claude=1 lost=1 codex=1 acp_order=1 acp_model=1"
# the core killed, and the window's next one ends at once (it lost the lock to a core still ending, as a retiring
# one does): the window starts another, and is back
printf '#!/bin/bash\nn=$(cat "%s/corewrap.n" 2>/dev/null || echo 0); n=$((n+1)); echo $n > "%s/corewrap.n"\n[ $n = 2 ] && exit 3\nexec "%s" "$@"\n' "$WORK" "$WORK" "$BIN" > "$WORK/corewrap.sh"
chmod +x "$WORK/corewrap.sh"; rm -f "$WORK/corewrap.n"
if [ -z "${MSYSTEM:-}" ]; then   # (a bash script as the core: Windows starts only programs)
core_gone
sock "a core that loses the lock, started again" COREDIE "selftest: coredie down=1 back=1 works=1" YCODE_CORE_EXE="$WORK/corewrap.sh"
[ "$(cat "$WORK/corewrap.n" 2>/dev/null)" -ge 3 ] 2>/dev/null && echo "ok    socket: started again after a lost lock" || { echo "FAIL  socket: not started again ($(cat "$WORK/corewrap.n" 2>/dev/null))"; fail=1; }
fi
# a core of an older build (YCODE_BUILD_ID stands for it) retires when a window of this build comes: at once when idle,
# after its turn when busy; the window goes on with a new core
core_gone
sock "an old idle core" QUEUE "selftest: queue queued=1" YCODE_BUILD_ID=old YCODE_CORE_LINGER=60
old_pid=$(cat "$WORK/data/run/core.pid" 2>/dev/null)
sock "a new window, the old core retired" MARKS "selftest: marks pinned=1"
pid_alive "$old_pid" && { echo "FAIL  socket: the old core did not retire"; pid_kill "$old_pid"; fail=1; } || echo "ok    socket: the old idle core retired"
core_gone
sock "an old busy core" BGSTART "selftest: bgstart running=1" YCODE_BUILD_ID=old YCODE_CORE_LINGER=60
old_pid=$(cat "$WORK/data/run/core.pid" 2>/dev/null)
sock "a new window, after the old core's turn" BGCHECK "selftest: bgcheck done=1"
for _ in 1 2 3 4 5 6 7 8 9 10; do pid_alive "$old_pid" || break; sleep 1; done   # (its turn's end, then it goes: up to 10 s)
pid_alive "$old_pid" && { echo "FAIL  socket: the old busy core did not retire"; pid_kill "$old_pid"; fail=1; } || echo "ok    socket: the old busy core retired after its turn"
# profiles of one CLI (research/ycode-多账号与多供应商设计.html 6), in a data dir of their own: pa and pb keep their
# sessions in one folder (their projects linked to it), pc in its own with a variable from the shell and models of
# its own, pd lacks its variable. Switched pa -> pb (the session goes on), -> pc (all handed over), -> pa (its session,
# the rest handed over), a model of pc's from the menu (its session, that model); an account added from pa and removed;
# a thread whose session became another account's outside ycode: stopped, nothing sent, gone on with when asked (plan 28)
#@ group 11
fresh
rm -rf "$WORK/profiles" && mkdir -p "$WORK/profiles/shared" "$WORK/profiles/cc/projects" "$WORK/profiles/ca" "$WORK/profiles/cb"
link_dir "$WORK/profiles/shared" "$WORK/profiles/ca/projects" && link_dir "$WORK/profiles/shared" "$WORK/profiles/cb/projects"
"$PY" -I - "$WORK/data/agents.json" "$WORK/profiles" <<'PY'
import json, sys
path, w = sys.argv[1], sys.argv[2]
agents = json.load(open(path))
agents += [{"id": "pa", "name": "Profile A", "base": "mock-claude", "home": w + "/ca"},
           {"id": "pb", "name": "Profile B", "base": "mock-claude", "home": w + "/cb"},
           {"id": "pc", "name": "Profile C", "base": "mock-claude", "home": w + "/cc", "env": {"MOCK_TOKEN": "${YCODE_TEST_TOKEN}"},
            "models": ["mock-x", {"value": "mock-y", "name": "Mock Y"}]},
           {"id": "pd", "name": "Profile D", "base": "mock-claude", "env": {"MOCK_TOKEN": "${YCODE_NO_SUCH_VAR}"}}]
json.dump(agents, open(path, "w"))
PY
run "base for the profiles"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_PROFILES=1 YCODE_HIBERNATE_SECONDS=2 YCODE_PROFILES_WORK="$WORK/profiles" YCODE_TEST_TOKEN=secret "$BIN" 2>&1)
if grep -q "selftest: profiles same=1 revert=1 full=1 back=1 model=1 missing=1 host=1 added=1 removed=1 stopped=1 went=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    profiles: accounts and providers of one CLI, a thread switched between them"
else echo "FAIL  profiles: accounts and providers of one CLI, a thread switched between them"; grep "selftest: profiles\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# providers (research/ycode-多账号与多供应商设计.html 7) against a fake API (tests/mock_api.py: models for the key "test-key"):
# its list fetched and two ticked, saved (the key in agents.json, 0600), a thread on it, changed with the key kept, a
# wrong key refused, one for Codex (a model provider of its own on the command line, the key in its environment)
#@ group 12
fresh
run "base for the providers"
"$PY" -I "$ROOT/tests/mock_api.py" "$WORK/api-port" & api_pid=$!
for i in $(seq 1 50); do [ -s "$WORK/api-port" ] && break; sleep 0.1; done
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_PROVIDERS=1 YCODE_TEST_API_PORT="$(cat "$WORK/api-port")" YCODE_TEST_KEY=test-key "$BIN" 2>&1)
kill "$api_pid" 2>/dev/null; wait "$api_pid" 2>/dev/null
if grep -q "selftest: providers listed=1 saved=1 ran=1 kept=1 refused=1 codex=1 quota=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    providers: a key, the models listed and ticked, Claude Code and Codex on it, its quota tested"
else echo "FAIL  providers: a key, the models listed and ticked, Claude Code and Codex on it"; grep "selftest: providers\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# C's panel while the window is made narrower and wider and the page's divider dragged: maximize and close
# always inside the card (the page grew to its content's width and pushed the panel off)
#@ group 13
fresh
run "base for the panel's fit"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_PANELFIT=1 "$BIN" 2>&1)
if grep -q "selftest: panelfit inside=1 seen=12" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    C's panel: its buttons inside at any width"
else echo "FAIL  C's panel: its buttons inside at any width"; grep "selftest: panelfit.*OUT\|selftest: panelfit inside\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# C's panel never shows a conversation: a draft's tab and a file in A, then C with the panel open shows the file
#@ group 14
fresh
run "base for the panel's tabs"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_PANELTABS=1 "$BIN" 2>&1)
if grep -q "selftest: paneltabs file=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    C's panel: a file, never a conversation"
else echo "FAIL  C's panel: a file, never a conversation"; grep "selftest: paneltabs\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the Agents page: each CLI once (native drivers, no ACP duplicates), a built-in switched off and on, an ACP agent
# added with a secret variable (the window gets its hint, saving keeps the value), removed; one on Codex's protocol at a
# command of its own (the mock's): Codex's driver and mark, removed
#@ group 15
fresh
run "base for the agents page"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_AGENTS=1 "$BIN" 2>&1)
if grep -q "selftest: agents once=1 off=1 on=1 added=1 kept=1 removed=1 proto=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    agents: each CLI once, switched off and on, an ACP agent and a Codex at its own path added and removed"
else echo "FAIL  agents: each CLI once, switched off and on, an ACP agent and a Codex at its own path added and removed"; grep "selftest: agents\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# batch 13 step 3: the providers' quotas against tests/mock_api.py (its quota paths by the key): six profiles of
# mock-claude, the way by "quota.kind" (the mock is on 127.0.0.1, which no host table knows), one found by trying, one
# by its own mapping; the key refused, the API busy (shot usage-quota)
fresh
run "base for the quotas"
"$PY" -I "$ROOT/tests/mock_api.py" "$WORK/api-port2" & api_pid=$!
for i in $(seq 1 50); do [ -s "$WORK/api-port2" ] && break; sleep 0.1; done
"$PY" -I - "$WORK/data/agents.json" "$(cat "$WORK/api-port2")" <<'PYEOF'
import json, sys
path, port = sys.argv[1], sys.argv[2]
a = json.load(open(path))
base = "http://127.0.0.1:%s" % port
def p(i, key, url="/api/anthropic", quota=None):
    e = {"id": i, "name": i, "base": "mock-claude", "url": base + url, "key": key}
    if quota: e["quota"] = quota
    a.append(e)
p("q-glm", "test-key", quota={"kind": "glm"})
p("q-relay", "test-key", url="/v1")
p("q-sub", "sub-key", url="/v1")
p("q-bad", "bad-key", quota={"kind": "deepseek"})
p("q-busy", "busy-key", quota={"kind": "deepseek"})
p("q-own", "test-key", quota={"kind": "custom", "path": "/custom/balance", "header": "X-Token: ${KEY}", "fields": {"remaining": "/data/balance"}, "unit": "CNY"})
a.append({"id": "q-volc", "name": "q-volc", "base": "mock-claude", "url": "https://ark.cn-beijing.volces.com/api/coding", "key": "k", "quota_cred": '{"ak": "TESTAK", "sk": "TESTSK"}'})
a.append({"id": "q-wallet", "name": "q-wallet", "base": "mock-claude", "url": base + "/v1", "key": "test-key", "quota": {"kind": "newapi"},
          "quota_cred": '{"access_token": "user-token", "user_id": 7}'})
json.dump(a, open(path, "w"))
PYEOF
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_QUOTA=1 YCODE_TEST_VOLC_URL="http://127.0.0.1:$(cat "$WORK/api-port2")" "$BIN" 2>&1)
kill "$api_pid" 2>/dev/null; wait "$api_pid" 2>/dev/null
if grep -qE "selftest: quota agents=([89]|[1-9][0-9]) windows=([1-9][0-9]) balances=[4-9] auth=1 busy=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    quotas: GLM, a relay found, sub2api, a mapping of its own, Volcengine signed, new-api's wallet; a refused key, a busy API"
else echo "FAIL  quotas"; grep "selftest: quota\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# batch 13 step 4: the CLIs' own accounts asked their own way (the mocks answer with MOCK_CLI_QUOTA): Claude's get_usage,
# Codex's rateLimits/read, agy's /usage, omp's usage --json (pretty printed); an agy answering with a turn refused (shot usage-quota-cli)
fresh
run "base for the CLIs' quotas"
"$PY" -I - "$WORK/data/agents.json" "$PY" "$ROOTW" <<'PYEOF'
import json, os, sys
path, py, root = sys.argv[1], sys.argv[2], sys.argv[3]
a = json.load(open(path))
for e in a:   # the mocks of Claude Code and Codex asked too (a self test asks only the ones that say so)
    if e.get("id") == "mock-claude": e["quota"] = {"cli": "claude"}
    if e.get("id") == "mock-codex": e["quota"] = {"cli": "codex"}
a.append({"id": "mock-agy", "name": "Mock agy", "command": py, "args": ["-I", root + "/tests/mock_agy.py", "acp"], "quota": {"cli": "agy"}})
a.append({"id": "mock-agy-spend", "name": "Mock agy that spends", "command": py, "args": ["-I", root + "/tests/mock_agy.py", "--spend", "acp"], "quota": {"cli": "agy"}})
home = path[:-len("/agents.json")] + "/agy-two"   # plan 28: an account of it, logged in, asked in its own folder
os.makedirs(home + "/.gemini")
open(home + "/.gemini/mock-login", "w").write("two@example.com")
a[-2]["cli"] = "agy"
a.append({"id": "agy-two", "name": "Agy Two", "base": "mock-agy", "home": home})
a.append({"id": "mock-omp", "name": "Mock omp", "command": py, "args": ["-I", root + "/tests/mock_omp.py", "acp"], "quota": {"cli": "omp"}})
json.dump(a, open(path, "w"))
PYEOF
out=$(env MOCK_CLI_QUOTA=1 YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_QUOTACLI=1 "$BIN" 2>&1)
if grep -q "selftest: quotacli answered=[5-9] errors=[1-9] apart=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    quotas: the CLIs asked their own way (Claude, Codex, agy and an account of it, omp); one that spends refused"
else echo "FAIL  quotas: the CLIs asked their own way"; grep "selftest: quotacli\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
ls "$WORK/data"/curl-*.cfg >/dev/null 2>&1 && { echo "FAIL  providers: a curl config (with a key) left behind"; fail=1; } || echo "ok    providers: no curl config left behind"
# the CLIs' logins from the Accounts page (core/agent/login.c) on the mocks: an account folder of mock-claude (claude auth
# status / login with a code / logout) and one of mock-codex (app-server account/read, login by ChatGPT, device code, key)
#@ group 16
fresh
mkdir -p "$WORK/la" "$WORK/lc" "$WORK/lm" && touch "$WORK/lm/manual"   # lm: its sign-in finishes only by the address pasted
"$PY" -I - "$WORK/data/agents.json" "$WORK" <<'PY'
import json, sys
path, w = sys.argv[1], sys.argv[2]
agents = json.load(open(path))
agents += [{"id": "la", "name": "Login A", "base": "mock-claude", "home": w + "/la"}, {"id": "lc", "name": "Login C", "base": "mock-codex", "home": w + "/lc"},
           {"id": "lm", "name": "Login M", "base": "mock-codex", "home": w + "/lm"}]
json.dump(agents, open(path, "w"))
PY
run "base for the logins"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_LOGINS=1 "$BIN" 2>&1)
if grep -q "selftest: logins claude_out=1 waiting=1 in=1 out=1 codex_in=1 device=1 key=1 added=1 refused=1 pasted=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q "Sanitizer\|not JSON" <<<"$out"
then echo "ok    logins: Claude Code and Codex logged in and out from the Accounts page"
else echo "FAIL  logins: Claude Code and Codex logged in and out from the Accounts page"; grep "selftest: logins\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# plan 28: accounts of agy on its mock (tests/mock_agy.py): added once an empty folder is seen to be signed out, logged in
# with the page's code, a thread on it and on agy's own login each its own; then, the variable that keeps them apart doing
# nothing any more, none is added, started or asked (nothing of the account's runs)
fresh
"$PY" -I - "$WORK/data/agents.json" "$PY" "$ROOTW" <<'PY'
import json, sys
path, py, root = sys.argv[1:4]
a = json.load(open(path))
a.append({"id": "mock-agy", "name": "Mock agy", "command": py, "args": ["-I", root + "/tests/mock_agy.py", "acp"], "cli": "agy"})
json.dump(a, open(path, "w"))
PY
run "base for the accounts"
out=$(env GEMINI_API_KEY=shell-key YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_ACCOUNTS=1 "$BIN" 2>&1)
runs=$WORK/data/mock-agy-runs
if grep -q "selftest: accounts waiting=1 in=1 mine=1 own=1 out=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q "Sanitizer\|not JSON" <<<"$out" \
   && [ "$(grep -c "^session/new isocheck - key=0" "$runs")" = 1 ] && grep -q "^session/new acc2 two@example.com key=0" "$runs" \
   && grep -q "^session/new .* owner@example.com key=1" "$runs" && [ ! -e "$WORK/data/isocheck" ]
then echo "ok    accounts: agy's checked, added, logged in, each thread on its own"
else echo "FAIL  accounts: agy's checked, added, logged in, each thread on its own"; grep "selftest: accounts\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; cat "$runs"; keep_out $LINENO; fail=1; fi
touch "$WORK/data/mock-agy-leaks"; : > "$runs"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_ACCOUNTS=leaks "$BIN" 2>&1)
if grep -q "selftest: accounts leaks state=1 refused=1 stopped=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out" && ! grep -q "acc[234]" "$runs"
then echo "ok    accounts: agy no longer keeping them apart, none added, started or asked"
else echo "FAIL  accounts: agy no longer keeping them apart, none added, started or asked"; grep "selftest: accounts\|Sanitizer\|ERROR\|timeout at step" <<<"$out" | head -5; cat "$runs"; keep_out $LINENO; fail=1; fi
rm -f "$WORK/data/mock-agy-leaks"
# G3: the Claude mock's stored session gone (out before system/init on --resume): the message goes to a new
# session with the conversation so far, a note says so, and the thread works on
#@ group 17
fresh
run "a Claude thread whose session will be lost" YCODE_AGENT=mock-claude YCODE_PROMPT="remember the word walnut"
touch "$WORK/data/mock-claude-lost"
run "its session lost, the message sent again" YCODE_AGENT=mock-claude YCODE_SELFTEST_REUSE=1 YCODE_PROMPT="and now the follow-up"
rm -f "$WORK/data/mock-claude-lost"
starts=$(grep -c . "$WORK/data/mock-claude-starts" 2>/dev/null)
fresh_start=$(tail -1 "$WORK/data/mock-claude-starts" 2>/dev/null | grep -vc " resume")
if grep -q "selftest: thread [0-9]* items=[0-9]* errors=0 status=0" <<<"$LAST" && grep -q "walnut" "$WORK/data/mock-claude-prompt.txt" \
   && grep -q "and now the follow-up" "$WORK/data/mock-claude-prompt.txt" && grep -qE "claude-resume-failed|could not reopen the previous session" <<<"$LAST" && [ "$fresh_start" = 1 ]
then echo "ok    a lost Claude session: a new one, given the conversation"
else echo "FAIL  a lost Claude session (starts=$starts fresh=$fresh_start)"; grep "selftest: thread\|could not reopen" <<<"$LAST" | head -3; keep_out $LINENO; fail=1; fi
# rewind to the start (YCODE_SELFTEST_REVERT=<turn>): the Claude mock can (the ACP one cannot), so a thread of its first
#@ group 18
fresh
run "a Claude thread to rewind"          YCODE_AGENT=mock-claude
run "rewound to the start, then asked again" YCODE_AGENT=mock-claude YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_REVERT=0
grep -q "selftest: after revert items=0 turns=0" <<<"$LAST" && echo "ok    rewind: the turns and their items gone" || { echo "FAIL  rewind"; grep "after revert" <<<"$LAST"; fail=1; }
#@ group 19
fresh
run "worktree thread and commit"         YCODE_SELFTEST_WORKTREE=1 YCODE_SELFTEST_COMMIT=1
# C1: a worktree made on the pool. One that cannot be made (the worktrees folder under a file): the message waits, the agent
# is not started in the project's folder by itself; "run in the project folder" sends it there
run "a worktree that cannot be made"     YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_WTFAIL=1 YCODE_WORKTREES_DIR="$WORK/proj/README.md/wt"
grep -q "selftest: wtfail failed=1 why=1 ran_before=0 in_project=1" <<<"$LAST" && echo "ok    worktree: a failure says why, runs in the folder only when asked" \
  || { echo "FAIL  worktree: a failure"; grep "wtfail\|gave up" <<<"$LAST"; fail=1; }
# a slow one (YCODE_WT_SLOW) stopped while it is made: rolled back at once, no folder and no branch left
branches0=$(git -C "$WORK/proj" branch --list 'ycode/*' | wc -l | tr -d ' ')
run "a worktree cancelled while it is made" YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_WTCANCEL=1 YCODE_WT_SLOW=30
branches=$(git -C "$WORK/proj" branch --list 'ycode/*' | wc -l | tr -d ' ')
if grep -q "selftest: wtcancel failed=1 why=1 ran_before=0 in_project=0 fast=1 term_told=1" <<<"$LAST" && [ "$branches" = "$branches0" ]
then echo "ok    worktree: cancelled while it is made, rolled back"
else echo "FAIL  worktree: cancel (branches=$branches)"; grep "wtcancel\|gave up" <<<"$LAST"; keep_out $LINENO; fail=1; fi
# the file tree shown while a slow worktree is made (its folder not there yet): listed by itself once it is made
run "a worktree's file tree while it is made" YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_WTTREE=1 YCODE_WT_SLOW=3
grep -q "selftest: wttree failed_while=1 listed=1 has=1" <<<"$LAST" && echo "ok    worktree: the file tree follows its folder once made" \
  || { echo "FAIL  worktree: the file tree while it is made"; grep "wttree\|gave up" <<<"$LAST"; fail=1; }
# the terminal shown while a slow worktree is made: its shell waits for the folder (it ended at once, an empty terminal),
# then starts in it by itself
run "a worktree's terminal while it is made" YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_WTTERM=1 YCODE_WT_SLOW=3
grep -q "selftest: wtterm waited=1 prompt=1 in_worktree=1 not_exited=1" <<<"$LAST" && echo "ok    worktree: its terminal waits for the folder, then runs in it" \
  || { echo "FAIL  worktree: the terminal while it is made"; grep "wtterm\|gave up" <<<"$LAST"; fail=1; }
# A4/A5: git killed twice (tests/fake_git.sh through YCODE_TEST_BIN): the Git view says so, then the list comes by itself
mkdir -p "$WORK/bin" && ln -sf "$ROOT/tests/fake_git.sh" "$WORK/bin/git"
run "git fails twice, then works"        YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_TURN=1 YCODE_SELFTEST_GITRETRY=1 \
    YCODE_TEST_BIN="$WORK/bin" YCODE_REAL_GIT="$(command -v git)" YCODE_FAKE_GIT_FAILS="$WORK/gitfails"
rm -f "$WORK/proj/retry-change.txt" "$WORK/gitfails"
grep -q "selftest: gitretry failed_first=1 retrying=1 recovered=1" <<<"$LAST" && echo "ok    git: a failure is an error, tried again until it works" \
  || { echo "FAIL  git: failure and retry"; grep "gitretry\|gave up" <<<"$LAST"; fail=1; }
# WTDELETE: a worktree thread after a turn, a file left uncommitted, deleted with its worktree: its snapshot under trash,
# its folder, branch and checkpoint refs gone (B1)
run "a worktree deleted with its thread"  YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_WTDELETE=1
iid=$(cat "$WORK/data/install-id"); th=$(sed -n 's/.*selftest: wtdelete gone=1 thread=\([0-9]*\).*/\1/p' <<<"$LAST"); br=$(sed -n 's/.*selftest: wtdelete gone=1 thread=[0-9]* branch=\(.*\)/\1/p' <<<"$LAST")
trash=$(git -C "$WORK/proj" for-each-ref "refs/ycode/$iid/trash" | wc -l | tr -d ' ')
ck=$(git -C "$WORK/proj" for-each-ref "refs/ycode/$iid/checkpoints/$th" | wc -l | tr -d ' ')
if [ -n "$th" ] && [ "$trash" -ge 1 ] && [ "$ck" = 0 ] && [ -z "$(git -C "$WORK/proj" branch --list "$br")" ]
then echo "ok    worktree: deleted with its thread (snapshot kept; folder, branch, checkpoints gone)"
else echo "FAIL  worktree: delete (thread=$th trash=$trash checkpoints=$ck branch=$br)"; grep "wtdelete\|gave up" <<<"$LAST"; keep_out $LINENO; fail=1; fi
# WTRESTORE: its folder deleted by hand: the next message finds it gone; made again with the turn's file, then sent
if [ -n "$WINDOWS" ]; then echo "skip  worktree: a folder gone by hand (Windows: not while the ACP agent, which never hibernates, runs in it)"; else
    run "a worktree's folder gone, made again" YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_WTRESTORE=1
    grep -q "selftest: wtrestore missing=1 back=1 file_back=1 answered=1" <<<"$LAST" && echo "ok    worktree: a folder gone, made again" \
      || { echo "FAIL  worktree: restore"; grep "wtrestore\|gave up" <<<"$LAST"; fail=1; }
fi
# WTCRASH: the core ends right after removing it (YCODE_WT_DIE_AT); the next start deletes on (prune, branch)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_WTDELETE=1 YCODE_WT_DIE_AT=2 "$BIN" 2>&1)
left=$(git -C "$WORK/proj" branch --list 'ycode/*' | wc -l | tr -d ' ')
run "after a crash while deleting"       YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md
after=$(git -C "$WORK/proj" branch --list 'ycode/*' | wc -l | tr -d ' ')
if [ "$after" -lt "$left" ]   # its branch (nothing of its own) deleted by the steps the next start did
then echo "ok    worktree: a delete cut short by a crash finishes at the next start"
else echo "FAIL  worktree: crash while deleting (branches $left, then $after)"; keep_out $LINENO; fail=1; fi
# C4: quitting while a push hangs 30 s (fake git): the process is out within 3 s of asking
s0=$("$PY" -c 'import time;print(time.time())')
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_QUITPUSH=1 YCODE_TEST_BIN="$WORK/bin" YCODE_REAL_GIT="$(command -v git)" YCODE_FAKE_GIT_SLOW=30 "$BIN" 2>&1 \
      | "$PY" -c 'import sys,time
t=None
for l in sys.stdin:
    sys.stdout.write(l)
    if "quitpush asked" in l: t=time.time()
print("quitpush took=%.1f" % (time.time()-t if t else 99))')
took=$(sed -n 's/^quitpush took=\([0-9.]*\)/\1/p' <<<"$out")
if grep -q "selftest: passed" <<<"$out" && "$PY" -c "import sys; sys.exit(0 if float('$took') < 3 else 1)"
then echo "ok    quit: out in ${took} s with a push hanging"
else echo "FAIL  quit with a push hanging (took $took s)"; keep_out $LINENO; fail=1; fi
# C5: a push hanging (fake git) cancelled from the Git view: answered within 3 s, its git gone
run "a hanging push cancelled"           YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_GITCANCEL=1 \
    YCODE_TEST_BIN="$WORK/bin" YCODE_REAL_GIT="$(command -v git)" YCODE_FAKE_GIT_SLOW=30
grep -q "selftest: gitcancel done=1 fast=1" <<<"$LAST" && echo "ok    git: a push cancelled" || { echo "FAIL  git: cancel a push"; grep "gitcancel\|gave up" <<<"$LAST"; fail=1; }
# G20/G21: switched and back with no message between: the message goes plain to its own session, rewinding still there
run "switched and back, nothing sent"    YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_SWITCHBACK=1
grep -q "selftest: switchback chosen=1 plain=1 revert=1" <<<"$LAST" && echo "ok    switch agent: a choice taken back costs nothing" \
  || { echo "FAIL  switch agent and back"; grep "switchback\|gave up" <<<"$LAST"; fail=1; }
git -C "$WORK/proj" for-each-ref refs/ycode | grep -q "/checkpoints/" && echo "ok    checkpoints" || { echo "FAIL  checkpoints were not written"; fail=1; }
# T8: a core with nothing to do and no client ends by itself: one that no client has come to yet not before 10 s (core.c
# FIRST_CLIENT_WAIT: the window that started it may be slow to come), however short YCODE_CORE_LINGER (2 s here); one whose
# client went after those 2 s. Both timed, side by side, each on a data folder of its own; 6 s more allowed, for a busy computer
#@ group 20
fresh
mkdir -p "$WORK/data-idle"
env YCODE_DATA_DIR="$WORK/data-idle" YCODE_CORE_LINGER=2 "$BIN" --core > "$WORK/idle.out" 2>&1 &
cpid=$!
( for _ in $(seq 1 240); do grep -q "^ycode core: pid" "$WORK/idle.out" && break; sleep 0.25; done
  t0=$(date +%s)   # (it listens: its time runs from here)
  for _ in $(seq 1 160); do kill -0 $cpid 2>/dev/null || break; sleep 0.25; done
  echo $(($(date +%s) - t0)) > "$WORK/idle.took" ) &
timer=$!
run "a base for a core left alone" YCODE_LINK=socket $CORE_WAIT_ENV YCODE_CORE_LINGER=2
t0=$(date +%s)
own_core "$LAST" "a base for a core left alone" || fail=1
left=$(cat "$WORK/data/run/core.pid" 2>/dev/null)
for _ in $(seq 1 80); do pid_alive "$left" || break; sleep 0.25; done
took=$(($(date +%s) - t0))
if [ -n "$left" ] && ! pid_alive "$left" && [ $took -le 8 ] && grep -q "no client and nothing to do for 2 s: ending" "$WORK/data/core.log"
then echo "ok    a core whose window went ends by itself after its 2 s (gone in $took s)"
else echo "FAIL  a core whose window went did not end after its 2 s ($took s)"; tail -3 "$WORK/data/core.log"; pid_alive "$left" && pid_kill "$left"; fail=1; fi
wait $timer
took=$(cat "$WORK/idle.took")
if ! kill -0 $cpid 2>/dev/null && [ "$took" -ge 9 ] && [ "$took" -le 16 ] && grep -q "no client and nothing to do for 10 s: ending" "$WORK/idle.out"   # (9: whole seconds)
then echo "ok    a core no client came to waits 10 s for one, then ends by itself (after $took s)"
else echo "FAIL  a core no client came to: not ended after its 10 s, or before ($took s)"; tail -3 "$WORK/idle.out"; kill $cpid 2>/dev/null; fail=1; fi
#@ group 24
fresh
run "a base for this group"
# worktree step 3: from a branch (side.txt only there; the branch named from the message)
git -C "$WORK/proj" checkout -q -b side && echo side > "$WORK/proj/side.txt" && git -C "$WORK/proj" add side.txt &&
    git -C "$WORK/proj" commit -qm side && git -C "$WORK/proj" checkout -q -
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_WTBASE=1 "$BIN" 2>&1)
if grep -q "selftest: wtbase from_branch=1 named=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    worktree: from a branch, named from the message"
else echo "FAIL  worktree: from a branch"; grep "selftest: wtbase\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the folder's uncommitted changes carried into the worktree; the folder itself untouched (its status the same)
printf '# demo\nchanged here\n' > "$WORK/proj/README.md"; echo new > "$WORK/proj/carry.txt"
before=$(git -C "$WORK/proj" status --porcelain)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_WTCARRY=1 "$BIN" 2>&1)
after=$(git -C "$WORK/proj" status --porcelain)
git -C "$WORK/proj" checkout -q -- README.md; rm -f "$WORK/proj/carry.txt"
if grep -q "selftest: wtcarry carried=1" <<<"$out" && [ "$before" = "$after" ] && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    worktree: uncommitted changes carried, the folder untouched"
else echo "FAIL  worktree: changes carried (before=[$before] after=[$after])"; grep "selftest: wtcarry\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# .worktreeinclude: its ignored "secrets/" copied, the ignored .env (not named) left, a note says what was copied
printf 'secrets/\n.env\n' > "$WORK/proj/.gitignore"; printf 'secrets/\n' > "$WORK/proj/.worktreeinclude"
mkdir -p "$WORK/proj/secrets" && echo k > "$WORK/proj/secrets/key.txt" && echo E=1 > "$WORK/proj/.env"
git -C "$WORK/proj" add .gitignore .worktreeinclude && git -C "$WORK/proj" commit -qm include
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_WTINCLUDE=1 "$BIN" 2>&1)
if grep -q "selftest: wtinclude copied=1 env_left=1 noted=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    worktree: .worktreeinclude's ignored files copied, the rest left"
else echo "FAIL  worktree: .worktreeinclude"; grep "selftest: wtinclude\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# worktree step 4: the draft's "where it runs" (shot wt-pick): a new worktree from "side" (made above), then a thread
# in that worktree as one there already
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_WTPICK=1 "$BIN" 2>&1)
if grep -q "selftest: wtpick from_branch=1 same=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    worktree: picked in the draft, a new one from a branch, then one there already"
else echo "FAIL  worktree: picked in the draft"; grep "selftest: wtpick\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# 30 worktrees made with git outside ycode's folder: all listed, external, the state of 12 worked out (a bound on git's
# commands), the view in a small window (shot wt-list)
for i in $(seq 1 30); do git -C "$WORK/proj" worktree add -q -b "many$i" "$WORK/many/w$i" >/dev/null 2>&1; done
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_WINDOW=900x700 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_WTLIST=1 "$BIN" 2>&1)
for i in $(seq 1 30); do git -C "$WORK/proj" worktree remove --force "$WORK/many/w$i" >/dev/null 2>&1; done
if grep -q "selftest: wtlist rows=31 unknown=18 more=0 external=30" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    worktree: 30 listed, the state of 12 worked out"
else echo "FAIL  worktree: 30 listed"; grep "selftest: wtlist\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# A11: back to before a turn in a folder whose files changed after it (as another thread would): the dialog says so and
# offers keeping the files first (shot revert-shared)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_REVERTSHARED=1 "$BIN" 2>&1)
rm -f "$WORK/proj/changed-elsewhere.txt"
if grep -q "selftest: revertshared since=1 files_offered=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    revert in a shared folder: later changes said, the files kept first"
else echo "FAIL  revert in a shared folder"; grep "selftest: revertshared\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# worktree step 5: a worktree's work applied to the project's folder (with its uncommitted changes: the mock's file
# there, staged, the branch untouched); then another updated to its base after the base moved on (base2.txt merged in)
rm -f "$WORK/proj/mock-output.txt"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_WTAPPLY=1 "$BIN" 2>&1)
staged=$(git -C "$WORK/proj" diff --cached --name-only)
git -C "$WORK/proj" reset -q; rm -f "$WORK/proj/mock-output.txt"
if grep -q "selftest: wtapply done=1 bar=1" <<<"$out" && [ "$staged" = "mock-output.txt" ] && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    worktree: its work applied to the project's folder"
else echo "FAIL  worktree: applied (staged=[$staged])"; grep "selftest: wtapply\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_WTUPDATE=1 "$BIN" 2>&1)
if grep -q "selftest: wtupdate done=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    worktree: updated to its base"
else echo "FAIL  worktree: updated to its base"; grep "selftest: wtupdate\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# U12: a find bar's search of a text over 64 KB on the analysis thread: its count back, a match typed counted once
# typing stops, out on the thread both times (runs=2)
"$PY" -c "
import sys
open(sys.argv[1], 'w').write(''.join('line %d with a needle in it\\n' % i for i in range(5000)))" "$WORK/proj/big.txt"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=big.txt YCODE_SELFTEST_FINDBIG=1 "$BIN" 2>&1)
rm -f "$WORK/proj/big.txt"
if grep -q "selftest: findbig first=5000 after=5001 out=1 runs=2" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    editor: a big text's find on the analysis thread"
else echo "FAIL  editor: a big text's find"; grep "selftest: findbig\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# U12: two panes showing two files, both find bars open: no search runs again frame after frame (each document its
# own find state). Shot find-panes
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_FINDPANES=1 "$BIN" 2>&1)
if grep -q "selftest: findpanes docs=2 again=0" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    editor: two panes' find bars do not search each other again"
else echo "FAIL  editor: two panes' find bars"; grep "selftest: findpanes\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# lint step 1: a C file with a "(" never closed: one error on the status bar, F8 goes to it (shot lint); the status bar
# still counts it after the problems are replaced between the editor's build and the bar (a use after free once)
printf 'int main(void) {\n    int x = 1;\n    return (x + 1;\n}\n' > "$WORK/proj/src/bad.c"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/bad.c YCODE_SELFTEST_LINT=1 "$BIN" 2>&1)
rm -f "$WORK/proj/src/bad.c"
if grep -q "selftest: lint errors=1 at_line=4 after_free=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    lint: a bracket left open, counted and gone to"
else echo "FAIL  lint: a bracket left open"; grep "selftest: lint\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# lint hover card: the pointer on the problem opens its card (shot lint-card); the pointer off it closes the card
printf 'int main(void) {\n    int x = 1;\n    return (x + 1;\n}\n' > "$WORK/proj/src/bad.c"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/bad.c YCODE_SELFTEST_LINTCARD=1 "$BIN" 2>&1)
rm -f "$WORK/proj/src/bad.c"
if grep -q "selftest: lintcard open=1" <<<"$out" && grep -q "selftest: lintcard closed=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    lint: the hover card opens on a problem and closes when the pointer leaves"
else echo "FAIL  lint: the hover card"; grep "selftest: lintcard\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# lint step 2: a saved Python file with a syntax error: the installed checker's error (ruff or python3) on the status
# bar and in the "!" list (shot lint-tools), and "Fix the problems" puts it in the composer
printf 'def f(:\n    return 1\n' > "$WORK/proj/src/bad.py"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/bad.py YCODE_SELFTEST_LINTTOOLS=1 "$BIN" 2>&1)
rm -f "$WORK/proj/src/bad.py"
if grep -Eq "selftest: linttools errors=[1-9][0-9]* source=(ruff|python3|python) listed=1 fixed=1 in_composer=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    lint: an installed checker's error, listed, handed to the composer"
else echo "FAIL  lint: an installed checker's error"; grep "selftest: linttools\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# lint step 3: a turn writes a C file with a bracket never closed: its review has 1 new problem (shot lint-turn), and
# "Let the agent fix" puts it in the composer without sending it
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_LINTTURN=1 "$BIN" 2>&1)
rm -f "$WORK/proj/broken.c"
if grep -q "selftest: lintturn problems=1 in_composer=1 not_sent=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    lint: a turn's new problem on its review, handed to the composer"
else echo "FAIL  lint: a turn's new problem"; grep "selftest: lintturn\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# F3: words only in an old conversation's text: found by the thread list's search, opened at that item, then found by
# the conversation's own find (shot search-words)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_SEARCHWORDS=1 "$BIN" 2>&1)
if grep -q "selftest: searchwords found=1 opened=1 infind=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    search: words in the conversations found, opened there, found again in it"
else echo "FAIL  search: words in the conversations"; grep "selftest: searchwords\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
#@ group 31
fresh
# bot step 1: made (its folder, files, git, a project apart, its draft opened), asked (its own agent in its folder, MEMORY.md
# in AGENTS.md); after a restart still there, then deleted (its project and folder go) (shot bot)
WORK_BOT="$WORK/bot"; rm -rf "$WORK_BOT"; mkdir -p "$WORK_BOT/data" "$WORK_BOT/trash"; cp -R "$WORK/proj" "$WORK_BOT/proj"
cp "$WORK/data/agents.json" "$WORK_BOT/data/"   # (its own data: a bot project does not show in the others' lists)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK_BOT/proj" YCODE_DATA_DIR="$WORK_BOT/data" YCODE_TRASH_DIR="$WORK_BOT/trash" YCODE_SHOT_DIR="$WORK/shots" \
      YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_BOT=1 "$BIN" 2>&1)
# (as a bot from before: no definition of its own, its role gone, a SOUL.md in its folder; the second run takes it from there)
"$PY" -I - "$WORK_BOT/data" <<'PYEOF'
import os, sqlite3, sys
d = sys.argv[1]
db = sqlite3.connect(os.path.join(d, "state.sqlite"))
db.execute("UPDATE bots SET def=NULL, role_id='gone-1'")
db.commit()
db.close()
for f in os.listdir(os.path.join(d, "bots")):
    if os.path.isdir(os.path.join(d, "bots", f)):
        open(os.path.join(d, "bots", f, "SOUL.md"), "w").write("LEGACY-SOUL-7: you write the daily report.\n")
PYEOF
out2=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK_BOT/proj" YCODE_DATA_DIR="$WORK_BOT/data" YCODE_TRASH_DIR="$WORK_BOT/trash" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_BOT=2 "$BIN" 2>&1)
if grep -q "selftest: bot made=1 files=1 opened=1 own_agent=1 memory=1 follows=1" <<<"$out" && grep -q "selftest: bot kept=1 moved=1 gone=1" <<<"$out2" \
   && grep -q "selftest: passed" <<<"$out" && grep -q "selftest: passed" <<<"$out2" && ! grep -q Sanitizer <<<"$out$out2"
then echo "ok    bot: made with its folder, asked in it with its own agent (its threads follow a new one), kept over a restart, deleted"
else echo "FAIL  bot"; grep "selftest: bot\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out$out2" | head -6; keep_out $LINENO; fail=1; fi
# bot memory (docs/design/bot/memory.md M1-M3, mock Claude): lines taken out put back, the owner's turn adds plainly, an
# automation's rules and preferences wait for the owner, its facts marked, its forget of a rule refused; the dialog takes
# one, the change undone (shot bot-memory, 900x700); M4: tidied up (the owner's kept), a line it took out written back is archived
WORK_BM="$WORK/botmem"; rm -rf "$WORK_BM"; mkdir -p "$WORK_BM/data" "$WORK_BM/trash"; cp -R "$WORK/proj" "$WORK_BM/proj"; cp "$WORK/data/agents.json" "$WORK_BM/data/"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK_BM/proj" YCODE_DATA_DIR="$WORK_BM/data" YCODE_TRASH_DIR="$WORK_BM/trash" YCODE_SHOT_DIR="$WORK/shots" \
      YCODE_WINDOW=900x700 YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_BOTMEM=1 "$BIN" 2>&1)
if grep -q "selftest: botmem homed=1 tools=1 restored=1 owner=1 kept_out=1 marked=1 pending=2 forgot=1 refused=1 dialog=1 taken=1 undone=1 tidied=1 guarded=1" <<<"$out" \
   && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    bot memory: lines put back, others' rules wait for the owner, marked, taken, undone"
else echo "FAIL  bot memory"; grep "selftest: botmem\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -6; keep_out $LINENO; fail=1; fi
# the bot page's data (docs/design/bot/page.md P1): its draft's first message makes its main conversation, another is a side
# one; a new main conversation (the old kept); an automation run in the main conversation; the activity; waiting counted
WORK_BH="$WORK/bothome"; rm -rf "$WORK_BH"; mkdir -p "$WORK_BH/data" "$WORK_BH/trash"; cp -R "$WORK/proj" "$WORK_BH/proj"; cp "$WORK/data/agents.json" "$WORK_BH/data/"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK_BH/proj" YCODE_DATA_DIR="$WORK_BH/data" YCODE_TRASH_DIR="$WORK_BH/trash" YCODE_SHOT_DIR="$WORK/shots" \
      YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_BOTHOME=1 "$BIN" 2>&1)
if grep -q "selftest: bothome homed=1 side=1 renewed=1 kept_old=1 into_home=1 run_done=1 activity=1 waiting=1 cleared=1 days=1" <<<"$out" \
   && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    bot home: its main conversation made, renewed; an automation run in it; activity; waiting counted"
else echo "FAIL  bot home"; grep "selftest: bothome\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -6; keep_out $LINENO; fail=1; fi
# the bot page (docs/design/bot/assistant.md BT8): the sidebar's row opens it (C); its draft makes the main conversation; its
# overview with 32 automations and 63 runs (shots bot-page-home, -lately), only the rows in view built; the title's menu of its
# conversations (-chats), its automations, memory and settings (-auto, -memory, -settings), "new main conversation?" (-new);
# A too (-a); 900x700: opened on the conversation, its panel covering (-narrow)
WORK_BP="$WORK/botpage"; rm -rf "$WORK_BP"; mkdir -p "$WORK_BP/data" "$WORK_BP/trash"; cp -R "$WORK/proj" "$WORK_BP/proj"; cp "$WORK/data/agents.json" "$WORK_BP/data/"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK_BP/proj" YCODE_DATA_DIR="$WORK_BP/data" YCODE_TRASH_DIR="$WORK_BP/trash" YCODE_SHOT_DIR="$WORK/shots" \
      YCODE_WINDOW=1100x600 YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_BOTPAGE=1 "$BIN" 2>&1)
if grep -q "selftest: window clamped" <<<"$out"; then   # a screen smaller than 1100x600 (102windev's): the page another; the second run needs the first's bot
    echo "skip  bot page (the screen is smaller than the window asked for)"
else
out2=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK_BP/proj" YCODE_DATA_DIR="$WORK_BP/data" YCODE_TRASH_DIR="$WORK_BP/trash" YCODE_SHOT_DIR="$WORK/shots" \
      YCODE_WINDOW=900x700 YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_BOTPAGE=2 "$BIN" 2>&1)
if grep -q "selftest: botpage row=1 drafted=1 main=1 listed=1 activity=1 tabs=3 asked=1 in_a=1 card=1 cleared=1" <<<"$out" && grep -q "selftest: botpage covered=1" <<<"$out2" \
   && grep -q "selftest: passed" <<<"$out" && grep -q "selftest: passed" <<<"$out2" && ! grep -q Sanitizer <<<"$out$out2"
then echo "ok    bot page: opened from its row, its main conversation, chats, activity, tabs, A, narrow"
else echo "FAIL  bot page"; grep "selftest: botpage\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out$out2" | head -6; keep_out $LINENO; fail=1; fi
fi
# the bot page P5 (docs/design/bot/page.md): its home a folder like any: files open the workbench in the bot panel's place
# (shot bot-files), its toggle puts it back; AGENTS.md read only (shot bot-agents-md); the owner's MEMORY.md saves, between
# turns and during an automation's (the owner's lines kept, the turn's marked); the main conversation switched on its own
# stays the bot and on its agent when the bot's changes, the side one follows; an automation on an agent of its own
WORK_BW="$WORK/botwork"; rm -rf "$WORK_BW"; mkdir -p "$WORK_BW/data" "$WORK_BW/trash"; cp -R "$WORK/proj" "$WORK_BW/proj"; cp "$WORK/data/agents.json" "$WORK_BW/data/"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK_BW/proj" YCODE_DATA_DIR="$WORK_BW/data" YCODE_TRASH_DIR="$WORK_BW/trash" YCODE_SHOT_DIR="$WORK/shots" \
      YCODE_WINDOW=1400x800 YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_BOTWORK=1 "$BIN" 2>&1)
if grep -q "selftest: botwork bench=1 swapped=1 readonly=1 between=1 during=1 marked=1 kept_bot=1 followed=1 stayed=1 auto_agent=1 un_mode=1" <<<"$out" \
   && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    bot home as a folder: the workbench, AGENTS.md read only, the owner's memory saves; agents switched per thread and automation"
else echo "FAIL  bot home as a folder"; grep "selftest: botwork\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -6; keep_out $LINENO; fail=1; fi
# a bot's memory to its sessions (docs/bots.md, the memory's delta, mock Claude): in a session's system prompt at its
# start; the owner's change told before the next message, only it; the bot's own writes not told back
WORK_BD="$WORK/botdelta"; rm -rf "$WORK_BD"; mkdir -p "$WORK_BD/data" "$WORK_BD/trash"; cp -R "$WORK/proj" "$WORK_BD/proj"; cp "$WORK/data/agents.json" "$WORK_BD/data/"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK_BD/proj" YCODE_DATA_DIR="$WORK_BD/data" YCODE_TRASH_DIR="$WORK_BD/trash" YCODE_SHOT_DIR="$WORK/shots" \
      YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_BOTDELTA=1 "$BIN" 2>&1)
if grep -q "selftest: botdelta given=1 fresh_clean=1 told=1 own_quiet=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    bot memory to its sessions: in the system prompt, its changes told once, its own not told back"
else echo "FAIL  bot memory to its sessions"; grep "selftest: botdelta\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -6; keep_out $LINENO; fail=1; fi
# ... and to one that slept, over an end of the app: who it is and its memory changed meanwhile are told before the next message (core/agent/knows.h)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK_BD/proj" YCODE_DATA_DIR="$WORK_BD/data" YCODE_TRASH_DIR="$WORK_BD/trash" YCODE_SHOT_DIR="$WORK/shots" \
      YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_BOTWAKE=1 "$BIN" 2>&1)
if grep -q "selftest: botwake told=1 once=1 quiet=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a bot's conversation that slept: who it is and what it remembers now, with the next message, once"
else echo "FAIL  a bot's conversation that slept"; grep "selftest: botwake\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -6; keep_out $LINENO; fail=1; fi
# a bot's channel (docs/bots.md), against a pretend Telegram (tests/mock_telegram.py): no owner yet, the first to write waits
# and is confirmed on the desktop; the owner's message answered in a thread of its home, a stranger's request let in, a stranger told no, a group message answered only when it names the bot, a bot's ignored, the owner's next
# message in the same thread
WORK_TG="$WORK/bottg"; rm -rf "$WORK_TG"; mkdir -p "$WORK_TG/data" "$WORK_TG/trash"; cp -R "$WORK/proj" "$WORK_TG/proj"; cp "$WORK/data/agents.json" "$WORK_TG/data/"
"$PY" -I "$ROOT/tests/mock_telegram.py" "$WORK_TG/data" & TG_PID=$!
for _ in $(seq 50); do [ -s "$WORK_TG/data/tg-port" ] && break; sleep 0.1; done
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK_TG/proj" YCODE_DATA_DIR="$WORK_TG/data" YCODE_TRASH_DIR="$WORK_TG/trash" YCODE_SHOT_DIR="$WORK/shots" \
      YCODE_NET_TEST_MAP="https://api.telegram.org=http://127.0.0.1:$(cat "$WORK_TG/data/tg-port" 2>/dev/null)" YCODE_BOT_TICK=1 \
      YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_WINDOW=1400x900 YCODE_SELFTEST_BOTTG=1 "$BIN" 2>&1)
kill $TG_PID 2>/dev/null; wait $TG_PID 2>/dev/null
if grep -q "selftest: bottg paired=1 owner=1 refused=1 let_in=1 group=1 ignored=1 not_bot=1 same_thread=1 asked=1 only_owner=1 approved=1 replied=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out" \
   && ! grep -q "123:TEST" <<<"$out"
then echo "ok    bot on Telegram: its owner and members answered, others told no, groups only when named, its token in no log"
else echo "FAIL  bot on Telegram"; grep "selftest: bottg\|Sanitizer\|ERROR\|timeout at step\|gave up\|123:TEST" <<<"$out" | head -6; keep_out $LINENO; fail=1; fi
# batch 21 (docs/design/bot/assistant.md BT11), the self tests' own channel (tests/mock_channel.py): the form drawn from its
# description, two secrets by name in bots.json and nowhere else, its owner's private chat not their id, a question asked
# elsewhere answered by a button or by replying to it, a placeholder in a message no secret; on again after a restart
WORK_CT="$WORK/botchan"; rm -rf "$WORK_CT"; mkdir -p "$WORK_CT/data" "$WORK_CT/trash"; cp -R "$WORK/proj" "$WORK_CT/proj"; cp "$WORK/data/agents.json" "$WORK_CT/data/"
"$PY" -I "$ROOT/tests/mock_channel.py" "$WORK_CT/data" & CT_PID=$!
for _ in $(seq 50); do [ -s "$WORK_CT/data/ct-port" ] && break; sleep 0.1; done
out=""
for n in 1 2; do
  out+=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK_CT/proj" YCODE_DATA_DIR="$WORK_CT/data" YCODE_TRASH_DIR="$WORK_CT/trash" YCODE_SHOT_DIR="$WORK/shots" \
      YCODE_NET_TEST_MAP="https://channel.test=http://127.0.0.1:$(cat "$WORK_CT/data/ct-port" 2>/dev/null)" YCODE_CHAN_TEST=1 YCODE_BOT_TICK=1 \
      YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_WINDOW=900x700 YCODE_SELFTEST_BOTCHAN=$n "$BIN" 2>&1)
done
kill $CT_PID 2>/dev/null; wait $CT_PID 2>/dev/null
if grep -q "selftest: botchan form=1 kept=1 paired=1 addressed=1 pressed=1 stranger=1 quoted=1 literal=1 room=1 replied=1" <<<"$out" && grep -q "selftest: botchan again=1" <<<"$out" \
   && [ "$(grep -c "selftest: passed" <<<"$out")" = 2 ] && ! grep -q "Sanitizer\|word{}" <<<"$out"
then echo "ok    a channel from its description: its form, two secrets, an address of its own, questions answered from it, kept"
else echo "FAIL  a channel from its description"; grep "selftest: botchan\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -6; keep_out $LINENO; fail=1; fi
# plan 29 (docs/design/bot/reach.md BR5): Feishu, against a pretend one (tests/mock_feishu.py): set up by scanning a code, who scanned
# is its owner, a stranger told no, groups only when named, an event in pieces, one sent twice, what could not go at first sent
# later, the connection cut and made again, a wrong secret tried once; its secret in bots.json alone; quitting not kept by its timers
WORK_FS="$WORK/botfs"; rm -rf "$WORK_FS"; mkdir -p "$WORK_FS/data" "$WORK_FS/trash"; cp -R "$WORK/proj" "$WORK_FS/proj"; cp "$WORK/data/agents.json" "$WORK_FS/data/"
"$PY" -I "$ROOT/tests/mock_feishu.py" "$WORK_FS/data" & FS_PID=$!
for _ in $(seq 50); do [ -s "$WORK_FS/data/fs-port" ] && break; sleep 0.1; done
FS_AT="127.0.0.1:$(cat "$WORK_FS/data/fs-port" 2>/dev/null)"
if [ "$(uname)" = Linux ]; then echo "skip  bot on Feishu: no WebSocket here yet"; else
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK_FS/proj" YCODE_DATA_DIR="$WORK_FS/data" YCODE_TRASH_DIR="$WORK_FS/trash" YCODE_SHOT_DIR="$WORK/shots" \
      YCODE_NET_TEST_MAP="https://open.feishu.cn=http://$FS_AT,https://accounts.feishu.cn=http://$FS_AT,wss://ws.feishu.test=ws://$FS_AT" YCODE_BOT_TICK=1 \
      YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_WINDOW=900x700 YCODE_SELFTEST_BOTFS=1 "$BIN" 2>&1)
if grep -q "selftest: botfs shown=1 let_go=1 kept=1 greeted=1 owner=1 refused=1 group=1 once=1 later=1 acked=1 again=1 bad=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" \
   && ! grep -q 'Sanitizer\|secret\\1' <<<"$out"
then echo "ok    bot on Feishu: connected by a code, its owner answered, others told no, late and repeated events, again after a cut"
else echo "FAIL  bot on Feishu"; grep "selftest: botfs\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -6; keep_out $LINENO; fail=1; fi
fi
kill $FS_PID 2>/dev/null; wait $FS_PID 2>/dev/null
# the same, its cards and files: an answer of Markdown as a card that calls nobody, as words when refused; a question's buttons, a
# stranger's press told no; files got (never a stranger's) and sent, a picture refused as one as a file
WORK_FC="$WORK/botfscard"; rm -rf "$WORK_FC"; mkdir -p "$WORK_FC/data" "$WORK_FC/trash"; cp -R "$WORK/proj" "$WORK_FC/proj"; cp "$WORK/data/agents.json" "$WORK_FC/data/"
"$PY" -I "$ROOT/tests/mock_feishu.py" "$WORK_FC/data" & FS_PID=$!
for _ in $(seq 50); do [ -s "$WORK_FC/data/fs-port" ] && break; sleep 0.1; done
FS_AT="127.0.0.1:$(cat "$WORK_FC/data/fs-port" 2>/dev/null)"
if [ "$(uname)" = Linux ]; then echo "skip  bot on Feishu, its cards: no WebSocket here yet"; else
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK_FC/proj" YCODE_DATA_DIR="$WORK_FC/data" YCODE_TRASH_DIR="$WORK_FC/trash" YCODE_SHOT_DIR="$WORK/shots" \
      YCODE_NET_TEST_MAP="https://open.feishu.cn=http://$FS_AT,wss://ws.feishu.test=ws://$FS_AT" YCODE_BOT_TICK=1 \
      YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_WINDOW=900x700 YCODE_SELFTEST_BOTFSCARD=1 "$BIN" 2>&1)
if grep -q "selftest: botfscard got=1 unasked=1 card=1 words=1 asked=1 stranger=1 pressed=1 toast=1 sent=1 plain=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" \
   && ! grep -q 'Sanitizer\|secret\\1' <<<"$out"
then echo "ok    bot on Feishu, its cards: Markdown, buttons, files both ways"
else echo "FAIL  bot on Feishu, its cards"; grep "selftest: botfscard\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -6; keep_out $LINENO; fail=1; fi
fi
kill $FS_PID 2>/dev/null; wait $FS_PID 2>/dev/null
# bot step 2: automations on time, caught up once within the grace, missed past it, skipped by their check; one left
# running at quit is "unknown" at the next start and nothing runs again (shot bot-automations)
WORK_BC="$WORK/botcron"; rm -rf "$WORK_BC"; mkdir -p "$WORK_BC/data" "$WORK_BC/trash"; cp -R "$WORK/proj" "$WORK_BC/proj"; cp "$WORK/data/agents.json" "$WORK_BC/data/"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK_BC/proj" YCODE_DATA_DIR="$WORK_BC/data" YCODE_TRASH_DIR="$WORK_BC/trash" YCODE_SHOT_DIR="$WORK/shots" \
      YCODE_BOT_TICK=1 YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_BOTCRON=1 "$BIN" 2>&1)
out2=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK_BC/proj" YCODE_DATA_DIR="$WORK_BC/data" YCODE_TRASH_DIR="$WORK_BC/trash" YCODE_SHOT_DIR="$WORK/shots" \
      YCODE_BOT_TICK=1 YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_BOTCRON=2 "$BIN" 2>&1)
if grep -q "selftest: botcron ontime=1 caught=1 missed=1 skipped=1 running=1 once=1" <<<"$out" && grep -q "selftest: botcron unknown=1 again=0" <<<"$out2" \
   && grep -q "selftest: passed" <<<"$out" && grep -q "selftest: passed" <<<"$out2" && ! grep -q Sanitizer <<<"$out$out2"
then echo "ok    bot automations: on time, caught up once, missed, skipped; left running is unknown after a restart"
else echo "FAIL  bot automations"; grep "selftest: botcron\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out$out2" | head -6; keep_out $LINENO; fail=1; fi
# batch 21 (docs/design/bot/assistant.md BT3): a bot's conversations with full access, each agent's own (the ACP one started with its
# argument; the one with none its widest mode, answered for), nothing asked, what it sends out as wide; an automation a tier lower:
# only its own folder, none of the bot's other conversations
WORK_BF="$WORK/botfull"; rm -rf "$WORK_BF"; mkdir -p "$WORK_BF/data" "$WORK_BF/trash"; cp -R "$WORK/proj" "$WORK_BF/proj"
"$PY" -I - "$WORK/data/agents.json" "$WORK_BF/data/agents.json" <<'PYEOF'
import json, sys
a = json.load(open(sys.argv[1]))
a.append(dict(a[0], id="mock-full", name="Mock full", full_arg="--dangerously-skip-permissions"))
json.dump(a, open(sys.argv[2], "w"))
PYEOF
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK_BF/proj" YCODE_DATA_DIR="$WORK_BF/data" YCODE_TRASH_DIR="$WORK_BF/trash" YCODE_SHOT_DIR="$WORK/shots" \
      YCODE_BOT_TICK=1 YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_BOTFULL=1 "$BIN" 2>&1)
if grep -q "selftest: botfull claude=1 child=1 codex=1 widest=1 arg=1 low=1 limits=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    bot with full access: each agent's own, nothing asked; a tier lower: its own folder only"
else echo "FAIL  bot with full access"; grep "selftest: botfull\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -6; keep_out $LINENO; fail=1; fi
# batch 21 BT4: a run past its time stops, its own turn and its worker's, though neither takes the stop; three failures in a row
# turn an automation off, its owner told (shots bot-capped, bot-stopped-itself)
WORK_BL="$WORK/botcap"; rm -rf "$WORK_BL"; mkdir -p "$WORK_BL/data" "$WORK_BL/trash"; cp -R "$WORK/proj" "$WORK_BL/proj"; cp "$WORK/data/agents.json" "$WORK_BL/data/"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK_BL/proj" YCODE_DATA_DIR="$WORK_BL/data" YCODE_TRASH_DIR="$WORK_BL/trash" YCODE_SHOT_DIR="$WORK/shots" \
      YCODE_BOT_TICK=1 YCODE_RUN_SECS=5 YCODE_STOP_GRACE=1 YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_BOTCAP=1 "$BIN" 2>&1)
if grep -q "selftest: botcap own=1 child=1 said=1 off=1 told=1 others=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    bot's caps: a run past its time stopped with its worker; three failures in a row turn an automation off"
else echo "FAIL  bot's caps"; grep "selftest: botcap\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -6; keep_out $LINENO; fail=1; fi
# plan 29 BR3: commands kept running for a bot: what one prints wakes it, gathered; memory within bounds, whole groups ended, with the core
# too when it crashes; one that will not stay turned off (shots bot-card-watch, bot-auto-watch, bot-home-watch, a small window)
WORK_BT="$WORK/bottail"; rm -rf "$WORK_BT"; mkdir -p "$WORK_BT/data" "$WORK_BT/trash"; cp -R "$WORK/proj" "$WORK_BT/proj"; cp "$WORK/data/agents.json" "$WORK_BT/data/"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK_BT/proj" YCODE_DATA_DIR="$WORK_BT/data" YCODE_TRASH_DIR="$WORK_BT/trash" YCODE_SHOT_DIR="$WORK/shots" \
      YCODE_LINK=socket $CORE_WAIT_ENV YCODE_CORE_LINGER=0 YCODE_BOT_TICK=1 YCODE_WINDOW=900x700 YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_BOTTAIL=1 "$BIN" 2>&1)
if grep -q "selftest: bottail built=1 matched=1 flood_runs=1 grown_kb=[-0-9]* small=1 gone=1 gave_up=1 told=1 itself=1 crash=1 again=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    bot's watched commands: gathered, bounded, ended whole, given up when they will not stay"
else echo "FAIL  bot's watched commands"; grep "selftest: bottail\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -6; keep_out $LINENO; fail=1; fi
# plan 29 BR4: files with a channel's messages, both ways: a stranger's never fetched, an album one message, in inbox/ under names of ours,
# what is not here said; sent from outbox/ only when others speak, a picture refused as one as a file, one gone said (shot bot-files)
WORK_BFI="$WORK/botfiles"; rm -rf "$WORK_BFI"; mkdir -p "$WORK_BFI/data" "$WORK_BFI/trash"; cp -R "$WORK/proj" "$WORK_BFI/proj"; cp "$WORK/data/agents.json" "$WORK_BFI/data/"
"$PY" -I "$ROOT/tests/mock_telegram.py" "$WORK_BFI/data" & TG_PID=$!
for _ in $(seq 50); do [ -s "$WORK_BFI/data/tg-port" ] && break; sleep 0.1; done
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK_BFI/proj" YCODE_DATA_DIR="$WORK_BFI/data" YCODE_TRASH_DIR="$WORK_BFI/trash" YCODE_SHOT_DIR="$WORK/shots" \
      YCODE_NET_TEST_MAP="https://api.telegram.org=http://127.0.0.1:$(cat "$WORK_BFI/data/tg-port" 2>/dev/null)" YCODE_BOT_TICK=1 YCODE_WINDOW=900x700 \
      YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_BOTFILES=1 "$BIN" 2>&1)
kill $TG_PID 2>/dev/null; wait $TG_PID 2>/dev/null
if grep -q "selftest: botfiles unasked=1 joined=1 kept=1 named=1 large=1 lost=1 order=1 ignored=1 missing=1 sent=1 plain=1 whole=1 told=1 low=1 outbox=1 left=0" <<<"$out" \
   && grep -q "selftest: passed" <<<"$out" && ! grep -q "Sanitizer\|123:TEST" <<<"$out"
then echo "ok    a bot's files: got into its inbox/, a stranger's never fetched; sent, from outbox/ only when others speak"
else echo "FAIL  a bot's files"; grep "selftest: botfiles\|Sanitizer\|ERROR\|timeout at step\|gave up\|123:TEST" <<<"$out" | head -6; keep_out $LINENO; fail=1; fi
# plan 29 BR3: a hook: a POST to an address of this computer wakes a bot, a tier lower; its key in one file only; two starts (shot bot-auto-hook)
WORK_BH="$WORK/bothook"; rm -rf "$WORK_BH"; mkdir -p "$WORK_BH/data" "$WORK_BH/trash"; cp -R "$WORK/proj" "$WORK_BH/proj"; cp "$WORK/data/agents.json" "$WORK_BH/data/"
bothook() { env YCODE_AGENT=mock YCODE_SELFTEST="$WORK_BH/proj" YCODE_DATA_DIR="$WORK_BH/data" YCODE_TRASH_DIR="$WORK_BH/trash" YCODE_SHOT_DIR="$WORK/shots" \
      YCODE_BOT_TICK=1 YCODE_WINDOW=900x700 YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_BOTHOOK="$1" "$BIN" 2>&1; }
out=$(bothook 1; bothook 2)
if grep -q "selftest: bothook made=1 refused=1 own=1 woke=1 low=1 many=1 secret=1 renewed=1" <<<"$out" && grep -q "selftest: bothook kept=1 silent=1 gone=1" <<<"$out" && [ "$(grep -c "selftest: passed" <<<"$out")" = 2 ] && ! grep -q Sanitizer <<<"$out"
then echo "ok    bot's hooks: a post wakes it, what is no post to it refused, its address kept in one file"
else echo "FAIL  bot's hooks"; grep "selftest: bothook\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -6; keep_out $LINENO; fail=1; fi
# batch 21 BT5-BT7: a bot makes its own automations (in its owner's turn at once, else kept for them to agree to), is woken only when a
# check says something new, asks its owner; a question outlives a restart, and expires (three starts; shots bot-card-*, a small window)
WORK_BK="$WORK/botask"; rm -rf "$WORK_BK"; mkdir -p "$WORK_BK/data" "$WORK_BK/trash"; cp -R "$WORK/proj" "$WORK_BK/proj"; cp "$WORK/data/agents.json" "$WORK_BK/data/"
botask() { env YCODE_AGENT=mock YCODE_SELFTEST="$WORK_BK/proj" YCODE_DATA_DIR="$WORK_BK/data" YCODE_TRASH_DIR="$WORK_BK/trash" YCODE_SHOT_DIR="$WORK/shots" \
      YCODE_BOT_TICK=1 YCODE_WINDOW=900x700 YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md "$@" "$BIN" 2>&1; }
out=$(botask YCODE_SELFTEST_BOTASK=1; botask YCODE_SELFTEST_BOTASK=2; botask YCODE_SELFTEST_BOTASK=3 YCODE_NOW_OFFSET=1300000)
if grep -q "selftest: botask made=1 card=1 quiet=1 woke=1 selfoff=1 proposed=1 agreed=1 asked=1 picked=1" <<<"$out" && grep -q "selftest: botask kept=1 worded=1" <<<"$out" &&
   grep -q "selftest: botask expired=1" <<<"$out" && [ "$(grep -c "selftest: passed" <<<"$out")" = 3 ] && ! grep -q Sanitizer <<<"$out"
then echo "ok    bot's own automations and questions: made, proposed, woken by what is new, answered, after a restart, expired"
else echo "FAIL  bot's own automations and questions"; grep "selftest: botask\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -6; keep_out $LINENO; fail=1; fi
# plan 25 OT9: what a bot does with its own tools is on its call's row: the automation and the question are cards there with no note after
# them, what it remembered goes to its memory; a call whose row comes later keeps its note (shots botown-*)
WORK_BO="$WORK/botown"; rm -rf "$WORK_BO"; mkdir -p "$WORK_BO/data" "$WORK_BO/trash"; cp -R "$WORK/proj" "$WORK_BO/proj"; cp "$WORK/data/agents.json" "$WORK_BO/data/"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK_BO/proj" YCODE_DATA_DIR="$WORK_BO/data" YCODE_TRASH_DIR="$WORK_BO/trash" YCODE_SHOT_DIR="$WORK/shots" \
      YCODE_WINDOW=900x700 YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_BOTOWN=1 "$BIN" 2>&1)
if grep -q "selftest: botown cards=1 alone=1 words=1 memory=1 autos=1 deleted=1 late=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a bot's own tools: on their rows, the automation's and the question's cards there, each going where it is"
else echo "FAIL  a bot's own tools on their rows"; grep "selftest: botown\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -6; keep_out $LINENO; fail=1; fi
# plan 29 BR1: a bot finds what was said before, by a word of two Chinese characters too, in a project's conversations when it asks for
# all; a tier lower only in its own; the window's search has the same short words (shot botsearch)
WORK_BF1="$WORK/botsearch"; rm -rf "$WORK_BF1"; mkdir -p "$WORK_BF1/data" "$WORK_BF1/trash"; cp -R "$WORK/proj" "$WORK_BF1/proj"; cp "$WORK/data/agents.json" "$WORK_BF1/data/"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK_BF1/proj" YCODE_DATA_DIR="$WORK_BF1/data" YCODE_TRASH_DIR="$WORK_BF1/trash" YCODE_SHOT_DIR="$WORK/shots" \
      YCODE_BOT_TICK=1 YCODE_WINDOW=900x700 YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_BOTSEARCH=1 "$BIN" 2>&1)
if grep -q "selftest: botsearch mine=1 all=1 none=1 row=1 low=1 window=1 infind=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a bot searches what was said before: short words, a project's when asked for all, a tier lower its own only; the window's search too"
else echo "FAIL  a bot searches what was said before"; grep "selftest: botsearch\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -6; keep_out $LINENO; fail=1; fi
# plan 29 BR2: what a bot writes under skills/ in its owner's turn is a skill of its own at once, told to its running conversation; what an
# automation writes waits, what it takes out comes back; agreed to, refused, undone, turned off (shots botskill-*)
WORK_BK="$WORK/botskill"; rm -rf "$WORK_BK"; mkdir -p "$WORK_BK/data" "$WORK_BK/trash"; cp -R "$WORK/proj" "$WORK_BK/proj"; cp "$WORK/data/agents.json" "$WORK_BK/data/"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK_BK/proj" YCODE_DATA_DIR="$WORK_BK/data" YCODE_TRASH_DIR="$WORK_BK/trash" YCODE_SHOT_DIR="$WORK/shots" \
      YCODE_BOT_TICK=1 YCODE_WINDOW=1100x900 YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_BOTSKILL=1 "$BIN" 2>&1)
if grep -q "selftest: botskill learned=1 refused=1 told=1 loaded=1 rules=1 waits=1 kept=1 card=1 dialog=1 agreed=1 no=1 undone=1 off=1 gone=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a bot's own skills: its owner's turn's at once, another's wait; read, agreed to, refused, undone, turned off"
else echo "FAIL  a bot's own skills"; grep "selftest: botskill\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -6; keep_out $LINENO; fail=1; fi
# plan 29 BR7: a bot has a look: an agent able to read only (its flags and what it was told are read from the mock's notes), two
# suggestions on its page; one refused, one agreed to (its main conversation has it as the owner's words); nothing new: nobody
# sent; something new: neither comes again; stopped; switched off (shots botlook-settings, -two, -going, -off)
WORK_BL="$WORK/botlook"; rm -rf "$WORK_BL"; mkdir -p "$WORK_BL/data" "$WORK_BL/trash"; cp -R "$WORK/proj" "$WORK_BL/proj"; cp "$WORK/data/agents.json" "$WORK_BL/data/"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK_BL/proj" YCODE_DATA_DIR="$WORK_BL/data" YCODE_TRASH_DIR="$WORK_BL/trash" YCODE_SHOT_DIR="$WORK/shots" \
      YCODE_BOT_TICK=1 YCODE_WINDOW=900x700 YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_BOTLOOK=1 "$BIN" 2>&1)
if grep -q "selftest: botlook on=1 two=1 limited=1 no=1 went=1 same=1 again=1 stopped=1 off=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a bot has a look: read only, its suggestions done or refused and not again, nobody sent when nothing is new"
else echo "FAIL  a bot has a look"; grep "selftest: botlook\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -6; keep_out $LINENO; fail=1; fi
# batch 21 BT9, BT10: a bot made with nothing filled in speaks first, writes who it is until its owner did (then it asks); named with @
# it works in its own folder, no wider than the thread that named it, its answer back there (shots bot-new, bot-first, bot-card-purpose)
WORK_BN="$WORK/botnew"; rm -rf "$WORK_BN"; mkdir -p "$WORK_BN/data" "$WORK_BN/trash"; cp -R "$WORK/proj" "$WORK_BN/proj"; cp "$WORK/data/agents.json" "$WORK_BN/data/"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK_BN/proj" YCODE_DATA_DIR="$WORK_BN/data" YCODE_TRASH_DIR="$WORK_BN/trash" YCODE_SHOT_DIR="$WORK/shots" \
      YCODE_WINDOW=900x700 YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_BOTNEW=1 "$BIN" 2>&1)
if grep -q "selftest: botnew first=1 purpose=1 held=1 agreed=1 second=1 asked=1 mode=1 back=1 narrow=1 carried=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a new bot speaks first and writes who it is; named with @ it works in its own place, no wider, its answer back"
else echo "FAIL  a new bot, a bot named with @"; grep "selftest: botnew\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -6; keep_out $LINENO; fail=1; fi
# batch 21 BT2: the bots of a data folder from before (entries of roles.json) split off at start: their own definitions, their threads
# running as them; one agents could call stays as a role of its own name (two starts, tests/botsplit.py between; shot roles-split)
WORK_BS="$WORK/botsplit"; rm -rf "$WORK_BS"; mkdir -p "$WORK_BS/data" "$WORK_BS/trash"; cp -R "$WORK/proj" "$WORK_BS/proj"; cp "$WORK/data/agents.json" "$WORK_BS/data/"
botsplit() { env YCODE_AGENT=mock YCODE_SELFTEST="$WORK_BS/proj" YCODE_DATA_DIR="$WORK_BS/data" YCODE_TRASH_DIR="$WORK_BS/trash" YCODE_SHOT_DIR="$WORK/shots" \
      YCODE_WINDOW=900x700 YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md "$@" "$BIN" 2>&1; }
out=$(botsplit YCODE_SELFTEST_BOTSPLIT=1; "$PY" -I "$ROOT/tests/botsplit.py" "$WORK_BS/data"; botsplit YCODE_SELFTEST_BOTSPLIT=2; "$PY" -I "$ROOT/tests/botsplit.py" "$WORK_BS/data" check)
if grep -q "selftest: botsplit made=1" <<<"$out" && grep -q "selftest: botsplit split=1 threads=1 listed=1" <<<"$out" && grep -q "botsplit own=1 mode=1 left=1 backup=1 stale=0" <<<"$out" &&
   [ "$(grep -c "selftest: passed" <<<"$out")" = 2 ] && ! grep -q Sanitizer <<<"$out"
then echo "ok    bots from before split from the roles: definitions, permission, threads, what stays a role"
else echo "FAIL  bots from before split from the roles"; grep "botsplit\|Sanitizer\|ERROR\|timeout at step\|gave up\|Error" <<<"$out" | head -6; keep_out $LINENO; fail=1; fi
# the tray (bot step 2, plan 11): in the resident process the window starts (`ycode --core`: the core and the tray in
# one); its menu: the background idle, the bot and its next time, a thread waiting with the icon's dot, what waits of a list of work (plan 30; a
# click starts the window at that list), the bot paused; "quit" asks first while a bot has an automation (answered no)
WORK_TR="$WORK/tray"; rm -rf "$WORK_TR"; mkdir -p "$WORK_TR/data" "$WORK_TR/trash"; cp -R "$WORK/proj" "$WORK_TR/proj"; cp "$WORK/data/agents.json" "$WORK_TR/data/"
out=$(env YCODE_LINK=socket $CORE_WAIT_ENV YCODE_CORE_LINGER=0 YCODE_AGENT=mock YCODE_SELFTEST="$WORK_TR/proj" YCODE_DATA_DIR="$WORK_TR/data" YCODE_TRASH_DIR="$WORK_TR/trash" \
      YCODE_SHOT_DIR="$WORK/shots" YCODE_TRAY_TEST="$WORK_TR/menu.txt" YCODE_TRAY_TEST_CONFIRM=no YCODE_LANG=en-US \
      YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_TRAY=1 "$BIN" 2>&1)
if grep -q "selftest: tray started=1 idle=1 listed=1 waiting=1 dot=1 list=1 paused=1 asked=1 alive=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out" \
   && grep -q "busy: 1" "$WORK_TR/menu.txt.log"   # a window connected: the process kept from App Nap (ykit/tray.h kit_tray_busy)
then echo "ok    tray: in the resident process beside a socket window, its menu follows, quitting asks first, not napped"
else echo "FAIL  tray"; grep "selftest: tray\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -6; keep_out $LINENO; fail=1; fi
# (the resident process stays with no window, by design: ended here, or it stays for good)
for p in $(lsof -t "$WORK_TR/data/run/core.lock" 2>/dev/null); do kill "$p" 2>/dev/null; done
[ -f "$WORK_TR/data/run/core.pid" ] && pid_kill "$(cat "$WORK_TR/data/run/core.pid")"   # (Windows: no lsof)
# plan 11: the window killed while a turn runs (no goodbye): the tray's warning, its row, a notification, the window
# opened again once; "Reopen" opens it; a window's complete quit then ends the resident process (core and tray)
WORK_TL="$WORK/traylost"; rm -rf "$WORK_TL"; mkdir -p "$WORK_TL/data"; cp -R "$WORK/proj" "$WORK_TL/proj"; cp "$WORK/data/agents.json" "$WORK_TL/data/"
TL_ENV=(YCODE_LINK=socket $CORE_WAIT_ENV YCODE_AGENT=mock YCODE_SELFTEST="$WORK_TL/proj" YCODE_DATA_DIR="$WORK_TL/data" YCODE_SHOT_DIR="$WORK/shots"
        YCODE_TRAY_TEST="$WORK_TL/menu.txt" YCODE_LANG=en-US YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md)
out=$(env "${TL_ENV[@]}" YCODE_SELFTEST_TRAYLOST=1 "$BIN" 2>&1)
for _ in $(seq 1 50); do grep -q "warn" "$WORK_TL/menu.txt" 2>/dev/null && break; sleep 0.1; done
if grep -q "selftest: traylost running=1 link=1" <<<"$out" && grep -q "icon: warn" "$WORK_TL/menu.txt" && grep -q "The window quit unexpectedly" "$WORK_TL/menu.txt" \
   && grep -q "^notify: The window quit unexpectedly" "$WORK_TL/menu.txt.log" && [ "$(grep -c '^open: -' "$WORK_TL/menu.txt.log")" = 1 ] && ! grep -q Sanitizer <<<"$out"
then echo "ok    tray: a window killed while working is said, notified, opened again once"
else echo "FAIL  tray: a window killed"; grep "selftest: traylost\|Sanitizer" <<<"$out" | head -3; cat "$WORK_TL/menu.txt" "$WORK_TL/menu.txt.log" 2>/dev/null | head -20; keep_out $LINENO; fail=1; fi
echo reopen > "$WORK_TL/menu.txt.click"
for _ in $(seq 1 50); do [ "$(grep -c '^open: -' "$WORK_TL/menu.txt.log")" = 2 ] && break; sleep 0.1; done
[ "$(grep -c '^open: -' "$WORK_TL/menu.txt.log")" = 2 ] && echo "ok    tray: \"Reopen\" opens the window" || { echo "FAIL  tray: reopen"; fail=1; }
tl_pid=$(cat "$WORK_TL/data/run/core.pid" 2>/dev/null)
sleep 3   # (its turn's end: quitting then asks nothing)
out=$(env "${TL_ENV[@]}" YCODE_SELFTEST_QUITALL=1 "$BIN" 2>&1)
for _ in $(seq 1 50); do pid_alive "$tl_pid" || break; sleep 0.1; done
if grep -q "selftest: quitall link=1" <<<"$out" && grep -q "lost=0" "$WORK_TL/menu.txt.log" && ! pid_alive "$tl_pid" && ! grep -q Sanitizer <<<"$out"
then echo "ok    tray: a window back clears it; quitting completely ends the core and the tray"
else echo "FAIL  tray: complete quit from the window"; pid_kill "$tl_pid"; keep_out $LINENO; fail=1; fi
# plan 11 step 7: a window whose thread is held while the core sends it something: the tray says it does not answer,
# then that it does again (thresholds shortened)
WORK_TH="$WORK/trayhang"; rm -rf "$WORK_TH"; mkdir -p "$WORK_TH/data"; cp -R "$WORK/proj" "$WORK_TH/proj"; cp "$WORK/data/agents.json" "$WORK_TH/data/"
out=$(env YCODE_LINK=socket $CORE_WAIT_ENV YCODE_CLIENT_STUCK=2 YCODE_LINK_PING_MS=500 YCODE_AGENT=mock YCODE_SELFTEST="$WORK_TH/proj" YCODE_DATA_DIR="$WORK_TH/data" \
      YCODE_SHOT_DIR="$WORK/shots" YCODE_TRAY_TEST="$WORK_TH/menu.txt" YCODE_LANG=en-US YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_TRAYHANG=1 "$BIN" 2>&1)
if grep -q "selftest: trayhang stuck=1 back=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    tray: a window that does not answer is said, and when it answers again"
else echo "FAIL  tray: a window that does not answer"; grep "selftest: trayhang\|Sanitizer\|gave up" <<<"$out" | head -3; keep_out $LINENO; fail=1; fi
[ -f "$WORK_TH/data/run/core.pid" ] && pid_kill "$(cat "$WORK_TH/data/run/core.pid")"
# plan 11 step 4: one window per data folder: a second launch brings it to the front (with what it was started for)
# and ends at once
WORK_SI="$WORK/single"; rm -rf "$WORK_SI"; mkdir -p "$WORK_SI/data"; cp -R "$WORK/proj" "$WORK_SI/proj"; cp "$WORK/data/agents.json" "$WORK_SI/data/"
rm -f "$WORK_SI/ready"
( env YCODE_LINK=socket $CORE_WAIT_ENV YCODE_SINGLE_INSTANCE=1 YCODE_AGENT=mock YCODE_SELFTEST="$WORK_SI/proj" YCODE_DATA_DIR="$WORK_SI/data" YCODE_SHOT_DIR="$WORK/shots" \
      YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_SINGLE=1 YCODE_SELFTEST_SINGLE_READY="$WORK_SI/ready" "$BIN" > "$WORK_SI/first.out" 2>&1 ) &
for _ in $(seq 1 150); do [ -f "$WORK_SI/ready" ] && break; sleep 0.2; done
second=$(env YCODE_LINK=socket $CORE_WAIT_ENV YCODE_SINGLE_INSTANCE=1 YCODE_DATA_DIR="$WORK_SI/data" "$BIN" --open-settings 2>&1); second_rc=$?
wait
if [ $second_rc = 0 ] && grep -q "brought to the front" <<<"$second" && grep -q "selftest: single raised=1 settings=1" "$WORK_SI/first.out" && grep -q "selftest: passed" "$WORK_SI/first.out"
then echo "ok    single instance: a second launch brings the window to the front"
else echo "FAIL  single instance"; grep "selftest: single\|Sanitizer\|gave up" "$WORK_SI/first.out" | head -3; echo "$second" | head -3; fail=1; fi
[ -f "$WORK_SI/data/run/core.pid" ] && pid_kill "$(cat "$WORK_SI/data/run/core.pid")"
#@ group 32
fresh
run "a base for this group"
# F4: a shortcut rebound (the old keys nothing, the new ones act, shown so), a conflict said and cleared; kept over a restart
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_KEYS=1 "$BIN" 2>&1)
out2=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_KEYS=2 "$BIN" 2>&1)
if grep -q "selftest: keys old_none=1 fired=1 shown=1 conflict=1 cleared=1" <<<"$out" && grep -q "selftest: keys kept=1" <<<"$out2" \
   && grep -q "selftest: passed" <<<"$out$out2" && ! grep -q Sanitizer <<<"$out$out2"
then echo "ok    shortcuts: rebound, the old keys off, a conflict said, kept over a restart"
else echo "FAIL  shortcuts"; grep "selftest: keys\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out$out2" | head -6; keep_out $LINENO; fail=1; fi
# F6: an ACP agent gets ycode's MCP service (HTTP, its token) and lists its tools
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_ACPMCP=1 "$BIN" 2>&1)
if grep -q "selftest: acpmcp listed=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    ACP agents get ycode's MCP service"
else echo "FAIL  ACP agents get ycode's MCP service"; grep "selftest: acpmcp\|Sanitizer\|ERROR\|gave up" <<<"$out" | head -4; keep_out $LINENO; fail=1; fi
# F5: a background task's command whole (opened: RK_BGCMD, its row has the description; mock_claude "late" lists it before
# its call comes, as Claude Code does at times) and output (Claude's file), a Codex command left running stopped from its row
# (shot bg-output)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_BGTASKS=1 "$BIN" 2>&1)
if grep -q "selftest: bgtasks shown=1 listed=1 stopped=1 claude_listed=1 claude_stopped=1 whole=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    background tasks: output shown, stopped"
else echo "FAIL  background tasks: output shown, stopped"; grep "selftest: bgtasks\|Sanitizer\|ERROR\|gave up" <<<"$out" | head -4; keep_out $LINENO; fail=1; fi
# F7: the recent commits (a merge with both its parents) and one's patch; a merge conflict resolved (both sides kept, staged)
# (shots history-list, history, conflicts)
WORK_GH="$WORK/githist"; rm -rf "$WORK_GH"; mkdir -p "$WORK_GH/data"; cp -R "$WORK/proj" "$WORK_GH/proj"; cp "$WORK/data/agents.json" "$WORK_GH/data/"
(cd "$WORK_GH/proj" && git checkout -q -b topic && echo topic > topic.txt && git add topic.txt && git commit -qm "topic: a file" && git tag t1 &&
    git checkout -q - && echo main > main.txt && git add main.txt && git commit -qm "main: a file" && git merge -q --no-ff -m "Merge topic" topic) || true
(cd "$WORK_GH/proj" && git checkout -q -b other && printf '# demo\nfrom other\n' > README.md && git commit -qam other &&
    git checkout -q - && printf '# demo\nfrom main\n' > README.md && git commit -qam main && git merge -q other >/dev/null 2>&1) || true
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK_GH/proj" YCODE_DATA_DIR="$WORK_GH/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_GITHIST=1 "$BIN" 2>&1)
if grep -q "selftest: githist listed=1 merges=1 patch=1 found=1 merged=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    git: recent commits and a patch; a conflict resolved and staged"
else echo "FAIL  git: history and conflicts"; grep "selftest: githist\|Sanitizer\|ERROR\|gave up" <<<"$out" | head -4; keep_out $LINENO; fail=1; fi
# F7's stash: README.md changed, stashed (back as committed, one stash), its patch shown, popped (the change back) (shot stash)
WORK_ST="$WORK/gitstash"; rm -rf "$WORK_ST"; mkdir -p "$WORK_ST/data"; cp -R "$WORK/proj" "$WORK_ST/proj"; cp "$WORK/data/agents.json" "$WORK_ST/data/"
(cd "$WORK_ST/proj" && git checkout -q -- . && git clean -qfd) || true
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK_ST/proj" YCODE_DATA_DIR="$WORK_ST/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/main.c YCODE_SELFTEST_GITSTASH=1 "$BIN" 2>&1)
if grep -q "selftest: gitstash pushed=1 shown=1 popped=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    git: changes stashed, a stash's patch shown, popped"
else echo "FAIL  git: stash"; grep "selftest: gitstash\|Sanitizer\|ERROR\|gave up" <<<"$out" | head -4; keep_out $LINENO; fail=1; fi
# T8: a thread row's icon a level (KIT_CHILD_INDENT) in from its project's heading, measured as painted
run "rows a level in from their heading"  YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_INDENT=1
grep -q "selftest: indent .*ok=1" <<<"$LAST" && echo "ok    thread rows indented from their heading" || { echo "FAIL  indent"; grep "selftest: indent" <<<"$LAST"; fail=1; }
# worktree step 3: the branch prefix and the location from the settings (a run without YCODE_WORKTREES_DIR: the setting counts)
out=$(env -u YCODE_WORKTREES_DIR YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_TEST_WT_LOCATION="$WORK/wt-set" YCODE_SELFTEST_WTPREFS=1 "$BIN" 2>&1)
if grep -q "selftest: wtprefs branch_ok=1 where_ok=1 icon=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    worktree: branch prefix and location from the settings"
else echo "FAIL  worktree settings"; grep "selftest: wtprefs\|Sanitizer\|ERROR\|gave up" <<<"$out" | head -4; keep_out $LINENO; fail=1; fi
# worktree step 3: a project that is itself a linked worktree: "new worktree" not offered, why said (shot wt-cannot)
WORK_LK="$WORK/linked"; rm -rf "$WORK_LK" "$WORK/linked-data"; mkdir -p "$WORK/linked-data"; cp "$WORK/data/agents.json" "$WORK/linked-data/"
git -C "$WORK/proj" worktree add -q "$WORK_LK" -b linked-test 2>/dev/null
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK_LK" YCODE_DATA_DIR="$WORK/linked-data" YCODE_SHOT_DIR="$WORK/shots" \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_WTCAN=1 "$BIN" 2>&1)
git -C "$WORK/proj" worktree remove --force "$WORK_LK" 2>/dev/null; git -C "$WORK/proj" branch -q -D linked-test 2>/dev/null
if grep -q "selftest: wtcan said=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    worktree: none offered from a linked worktree, why said"
else echo "FAIL  worktree: linked"; grep "selftest: wtcan\|Sanitizer\|ERROR\|gave up" <<<"$out" | head -4; keep_out $LINENO; fail=1; fi
# worktree step 4/5: the Git view's worktree row: "Open" on hover selects its thread; its menu updates it to the base
if [ -n "$WINDOWS" ]; then echo "skip  worktree: the Git view's row (the test commits with sh)"; else
    run "a worktree row's open and update" YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_WTROW=1
    grep -q "selftest: wtrow shown=1 opened=1 updated=1" <<<"$LAST" && echo "ok    worktree: the Git view's row opens its thread, updates it" || { echo "FAIL  worktree: Git view row"; grep "wtrow\|gave up" <<<"$LAST"; fail=1; }
fi
# worktree step 5: deleted with "and its branch" when the branch has a commit of its own: the branch gone (the only -D)
if [ -n "$WINDOWS" ]; then echo "skip  worktree: deleted with its branch (the test commits with sh)"; else
    run "a worktree deleted with its branch" YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_WTDELBRANCH=1
    grep -q "selftest: wtdelbranch offered=1 gone=1" <<<"$LAST" && echo "ok    worktree: deleted with its branch when asked" || { echo "FAIL  worktree: delete with branch"; grep "wtdelbranch\|gave up" <<<"$LAST"; fail=1; }
fi
# B5, B6: a 65th tab not opened and said so; a folder of 4100 files lists 4096 and says how many more
mkdir -p "$WORK/proj/many" "$WORK/proj/big"; for i in $(seq -w 0 69); do : > "$WORK/proj/many/f$i.txt"; done
(cd "$WORK/proj/big" && for i in $(seq 1 4100); do : > "e$i"; done)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_CAPS=1 "$BIN" 2>&1)
rm -rf "$WORK/proj/many" "$WORK/proj/big"
if grep -q "selftest: caps tabs=64 said=1 listed=4096 more=4" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    limits: the 65th tab said, a folder past 4096 says how many more"
else echo "FAIL  limits"; grep "selftest: limits\|Sanitizer\|ERROR\|gave up" <<<"$out" | head -4; keep_out $LINENO; fail=1; fi
# F9: a conversation exported as Markdown
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_TURN=1 YCODE_SELFTEST_EXPORT=1 "$BIN" 2>&1)
if grep -q "selftest: export ok=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a conversation exported as Markdown"
else echo "FAIL  export"; grep "selftest: export\|Sanitizer\|gave up" <<<"$out" | head -3; keep_out $LINENO; fail=1; fi
# F12: a picture too large goes to the agent shrunk (a PNG of at most 1568 a side)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_IMGSHRINK=1 "$BIN" 2>&1)
if grep -q "selftest: imgshrink shrunk=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a picture too large is shrunk before it is sent"
else echo "FAIL  picture shrinking"; grep "selftest: imgshrink\|Sanitizer\|gave up" <<<"$out" | head -3; keep_out $LINENO; fail=1; fi
# SC18: a window nobody sees while 4 agents stream: at most 2 frames a second (tests/bench.sh unfocused has the numbers)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_BENCH=unfocused YCODE_BENCH_AGENTS=4 YCODE_BENCH_UNSEEN=1 "$BIN" 2>&1)
fps=$(sed -n 's/^bench: unfocused \([0-9.]*\) frames.*4 agents streaming.*/\1/p' <<<"$out")
if [ -n "$fps" ] && awk "BEGIN { exit !($fps <= 2) }" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a window nobody sees draws $fps frames/s while 4 agents stream"
else echo "FAIL  a window nobody sees: ${fps:-no measure} frames/s"; grep "bench: \|Sanitizer\|gave up" <<<"$out" | head -3; keep_out $LINENO; fail=1; fi
# 12-25: seen, another window having the focus: what runs goes on moving (it stood still), at most 20 frames a second
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_BENCH=unfocused YCODE_BENCH_AGENTS=4 "$BIN" 2>&1)
fps=$(sed -n 's/^bench: unfocused \([0-9.]*\) frames.*4 agents streaming.*/\1/p' <<<"$out")
if [ -n "$fps" ] && awk "BEGIN { exit !($fps >= 8 && $fps <= 20) }" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a window beside the one in use goes on moving ($fps frames/s)"
else echo "FAIL  a window beside the one in use: ${fps:-no measure} frames/s"; grep "bench: \|Sanitizer\|gave up" <<<"$out" | head -3; keep_out $LINENO; fail=1; fi
# F14: a CSV file as a table, from its source, then beside it (SC13; shots csv, csv-split)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_CSVTABLE=1 "$BIN" 2>&1)
if grep -q "selftest: csv ok=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a CSV file as a table"
else echo "FAIL  CSV table"; grep "selftest: csv\|Sanitizer\|gave up" <<<"$out" | head -3; keep_out $LINENO; fail=1; fi
# SC14: a page whose data cannot be had says why, "try again" brings it (13 pages, small window; shots res-<page>)
mkdir -p "$WORK/nohome"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 YCODE_WINDOW=900x700 \
      YCODE_SELFTEST_TIMEOUT=110 YCODE_IMPORT_HOME="$WORK/nohome" YCODE_TEST_RES_FAIL="$WORK/res-fail" YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_RESFAIL=1 "$BIN" 2>&1)
rm -f "$WORK/res-fail"
if grep -q "selftest: resfail said=13 back=13 of 13" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a page whose data cannot be had says why and tries again"
else echo "FAIL  pages whose data cannot be had"; grep "selftest: resfail\|Sanitizer\|gave up\|timeout" <<<"$out" | head -6; keep_out $LINENO; fail=1; fi
# S6: the user's themes: one chosen shows, a broken one says why, a saved change shows at once, a deleted one falls back
# (shot themes)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_THEMES=1 "$BIN" 2>&1)
if grep -q "selftest: themes chosen=1 bad=1 live=1 back=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    themes: chosen, broken one said, live, fallen back"
else echo "FAIL  themes"; grep "selftest: themes\|Sanitizer\|gave up" <<<"$out" | head -4; keep_out $LINENO; fail=1; fi
rm -rf "$WORK/data/themes"
# the built-in themes: each chosen in turn shows (shots theme-<id>, themes-menu at 900x700)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_WINDOW=900x700 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_BUILTINTHEMES=1 "$BIN" 2>&1)
if grep -q "selftest: builtin themes 20 of 20 shown" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    built-in themes: each one shows"
else echo "FAIL  built-in themes"; grep "selftest: builtin\|Sanitizer\|gave up" <<<"$out" | head -4; keep_out $LINENO; fail=1; fi
# Y4, Y5: the user's language files: a new language colors its file, a broken file says why, a saved change shows at once,
# a deleted one goes back to plain text, no old set left held (shot syntaxes)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_SYNTAXES=1 "$BIN" 2>&1)
if grep -q "selftest: syntaxes lang=1 bad=1 live=1 back=1 freed=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    language files: a new language, a broken one said, live, gone again"
else echo "FAIL  language files"; grep "selftest: syntaxes\|Sanitizer\|gave up" <<<"$out" | head -4; keep_out $LINENO; fail=1; fi
rm -rf "$WORK/data/syntaxes" "$WORK/proj/app.mdsl"
# F10: a Markdown file's https picture: its text while the setting is off, the picture when on (tests/mock_net.py
# serves it: core/net's YCODE_NET_TEST_MAP points https://example.test at it; no network)
rm -f "$WORK/net-ports"
YCODE_FAKE_PNG="$ROOT/tests/unit/data/images/t.png" "$PY" -I "$ROOT/tests/mock_net.py" "$WORK/net-ports" & net_pid=$!
for _ in $(seq 1 100); do [ -s "$WORK/net-ports" ] && break; sleep 0.1; done
net_map=$("$PY" -I -c 'import json,sys; d=json.load(open(sys.argv[1])); h=d["host"]; print("https://example.test=http://%s:%d" % ("[::1]" if h == "::1" else h, d["http"]))' "$WORK/net-ports")
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_NET_TEST_MAP="$net_map" YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_NETIMAGE=1 "$BIN" 2>&1)
kill "$net_pid" 2>/dev/null; wait "$net_pid" 2>/dev/null
if grep -q "selftest: netimage off=1 shown=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    Markdown's pictures from the network: off by default, shown when on"
else echo "FAIL  network pictures"; grep "selftest: netimage\|Sanitizer\|gave up" <<<"$out" | head -3; keep_out $LINENO; fail=1; fi
#@ group 33
# api-client.md: an endpoint asked directly only (tests/mock_net.py's Chat Completions): added in the provider dialog,
# tested (works; one refused, its server's words kept), the reply translation and a commit message asked of it, no CLI
fresh
run "base for asking directly"
rm -f "$WORK/net-ports"
"$PY" -I "$ROOT/tests/mock_net.py" "$WORK/net-ports" & net_pid=$!
for _ in $(seq 1 100); do [ -s "$WORK/net-ports" ] && break; sleep 0.1; done
net_host=$("$PY" -I -c 'import json,sys; d=json.load(open(sys.argv[1])); h=d["host"]; print("http://%s:%d" % ("[::1]" if h == "::1" else h, d["http"]))' "$WORK/net-ports")
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_TEST_NET_HOST="$net_host" YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_TURN=1 YCODE_SELFTEST_DIRECT=1 "$BIN" 2>&1)
kill "$net_pid" 2>/dev/null; wait "$net_pid" 2>/dev/null
if grep -q "selftest: direct added=1 tested=1 refused=1 translated=1 written=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    asked directly: an endpoint added, tested, refused, translating, writing a commit message"
else echo "FAIL  asked directly"; grep "selftest: direct\|Sanitizer\|gave up\|timeout at step" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# U19: a picture previewed in the files panel, decoded by the core (shot image-preview)
cp "$ROOT/tests/unit/data/images/t.png" "$WORK/proj/pic.png"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_IMGPREVIEW=1 "$BIN" 2>&1)
rm -f "$WORK/proj/pic.png"
if grep -q "selftest: imgpreview shown=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a picture's preview decoded by the core"
else echo "FAIL  picture preview"; grep "selftest: imgpreview\|Sanitizer\|gave up" <<<"$out" | head -3; keep_out $LINENO; fail=1; fi
# plan 32 C3: files that are not text shown in hex: a small one whole, a large one's first 1 MB, said (shots hex-small, hex-large)
"$PY" -I -c 'import sys
open(sys.argv[1] + "/small.bin", "wb").write(b"\x7fELF\x02\x01\x01" + bytes(9) + bytes(range(256)) * 4)
open(sys.argv[1] + "/large.bin", "wb").write((b"\x00demo\xff\xfe\x01") * (3 << 16))' "$WORK/proj"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_HEXVIEW=1 "$BIN" 2>&1)
rm -f "$WORK/proj/small.bin" "$WORK/proj/large.bin"
if grep -q "selftest: hexview small=1040 large=1048576" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q "Sanitizer\|share id" <<<"$out"
then echo "ok    files that are not text, in hex"
else echo "FAIL  files that are not text, in hex"; grep "selftest: hexview\|Sanitizer\|gave up\|share id" <<<"$out" | head -4; keep_out $LINENO; fail=1; fi
# plan 32 C1: changed pictures in the diff: before and after, beside each other or under a divider; what is not a picture said (shots diffpic-*)
"$PY" -I "$ROOT/tests/make_pictures.py" "$WORK/proj/art" before && git -C "$WORK/proj" add art && git -C "$WORK/proj" -c user.email=t@t -c user.name=t commit -qm art
"$PY" -I "$ROOT/tests/make_pictures.py" "$WORK/proj/art" after; cp "$ROOT/tests/unit/data/images/r16.jpg" "$WORK/proj/art/new.jpg"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_DIFFPIC=1 "$BIN" 2>&1)
if grep -q "selftest: diffpic right=6 of 6" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q "Sanitizer\|share id" <<<"$out"
then echo "ok    changed pictures in the diff: before and after"
else echo "FAIL  changed pictures in the diff"; grep "selftest: diffpic\|Sanitizer\|gave up\|share id" <<<"$out" | head -8; keep_out $LINENO; fail=1; fi
git -C "$WORK/proj" checkout -q -- art; rm -f "$WORK/proj/art/new.jpg"
# worktree step 6: run.json's setup asked for, run in the new worktree before the agent; a failing one's card, gone on
# without it (shot wt-setup-failed)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_WTSETUP=1 "$BIN" 2>&1)
if grep -q "selftest: wtsetup asked=1 ran=1 failed_card=1 went=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    worktree setup: asked, run before the agent; a failure's card"
else echo "FAIL  worktree setup"; grep "selftest: wtsetup\|Sanitizer\|gave up" <<<"$out" | head -4; keep_out $LINENO; fail=1; fi
# lint step 5: F2 renames a local at its 3 uses in its function; word completion's ghost, Tab takes it (shot rename)
printf 'def area(width, height):\n    size = width * height\n    total = size + 1\n    return size * total\n' > "$WORK/proj/src/ren.py"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=src/ren.py YCODE_SELFTEST_FOCUS=1 YCODE_SELFTEST_RENAME=1 "$BIN" 2>&1)
rm -f "$WORK/proj/src/ren.py"
if grep -q "selftest: rename picked=3 renamed=1 ghost=1 took=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    editor: F2 renames a local in its block; a word completed with Tab"
else echo "FAIL  editor: rename in block, word completion"; grep "selftest: rename\|Sanitizer\|gave up" <<<"$out" | head -4; printf '%s\n' "$out" > "$ROOT/tmp/logs/rename-out.txt"; keep_out $LINENO; fail=1; fi
# the completion list: a function's name, a Python relative import, a Markdown link's folder and one in it, a heading's
# anchor, Esc (shots suggest-words, suggest-path; a small window)
mkdir -p "$WORK/proj/src/sug/pkg"
printf 'def compute_total(values):\n    total = 0\n    return total\n' > "$WORK/proj/src/sug/a.py"
printf 'X = 1\n' > "$WORK/proj/src/sug/util_a.py"; printf 'Y = 2\n' > "$WORK/proj/src/sug/pkg/mod.py"
printf '# Notes\n\n## Getting started\nSee [a](\n' > "$WORK/proj/src/sug/notes.md"
mkdir -p "$WORK/proj/src/sug/c/ui" "$WORK/proj/src/sug/web"
printf '#include "ui/widget.h"\n' > "$WORK/proj/src/sug/c/main.c"; printf '#pragma once\n' > "$WORK/proj/src/sug/c/ui/widget.h"
printf "import a from './a.js'\n" > "$WORK/proj/src/sug/web/app.ts"; printf 'export const x = 1\n' > "$WORK/proj/src/sug/web/lib.ts"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_WINDOW=900x700 YCODE_SELFTEST_FILE=src/sug/a.py YCODE_SELFTEST_FOCUS=1 YCODE_SELFTEST_SUGGEST=1 "$BIN" 2>&1)
rm -rf "$WORK/proj/src/sug"
if grep -q "selftest: suggest words=1 took=1 pymod=1 pytook=1 path=1 deeper=1 anchor=1 esc=1 include=1 module=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    editor: the completion list (names, a relative import, a link's folders, an anchor, an include by name, an ESM import)"
else echo "FAIL  editor: completion list"; grep "selftest: suggest\|Sanitizer\|gave up" <<<"$out" | head -4; keep_out $LINENO; fail=1; fi
# following links: ⌘-click on a Markdown link to another file's heading, to a script; an import, a Python relative import, a
# bare include; a missing one said; the preview's links (an anchor scrolled to, a file opened; a neighbour in a folder git
# ignores) (shots link-heading, link-preview)
mkdir -p "$WORK/proj/src/lk/docs" "$WORK/proj/src/lk/web" "$WORK/proj/src/lk/py" "$WORK/proj/src/lk/c/ui"
{ printf '# A\n\n[to b](b.md#second-part)\n[top](#a)\n[code](../web/app.ts)\n[gone](nope.md)\n\n'
  for i in $(seq 1 80); do printf 'Line %s of the text.\n\n' "$i"; done; printf '## Tail\n\nThe end.\n'; } > "$WORK/proj/src/lk/docs/a.md"
printf '# B\n\nintro\n\n## Second part\nhere\n' > "$WORK/proj/src/lk/docs/b.md"
printf "import { x } from './lib.js'\n" > "$WORK/proj/src/lk/web/app.ts"; printf 'export const x = 1\n' > "$WORK/proj/src/lk/web/lib.ts"
printf 'from .util import X\n' > "$WORK/proj/src/lk/py/a.py"; printf 'X = 1\n' > "$WORK/proj/src/lk/py/util.py"
printf '#include "w.h"\n' > "$WORK/proj/src/lk/c/main.c"; printf '#pragma once\n' > "$WORK/proj/src/lk/c/ui/w.h"
mkdir -p "$WORK/proj/src/lk/ign"; printf '*\n' > "$WORK/proj/src/lk/ign/.gitignore"
printf '# N\n\n[c](c.md)\n' > "$WORK/proj/src/lk/ign/n.md"; printf '# C\n' > "$WORK/proj/src/lk/ign/c.md"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_FOCUS=1 YCODE_SELFTEST_LINKS=1 "$BIN" 2>&1)
rm -rf "$WORK/proj/src/lk"
if grep -q "selftest: links heading=1 code=1 ts=1 py=1 include=1 missing=1 preview_anchor=1 preview_link=1 ignored=1 followed=8" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    editor: links followed (a heading in another file, imports, an include, the preview's)"
else echo "FAIL  editor: following links"; grep "selftest: links\|Sanitizer\|gave up" <<<"$out" | head -4; keep_out $LINENO; fail=1; fi
# typing: bracket and quote pairs, Backspace in a pair, Return splitting "{}", a comment continued and ended, Shift+Tab, ⇧⌥A,
# a Markdown list continued and ended (shot editing); the caret line's blame, kept through a line put in above (shot blame).
# The blamed file is committed for it, the commit taken back after (the index and the other files as they were)
mkdir -p "$WORK/proj/src/ed" "$WORK/proj/src/bl"
printf 'x\n' > "$WORK/proj/src/ed/t.c"; printf -- '- one\n' > "$WORK/proj/src/ed/n.md"
printf 'int a;\nint b;\nint c;\n' > "$WORK/proj/src/bl/a.c"
git -C "$WORK/proj" add src/bl && git -C "$WORK/proj" -c user.name=Ann -c user.email=ann@example.com commit -q -m "add lines" -- src/bl
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_FOCUS=1 YCODE_SELFTEST_EDITING=1 YCODE_SELFTEST_BLAME=1 "$BIN" 2>&1)
git -C "$WORK/proj" reset -q --soft HEAD~1 && git -C "$WORK/proj" reset -q -- src/bl
rm -rf "$WORK/proj/src/ed" "$WORK/proj/src/bl"
if grep -q "selftest: editing pairs=1 delpair=1 split=1 cont=1 ended=1 outdent=1 block=1 list=1 listend=1" <<<"$out" && \
   grep -q "selftest: blame shown=1 mapped=1 new_line=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    editor: typing (pairs, Return, comments, lists, Tab, ⇧⌥A); the caret line's blame"
else echo "FAIL  editor: typing, blame"; grep "selftest: editing\|selftest: blame\|Sanitizer\|gave up" <<<"$out" | head -4; keep_out $LINENO; fail=1; fi
# batch 8 step 4 (J30): a fake home (the CLIs and ycode look for skills by HOME: never the person's): the shared folder's
# skill, Claude's link to it, Codex's own; the Skills page lists two, the shared one seen by both (shot skills)
fake_home
out=$(env HOME="$FH" YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_SKILLS=1 "$BIN" 2>&1)
if grep -q "selftest: skills listed=2 staged=1 installed=1 linked=1 removed=1 watched=1 asked=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    skills: listed from the shared folder and the agents' own, once each"
else echo "FAIL  skills"; grep "selftest: skills\|Sanitizer\|gave up" <<<"$out" | head -4; printf '%s\n' "$out" > "$ROOT/tmp/logs/skills-out.txt"; keep_out $LINENO; fail=1; fi
# J30: the skills running agents report, merged into the Skills page (mock Claude's commands, mock Codex's skills/list;
# the fake home of SKILLS). Shot skills-reported
out=$(env HOME="$FH" YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_SKILLREP=1 "$BIN" 2>&1)
if grep -q "selftest: skillrep merged=1 synced=1 codex=1 command_left=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    skills: what running agents report merged in"
else echo "FAIL  skills reported"; grep "selftest: skillrep\|Sanitizer\|gave up" <<<"$out" | head -4; keep_out $LINENO; fail=1; fi
# docs/design/agent/translation.md TR10: mock Claude's replies translated by mock Claude as a text job (no session kept, no
# tools, no MCP, no settings, the empty folder agents/translation): streamed, closed and opened again with no new job, a slow
# one stopped, a failing one's error (shots translate-open, translate-error); after a restart the kept one, no new job
fresh
run "a base for the translations"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_TRANSLATE=1 "$BIN" 2>&1)
out2=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_TRANSLATE=2 "$BIN" 2>&1)
if grep -q "selftest: translate text=1 running=1 closed=1 reopened=1 flags=1 stopped=1 failed=1 jobs=3" <<<"$out" && grep -q "selftest: passed" <<<"$out" \
   && grep -q "selftest: translate kept=1 jobs=3" <<<"$out2" && grep -q "selftest: passed" <<<"$out2" && ! grep -q Sanitizer <<<"$out$out2"
then echo "ok    a reply translated: streamed, kept, stopped, failed"
else echo "FAIL  reply translation"; grep "selftest: translate\|Sanitizer\|gave up" <<<"$out$out2" | head -4; keep_out $LINENO; fail=1; fi
# docs/design/agent/translation-select.md SL8: a selection translated in a popover by mock Claude (a text job): a real drag and
# its "Translate", the same text again from the cache (no new job), a slow one closed while it runs, a failing one's error
# (shots seltr-open, seltr-error); the core's counts (RK_STATS' seltr, textjob)
fresh
run "a base for the selections translated"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_SELTRANSLATE=1 "$BIN" 2>&1)
if grep -q "selftest: seltr sel=1 text=1 cached=1 stopped=1 failed=1 stats=1 jobs=3" <<<"$out" && grep -q "selftest: passed" <<<"$out" \
   && ! grep -q Sanitizer <<<"$out"
then echo "ok    a selection translated: the bar's button, the cache, closed while running, failed"
else echo "FAIL  selection translation"; grep "selftest: seltr\|Sanitizer\|gave up" <<<"$out" | head -4; keep_out $LINENO; fail=1; fi
# docs/design/agent/translation-send.md TS9: the person's messages translated by mock Claude before mock Claude gets them
# (streamed, the agent given the translation), English as written, a slow one stopped and tried again with one held behind
# it, a failing one sent as written, one steered in translated first (shots send-done-open, send-translating, send-failed,
# settings-send-translation)
fresh
run "a base for the messages translated before they go"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_TRANSLATE_SEND=1 "$BIN" 2>&1)
if grep -q "selftest: sendtr agent=1 states=1 skip=1 stopped=1 held=1 retry=1 failed=1 original=1 steer=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" \
   && ! grep -q Sanitizer <<<"$out"
then echo "ok    a message translated before it is sent: stopped, held, tried again, as written, steered"
else echo "FAIL  messages translated before they are sent"; grep "selftest: sendtr\|Sanitizer\|gave up" <<<"$out" | head -4; keep_out $LINENO; fail=1; fi
#@ group 34
fresh
run "a base for this group"
fake_home   # (the skills' and MCP servers' fake home, as group 33 makes it)
# J31: a skill installed from git (a repository here, file://), its repository given a commit; "update" offers the diff
# (the new line in it), applied: the installed file has it (shot skill-update). A home of its own
FH2="$WORK/home2"; rm -rf "$FH2" "$WORK/gitskill"; mkdir -p "$FH2/.agents/skills" "$WORK/gitskill"
printf -- '---\nname: gitskill\ndescription: From git\n---\nversion one\n' > "$WORK/gitskill/SKILL.md"
git -C "$WORK/gitskill" init -q && git -C "$WORK/gitskill" add . && git -C "$WORK/gitskill" -c user.email=t@t -c user.name=t commit -qm one
gs_path=$WORK/gitskill; [ -n "$WINDOWS" ] && gs_path=/$(cygpath -m "$WORK/gitskill")
out=$(env HOME="$FH2" YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_TEST_SKILL_URL="file://$gs_path" YCODE_SELFTEST_SKILLUPDATE=install "$BIN" 2>&1)
printf -- '---\nname: gitskill\ndescription: From git\n---\nversion two\n' > "$WORK/gitskill/SKILL.md"
git -C "$WORK/gitskill" -c user.email=t@t -c user.name=t commit -qam two
out2=$(env HOME="$FH2" YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_SKILLUPDATE=update "$BIN" 2>&1)
if grep -q "selftest: skillupdate installed=1" <<<"$out" && grep -q "selftest: skillupdate offered=1 applied=1" <<<"$out2" \
   && grep -q "selftest: passed" <<<"$out" && grep -q "selftest: passed" <<<"$out2" && ! grep -q Sanitizer <<<"$out$out2"
then echo "ok    skills: updated from git, its diff confirmed first"
else echo "FAIL  skills update"; grep "selftest: skillupdate\|Sanitizer\|gave up" <<<"$out$out2" | head -4; keep_out $LINENO; fail=1; fi
# batch 8 J32, J33: in the same fake home, roles that allow only "own": a skill turned off, one added for a role only;
# mock Claude and mock Codex sessions of those roles report what they were given (shot skills-off)
[ -f "$WORK/data/roles.json" ] && cp "$WORK/data/roles.json" "$WORK/roles.json.keep"
printf '{"roles":[{"id":"rev","name":"Rev","agent":"mock-claude","skills":["own"]},{"id":"rev2","name":"Rev2","agent":"mock-codex","skills":["own"]},{"id":"rev3","name":"Rev3","agent":"mock"}]}' > "$WORK/data/roles.json"
mkdir -p "$WORK/data/roles/rev3/skills/acpone"; printf -- '---\nname: acpone\ndescription: For an ACP role\n---\n' > "$WORK/data/roles/rev3/skills/acpone/SKILL.md"
out=$(env HOME="$FH" YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_SKILLOFF=1 "$BIN" 2>&1)
rm -rf "$WORK/data/roles" "$WORK/data/skills-off.json" "$WORK/data/roles.json"
[ -f "$WORK/roles.json.keep" ] && mv "$WORK/roles.json.keep" "$WORK/data/roles.json"
if grep -q "selftest: skilloff off=1 own_dir=1 claude=1 codex=1 acp=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    skills off: per session for Claude and Codex, a role's whitelist and its own skills"
else echo "FAIL  skills off"; grep "selftest: skilloff\|Sanitizer\|gave up" <<<"$out" | head -4; keep_out $LINENO; fail=1; fi
# J43: a CLI's own servers turned off for ycode's sessions: Claude's fs (strict, keep written in), Codex's pencil
# (enabled = false in the thread); neither CLI's file changed (shot mcp-off)
printf '{"mcpServers":{"fs":{"type":"stdio","command":"npx","args":["-y","fs"]},"keep":{"command":"k","args":[]}}}' > "$FH/.claude.json"
mkdir -p "$FH/.codex"; printf 'model = "x"\n[mcp_servers.node_repl]\ncommand = "n"\n[mcp_servers.pencil]\ncommand = "p"\n' > "$FH/.codex/config.toml"
cl_before=$(cat "$FH/.claude.json"); cx_before=$(cat "$FH/.codex/config.toml")
out=$(env HOME="$FH" YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_MCPOFF=1 "$BIN" 2>&1)
same=0; [ "$cl_before" = "$(cat "$FH/.claude.json")" ] && [ "$cx_before" = "$(cat "$FH/.codex/config.toml")" ] && same=1
rm -f "$FH/.codex/config.toml"
if grep -q "selftest: mcpoff listed=1 shown_off=1 claude=1 codex=1" <<<"$out" && [ $same = 1 ] && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    MCP: a CLI's own servers off in ycode's sessions, its files untouched"
else echo "FAIL  MCP own off (files same=$same)"; grep "selftest: mcpoff\|Sanitizer\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# J45: a Codex server's OAuth login through Codex itself (mock Codex's app-server): the page to open, then done (shot mcp-login)
mkdir -p "$FH/.codex"; printf '[mcp_servers.local]\ncommand = "l"\n[mcp_servers.remote]\nurl = "https://x/mcp"\n' > "$FH/.codex/config.toml"
out=$(env HOME="$FH" YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_MCPLOGIN=1 "$BIN" 2>&1)
rm -f "$FH/.codex/config.toml"
if grep -q "selftest: mcplogin http=1 address=1 done=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    MCP: a Codex server's login through Codex, its page to open"
else echo "FAIL  MCP login"; grep "selftest: mcplogin\|Sanitizer\|gave up" <<<"$out" | head -4; keep_out $LINENO; fail=1; fi
# batch 8 step 5 (J40, J41, J46): a fake home with Claude's own MCP server; ycode's library added to and imported into,
# its file 0600, the window given no values, a mock Claude session given both (shot mcp-page)
printf '{"mcpServers":{"fs":{"type":"stdio","command":"npx","args":["-y","fs"],"env":{"K":"v"}}}}' > "$FH/.claude.json"
[ -f "$WORK/data/roles.json" ] && cp "$WORK/data/roles.json" "$WORK/roles.json.keep"
printf '{"roles":[{"id":"mo","name":"Mo","agent":"mock-codex","mcp":["echo"],"mcp_only":true}]}' > "$WORK/data/roles.json"   # J44
out=$(env HOME="$FH" YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_TEST_MCP_CMD="$PY" YCODE_TEST_MCP_ARG="-I $ROOTW/tests/mock_mcp.py" YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_MCPLIB=1 "$BIN" 2>&1)
rm -f "$FH/.claude.json" "$WORK/data/mcp.json" "$WORK/data/roles.json"
[ -f "$WORK/roles.json.keep" ] && mv "$WORK/roles.json.keep" "$WORK/data/roles.json"
if grep -q "selftest: mcplib own=1 added=1 masked=1 imported=1 given=1 codex=1 only=1 tested=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    mcp library: Claude's own listed, added, imported, given to a session with values expanded"
else echo "FAIL  mcp library"; grep "selftest: mcplib\|Sanitizer\|gave up" <<<"$out" | head -4; keep_out $LINENO; fail=1; fi
# batch 8 step 3 (J10, J13, J14): a role named in a message: the main agent told whom, the roster, the role's thread
# started (mock Claude dispatches to a role on mock Codex), its report back
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_DISPATCH=1 "$BIN" 2>&1)
if grep -q "selftest: dispatch named=1 roster=1 as_role=1 reported=1 no_ask=1 not_sent=1 direct=1 fallback=1 chips=1 hint=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    dispatch: a named role started by the main agent, its report back"
else echo "FAIL  dispatch"; grep "selftest: dispatch\|Sanitizer\|gave up" <<<"$out" | head -4; keep_out $LINENO; fail=1; fi
# start_thread's model and effort (mock_claude "pick models"): named in list_roles, a wrong one refused, the asked one and
# the person's default for the agent ("agent itself" row) reach the children's starts (shot agent-models)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_PICKMODEL=1 "$BIN" 2>&1)
if grep -q "selftest: pickmodel listed=1 badmodel=1 badeffort=1 asked=1 dflt=1 started_asked=1 started_dflt=1 labeled=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    start_thread's model and effort: listed, checked, asked for, the agent's default"
else echo "FAIL  start_thread's model and effort"; grep "selftest: pickmodel\|Sanitizer\|gave up" <<<"$out" | head -4; keep_out $LINENO; fail=1; fi
# batch 8 step 2 (J15-J19): a thread driven by the one that started it: no row, the person's message refused, its waiting
# bubbles up, taken over and the driver told; send_to_thread and a refusal (mock_claude "drive it"; shot driven)
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_DRIVEN=1 "$BIN" 2>&1)
if grep -q "selftest: driven tools=1 unlisted=1 bubbled=1 heard=1 taken=1 told=1 carded=1 paneled=1 barred=1 tokens=1 summed=1 put_in=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    driven threads: no row, the person refused, waiting bubbles up, taken over"
else echo "FAIL  driven threads"; grep "selftest: driven\|Sanitizer\|gave up" <<<"$out" | head -4; keep_out $LINENO; fail=1; fi
# batch 8 step 1, batch 21 step 3: a role saved, a thread started as it runs as it, the mock agent got its background (shot
# roles); a field set by hand kept when it is renamed in its card; a starter (shot role-starter) saved with no agent of its
# own: on mock Claude its "read only" is plan mode
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_ROLES=1 "$BIN" 2>&1)
if grep -q "selftest: roles saved=1 runs_as=1 got_bg=1 capped=1 labelled=1 colored=1 avatar=1 picked=1 kept=1 renamed=1 deleted=1 starter=1 neutral=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    roles: saved, a thread runs as one, its background sent; a starter with no agent of its own"
else echo "FAIL  roles"; grep "selftest: roles\|Sanitizer\|gave up" <<<"$out" | head -4; keep_out $LINENO; fail=1; fi
# 12-10: bots off: no Bots section or commands (shot roles-plain), a role saved makes no bot; on: one made; off: it stays,
# unshown and not called by its name; on: back
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_BOTSOFF=1 "$BIN" 2>&1)
if grep -q "selftest: botsoff gone=1 nocmd=1 plain=1 made=1 kept=1 unshown=1 back=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    bots off: roles alone; a bot there stays, unshown, and comes back"
else echo "FAIL  bots off"; grep "selftest: botsoff\|Sanitizer\|gave up" <<<"$out" | head -4; keep_out $LINENO; fail=1; fi
# worktree step 6: the Storage page: a worktree and a stray folder listed (shot storage); deleted, then restored
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_STORAGE=1 "$BIN" 2>&1)
if grep -q "selftest: storage listed=1 deleted=1 restored=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    storage: worktrees and stray folders listed, deleted, restored"
else echo "FAIL  storage"; grep "selftest: storage\|Sanitizer\|gave up" <<<"$out" | head -4; keep_out $LINENO; fail=1; fi

#@ group 30
# the default place of worktrees (no root set): <project>/.worktrees/t<thread>, ".worktrees/" in .git/info/exclude so
# the project's git status stays clean
fresh
out=$(env -u YCODE_WORKTREES_DIR YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" \
      YCODE_SELFTEST_WORKTREE=1 "$BIN" 2>&1)
if grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out" && [ -d "$WORK/proj/.worktrees/t1" ] &&
   grep -qx '.worktrees/' "$WORK/proj/.git/info/exclude" && [ -z "$(git -C "$WORK/proj" status --porcelain)" ]
then echo "ok    worktrees in the project's .worktrees, kept out of git"
else echo "FAIL  worktrees in the project's .worktrees"; grep "selftest\|Sanitizer" <<<"$out" | tail -3; keep_out $LINENO; fail=1; fi
#@ group 27
# the agent's questions as a form in the composer's place (views/question.c): mock-claude's AskUserQuestion (one answer
# chosen by its key goes on by itself, two of the next and one's own typed, Return answers; then long descriptions in
# the pane, Esc skips) and mock-codex's request_user_input (a secret typed: the agent has it, the conversation not).
# Shots question-1, question-2, question-long, question-codex
fresh
run "base for the questions (Claude)" YCODE_AGENT=mock-claude
out=$(env YCODE_AGENT=mock-claude YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_QUESTION=1 "$BIN" 2>&1)
if grep -q "selftest: question form=1 went_on=1 fits=1 held=1 skipped=1" <<<"$out" \
   && grep -qF 'selftest: question reply=answers: {"Where should the key file go?": "Engine secrets file (Recommended)", "Which checks should run?": "Unit tests, Lint, my own"}' <<<"$out" \
   && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    the agent's questions as a form (Claude)"
else echo "FAIL  the agent's questions as a form (Claude)"; grep "selftest: question\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
fresh
run "base for the questions (Codex)" YCODE_AGENT=mock-codex
out=$(env YCODE_AGENT=mock-codex YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_QUESTION=2 "$BIN" 2>&1)
if grep -q "selftest: question form=1 went_on=1 .* hidden=1" <<<"$out" \
   && grep -qF 'selftest: question reply=answers: {"place": {"answers": ["Environment"]}, "token": {"answers": ["s3cret"]}}' <<<"$out" \
   && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    the agent's questions as a form (Codex, a secret)"
else echo "FAIL  the agent's questions as a form (Codex)"; grep "selftest: question\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# Codex asking for more than its sandbox gives (item/permissions/requestApproval: the network and a folder to write), then a
# command its network rules stopped: each a request naming what it asks (the paths, the host), allowed once and granted
# as asked for the turn (docs/agents.md "Codex 的模式"). Shot codex-permission
out=$(env YCODE_AGENT=mock-codex YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_CODEXPERM=1 "$BIN" 2>&1)
if grep -q "selftest: codexperm asked=2 named=1 hosted=1" <<<"$out" \
   && grep -qF 'selftest: codexperm reply=granted: {"permissions": {"fileSystem": {"entries": [{"access": "write", "path": {"path": "/tmp/mock-cache", "type": "path"}}]}, "network": {"enabled": true}}, "scope": "turn"} | {"decision": "accept"}' <<<"$out" \
   && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    Codex asks for more permissions; the host a command needs named"
else echo "FAIL  Codex asks for more permissions"; grep "selftest: codexperm\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# a role changed under a conversation of Codex's: among its instructions, before the next turn; an older Codex, in front of the message (core/agent/knows.h)
fresh
run "base for a role changed under Codex" YCODE_AGENT=mock
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_KNOWSCODEX=1 "$BIN" 2>&1)
if grep -q "selftest: knowscodex began=1 instructed=1 once=1 older=1" <<<"$out" && grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"
then echo "ok    a role changed under a conversation: Codex has it among its instructions, once"
else echo "FAIL  a role changed under a conversation of Codex's"; grep "selftest: knowscodex\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out" | head -5; keep_out $LINENO; fail=1; fi
# the agents' catalog and the person's picks (research/ycode-agent选择与能力探测.html; catalog.c): mock-codex never ran here,
# its draft has its models and levels from the probe (no turn; mock-claude's started with no settings of the person's
# read); "small" has no levels, "default" its own; a level picked and sent is the next draft's; a switch after talking
# shows the next agent's options, its start takes the level chosen there; after a restart the last agent and the level
# kept. Shot agentpick-switch
fresh
run "base for the agents' picks"
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_PROBE=mock-claude,mock-codex YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_AGENTPICK=1 "$BIN" 2>&1)
out2=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REUSE=1 \
      YCODE_PROBE=mock-claude,mock-codex YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_AGENTPICK=2 "$BIN" 2>&1)
if grep -q "selftest: agentpick probed=1 codex=1 small_none=1 back=1 kept_agent=1 kept_level=1 next=1 took=1" <<<"$out" \
   && grep -q "selftest: agentpick restart agent=1 level=1" <<<"$out2" \
   && grep -q "selftest: passed" <<<"$out" && grep -q "selftest: passed" <<<"$out2" && ! grep -q Sanitizer <<<"$out$out2"
then echo "ok    the agents' catalog (probed) and the person's picks kept"
else echo "FAIL  the agents' catalog and the person's picks"; grep "selftest: agentpick\|Sanitizer\|ERROR\|timeout at step\|gave up" <<<"$out$out2" | head -5; keep_out $LINENO; fail=1; fi

#@ group 35
# servers over SSH (plan 22, docs/servers.md): the core against a throwaway sshd (tests/ssh/lab.sh; no docker: skipped),
# the window: 140 servers in a small one, and from an empty list to a server added, logged into, looked up in the
# activity and deleted (YCODE_SELFTEST_SERVERS)
if [ -n "$WINDOWS" ]; then echo "skip  servers: POSIX only"
else
    LABD="$WORK/lab"; labup=$("$ROOT/tests/ssh/lab.sh" up "$LABD" 2>&1); r=$?
    if [ $r = 0 ]; then
        "$ROOT/tests/ssh/core-check.sh" "$(dirname "$BIN")" "$LABD" || fail=1
        "$ROOT/tests/ssh/exec-check.sh" "$(dirname "$BIN")" "$LABD" || fail=1   # step 2: an agent on them
        YCODE_SELFTEST_SERVERS= "$ROOT/tests/ssh/ui-check.sh" "$(dirname "$BIN")" "$LABD" "$WORK/shots/servers" || fail=1
        "$ROOT/tests/ssh/lab.sh" down "$LABD"
    elif [ $r = 77 ]; then
        echo "skip  servers: with a real sshd (no docker)"
        "$ROOT/tests/ssh/ui-check.sh" "$(dirname "$BIN")" - "$WORK/shots/servers" "many plain" || fail=1
    else echo "FAIL  servers: the lab did not start: $labup"; fail=1; fi
fi

#@ group 29
# a remote environment's files and ports (docs/remote.md "文件和端口"): whole without a window, with the program and with
# ycoded at the far end (tests/tools-check.sh); in the window (tests/rtools-ui-check.sh): over SSH, straight and through a relay, a device
# that may only look, an old host, the page in both themes in small windows
if [ -n "$WINDOWS" ] || [ ! -x "$(dirname "$BIN")/ycode_toolsclient" ]; then echo "skip  tools: POSIX with libnpf only"
else
    "$ROOT/tests/rtools-ui-check.sh" "$(dirname "$BIN")" "$WORK/shots/rtools" > "$WORK/rtools.out" 2>&1 & rt_pid=$!
    for far in "$BIN" "$(dirname "$BIN")/ycoded"; do
        [ -x "$far" ] || { echo "skip  tools: ycoded not built"; continue; }
        "$ROOT/tests/tools-check.sh" "$far" > "$WORK/tools.out" 2>&1 || fail=1
        grep "^ok\|^FAIL\|^   " "$WORK/tools.out" | sed "s/ tools:/ tools ($(basename "$far")):/"
    done
    wait $rt_pid || fail=1
    if grep -q "^FAIL" "$WORK/rtools.out"; then cat "$WORK/rtools.out"; else grep "^ok\|^skip" "$WORK/rtools.out"; fi
fi
# the remote desktop and the platform's config: an old platform upgraded, with the service and without (tests/desk-service-check.sh)
if [ -n "$WINDOWS" ]; then echo "skip  desk-service: POSIX only"
else
    dout=$("$ROOT/tests/desk-service-check.sh" "$(dirname "$BIN")" 2>&1)
    if grep -q "desk-service-check ok" <<<"$dout"; then echo "ok    desk-service: the platform's config reaches the service"
    elif grep -q "^skip" <<<"$dout"; then grep "^skip" <<<"$dout"
    else echo "FAIL  desk-service: the platform's config"; grep FAIL <<<"$dout"; fail=1; fi
fi
# a service installed by an older version is told from one that is down, and the settings say so (tests/desk-old-service-check.sh)
if [ -n "$WINDOWS" ]; then echo "skip  desk-old-service: POSIX only"
else
    dout=$(SHOTS="$WORK/shots/desk-old" "$ROOT/tests/desk-old-service-check.sh" "$(dirname "$BIN")" 2>&1)
    if grep -q "desk-old-service-check ok" <<<"$dout"; then echo "ok    desk-old-service: a service of an older version is found and said in the settings"
    else echo "FAIL  desk-old-service: a service of an older version"; grep FAIL <<<"$dout"; fail=1; fi
fi
# the remote desktop's host side (plan 19 D3): the desk agent, a grant, YRemote's lab viewer decoding with it, reused and
# missing grants refused, a view grade's grant seeing only, no token in the logs, "allow" off (tests/desk-check.sh)
if [ -n "$WINDOWS" ]; then echo "skip  desk: POSIX only"
else
    dout=$("$ROOT/tests/desk-check.sh" "$(dirname "$BIN")" 2>&1 | grep -v Terminated)
    if grep -q "desk-check ok" <<<"$dout"; then echo "ok    desk: the host side (agent, grants, a viewer)"
    elif grep -q "^skip" <<<"$dout"; then echo "$dout"
    else echo "FAIL  desk: the host side"; grep FAIL <<<"$dout"; fail=1; fi
    # the window (plan 19 D4b): a direct environment's section, the grant, the page live over the main content, its
    # terminal in that machine's home folder, back and again, the sessions ended with the environment; A and C
    for lay in 0 1; do
        dout=$(DESK_LAYOUT=$lay "$ROOT/tests/desk-ui-check.sh" "$(dirname "$BIN")" "$WORK/shots/desk-$lay" 2>&1)
        if grep -q "desk-ui-check ok" <<<"$dout"; then echo "ok    desk: the window (layout $lay: section, grant, page, home terminal, back, environment switched)"
        else echo "FAIL  desk: the window (layout $lay)"; grep "selftest: desk\|FAIL" <<<"$dout" | head -4; fail=1; fi
    done
    # the host's window (D5): the settings' group, a viewer from outside in the status bar, its menu, disconnect all
    dout=$("$ROOT/tests/desk-host-check.sh" "$(dirname "$BIN")" "$WORK/shots/desk-host" 2>&1)
    if grep -q "desk-host-check ok" <<<"$dout"; then echo "ok    desk: the host's window (settings, viewed in the status bar, disconnect all)"
    elif grep -q "^skip" <<<"$dout"; then echo "$dout"
    else echo "FAIL  desk: the host's window"; grep "selftest: deskhost" <<<"$dout" | head -4; fail=1; fi
fi
# remote, step 0 and the SSH bridge (docs/design/remote/, plan 09): tests/wireclient.c speaks frames with no window. A
# fake ssh prints a shell's start-up text, then runs `ycode --bridge`: the bridge starts a core (none there), its line is
# found after the text, the hello says remote by ssh with the full grade and this data folder's machine id; a remote
# CMD_QUIT is refused (the core still answers). The remote host's helper's way (CMD_BRIDGE on the endpoint): a "view"
# device's change is refused and said so; a remote client of another build does not make the core retire; protocols
# that do not meet are told so in a fixed form
WC="$(dirname "$BIN")/ycode_wireclient"
if [ -n "$WINDOWS" ] || [ ! -x "$WC" ]; then echo "skip  remote: the frames client (POSIX, ycode_wireclient)"
else
    RD="$WORK/remote" && rm -rf "$RD" && mkdir -p "$RD/data"
    printf '#!/bin/sh\necho "Welcome to the host (motd)"\nexec env YCODE_DATA_DIR="%s" YCODE_CORE_LINGER=3 "%s" --bridge\n' "$RD/data" "$BIN" > "$RD/fakessh"
    chmod +x "$RD/fakessh"
    out=$(printf 'hello remote-test\nsend CMD_PING\nexpect EV_PONG 5000\nsend CMD_QUIT\nnone EV_BYE 1500\nsend CMD_PING\nexpect EV_PONG 5000\n' | "$WC" --spawn "$RD/fakessh" 2>&1)
    mid=$(cat "$RD/data/machine.id" 2>/dev/null)
    if grep -q "bridge build=.* machine=$mid .*junk=27" <<<"$out" && grep -q '"remote":true,"scope":2,"route":"ssh"' <<<"$out" \
       && grep -q "\"machine\":\"$mid\"" <<<"$out" && [ "$(grep -c 'got EV_PONG' <<<"$out")" = 2 ] && grep -q "may not send command" "$RD/data/core.log"
    then echo "ok    remote: the SSH bridge (a core started, its line after the motd, a remote quit refused)"
    else echo "FAIL  remote: the SSH bridge"; head -5 <<<"$out"; keep_out $LINENO; fail=1; fi
    EP="$RD/data/run/core.sock"; TOK=$(cat "$RD/data/run/core.token" 2>/dev/null)
    out=$(printf 'hello device other-build+x\nsend CMD_ADD_PROJECT /tmp\nexpect EV_TOAST 5000 core-remote-refused\nsend CMD_PING\nexpect EV_PONG 3000\n' | "$WC" --endpoint "$EP" --token "$TOK" --bridge view 2>&1)
    out2=$(printf 'hello x 0 5 9\n' | "$WC" --endpoint "$EP" --token "$TOK" --bridge full 2>&1)
    sleep 0.3
    if grep -q '"scope":1,"route":"npf"' <<<"$out" && grep -q "got EV_TOAST" <<<"$out" && grep -q "got EV_PONG" <<<"$out" \
       && grep -q '"incompatible":true' <<<"$out2" && ! grep -q "retiring" "$RD/data/core.log"
    then echo "ok    remote: grades and versions (view refused a change, another build kept the core, protocols that do not meet told)"
    else echo "FAIL  remote: grades and versions"; head -5 <<<"$out$out2"; keep_out $LINENO; fail=1; fi
    # system notifications among remote clients (remote.md "衔接"): both post while neither was used; the one used
    # posts, the other is told it does not (local windows never get EV_NOTIFIER: they post as before)
    (printf 'hello b\nexpecti EV_NOTIFIER 1 5000\nexpecti EV_NOTIFIER 0 8000\n' | "$WC" --endpoint "$EP" --token "$TOK" --bridge full > "$RD/b.out" 2>&1; echo "rc=$?" >> "$RD/b.out") &
    sleep 0.5
    out=$(printf 'hello a\nexpecti EV_NOTIFIER 1 5000\nsend CMD_THREAD_SEEN\npause 800\nnone EV_NOTIFIER 1000\n' | "$WC" --endpoint "$EP" --token "$TOK" --bridge full 2>&1; echo "rc=$?")
    wait
    out2=$(cat "$RD/b.out")
    if grep -q "rc=0" <<<"$out" && grep -q "got EV_NOTIFIER i1=0" <<<"$out2" && grep -q "rc=0" <<<"$out2"
    then echo "ok    remote: one remote client posts the notifications (the one used last)"
    else echo "FAIL  remote: notifications among remote clients"; tail -3 <<<"$out$out2"; keep_out $LINENO; fail=1; fi
    # the device table (remote.md "设备表"): a device by SSH, revoked from this machine: its connection ends now, its next
    # hello is refused; RK_DEVICES / remote/devices.json have it revoked
    (printf 'hello phone\nsend CMD_PING\nexpect EV_PONG 3000\npause 3000\nsend CMD_PING\nexpect EV_PONG 3000\n' | "$WC" --spawn "$RD/fakessh" > "$RD/p.out" 2>&1; echo "rc=$?" >> "$RD/p.out") &
    sleep 1.5
    TOK=$(cat "$RD/data/run/core.token" 2>/dev/null)   # (the core the bridge started may be a new one: its token)
    printf 'hello local\nsendf CMD_DEVICE i1=2 s1=phone\nsend CMD_PING\nexpect EV_PONG 3000\n' | "$WC" --endpoint "$EP" --token "$TOK" >/dev/null 2>&1
    wait
    out=$(printf 'hello phone\n' | "$WC" --spawn "$RD/fakessh" 2>&1; echo "rc=$?")
    if grep -q "rc=1" "$RD/p.out" && grep -q 'hello i1=0 s1={"revoked":true}' <<<"$out" && grep -q '"revoked": true' "$RD/data/remote/devices.json"
    then echo "ok    remote: a device revoked: its connection ended, its next hello refused (told it is revoked)"
    else echo "FAIL  remote: device revoke"; tail -2 "$RD/p.out"; tail -2 <<<"$out"; keep_out $LINENO; fail=1; fi
    # the settings page "Devices & remote" over that data folder (its core in a process of its own): shot remote-page
    mkdir -p "$RD/proj" && (cd "$RD/proj" && echo hi > README.md && git init -q && git add . && git -c user.email=t@t -c user.name=t commit -qm init)
    mkdir -p "$WORK/shots"
    printf '[{"id":"mock","name":"Mock agent","command":"%s","args":["-I","%s/tests/mock_acp.py"]}]' "$PY" "$ROOTW" > "$RD/data/agents.json"
    out=$(env YCODE_LINK=socket $CORE_WAIT_ENV YCODE_CORE_LINGER=3 YCODE_AGENT=mock YCODE_SELFTEST="$RD/proj" YCODE_DATA_DIR="$RD/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_REMOTEPAGE=1 "$BIN" 2>&1)
    if grep -q "selftest: passed" <<<"$out" && [ -f "$WORK/shots/remote-page.png" ] && ! grep -q Sanitizer <<<"$out"
    then echo "ok    remote: the settings page \"Devices & remote\""
    else echo "FAIL  remote: the settings page"; grep "selftest\|Sanitizer" <<<"$out" | head -3; keep_out $LINENO; fail=1; fi
    # what deleting a conversation's worktree would take (RK_WTSUMMARY), asked for while that is still being made: "it cannot go" then, and by itself
    # "it can" once it is there (git/worktree.c set_state); deleted with it
    out=$(printf 'hello wt\nsendf CMD_NEW_THREAD project=1 s1=mock i1=1 s2=in%%20a%%20worktree\nexpect EV_THREAD 10000\nsub wtsummary - 0 @\nexpectres wtsummary 10000 deletable%%090\nexpectres wtsummary 30000 deletable%%091\nsendf CMD_CANCEL thread=@\nsendf CMD_DELETE_THREAD thread=@ i1=1\nexpect EV_THREAD_GONE 10000\n' | "$WC" --spawn "$RD/fakessh" 2>&1; echo "rc=$?")
    if grep -q "rc=0" <<<"$out"; then echo "ok    worktree: whether it can be deleted is asked while it is made, and said again once it is there"
    else echo "FAIL  worktree: whether it can be deleted, once it is there"; tail -4 <<<"$out"; keep_out $LINENO; fail=1; fi
    # the platform by its address (views/platfield.c, core/remote/platfetch.c): a server on loopback gives its
    # /.well-known/ycode-platform.json; a config kept from before with another root at that address: the warning shown
    PW="$WORK/platweb" && rm -rf "$PW" && mkdir -p "$PW/.well-known" "$RD/data/remote/platforms"
    cp "$ROOT/tests/fuzz/corpus/platform/config.json" "$PW/.well-known/ycode-platform.json"
    "$PY" -c 'import json,sys; c=json.load(open(sys.argv[1])); c["roots"]=["A"*43]; print(json.dumps(c))' "$PW/.well-known/ycode-platform.json" > "$RD/data/remote/platforms/0000000000000000.json"
    WP=$((19000 + $$ % 900))
    ( cd "$PW" && exec "$PY" -m http.server "$WP" --bind 127.0.0.1 >/dev/null 2>&1 ) &
    WPID=$!
    sleep 0.5
    out=$(env YCODE_LINK=socket $CORE_WAIT_ENV YCODE_CORE_LINGER=3 YCODE_AGENT=mock YCODE_SELFTEST="$RD/proj" YCODE_DATA_DIR="$RD/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_WINDOW=1100x900 YCODE_SELFTEST_REMOTEPAGE=1 YCODE_SELFTEST_PLATFIELD="http://127.0.0.1:$WP" "$BIN" 2>&1)
    kill $WPID 2>/dev/null; rm -f "$RD/data/remote/platforms/0000000000000000.json"
    if grep -q "selftest: passed" <<<"$out" && grep -q "selftest: platfield config=1 changed=1" <<<"$out" && grep -q '"name":"Test platform"' <<<"$out" && [ -f "$WORK/shots/remote-page-platform.png" ] && ! grep -q Sanitizer <<<"$out"
    then echo "ok    remote: a platform by its address: looked up, its name and fingerprint, another root there before warned of"
    else echo "FAIL  remote: the platform by its address"; grep "selftest\|Sanitizer" <<<"$out" | head -3; keep_out $LINENO; fail=1; fi
    # the core with no window (ycoded, CUI not linked) through the bridge: a project added, a thread's turn with the mock
    # agent, its request answered, the turn done (plan 09 step 0: what an SSH host runs)
    YD="$(dirname "$BIN")/ycoded"
    if [ -x "$YD" ]; then
        HD="$WORK/headless" && rm -rf "$HD" && mkdir -p "$HD/data" "$HD/proj"
        (cd "$HD/proj" && echo hi > README.md && git init -q && git add . && git -c user.email=t@t -c user.name=t commit -qm init)
        cp "$WORK/data/agents.json" "$HD/data/" 2>/dev/null || printf '[{"id":"mock","name":"Mock agent","command":"%s","args":["-I","%s/tests/mock_acp.py"]}]' "$PY" "$ROOTW" > "$HD/data/agents.json"
        printf '#!/bin/sh\necho motd\nexec env YCODE_DATA_DIR="%s" YCODE_CORE_LINGER=2 "%s" --bridge\n' "$HD/data" "$YD" > "$HD/ssh"
        chmod +x "$HD/ssh"
        out=$(printf 'hello t\nsendf CMD_ADD_PROJECT s1=%s\nexpect EV_PROJECT 10000\nsendf CMD_NEW_THREAD project=@ s1=mock s2=hello%%20there\nexpect EV_THREAD 10000\nexpecti EV_SUMMARY 1 30000\nsendf CMD_PERMISSION thread=@ seq=@ s1=allow\nexpecti EV_STATUS 0 30000\n' "$HD/proj" | "$WC" --spawn "$HD/ssh" 2>&1; echo "rc=$?")
        if grep -q "rc=0" <<<"$out" && grep -q "got EV_STATUS i1=0" <<<"$out" && [ -f "$HD/proj/mock-output.txt" ]
        then echo "ok    remote: a turn on the core with no window (ycoded) through the bridge"
        else echo "FAIL  remote: a turn on ycoded"; tail -3 <<<"$out"; keep_out $LINENO; fail=1; fi
        # the same request answered by two remote clients (remote.md "同时操作"): the first counts, the other told by whom
        (printf 'hello b\nexpecti EV_SUMMARY 1 30000\npause 1500\nsendf CMD_PERMISSION thread=@ seq=@ s1=allow\nexpect EV_TOAST 5000 answered-elsewhere\n' | "$WC" --spawn "$HD/ssh" > "$HD/b.out" 2>&1; echo "rc=$?" >> "$HD/b.out") &
        sleep 1.5
        out=$(printf 'hello a\nsendf CMD_NEW_THREAD project=1 s1=mock s2=again\nexpecti EV_SUMMARY 1 30000\nsendf CMD_PERMISSION thread=@ seq=@ s1=allow\nexpecti EV_STATUS 0 30000\n' | "$WC" --spawn "$HD/ssh" 2>&1; echo "rc=$?")
        wait
        out2=$(cat "$HD/b.out")
        if grep -q "rc=0" <<<"$out" && grep -q "got EV_TOAST" <<<"$out2" && grep -q "rc=0" <<<"$out2"
        then echo "ok    remote: one approval answered from two clients: the first counts, the other told"
        else echo "FAIL  remote: two clients answering one approval"; tail -3 <<<"$out$out2"; keep_out $LINENO; fail=1; fi
    else echo "skip  remote: ycoded not built"; fi
    # YCode's own file picker (PREF_FILE_PICKER; views/filepick.c): open, a save onto a file there asked first, a new name, a
    # folder, over this computer's core (RK_BROWSE n 2). Shots filepick-*
    fresh
    run "file picker: YCode's own (open, save and replace, folder)" YCODE_WINDOW=900x700 YCODE_SELFTEST_FILEPICK=1
    grep -q "selftest: filepick open=1 replace=1 save=1 folder=1 files=[1-9]" <<<"$LAST" || { echo "FAIL  file picker"; grep "filepick" <<<"$LAST" | head -3; fail=1; }
    # the window switching environments (remote.md "单窗口，窗口内切换环境"; plan 09 step 1): a fake ssh runs the bridge on a
    # data folder of its own with a project there; switched to, back to this computer and to it again: each one's tabs
    # restored, the file shown is that machine's, this computer's settings the same in both. Shots envswitch-*
    fresh
    ED="$WORK/envsw" && rm -rf "$ED" && mkdir -p "$ED/rdata" "$ED/rproj"
    (cd "$ED/rproj" && echo "# rproj" > README.md && echo remote > REMOTE.md && git init -q && git add . && git -c user.email=t@t -c user.name=t commit -qm init)
    cp "$WORK/data/agents.json" "$ED/rdata/" 2>/dev/null
    printf '#!/bin/sh\nexec env YCODE_DATA_DIR="%s" YCODE_CORE_LINGER=5 "%s" --bridge\n' "$ED/rdata" "$BIN" > "$ED/ssh0"
    chmod +x "$ED/ssh0"
    # the window's ssh asks for a password through SSH_ASKPASS first (this program as askpass: the window's dialog answers)
    printf '#!/bin/sh\na=$("$SSH_ASKPASS" "fake@host'"'"'s password:") || exit 255\n[ "$a" = secret ] || { echo "Permission denied (password)." >&2; exit 255; }\nexec "%s"\n' "$ED/ssh0" > "$ED/ssh"
    chmod +x "$ED/ssh"
    printf 'hello t\nsendf CMD_ADD_PROJECT s1=%s\nexpect EV_PROJECT 10000\n' "$ED/rproj" | "$WC" --spawn "$ED/ssh0" >/dev/null 2>&1
    run "remote: switching environments in the window" YCODE_SSH="$ED/ssh" YCODE_SELFTEST_ENVSWITCH=fake-host
    grep -q "selftest: envswitch local_tab=1 remote_tab=1 home_kept=1 settings_kept=1 switches=3 askpass=[1-9] remote_term=1 cached=1 upload=1" <<<"$LAST" && grep -q "selftest: envswitch menu open=1" <<<"$LAST" && grep -q "selftest: envswitch notes=1 " <<<"$LAST" && grep -q "selftest: envswitch status path=1 net=-1 app=[0-9]* card=1" <<<"$LAST" && ls "$WORK"/data/remote/*/cache.bin "$WORK"/data/remote/*/backups/*.txt >/dev/null 2>&1 && echo "ok    remote: each environment's tabs, this computer's settings in both, ssh's password asked in the window, the status bar's SSH and its response time (the hover card), a remote terminal, the display cache, a dropped file uploaded, a remote file fetched to open here, unsaved backups' copies here sent back, a file over 1 MB opened" || { echo "FAIL  remote: environment switch"; grep "envswitch" <<<"$LAST" | head -3; fail=1; }
    # revoked there (plan 09 "安全底线"): the window is told, its display cache of that machine goes, it does not try again
    printf 'hello t\nsend CMD_PING\nexpect EV_PONG 5000\n' | "$WC" --spawn "$ED/ssh0" >/dev/null 2>&1   # (that core up)
    RDEV=$(grep -o '"key": *"device-[0-9a-f]*"' "$ED/rdata/remote/devices.json" | head -1 | grep -o 'device-[0-9a-f]*')
    printf 'hello local\nsendf CMD_DEVICE i1=2 s1=%s\nsend CMD_PING\nexpect EV_PONG 3000\n' "$RDEV" | "$WC" --endpoint "$ED/rdata/run/core.sock" --token "$(cat "$ED/rdata/run/core.token")" >/dev/null 2>&1
    out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SSH="$ED/ssh0" YCODE_SELFTEST_ENVGO= YCODE_SELFTEST_ENVGO_REVOKED=1 "$BIN" 2>&1)
    for i in $(seq 1 20); do ls "$WORK"/data/remote/*/cache.bin >/dev/null 2>&1 || break; sleep 0.3; done   # (this computer's core removes it)
    printf 'hello t\nsend CMD_PING\nexpect EV_PONG 5000\n' | "$WC" --spawn "$ED/ssh0" >/dev/null 2>&1   # (that core up again; refused, still started)
    printf 'hello local\nsendf CMD_DEVICE i1=3 s1=%s\nsend CMD_PING\nexpect EV_PONG 3000\n' "$RDEV" | "$WC" --endpoint "$ED/rdata/run/core.sock" --token "$(cat "$ED/rdata/run/core.token")" >/dev/null 2>&1   # (forgotten: let in again below)
    if [ -n "$RDEV" ] && grep -q "selftest: envgo up=0 .*status=revoked" <<<"$out" && grep -q "revoked this device: its display cache cleared" <<<"$out" && ! ls "$WORK"/data/remote/*/cache.bin >/dev/null 2>&1
    then echo "ok    remote: a revoked device's window told, its display cache of that machine cleared"
    else echo "FAIL  remote: revoked in the window ($RDEV)"; grep "envgo\|revoked" <<<"$out" | head -3; keep_out $LINENO; fail=1; fi
    # the host has no ycoded of this build: the script asks for it, the window sends its own through ssh's standard input, the
    # script checks it and keeps it under ~/.ycode/bin/<build>/ (a fake ssh that runs the command with sh, as sshd would)
    if [ -x "$(dirname "$BIN")/ycoded" ]; then
        mkdir -p "$ED/rhome"
        printf '#!/bin/sh\nfor a; do last=$a; done\nexec env HOME="%s" YCODE_DATA_DIR="%s" YCODE_CORE_LINGER=5 PATH=/usr/bin:/bin sh -c "$last"\n' "$ED/rhome" "$ED/rdata" > "$ED/ssh-sh"
        chmod +x "$ED/ssh-sh"
        run "remote: the host's build installed through ssh" YCODE_SSH="$ED/ssh-sh" YCODE_SELFTEST_ENVSWITCH=fake-host
        if ls "$ED"/rhome/.ycode/bin/*/ycoded >/dev/null 2>&1 && grep -q "envswitch remote up=1 .* home=$ED/rhome" <<<"$LAST"
        then echo "ok    remote: ycoded sent to the host, checked, kept and run there"
        else echo "FAIL  remote: install through ssh"; grep "envswitch" <<<"$LAST" | head -3; fail=1; fi
    else echo "skip  remote: install through ssh (ycoded not built)"; fi
    # the same with no build for the host here (docs/remote.md "主机的构建"): this computer's core downloads it from the release
    # (tests/mock_net.py's /rel/: SHA256SUMS signed with a key of the test's, ycoded-<machine>.xz packed by
    # tools/pack-hostbuild.sh), checks it, unpacks it once, keeps it in hostbuilds/<machine>/ with info.json (another
    # version's folder and an old one removed); the card's three steps seen. First a host with no xz on its PATH (macOS's
    # /usr/bin): unpacked here, sent raw. Then one with xz: the kept .xz sent as it is (no download), unpacked there
    xzv=$(xz --version 2>/dev/null | sed -n '1s/^xz (XZ Utils) //p')
    if [ -x "$(dirname "$BIN")/ycoded" ] && command -v minisign >/dev/null 2>&1 && case $xzv in 5.[4-9]*|5.[1-9][0-9]*|[6-9]*) true;; *) false;; esac; then
        REL="$ED/rel" && rm -rf "$REL" "$ED"/rhome/.ycode/bin "$WORK"/data/hostbuilds && mkdir -p "$REL"
        hos=$(uname -s); [ "$hos" = Linux ] && hos=linux; [ "$hos" = Darwin ] && hos=macos
        har=$(uname -m); { [ "$har" = x86_64 ] || [ "$har" = amd64 ]; } && har=x64; [ "$har" = aarch64 ] && har=arm64
        hm="$hos-$har"
        cp "$(dirname "$BIN")/ycoded" "$REL/ycoded" && "$ROOT/tools/pack-hostbuild.sh" "$REL/ycoded" "$hm" >/dev/null && rm "$REL/ycoded"
        (cd "$REL" && { sha256sum "ycoded-$hm.xz" 2>/dev/null || shasum -a 256 "ycoded-$hm.xz"; } > SHA256SUMS)
        minisign -G -E -W -p "$ED/rel.pub" -s "$ED/rel.key" >/dev/null 2>&1 && minisign -S -s "$ED/rel.key" -m "$REL/SHA256SUMS" -t test >/dev/null 2>&1
        mkdir -p "$WORK/data/hostbuilds/other-arm64" "$WORK/data/hostbuilds/0.7.0"   # (another version's, an old layout's: both go)
        printf '{"version":"0.0.1","file":"ycoded.xz","size":3}' > "$WORK/data/hostbuilds/other-arm64/info.json"; printf abc > "$WORK/data/hostbuilds/other-arm64/ycoded.xz"
        rm -f "$WORK/net-ports"
        YCODE_FAKE_REL="$REL" "$PY" -I "$ROOT/tests/mock_net.py" "$WORK/net-ports" & rel_pid=$!
        for _ in $(seq 1 100); do [ -s "$WORK/net-ports" ] && break; sleep 0.1; done
        rel_map=$("$PY" -I -c 'import json,sys; d=json.load(open(sys.argv[1])); h=d["host"]; print("https://example.test=http://%s:%d" % ("[::1]" if h == "::1" else h, d["http"]))' "$WORK/net-ports")
        hbenv="YCODE_HOSTBUILD_FETCH=1 YCODE_HOSTBUILD_URL=https://example.test/rel/ YCODE_UPDATE_PUBKEY=$(sed -n 2p "$ED/rel.pub") YCODE_NET_TEST_MAP=$rel_map"
        first=raw; [ -x /usr/bin/xz ] || [ -x /bin/xz ] && first=xz   # (the first host's PATH is /usr/bin:/bin)
        run "remote: the host's build downloaded here, then sent" YCODE_SSH="$ED/ssh-sh" YCODE_SELFTEST_ENVSWITCH=fake-host $hbenv
        if ls "$ED"/rhome/.ycode/bin/*/ycoded >/dev/null 2>&1 && [ -f "$WORK/data/hostbuilds/$hm/ycoded.xz" ] \
           && grep -q '"raw_sha256"' "$WORK/data/hostbuilds/$hm/info.json" && grep -q "\"version\": *\"$("$(dirname "$BIN")/ycoded" --version | cut -d+ -f1)\"" "$WORK/data/hostbuilds/$hm/info.json" \
           && [ ! -e "$WORK/data/hostbuilds/other-arm64" ] && [ ! -e "$WORK/data/hostbuilds/0.7.0" ] \
           && grep -q "envswitch install steps=[37] shots=3 checking=[1-9][0-9]* downloading=[1-9][0-9]* ready=1 failed=0 sent=$first" <<<"$LAST" && grep -q "envswitch remote up=1" <<<"$LAST"
        then echo "ok    remote: the host's build downloaded (its signed list checked, unpacked once), kept with its info.json, other versions removed, sent ($first) with the steps shown"
        else echo "FAIL  remote: the host's build downloaded"; grep "envswitch\|host build" <<<"$LAST" | head -4; ls -R "$WORK/data/hostbuilds" | head; fail=1; fi
        # the second host has xz: the kept .xz goes as it is (no download this time)
        rm -rf "$ED"/rhome/.ycode/bin
        printf '#!/bin/sh\nfor a; do last=$a; done\nexec env HOME="%s" YCODE_DATA_DIR="%s" YCODE_CORE_LINGER=5 PATH="%s:/usr/bin:/bin" sh -c "$last"\n' "$ED/rhome" "$ED/rdata" "$(dirname "$(command -v xz)")" > "$ED/ssh-xz"
        chmod +x "$ED/ssh-xz"
        run "remote: the kept host build sent packed" YCODE_SSH="$ED/ssh-xz" YCODE_SELFTEST_ENVSWITCH=fake-host $hbenv
        kill "$rel_pid" 2>/dev/null; wait "$rel_pid" 2>/dev/null
        if ls "$ED"/rhome/.ycode/bin/*/ycoded >/dev/null 2>&1 && grep -q "envswitch install steps=[0-9]* shots=[0-9] checking=1 downloading=0 ready=1 failed=0 sent=xz" <<<"$LAST" && grep -q "envswitch remote up=1" <<<"$LAST"
        then echo "ok    remote: the kept host build sent as .xz and unpacked by the host's xz (not downloaded again)"
        else echo "FAIL  remote: the kept host build sent packed"; grep "envswitch\|host build" <<<"$LAST" | head -4; fail=1; fi
    else echo "skip  remote: the host's build downloaded (ycoded not built, no minisign, or no xz 5.4)"; fi
    # plan 29 BR6: a bot moved to that machine and back, and a new one made there from the dialog here: its memory, notes and
    # skills arrived, what stays behind did not, its automations off, the first one paused; its agent not known there: another,
    # an installed one (that machine has the mock only). Shots botmove-settings, -ask, -done, -there, -lives
    fresh
    MV="$WORK/botmove" && rm -rf "$MV" && mkdir -p "$MV/rdata" "$MV/rhome"
    { printf '['; for b in claude-code codex-cli antigravity omp pi opencode cursor copilot qwen goose; do printf '{"id":"%s","enabled":false},' $b; done
      printf '{"id":"mock","name":"Mock agent","command":"%s","args":["-I","%s/tests/mock_acp.py"]}]' "$PY" "$ROOTW"; } > "$MV/rdata/agents.json"
    printf '#!/bin/sh\nexec env HOME="%s" YCODE_DATA_DIR="%s" YCODE_BOT_TICK=1 YCODE_CORE_LINGER=5 "%s" --bridge\n' "$MV/rhome" "$MV/rdata" "$BIN" > "$MV/ssh"
    chmod +x "$MV/ssh"
    printf 'hello t\nsendf CMD_SETTINGS_SET s1=bots.enabled s2=false\nsend CMD_PING\nexpect EV_PONG 5000\n' | "$WC" --spawn "$MV/ssh" >/dev/null 2>&1   # (bots off there: turned on by what arrives)
    run "remote: a bot moved to another computer and back" YCODE_SSH="$MV/ssh" YCODE_TEST_REMOTE_DATA="$MV/rdata" YCODE_BOT_TICK=1 YCODE_TRASH_DIR="$WORK/trash" YCODE_WINDOW=1100x700 \
        YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_BOTMOVE=1
    if grep -q "selftest: botmove went=1 off=1 paused=1 agent=1 opened=1 there_paused=1 back=1 home_paused=1 kept=1 lives=1" <<<"$LAST"
    then echo "ok    remote: the moved bot whole there, its automations off, the one it was paused; a new one made there from here"
    else echo "FAIL  remote: a bot moved"; grep "selftest: botmove" <<<"$LAST" | head -4; keep_out $LINENO; fail=1; fi
    # libnpf, the direct route (plan 09 step 2; the offline direct of remote.md): `ycode remote enable` on a host data folder
    # starts its core and the core its helper (`--remote-host`, libnpf on 127.0.0.1); the window switches to a "direct:"
    # environment with the host's key: the same tabs and settings checks over libnpf. Then the helper is killed (-9): the
    # core starts another; the core killed: its helper ends
    NP="$WORK/npf" && rm -rf "$NP" && mkdir -p "$NP/data" "$NP/proj"
    (cd "$NP/proj" && echo "# hproj" > README.md && echo remote > REMOTE.md && git init -q && git add . && git -c user.email=t@t -c user.name=t commit -qm init)
    cp "$WORK/data/agents.json" "$NP/data/"
    PORT=$((47100 + $$ % 800))
    printf '#!/bin/sh\nexec env YCODE_UPLOAD_WAIT=20 YCODE_TEST_REMOTE_DROP=clientcheck-drop YCODE_DATA_DIR="%s" "%s" --bridge\n' "$NP/data" "$BIN" > "$NP/ssh" && chmod +x "$NP/ssh"
    env YCODE_UPLOAD_WAIT=20 YCODE_TEST_REMOTE_DROP=clientcheck-drop YCODE_DATA_DIR="$NP/data" "$BIN" remote enable --port $PORT --host 127.0.0.1 >/dev/null 2>&1
    printf 'hello t\nsendf CMD_ADD_PROJECT s1=%s\nexpect EV_PROJECT 10000\n' "$NP/proj" | "$WC" --spawn "$NP/ssh" >/dev/null 2>&1
    KEY=$(env YCODE_DATA_DIR="$NP/data" "$BIN" remote key)
    fresh
    run "remote: switching to a direct environment (libnpf)" YCODE_UPLOAD_LATE=1,drop YCODE_SELFTEST_ENVSWITCH="direct:127.0.0.1:$PORT:$KEY"
    if grep -q "selftest: envswitch local_tab=1 remote_tab=1 home_kept=1 settings_kept=1" <<<"$LAST" && grep -q "selftest: envswitch npf_upload=1" <<<"$LAST" && grep -q "connected remote by npf" "$NP/data/core.log" && grep -q "upload [0-9]* waited for" "$NP/data/core.log" && grep -q "upload 2: nothing of it for 20 s" "$NP/data/core.log" && grep -q "selftest: envswitch upload_timeout toast=[^-]" <<<"$LAST"
    then echo "ok    remote: a direct environment through libnpf (the host's helper, the main channel, a large command uploaded on the bulk one, one that never came given up on)"
    else echo "FAIL  remote: direct environment"; grep "envswitch" <<<"$LAST" | head -3; tail -3 "$NP/data/remote-host.log"; fail=1; fi
    # SC10: to it and back 50 times, half of them left before it is up
    run "remote: 50 switches to a direct environment and back" YCODE_SELFTEST_ENVLOOP="direct:127.0.0.1:$PORT:$KEY"
    # plan 17 step 2: the phone apps' library through include/ycode_client.h only, to the same host: connect, projects, a
    # new thread, its permission answered, the streamed answer read item by item, a slow turn stopped, closed and opened again;
    # then the host's core closes its connection (YCODE_TEST_REMOTE_DROP) while the libnpf session stays up: up again on
    # the same session by itself (the service asked again), a command after it answered. Between them the core is killed with
    # an approval waiting and started again (clientcheck itself, with the same YCODE_TEST_REMOTE_DROP): shown closed
    CC="$(dirname "$BIN")/ycode_clientcheck"
    if [ -x "$CC" ]; then
        out=$(cd "$WORK" && YCODE_UPLOAD_WAIT=20 YCODE_TEST_REMOTE_DROP=clientcheck-drop YCODE_LINK_PING_MS=2000 YCODE_CHECK_YCODE="$BIN" YCODE_CHECK_HOST_DATA="$NP/data" "$CC" 127.0.0.1 "$PORT" "$KEY" "$NP/clientdata" 2>&1)
        if grep -q "^clientcheck: all ok" <<<"$out" && ! grep -q "Sanitizer" <<<"$out" && grep -q "closed (YCODE_TEST_REMOTE_DROP)" "$NP/data/core.log" \
           && grep -q "ycode npf link: up in [0-9]* ms .*again, [1-9]" <<<"$out"
        then echo "ok    remote: the phone apps' library (connect, a thread, permission, the answer, stop, reopen; dropped by the core, up again on the same session: $(grep -o 'dropped by the host.s core, up again ok ([0-9]* ms)' <<<"$out" | grep -o '[0-9]* ms'))"
        else echo "FAIL  remote: the phone apps' library"; grep "clientcheck\|Sanitizer" <<<"$out" | tail -4; fail=1; fi
    else echo "skip  remote: the phone apps' library (ycode_clientcheck not built)"; fi
    # a device that is gone before the helper has opened its connection to the core (a phone's second try, given up; seen
    # on a busy machine, here with the helper's loop held back): the helper lives, one start of it only
    if [ -x "$CC" ]; then
        QH="$WORK/npf-quick" && rm -rf "$QH" && mkdir -p "$QH/data" && cp "$WORK/data/agents.json" "$QH/data/"
        env YCODE_TEST_HOST_SLOW=400 YCODE_DATA_DIR="$QH/data" "$BIN" remote enable --port $((PORT + 1)) --host 127.0.0.1 >/dev/null 2>&1
        QK=$(env YCODE_DATA_DIR="$QH/data" "$BIN" remote key)
        out=$(cd "$WORK" && "$CC" quick 127.0.0.1 $((PORT + 1)) "$QK" "$QH/clientdata" 2>&1)
        if grep -q "^clientcheck: all ok" <<<"$out" && [ "$(grep -c "listening for direct" "$QH/data/remote-host.log")" = 1 ]
        then echo "ok    remote: devices gone before the helper took them to the core"
        else echo "FAIL  remote: devices gone at once"; grep "clientcheck" <<<"$out" | tail -2; tail -4 "$QH/data/remote-host.log"; fail=1; fi
        env YCODE_DATA_DIR="$QH/data" "$BIN" remote disable >/dev/null 2>&1
        QP=$(cat "$QH/data/run/core.pid" 2>/dev/null); [ -n "$QP" ] && kill "$QP" 2>/dev/null
    fi
    H1=$(grep -c "listening for direct" "$NP/data/remote-host.log")
    CP=$(cat "$NP/data/run/core.pid" 2>/dev/null)
    HP=$(pgrep -P "${CP:-0}" -f -- "--remote-host")   # (this core's own: other checks at the same time have theirs)
    [ -n "$HP" ] && kill -9 "$HP"
    sleep 2.5
    H2=$(grep -c "listening for direct" "$NP/data/remote-host.log")
    HP2=$(pgrep -P "${CP:-0}" -f -- "--remote-host")   # (the one started again)
    [ -n "$CP" ] && kill -9 "$CP"
    sleep 3
    # (it ends at once: its standard input, the core's pipe, closed with the core; else its 2 s watch of the core's pid)
    if [ "$H2" -gt "$H1" ] && [ -n "$HP2" ] && [ "$HP2" != "$HP" ] && ! kill -0 "$HP2" 2>/dev/null
    then echo "ok    remote: the helper killed is started again; the core killed, its helper ends"
    else echo "FAIL  remote: the helper's watch (listening $H1 then $H2)"; tail -3 "$NP/data/remote-host.log"; fail=1; fi
    # the platform (plan 09 step 3; ycode-platform, its own repository): its binary from YCODE_PLATFORM_BIN or beside this
    # checkout; never the official one (a platform of its own on loopback, dev TLS). The host imports its config, enables
    # remote, logs in to an account (the owner), enrolls (a number), makes a share code; the window pairs with the link
    # through the platform's relay and switches as before. No binary: skipped, said so
    PBIN=${YCODE_PLATFORM_BIN:-$ROOT/../ycode-platform/bin/ycode-platform}
    [ -x "$PBIN" ] || PBIN=$ROOT/../../../ycode-platform/bin/ycode-platform
    if [ -x "$PBIN" ]; then
        PL="$WORK/plat" && rm -rf "$PL" && mkdir -p "$PL/pd" "$PL/data" "$PL/proj"
        export YCP_PROBE_UDP=127.0.0.1:0   # (each platform's own: the default, 3479, is one port for all, another run's too)
        PP=$((18000 + $$ % 900)); PU=$((PP + 1000))
        "$PBIN" init --data "$PL/pd" --public 127.0.0.1 --port $PP --udp-port $PU --name "Test platform" >/dev/null 2>&1
        "$PBIN" account add --data "$PL/pd" --login me@example.com --password secret123 --name Me >/dev/null 2>&1
        "$PBIN" config --data "$PL/pd" > "$PL/config.json" 2>/dev/null
        "$PBIN" serve --data "$PL/pd" --listen 127.0.0.1:$PP --public 127.0.0.1 --port $PP --udp-port $PU --dev-tls > "$PL/serve.log" 2>&1 &
        PSV=$!
        (cd "$PL/proj" && echo "# hproj" > README.md && echo remote > REMOTE.md && git init -q && git add . && git -c user.email=t@t -c user.name=t commit -qm init)
        printf '[{"id":"mock","name":"Mock agent","command":"%s","args":["-I","%s/tests/mock_acp.py"]}]' "$PY" "$ROOTW" > "$PL/data/agents.json"
        printf '#!/bin/sh\nexec env YCODE_DATA_DIR="%s" "%s" --bridge\n' "$PL/data" "$BIN" > "$PL/ssh" && chmod +x "$PL/ssh"
        export_dd() { env YCODE_DATA_DIR="$PL/data" "$BIN" remote "$@"; }
        export_dd platform import "$PL/config.json" >/dev/null 2>&1
        export_dd enable --port $((PP + 2000)) >/dev/null 2>&1   # (every address: the offline direct key is given with the LAN ones)
        export_dd login me@example.com secret123 >/dev/null 2>&1
        for i in $(seq 1 60); do grep -q '"online":true' "$PL/data/remote/host-status.json" 2>/dev/null && grep -q '"owner":"[1-9]' "$PL/data/remote/host-status.json" && break; sleep 0.5; done
        printf 'hello t\nsendf CMD_ADD_PROJECT s1=%s\nexpect EV_PROJECT 10000\n' "$PL/proj" | "$WC" --spawn "$PL/ssh" >/dev/null 2>&1
        LINK=$(export_dd pair --uses 3 2>&1)
        fresh
        run "remote: switching to an environment on a platform (pairing link)" YCODE_SELFTEST_PLATFORM="$PL/config.json" YCODE_SELFTEST_ENVSWITCH="$LINK"
        if grep -q "selftest: envswitch local_tab=1 remote_tab=1 home_kept=1 settings_kept=1" <<<"$LAST" && grep -q "connected remote by npf" "$PL/data/core.log" \
           && grep -q '"number":"[1-9]' "$PL/data/remote/host-status.json" && grep -qE "selftest: envswitch status path=[45] net=[0-9]+ app=[0-9]+ card=1" <<<"$LAST" \
           && grep -q "selftest: envswitch remote thread=1 answered=1" <<<"$LAST"
        then echo "ok    remote: through the platform (enrolled, owned, a share code paired, the relay; the status bar's path and round trips; back to this computer from the menu with a streamed answer on screen)"
        else echo "FAIL  remote: through the platform (link $LINK)"; cat "$PL/data/remote/host-status.json" 2>/dev/null; tail -3 "$PL/data/remote-host.log"; fail=1; fi
        # reconnecting through the platform (docs/remote.md "重连"): the phone apps' library paired, the host away 24 s (its
        # session's end seen: the channels' ends come first), libnpf's delay grown (a call refused at once, doubling), the
        # host back: "reconnect" up at once, not after that delay
        CC="$(dirname "$BIN")/ycode_clientcheck"
        if [ -x "$CC" ]; then
            PLINK=$(export_dd pair --uses 1 2>&1 | grep -o 'ycode://pair/[^ ]*' | head -1)
            out=$(cd "$WORK" && YCODE_CHECK_YCODE="$BIN" YCODE_CHECK_HOST_DATA="$PL/data" "$CC" pair "$PLINK" "$PL/config.json" "$PL/clientpair" 2>&1)
            # (in less time than libnpf's own retry had left, from none to some 10 s as it falls; no "tried now": that retry had just got a session itself)
            took=$(sed -nE 's/^clientcheck: host away and back, reconnect ok \(([0-9]+) ms.*/\1/p' <<<"$out" | head -1)
            own=$(sed -nE "s/.*tried now.*own retry was in ([0-9]+) ms.*/\1/p" <<<"$out" | tail -1)
            if grep -q "^clientcheck: all ok" <<<"$out" && ! grep -q "Sanitizer" <<<"$out" \
               && { { [ -n "$took" ] && { [ "$took" -lt "${own:-0}" ] || ! grep -q "tried now" <<<"$out"; }; } || grep -q "up before it was asked" <<<"$out"; }
            then echo "ok    remote: reconnecting through the platform ($(grep -oE 'reconnect ok \([0-9]+ ms after it\)|up before it was asked' <<<"$out" | head -1); libnpf's own retry: $(grep -oE "own retry was in [0-9]+ ms" <<<"$out" | grep -oE '[0-9]+ ms' | head -1))"
            else echo "FAIL  remote: reconnecting through the platform"; grep "clientcheck\|tried now\|Sanitizer" <<<"$out" | tail -8; fail=1; fi
            for i in $(seq 1 40); do grep -q '"online":true' "$PL/data/remote/host-status.json" 2>/dev/null && break; sleep 0.5; done   # (online again for the rest)
        fi
        # the settings page's share code on that host (owned, online): its link, and the same link as a QR code (decoded
        # from the shot when python has OpenCV)
        printf '[{"id":"mock","name":"Mock agent","command":"%s","args":["-I","%s/tests/mock_acp.py"]}]' "$PY" "$ROOTW" > "$PL/data/agents.json"
        out=$(env YCODE_LINK=socket $CORE_WAIT_ENV YCODE_CORE_LINGER=3 YCODE_AGENT=mock YCODE_SELFTEST="$PL/proj" YCODE_DATA_DIR="$PL/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_WINDOW=1100x1400 YCODE_SELFTEST_REMOTEPAGE=share "$BIN" 2>&1)
        QLINK=$(grep -o 'remote share link=ycode://pair/[^ ]*' <<<"$out" | sed 's/.*link=//')
        QDEC=$("$PY" -I "$ROOTW/tests/qr_decode.py" "$WORK/shots/remote-page-share.png" 2>/dev/null || echo "-")
        if grep -q "selftest: passed" <<<"$out" && [ -n "$QLINK" ] && { [ "$QDEC" = "-" ] || [ "$QDEC" = "$QLINK" ]; }
        then echo "ok    remote: a share code from the settings page, its QR code the same link ($( [ "$QDEC" = "-" ] && echo "not decoded: no OpenCV" || echo decoded))"
        else echo "FAIL  remote: the settings page's share code ($QLINK / $QDEC)"; grep "selftest" <<<"$out" | tail -3; keep_out $LINENO; fail=1; fi
        # the window by itself after a break longer than its wait for the direct way (2026-12-24: it changed to the direct
        # address for good, and stayed "waiting for the host" where that is not reached). First that address not answering (the
        # host's direct port on loopback only, as from another network), the host away: back through the platform. Then the
        # platform away: the direct way, and back to the platform once it is there again. The wait 4 s here, 15 s below
        envdrop() { rm -f "$PL/up" "$PL/direct"
            env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_LINK_BACKUP_MS=4000 YCODE_LINK_PING_MS=2000 \
                YCODE_SELFTEST_ENVGO= YCODE_SELFTEST_ENVGO_DROP="$PL/up" "$@" "$BIN" > "$PL/drop.out" 2>&1 & DRP=$!
            for i in $(seq 1 240); do [ -f "$PL/up" ] && break; sleep 0.25; done; sleep 1; }
        dropped_ok() { grep -q "selftest: envgo drop dropped=1 back=1" "$PL/drop.out" && grep -q "selftest: passed" "$PL/drop.out" && ! grep -q Sanitizer "$PL/drop.out" && grep -q "offline direct key tried" "$PL/drop.out"; }
        export_dd disable >/dev/null 2>&1; export_dd enable --port $((PP + 2000)) --host 127.0.0.1 >/dev/null 2>&1
        for i in $(seq 1 60); do grep -q '"online":true' "$PL/data/remote/host-status.json" 2>/dev/null && break; sleep 0.5; done
        envdrop
        export_dd disable >/dev/null 2>&1; sleep 10; export_dd enable --port $((PP + 2000)) --host 127.0.0.1 >/dev/null 2>&1
        wait $DRP
        if dropped_ok && ! grep -q "the direct way used" "$PL/drop.out"
        then echo "ok    remote: the host away longer than the wait, its direct address not reached: back through the platform by itself"
        else echo "FAIL  remote: back through the platform after the direct way was tried"; grep "envgo\|npf link\|Sanitizer" "$PL/drop.out" | tail -6; fail=1; fi
        export_dd disable >/dev/null 2>&1; export_dd enable --port $((PP + 2000)) --host "" >/dev/null 2>&1
        for i in $(seq 1 60); do grep -q '"online":true' "$PL/data/remote/host-status.json" 2>/dev/null && break; sleep 0.5; done
        envdrop YCODE_SELFTEST_ENVGO_RETURN="$PL/direct"
        kill $PSV 2>/dev/null; wait $PSV 2>/dev/null
        for i in $(seq 1 160); do [ -f "$PL/direct" ] && break; sleep 0.25; done
        "$PBIN" serve --data "$PL/pd" --listen 127.0.0.1:$PP --public 127.0.0.1 --port $PP --udp-port $PU --dev-tls >> "$PL/serve.log" 2>&1 &
        PSV=$!
        wait $DRP
        if dropped_ok && grep -q "the direct way used" "$PL/drop.out" && grep -q "selftest: envgo return platform=1" "$PL/drop.out"
        then echo "ok    remote: the platform away: the direct way, then back on the platform by itself"
        else echo "FAIL  remote: the direct way and back to the platform"; grep "envgo\|npf link\|Sanitizer" "$PL/drop.out" | tail -6; fail=1; fi
        # offline direct (remote.md): the device kept the host's direct key; the platform stopped, the same environment is
        # reached on it after FALLBACK_AFTER
        kill $PSV 2>/dev/null; sleep 1
        out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$WORK/proj" YCODE_DATA_DIR="$WORK/data" YCODE_SHOT_DIR="$WORK/shots" YCODE_SELFTEST_ENVGO= "$BIN" 2>&1)
        if grep -q "selftest: envgo up=1" <<<"$out" && grep -q "offline direct key tried" <<<"$out"
        then echo "ok    remote: the platform down, its offline direct key reached the host"
        else echo "FAIL  remote: offline direct"; grep "envgo\|offline" <<<"$out" | head -3; keep_out $LINENO; fail=1; fi
        # revoked on the host: its libnpf pairing goes too (the helper's request file)
        DKEY=$(grep -o 'key:[0-9a-f]*' "$PL/data/remote/devices.json" | head -1)
        printf 'hello local\nsendf CMD_DEVICE i1=2 s1=%s\nsend CMD_PING\nexpect EV_PONG 3000\n' "$DKEY" | "$WC" --endpoint "$PL/data/run/core.sock" --token "$(cat "$PL/data/run/core.token")" >/dev/null 2>&1
        for i in $(seq 1 10); do grep -q "unpaired $DKEY (1 row)" "$PL/data/remote-host.log" && break; sleep 0.5; done
        grep -q "unpaired $DKEY (1 row)" "$PL/data/remote-host.log" && echo "ok    remote: a device revoked on the host: its pairing removed in libnpf" || { echo "FAIL  remote: revoke's unpairing ($DKEY)"; tail -3 "$PL/data/remote-host.log"; fail=1; }
        # the safety floor (plan 09 "安全底线"): libnpf's settings in effect on the host; no secret and no content in any log;
        # an environment removed takes its display cache with it
        floor=1
        grep -q "in effect hosted_trust=0 remote_admin=off published=1 (ycode/" "$PL/data/remote-host.log" || { floor=0; echo "  host: $(grep 'in effect' "$PL/data/remote-host.log" | tail -1)"; }
        PSKHEX=$(grep -o '"psk"[^"]*"[0-9a-f]*"' "$PL/data/remote/host.json" | grep -o '[0-9a-f]\{64\}')
        for secret in secret123 "${LINK##*/}" "$PSKHEX" uploaded-42 edited-77; do
            [ -n "$secret" ] || continue
            if grep -rlF -- "$secret" "$PL/data"/*.log "$PL/serve.log" "$WORK/data"/*.log 2>/dev/null | head -1 | grep -q . || grep -qF -- "$secret" <<<"$LAST"; then
                floor=0; echo "  a log has a secret or content: ${secret:0:6}…"
            fi
        done
        EID=$("$PY" -c 'import json,sys; print(next((e["id"] for e in json.load(open(sys.argv[1])) if e.get("route","").startswith("npf:")), ""))' "$WORK/data/remote/environments.json" 2>/dev/null)
        if [ -n "$EID" ] && [ -d "$WORK/data/remote/$EID" ]; then
            printf '#!/bin/sh\nexec env YCODE_DATA_DIR="%s" YCODE_CORE_LINGER=5 "%s" --bridge\n' "$WORK/data" "$BIN" > "$WORK/home-bridge" && chmod +x "$WORK/home-bridge"
            printf 'hello t\nsend CMD_PING\nexpect EV_PONG 5000\n' | "$WC" --spawn "$WORK/home-bridge" >/dev/null 2>&1   # (its core up)
            printf 'hello local\nsendf CMD_ENV i1=2 s1=%s\nsend CMD_PING\nexpect EV_PONG 3000\n' "$EID" | "$WC" --endpoint "$WORK/data/run/core.sock" --token "$(cat "$WORK/data/run/core.token")" >/dev/null 2>&1
            for i in $(seq 1 10); do [ -d "$WORK/data/remote/$EID" ] || break; sleep 0.3; done
            [ -d "$WORK/data/remote/$EID" ] && { floor=0; echo "  the removed environment's folder (its display cache) is still there"; }
        else floor=0; echo "  no platform environment with a folder to remove ($EID)"; fi
        [ "$floor" = 1 ] && echo "ok    remote: the safety floor (no hosted trust, no remote administration, one service; no secret in the logs; a removed environment's cache gone)" || { echo "FAIL  remote: the safety floor"; fail=1; }
        export_dd disable >/dev/null 2>&1
        CP=$(cat "$PL/data/run/core.pid" 2>/dev/null); [ -n "$CP" ] && kill "$CP" 2>/dev/null
        kill $PSV 2>/dev/null
        # adding a computer to an account (remote.md "在浏览器里登录", "认领码"): a platform of its own over plain http (this
        # computer only: core/net takes http just here), two hosts. The first by the browser: its settings page asks, the
        # selftest says the page instead of opening it, the user allows it by the platform's API; the second by a claim code
        # from the API, on the same machine with hardware of its own (YCODE_NPF_HW_INFO: else the platform takes it for a
        # clone of the first). Shots remote-page-link, remote-page-linked
        PL2="$WORK/plat2" && rm -rf "$PL2" && mkdir -p "$PL2/pd" "$PL2/h1" "$PL2/h2" "$PL2/proj"
        QP=$((PP + 3)); QU=$((PU + 3)); QB="http://127.0.0.1:$QP"
        "$PBIN" init --data "$PL2/pd" --public 127.0.0.1 --port $QP --udp-port $QU --name "Link platform" --no-tls >/dev/null 2>&1
        "$PBIN" account add --data "$PL2/pd" --login me@example.com --password secret123 --name Me >/dev/null 2>&1
        "$PBIN" config --data "$PL2/pd" > "$PL2/config.json" 2>/dev/null
        "$PBIN" serve --data "$PL2/pd" --listen 127.0.0.1:$QP --public 127.0.0.1 --port $QP --udp-port $QU --no-tls > "$PL2/serve.log" 2>&1 &
        PSV2=$!
        (cd "$PL2/proj" && echo hi > README.md && git init -q && git add . && git -c user.email=t@t -c user.name=t commit -qm init)
        printf '[{"id":"mock","name":"Mock agent","command":"%s","args":["-I","%s/tests/mock_acp.py"]}]' "$PY" "$ROOTW" > "$PL2/h1/agents.json"
        h1() { env YCODE_DATA_DIR="$PL2/h1" "$BIN" remote "$@"; }
        h2() { env YCODE_DATA_DIR="$PL2/h2" YCODE_NPF_HW_INFO="second-board|second-disk|second-nic" YCODE_NPF_SERIAL=second-host "$BIN" remote "$@"; }
        st_of() { cat "$PL2/$1/remote/host-status.json" 2>/dev/null; }
        sleep 1
        h1 platform import "$PL2/config.json" >/dev/null 2>&1; h1 enable --port $((QP + 2000)) >/dev/null 2>&1
        for i in $(seq 1 60); do st_of h1 | grep -q '"number":"[1-9]' && st_of h1 | grep -q '"online":true' && break; sleep 0.5; done
        ( env YCODE_LINK=socket $CORE_WAIT_ENV YCODE_CORE_LINGER=3 YCODE_AGENT=mock YCODE_SELFTEST="$PL2/proj" YCODE_DATA_DIR="$PL2/h1" YCODE_SHOT_DIR="$WORK/shots" \
              YCODE_SELFTEST_REMOTEPAGE=1 YCODE_SELFTEST_LINK=1 "$BIN" > "$PL2/link.out" 2>&1 ) &
        SELP=$!
        LCODE=""
        for i in $(seq 1 120); do LCODE=$(grep -o 'selftest: link url=[^ ]* code=[A-Z0-9-]*' "$PL2/link.out" 2>/dev/null | sed 's/.*code=//'); [ -n "$LCODE" ] && break; sleep 0.5; done
        CS=$(curl -s -c "$PL2/jar" -H 'Content-Type: application/json' -d '{"login":"me@example.com","password":"secret123"}' "$QB/api/login" | "$PY" -c 'import json,sys; print(json.load(sys.stdin).get("csrf",""))' 2>/dev/null)
        LSHOW=$(curl -s -b "$PL2/jar" "$QB/api/account/link/$LCODE")
        curl -s -b "$PL2/jar" -H 'Content-Type: application/json' -H "X-CSRF: $CS" -H "Origin: $QB" -d '{"approve":true}' "$QB/api/account/link/$LCODE" >/dev/null
        wait $SELP
        for i in $(seq 1 20); do st_of h1 | grep -q '"owner":"[1-9]' && break; sleep 0.5; done
        if [ -n "$LCODE" ] && grep -q '"user_code"' <<<"$LSHOW" && grep -q "selftest: link over=1" "$PL2/link.out" && grep -q "selftest: passed" "$PL2/link.out" && st_of h1 | grep -q '"owner":"[1-9]'
        then echo "ok    remote: a computer added to an account by the browser (the page allowed, its claim code taken)"
        else echo "FAIL  remote: the browser login (code $LCODE)"; grep "selftest\|link" "$PL2/link.out" | tail -3; st_of h1; tail -3 "$PL2/h1/remote-host.log" 2>/dev/null; fail=1; fi
        h2 platform import "$PL2/config.json" >/dev/null 2>&1; h2 enable --port $((QP + 2001)) >/dev/null 2>&1
        for i in $(seq 1 60); do st_of h2 | grep -q '"number":"[1-9]' && st_of h2 | grep -q '"online":true' && break; sleep 0.5; done
        CCODE=$(curl -s -b "$PL2/jar" -H 'Content-Type: application/json' -H "X-CSRF: $CS" -H "Origin: $QB" -d '{}' "$QB/api/account/claims" | "$PY" -c 'import json,sys; print(json.load(sys.stdin).get("code",""))' 2>/dev/null)
        h2 claim "$(tr 'A-Z' 'a-z' <<<"$CCODE" | tr -d -)" >/dev/null 2>&1
        for i in $(seq 1 20); do st_of h2 | grep -q '"owner":"[1-9]' && break; sleep 0.5; done
        N1=$(st_of h1 | grep -o '"number":"[0-9]*"'); N2=$(st_of h2 | grep -o '"number":"[0-9]*"')
        if [ -n "$CCODE" ] && st_of h2 | grep -q '"owner":"[1-9]' && [ -n "$N2" ] && [ "$N1" != "$N2" ] && [ ! -f "$PL2/h2/remote/host-account.json" ]
        then echo "ok    remote: a second host on this machine (hardware of its own) added by a claim code"
        else echo "FAIL  remote: the claim code on a second host ($CCODE; $N1 $N2)"; st_of h2; tail -3 "$PL2/h2/remote-host.log" 2>/dev/null; fail=1; fi
        # another platform imported (its own keys: a platform installed again): the node's identity there was the old
        # one's, refused for ever ("unauthenticated", 102windev 2026-12-17); kept aside, enrolled anew, online
        P3=$((QP + 37)); mkdir -p "$PL2/p3"
        "$PBIN" init --data "$PL2/p3" --public 127.0.0.1 --port $P3 --udp-port $((P3 + 1000)) --name "Platform three" >/dev/null 2>&1
        "$PBIN" config --data "$PL2/p3" > "$PL2/p3.json" 2>/dev/null
        "$PBIN" serve --data "$PL2/p3" --listen 127.0.0.1:$P3 --public 127.0.0.1 --port $P3 --udp-port $((P3 + 1000)) --dev-tls > "$PL2/p3.log" 2>&1 &
        PSV3=$!
        ID3=$(h2 platform import "$PL2/p3.json" 2>&1 | grep -oE '\([0-9a-f]{16}\)' | tr -d '()')
        for i in $(seq 1 60); do st_of h2 | grep -q "\"platform\":\"$ID3\".*\"number\":\"[1-9][0-9]*\",\"online\":true" && break; sleep 0.5; done
        if [ -n "$ID3" ] && st_of h2 | grep -q "\"platform\":\"$ID3\".*\"online\":true" && [ "$(st_of h2 | grep -o '"number":"[0-9]*"')" != "$N2" ] \
           && grep -q "the node's identity was another platform's" "$PL2/h2/remote-host.log" && ls "$PL2/h2/remote" | grep -q '^host-node\..*\.old$'
        then echo "ok    remote: another platform imported: the old one's identity kept aside, enrolled anew and online"
        else echo "FAIL  remote: another platform imported ($ID3)"; st_of h2; tail -3 "$PL2/h2/remote-host.log" 2>/dev/null; fail=1; fi
        kill $PSV3 2>/dev/null
        for h in h1 h2; do env YCODE_DATA_DIR="$PL2/$h" "$BIN" remote disable >/dev/null 2>&1; CP=$(cat "$PL2/$h/run/core.pid" 2>/dev/null); [ -n "$CP" ] && kill "$CP" 2>/dev/null; done
        kill $PSV2 2>/dev/null
    else echo "skip  remote: through the platform (no ycode-platform binary: YCODE_PLATFORM_BIN)"; fi
fi

