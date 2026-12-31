#!/bin/bash
# The Android app's instrumented tests against a mock host (plan 17 step 6; docs/mobile.md "Android 的测试"): a headless
# core (ycoded) with its own data folder in a temporary directory, the mock agents only (tests/mock_*.py; never a real
# CLI's account), two small git projects, the direct route on loopback. The emulator reaches it at 10.0.2.2. Then
# gradle's connectedDebugAndroidTest with the host given as an instrumentation argument; the host stopped either way.
# That the tests ran is read from what gradle wrote, not from how it ended (tools/android-results.py). The host's core.log is
# left in apps/android/app/build/outputs/mock-host/<main, bots or group>/, the direct key taken out of it (CI uploads it).
#
#   tools/android-test.sh                 build-client's library must be built (tools/build-client.sh android), an
#                                         emulator or a device attached (adb devices)
#   tools/android-test.sh --host-only     the host started and its address printed (YCODE_DIRECT=...), left running
#   tools/android-test.sh --bots [--host-only]   a bot too, with things waiting for its owner (tests/phone_bots.py), and
#                                         only the test that answers them (they fill the home page)
#   tools/android-test.sh --group [--host-only]  a project group of the two too, with a conversation in it and a file of
#                                         each changed, and only its test (the group's pages: files, changes, terminals)
#
# Environment: YCODE_BIN_DIR (where ycoded and ycode_wireclient are; default build/), YCODE_TEST_PORT (default 47561),
# YCODE_TEST_BIND (the address the host listens on; default 127.0.0.1), YCODE_TEST_DIR (the scratch folder; default a
# new temporary one), GRADLE (default ./gradlew), JAVA_HOME (JDK 21).
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BIN=${YCODE_BIN_DIR:-$ROOT/build}
PORT=${YCODE_TEST_PORT:-47561}
BIND=${YCODE_TEST_BIND:-127.0.0.1}
W=${YCODE_TEST_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/ycode-android-test.XXXXXX")}
HOST_ONLY=0 BOTS=0 GROUP=0
for a in "$@"; do case $a in --host-only) HOST_ONLY=1 ;; --bots) BOTS=1 ;; --group) GROUP=1 ;; *) echo "android-test: $a?" >&2; exit 2 ;; esac; done
for b in ycoded ycode_wireclient; do
    [ -x "$BIN/$b" ] || { echo "android-test: no $BIN/$b (cmake --build build --target ycoded ycode_wireclient)" >&2; exit 1; }
done
export YCODE_DATA_DIR=$W/data YCODE_TRASH_DIR=$W/trash YCODE_IMPORT_HOME=$W/importhome
export YCODE_NO_SYSTEMD_RUN=1   # (Linux: a unit of the user's manager writes to the journal, not to core.log)
# (never the person's own data: the core this starts runs agents and keeps threads)
case "$YCODE_DATA_DIR" in "$HOME/.ycode"|"$HOME/.ycode/"*) echo "android-test: refusing $YCODE_DATA_DIR" >&2; exit 1 ;; esac
mkdir -p "$W/data" "$W/trash" "$W/importhome" "$W/projs"

