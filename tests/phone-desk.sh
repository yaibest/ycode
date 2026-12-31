#!/bin/bash
# The phone apps' remote desktop and files (docs/mobile.md "远程桌面和文件") on a simulator or an emulator, against this
# machine's own build of ycode as the computer: the picture is the test source's (no screen, no permission), what the phone
# does goes to a log and never into this machine, the clipboard is left alone, the files are a scratch folder's. Three
# computers: one that allows it, one that does not, one where the phone may only look. Then what each was told and what lies
# in its folder.
#
#   tests/phone-desk.sh ios|android [build dir]        the tests; SHOTS=dir: the pictures, light and dark, in both languages
#   tests/phone-desk.sh hosts [build dir]              the computers only: their addresses printed, left running until Ctrl+C
#
# On a Mac the computer is build/ycode. On Linux (CI, android only) it is a ycoded made with -DYCODE_HEADLESS_DESK=ON: there
# is no encoder there, so what needs the picture is skipped and what is said without one is tried.
# Environment: ONLY (DeskUITests/testView; deskView), KEEP=1 (the scratch folder left), YCODE_TEST_PORT (47611; 9 from it),
# YCODE_TEST_BIND (127.0.0.1), IOS_DEST ("platform=iOS Simulator,name=iPhone 17 Pro"), GRADLE (./gradlew), YCODE_DESK_HOSTS
# (android: the computers of a "hosts" that runs elsewhere, what it printed in a file), YCODE_TEST_PLATFORM (ycc.yai.best, the
# test one: the first computer is reached through it, by its number and pairing password; needs the network, leaves three test devices there: the
# computer, its desktop, the phone).
# YCODE_DESK_WIDE=1: the device on its side.
# Needs tools/build-client.sh, and for Android one device in adb devices.
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd)
WHAT=${1:-}; B=${2:-$ROOT/build}
case $WHAT in ios|android|hosts) ;; *) sed -n '2,21p' "$0"; exit 2 ;; esac
APP=ycode BLIND=
[ "$(uname)" = Darwin ] || { APP=ycoded BLIND=1; [ "$WHAT" != ios ] || { echo "skip  phone-desk ios: macOS only"; exit 0; }; }
for b in $APP ycode_wireclient; do [ -x "$B/$b" ] || { echo "phone-desk: no $B/$b" >&2; exit 1; }; done
unset YCODE_DATA_DIR
export YCODE_HIDDEN=1
PLAT=${YCODE_TEST_PLATFORM:-}
free=$(df -Pk "${TMPDIR:-/tmp}" | awk 'NR == 2 { print int($4 / 1024) }')   # (three times 200 MB here, and what the device's own tools take)
[ "${free:-0}" -ge 3000 ] || { echo "phone-desk: only $free MB free in ${TMPDIR:-/tmp}: a full disk fails in many ways, 3000 are asked for" >&2; exit 1; }
# a Mac whose screen is locked gives no files (nobody is there), and says so on the phone: not begun then (unless the hosts run elsewhere), and kept from locking meanwhile
locked() { ioreg -n Root -d1 -a 2>/dev/null | grep -A1 CGSSessionScreenIsLocked | grep -q "<true/>"; }
if [ -z "${YCODE_DESK_HOSTS:-}" ] && locked; then echo "phone-desk: this computer's screen is locked: it would let no phone at its files" >&2; exit 1; fi
[ "$(uname)" != Darwin ] || caffeinate -d -w $$ &
W=$(mktemp -d "${TMPDIR:-/tmp}/phone-desk.XXXXXX")
P=${YCODE_TEST_PORT:-47611} BIND=${YCODE_TEST_BIND:-127.0.0.1}
trap 'kill $(jobs -p) 2>/dev/null; wait 2>/dev/null; [ -n "${KEEP:-}" ] && { rm -f "$W"/*/files/large.bin; echo "phone-desk: kept $W"; } || rm -rf "$W"' EXIT
PY=$(command -v python3)

