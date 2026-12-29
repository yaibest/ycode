#!/bin/bash
# The quick local check (T4): what a push must pass, without the self tests (tests/run.sh): the unit tests, the layers
# (and R1, the core's toasts), the generated tables, the fuzz seeds replayed, the Windows and Linux sources
# compile-checked. The build comes first; the rest do not depend on each other and run side by side, so all of it takes
# as long as the longest: about a minute, and two and a half the first time in a new worktree, which builds the fuzz
# targets. Every step that fails is shown; exit 1 when one did. tools/hooks/pre-push runs it.
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BUILD=${BUILD:-$ROOT/build}
cd "$ROOT"
# (SC25: the hook was never put in, and nothing said so for weeks)
[ -n "${CI:-}" ] || [ -x "$(git rev-parse --git-path hooks)/pre-push" ] || echo "note  the pre-push hook is not installed: make hooks (it runs this before each push)"
[ -f "$BUILD/CMakeCache.txt" ] || cmake -S . -B "$BUILD" -DCMAKE_BUILD_TYPE=Debug -DYCODE_ASAN=ON >/dev/null || exit 1   # (a worktree's first push)

LOGS=$(mktemp -d) || exit 1
trap 'rm -rf "$LOGS"' EXIT
STEPS=() FAILED=0
start() { local i=${#STEPS[@]} s; STEPS+=("$1"); shift; ( s=$SECONDS; "$@" >"$LOGS/$i.out" 2>&1; echo "$? $((SECONDS - s))" >"$LOGS/$i.end" ) & }
finish() {   # what was started, in that order
    local i code secs
    wait
    for i in "${!STEPS[@]}"; do
        code=1 secs=0; [ -f "$LOGS/$i.end" ] && read -r code secs <"$LOGS/$i.end"
        if [ "$code" = 0 ]; then echo "ok    ${STEPS[$i]} ($secs s)"; else echo "FAIL  ${STEPS[$i]}"; tail -20 "$LOGS/$i.out"; FAILED=1; fi
    done
    STEPS=()
}
unit() { "$BUILD/$1" >"$LOGS/$1.log" 2>&1; local code=$?; grep -E 'FAIL|ERROR|runtime error' "$LOGS/$1.log" | head -15; tail -1 "$LOGS/$1.log"; [ $code = 0 ] && tail -1 "$LOGS/$1.log" | grep -q ' 0 failed'; }

start "build" cmake --build "$BUILD" -j8 --target ycode ycode_unit ycode_core_unit ycode_client_unit
finish
[ $FAILED = 0 ] || exit 1
start "unit tests" unit ycode_unit
start "core tests" unit ycode_core_unit
start "client tests" unit ycode_client_unit
start "layers" sh -c 'out=$(tools/check-deps.sh); echo "$out"; [ -z "$out" ]'
start "interface text tables" python3 -I tools/gen-i18n.py --check
start "phone text tables" python3 -I tools/gen-mobile-strings.py --check
start "agent marks table" python3 -I tools/gen-brand-icons.py --check
start "fuzz seeds" nice -n 5 tools/fuzz.sh replay      # (these two take every core: the unit tests go first)
start "Windows and Linux sources" nice -n 5 tools/check-cross.sh
finish
exit $FAILED