stop() {   # (the core's helper ends with it: its standard input is the core's pipe)
    [ -f "$W/data/run/core.pid" ] && kill "$(cat "$W/data/run/core.pid")" 2>/dev/null || true
}
KIND=main ONLY= KEY=
[ $BOTS = 0 ] || { KIND=bots ONLY=botsWaiting; }
[ $GROUP = 0 ] || { KIND=group ONLY=projectGroup; }
APP=$ROOT/apps/android/app
KEPT=$APP/build/outputs/mock-host/$KIND
finish() {   # (however it ends: the host stopped, its log kept without the key)
    stop
    [ -f "$W/data/core.log" ] || { echo "android-test: the host left no core.log in $W/data" >&2; return 0; }
    mkdir -p "$KEPT"
    [ -n "$KEY" ] || KEY=$("$BIN/ycoded" remote key 2>/dev/null || true)
    if [ ${#KEY} -eq 64 ]; then sed "s/$KEY/<direct key>/g" "$W/data/core.log" > "$KEPT/core.log"
    else echo "android-test: the host's key is not known: its core.log not kept" >&2; fi
}
[ $HOST_ONLY = 1 ] || { rm -f "$KEPT/core.log"; trap finish EXIT; }

PY=$(command -v python3)
printf '[{"id":"mock","name":"Mock agent","command":"%s","args":["-I","%s/tests/mock_acp.py"]},{"id":"mock-claude","name":"Mock Claude","command":"%s","args":["-I","%s/tests/mock_claude.py"],"driver":"claude"},{"id":"mock-codex","name":"Mock Codex","command":"%s","args":["-I","%s/tests/mock_codex.py"],"driver":"codex"}]' \
    "$PY" "$ROOT" "$PY" "$ROOT" "$PY" "$ROOT" > "$W/data/agents.json"
for p in hello-app webshop; do
    mkdir -p "$W/projs/$p"
    (cd "$W/projs/$p" && printf '# %s\n\nA test project.\n' $p > README.md && printf 'int main(void) {\n    return 0; /* edit me */\n}\n' > main.c \
        && git init -q && git add . && git -c user.email=t@t -c user.name=t commit -qm init)
done

"$BIN/ycoded" remote enable --port "$PORT" --host "$BIND" >/dev/null
printf '#!/bin/sh\nexec env YCODE_DATA_DIR="%s" YCODE_IMPORT_HOME="%s" "%s" --bridge\n' "$W/data" "$W/importhome" "$BIN/ycoded" > "$W/ssh"
chmod +x "$W/ssh"
for p in hello-app webshop; do
    printf 'hello t\nsendf CMD_ADD_PROJECT s1=%s\nexpect EV_PROJECT 10000\n' "$W/projs/$p" | "$BIN/ycode_wireclient" --spawn "$W/ssh" >/dev/null \
        || { echo "android-test: adding $p to the host failed" >&2; exit 1; }
done
if [ $BOTS = 1 ]; then   # (made by the core, the rest put in with it stopped; the next connection starts it again)
    printf 'hello t\nsendf CMD_SETTINGS_SET s1=bots.enabled s2=true seq=1\nsendf CMD_BOT_CREATE s1=Helper s2=mock s3=You_help.\nexpect EV_BOT 10000\npause 1500\n' | "$BIN/ycode_wireclient" --spawn "$W/ssh" >/dev/null \
        || { echo "android-test: making a bot on the host failed" >&2; exit 1; }
    stop; sleep 2
    "$PY" -I "$ROOT/tests/phone_bots.py" "$W/data"
    printf 'hello t\n' | "$BIN/ycode_wireclient" --spawn "$W/ssh" >/dev/null
fi
if [ $GROUP = 1 ]; then
    for p in hello-app webshop; do printf '\nChanged in %s.\n' $p >> "$W/projs/$p/README.md"; done
    printf 'hello t\nsendf CMD_GROUP i1=0 s1=Shop s2=[1,2]\nexpect EV_GROUP_DONE 10000\nsendf CMD_NEW_THREAD project=@ s1=mock s2=hello%%20group\nexpect EV_THREAD 10000\nexpecti EV_SUMMARY 1 30000\nsendf CMD_PERMISSION thread=@ seq=@ s1=allow\nexpecti EV_STATUS 0 30000\n' \
        | "$BIN/ycode_wireclient" --spawn "$W/ssh" >"$W/group.log" 2>&1 || { echo "android-test: making a project group on the host failed" >&2; cat "$W/group.log" >&2; exit 1; }
fi
KEY=$("$BIN/ycoded" remote key)
[ ${#KEY} -eq 64 ] || { echo "android-test: no direct key from the host" >&2; exit 1; }
DIRECT=10.0.2.2:$PORT:$KEY
echo "android-test: host up in $W (port $PORT)"
if [ $HOST_ONLY = 1 ]; then echo "YCODE_DIRECT=$DIRECT"; exit 0; fi

cd "$ROOT/apps/android"
RESULTS=$APP/build/outputs/androidTest-results
[ ! -d "$RESULTS" ] || find "$RESULTS" -name 'TEST-*.xml' -delete   # (the last run's: not to be taken for this one's)
ARGS=(-Pandroid.testInstrumentationRunnerArguments.YCODE_DIRECT="$DIRECT")
if [ -n "$ONLY" ]; then ARGS+=(-Pandroid.testInstrumentationRunnerArguments.class=best.yai.ycode.FlowTest#$ONLY)
else ARGS+=(-Pandroid.testInstrumentationRunnerArguments.notClass=best.yai.ycode.DeskTest); fi   # (its computers: tests/phone-desk.sh)
[ $BOTS = 0 ] || ARGS+=(-Pandroid.testInstrumentationRunnerArguments.YCODE_BOTS=1)
[ $GROUP = 0 ] || ARGS+=(-Pandroid.testInstrumentationRunnerArguments.YCODE_GROUP=1)
rc=0
${GRADLE:-./gradlew} --no-daemon :app:connectedDebugAndroidTest "${ARGS[@]}" || rc=$?
if [ -n "$ONLY" ]; then python3 -I "$ROOT/tools/android-results.py" "$RESULTS" "$APP/src/androidTest" --only "$ONLY" || rc=1
else python3 -I "$ROOT/tools/android-results.py" "$RESULTS" "$APP/src/androidTest" --not-class DeskTest --may-skip projectGroup,botsWaiting || rc=1; fi
[ $rc = 0 ] || exit $rc
[ $BOTS = 0 ] || { sleep 1; "$PY" -I "$ROOT/tests/phone_bots.py" "$W/data" check; }