host() {   # name, first port, allow
    local n=$1 p=$2 d=$W/$1/data
    mkdir -p "$d/desk" "$d/remote" "$W/$n/files" "$W/$n/trash" "$W/$n/importhome" "$W/$n/proj/hello-app"
    openssl rand -hex 32 > "$W/$n/key"
    (umask 077
     printf '{"allow":%s,"port":%d,"psk":"%s"}\n' "$3" $((p + 1)) "$(openssl rand -hex 32)" > "$d/desk/desk.json"
     printf '{"enabled":true,"direct_port":%d,"direct_host":"%s","psk":"%s"}\n' "$p" "$BIND" "$(cat "$W/$n/key")" > "$d/remote/host.json")
    local serial=()
    if [ -n "$PLAT" ] && [ $n = on ]; then   # (a made-up computer: this one's own serial is the real YCode's there)
        curl -fsS -m 15 "https://$PLAT/.well-known/ycode-platform.json" > "$d/remote/platform.json" || { echo "phone-desk: no config from $PLAT"; exit 1; }
        chmod 600 "$d/remote/platform.json"
        local r; r=$(openssl rand -hex 4)
        serial=(YCODE_NPF_SERIAL="ycode-test-$r" YCODE_NPF_HW_INFO="test-b-$r|test-d-$r|test-m-$r")
    fi
    printf '[{"id":"mock","name":"Mock agent","command":"%s","args":["-I","%s/tests/mock_acp.py"]}]' "$PY" "$ROOT" > "$d/agents.json"
    echo "hello from the computer" > "$W/$n/files/hello.txt"
    mkdir -p "$W/$n/files/Pictures"
    echo "one" > "$W/$n/files/Pictures/one.txt"
    head -c 200000000 /dev/zero > "$W/$n/files/large.bin"
    printf '# hello-app\n' > "$W/$n/proj/hello-app/README.md"
    (cd "$W/$n/proj/hello-app" && git init -q && git add . && git -c user.email=t@t -c user.name=t commit -qm init)
    env ${serial[@]+"${serial[@]}"} YCODE_DATA_DIR="$d" YCODE_TRASH_DIR="$W/$n/trash" YCODE_IMPORT_HOME="$W/$n/importhome" YCODE_DESK_TEST_SOURCE=1 YREMOTE_NO_CLIP=1 YREMOTE_FILES_DIR="$W/$n/files" \
        YCODE_TRAY_TEST="$W/$n/tray.txt" YCODE_CORE_LINGER=3600 "$B/$APP" --core > "$W/$n/core.out" 2>&1 &
    [ $n != on ] || CORE_ON=$!
    for _ in $(seq 100); do [ -S "$d/run/core.sock" ] && [ -s "$d/run/core.token" ] && break; sleep 0.1; done
    printf 'hello t\nsendf CMD_ADD_PROJECT s1=%s\nexpect EV_PROJECT 10000\n' "$W/$n/proj/hello-app" | wire "$n" > /dev/null || { echo "phone-desk: the $n host did not start"; tail -5 "$W/$n/core.out"; exit 1; }
}
wire() { "$B/ycode_wireclient" --endpoint "$W/$1/data/run/core.sock" --token "$(cat "$W/$1/data/run/core.token")"; }
CORE_ON=
watch() {   # every device that comes to "view" may only look from then on; a folder "cut" made on "on" ends its desk agent once
    while sleep 0.3; do
        k=$("$PY" -I -c 'import json,sys
try: d = json.load(open(sys.argv[1]))
except Exception: sys.exit()
for v in d:
    if v.get("scope", 0) != 1: print(v["key"].replace("%", "%25").replace(" ", "%20"))' "$W/view/data/remote/devices.json" 2>/dev/null | head -1)
        ! rmdir "$W/on/files/cut" 2>/dev/null || pkill -KILL -P "$CORE_ON" -f -- --desk-agent
        [ -z "$k" ] || printf 'hello t\nsendf CMD_DEVICE i1=1 s1=%s i2=1\npause 200\n' "$k" | wire view > /dev/null
    done
}
HOSTS=${YCODE_DESK_HOSTS:-$W/hosts}
if [ -z "${YCODE_DESK_HOSTS:-}" ]; then
    host on $P true; host off $((P + 3)) false; host view $((P + 6)) true
    watch &
    for n in on:$P off:$((P + 3)) view:$((P + 6)); do
        echo "${n%%:*}: YCODE_DIRECT=127.0.0.1:${n##*:}:$(cat "$W/${n%%:*}/key")   files: $W/${n%%:*}/files   log: $W/${n%%:*}/data/desk/desk-agent.log"
    done > "$HOSTS"
    if [ -n "$PLAT" ]; then
        for _ in $(seq 300); do grep -q "on the platform" "$W/on/data/desk/desk-agent.log" 2>/dev/null && break; sleep 0.1; done
        # (no account there, so no share code: the pairing password in its place, taken the same way)
        N=; for _ in $(seq 50); do N=$(sed -n 's/.*"platform":"\([0-9a-f]*\)".*"number":"\([0-9]*\)".*/\1\/\2/p' "$W/on/data/remote/host-status.json" 2>/dev/null); [ -z "$N" ] || break; sleep 0.2; done
        C=$(openssl rand -hex 6 | tr a-f A-F)
        [ -n "$N" ] && env YCODE_DATA_DIR="$W/on/data" "$B/$APP" remote password "$C" > "$W/pair.log" 2>&1 || { echo "phone-desk: not on $PLAT"; tail -2 "$W/pair.log" "$W/on/data/remote-host.log"; exit 1; }
        L="ycode://pair/$N/$C?a=$PLAT"
        "$PY" -I -c 'import re,sys; f=sys.argv[1]; s=open(f).read(); open(f,"w").write(re.sub(r"(?m)^(on: YCODE_DIRECT=)\S+", lambda m: m.group(1)+sys.argv[2], s))' "$HOSTS" "$L"
    fi
    if [ "$WHAT" = hosts ]; then [ -z "$BLIND" ] || echo "blind: no picture" >> "$HOSTS"; cat "$HOSTS"; wait; fi
fi
direct() { sed -n "s/^$2: YCODE_DIRECT=\([^ ]*\).*/\1/p" "$HOSTS" | sed "s/^127\.0\.0\.1:/$1:/"; }
place() { sed -n "s/^$1:.* $2: \([^ ]*\).*/\1/p" "$HOSTS"; }
grep -q '^blind' "$HOSTS" && BLIND=1
status=0
check() { if [ "$2" = 0 ]; then echo "ok    phone-desk $WHAT: $1"; else echo "FAIL  phone-desk $WHAT: $1"; status=1; fi; }

if [ "$WHAT" = ios ]; then
    export TEST_RUNNER_YCODE_DESK_ON=$(direct 127.0.0.1 on) TEST_RUNNER_YCODE_DESK_OFF=$(direct 127.0.0.1 off) TEST_RUNNER_YCODE_DESK_VIEW=$(direct 127.0.0.1 view)
    export TEST_RUNNER_YCODE_DESK_FOLDER=$(place on files)
    [ -z "${YCODE_DESK_WIDE:-}" ] || export TEST_RUNNER_YCODE_DESK_WIDE=1
    R=$W/result.xcresult
    (cd "$ROOT/apps/ios" && xcodebuild test -project YCode.xcodeproj -scheme YCode -destination "${IOS_DEST:-platform=iOS Simulator,name=iPhone 17 Pro}" -derivedDataPath "$ROOT/build-client/dd" \
        -skipPackagePluginValidation -skipMacroValidation -collect-test-diagnostics never -only-testing:YCodeUITests/${ONLY:-DeskUITests} -resultBundlePath "$R") > "$W/ui.log" 2>&1
    rc=$?
    grep -E "Test Case .*(passed|failed)|error:" "$W/ui.log" | cut -c1-240
    [ -z "${SHOTS:-}" ] || { mkdir -p "$SHOTS"; xcrun xcresulttool export attachments --path "$R" --output-path "$W/shots" > /dev/null 2>&1 \
        && "$PY" -I -c 'import json,os,re,shutil,sys
for t in json.load(open(sys.argv[1] + "/manifest.json")):
    for a in t["attachments"]:
        n = re.sub(r"_\d+_[0-9A-F-]{36}", "", a["suggestedHumanReadableName"])
        if n.endswith(".png") and "Snapshot" not in n: shutil.copy(os.path.join(sys.argv[1], a["exportedFileName"]), os.path.join(sys.argv[2], n))' "$W/shots" "$SHOTS"; }
else
    # (gradle takes the app off the device when it is done: what the tests keep is in the device's Download)
    A=$ROOT/apps/android KEPT=/sdcard/Download/ycode-desk-shots
    R=$A/app/build/outputs/androidTest-results
    [ ! -d "$R" ] || find "$R" -name 'TEST-*.xml' -delete
    adb shell rm -rf $KEPT
    turns=$(adb shell settings get system accelerometer_rotation | tr -d '\r')
    G=-Pandroid.testInstrumentationRunnerArguments
    (cd "$A" && ${GRADLE:-./gradlew} --no-daemon :app:connectedDebugAndroidTest $G.class=best.yai.ycode.DeskTest${ONLY:+#$ONLY} \
        $G.YCODE_DESK_ON=$(direct 10.0.2.2 on) $G.YCODE_DESK_OFF=$(direct 10.0.2.2 off) $G.YCODE_DESK_VIEW=$(direct 10.0.2.2 view) \
        $G.YCODE_DESK_FOLDER="$(place on files)" ${BLIND:+$G.YCODE_DESK_BLIND=1} ${YCODE_DESK_WIDE:+$G.YCODE_DESK_WIDE=1}) > "$W/ui.log" 2>&1
    rc=$?
    [ $rc = 0 ] || grep -vE "^> Task|^$" "$W/ui.log" | tail -40 | cut -c1-300
    if [ -n "${ONLY:-}" ]; then "$PY" -I "$ROOT/tools/android-results.py" "$R" "$A/app/src/androidTest" --only "$ONLY"
    else "$PY" -I "$ROOT/tools/android-results.py" "$R" "$A/app/src/androidTest" --class DeskTest --may-skip $([ -n "$BLIND" ] && echo deskPicture || echo deskBlind); fi || rc=1
    [ -z "${SHOTS:-}" ] || { mkdir -p "$SHOTS"; adb pull $KEPT/. "$SHOTS" > /dev/null; }
    adb shell rm -rf $KEPT
    # upright again for what runs after: Android's home screen keeps how the last app lay beside how it lies itself, and turns
    # the next app so (the app is gone by the test's end: it is another one that has to be in front as it is turned back)
    if [ -n "${YCODE_DESK_WIDE:-}" ]; then
        adb shell 'am start -a android.settings.SETTINGS; sleep 2; cmd window user-rotation lock 0; sleep 1; input keyevent HOME' > /dev/null 2>&1
        [ "$turns" != 1 ] || adb shell cmd window user-rotation free > /dev/null
    fi
fi
[ $rc = 0 ]; check "the app's own tests" $?
[ -z "${ONLY:-}" ] || exit $status
[ -z "${YCODE_DESK_HOSTS:-}" ] || exit $status   # (what they were told is where they run)
L=$W/on/data/desk/desk-agent.log
if [ -z "$BLIND" ]; then
[ "$(grep -c "desk test: button 1 down" "$L")" -ge 1 ]; check "a tap on the pad clicked" $?
grep -q "desk test: \(key\|text\)" "$L"; check "what was typed came" $?
! grep -q "desk test:" "$W/view/data/desk/desk-agent.log"; check "a phone that may only view did nothing there" $?
fi
[ -d "$W/on/files/from the phone" ]; check "a folder made there" $?
[ "$WHAT" = ios ] && n=$(ls "$W/on/files/from the phone" | wc -l) || n=$(grep -c "sent from the phone" "$W/on/files/from the phone/note.txt")
[ "$n" -ge 1 ]; check "a file sent into it" $?
[ "$(cat "$W"/*/data/remote-host.log | grep -c "listening for direct")" = 3 ]; check "the computers' helpers lived through it" $?
[ $status = 0 ] || ! locked || echo "phone-desk: this computer's screen is locked now: what failed about files may be that"
[ $status = 0 ] || { KEEP=1; tail -4 "$W"/*/data/desk/desk-agent.log | cut -c1-200; }
[ $status = 0 ] && echo "phone-desk ok"
exit $status
