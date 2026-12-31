#!/bin/bash
# A remote desktop's service installed by an older version (docs/remote.md "服务模式"): it has no pipe for the platform's
# config, the core says so in RK_DESK ("service_old") and the settings ask to install it again. A stand-in plays the
# service's two pipes (sockets here: YCODE_DESK_TEST_SERVICE): none (the service is down), both, the platform's missing
# for a moment only, the grants' alone (an older version: one that lets only the looking when it is asked for the files,
# libyremote before 0.2.0), gone again, and last the real one (`ycode --service`, not
# installed). POSIX only: Windows by hand (docs/remote.md). Temporary folders only, about 40 s.
# SHOTS=dir: the settings' page in a window too, in both languages and a small window (desk-old-<lang>.png).
# Usage: tests/desk-old-service-check.sh [ycode build dir]
set -u
export YCODE_HIDDEN=${YCODE_HIDDEN:-1}   # nothing on this computer's screen (tests/run.sh, tests/offscreen.sh)
ROOT=$(cd "$(dirname "$0")/.." && pwd)
B=${1:-$ROOT/build}; BIN="$B/ycode"
W=$(mktemp -d /tmp/ycdold.XXXXXX)   # (short: a socket's path has 103 bytes)
D=$W/data; S=$W/svc
mkdir -p "$D/desk" "$D/remote" "$S" "$W/proj"
status=0
check() { if [ "$2" = 0 ]; then echo "ok    desk-old-service: $1"; else echo "FAIL  desk-old-service: $1"; status=1; fi; }
wait_for() { local n=$1; shift; for i in $(seq $((n * 5))); do "$@" && return 0; sleep 0.2; done; return 1; }
PORT=$((27000 + $$ % 900)); SPORT=$((PORT + 1000))
printf '{"allow":true,"port":%d,"psk":"%s"}\n' $SPORT "$(openssl rand -hex 32)" > "$D/desk/desk.json"
printf '{"enabled":true,"direct_port":%d,"direct_host":"127.0.0.1","psk":"%s"}\n' $PORT "$(openssl rand -hex 32)" > "$D/remote/host.json"
echo $SPORT > "$S/port"; chmod 600 "$D"/*/*.json
CORE=; SVC=; FAKE=; WIN=
cleanup() { for p in $WIN $CORE $SVC $FAKE; do kill $p 2>/dev/null; done; sleep 0.5; [ -f "$D/run/core.pid" ] && kill "$(cat "$D/run/core.pid")" 2>/dev/null; }
trap cleanup EXIT
cat > "$W/fake.py" <<'PY'
import json, os, select, socket, sys, time
d, late = sys.argv[1], float(sys.argv[2])   # late: seconds after the first caller until the platform's pipe is there; -1 never
def listen(n):
    p = d + "/" + n
    if os.path.exists(p): os.unlink(p)
    s = socket.socket(socket.AF_UNIX); s.bind(p); s.listen(8); return s
if os.path.exists(d + "/ycode-desk-platform"): os.unlink(d + "/ycode-desk-platform")
ls = [listen("ycode-desk-platform")] if late == 0 else []
ls.append(listen("ycode-desk-grants"))
at, held = None, []
while True:
    r, _, _ = select.select(ls + held, [], [], 0.05)
    for s in r:
        if s in ls: held.append(s.accept()[0]); at = at or time.time(); continue
        got = s.recv(65536)
        if not got: held.remove(s); continue
        for l in got.splitlines():
            m = json.loads(l)
            if m.get("msg") == "ask":
                p = m["perms"]
                s.sendall((json.dumps({"msg": "give", "id": m["id"], "ok": True, "token": "ab" * 32, "perms": 1 if p > 63 else p, "ttl": 60, "port": 9, "psk": "cd" * 32}) + "\n").encode())
    if late > 0 and at and time.time() - at >= late: ls.append(listen("ycode-desk-platform")); late = 0
PY
fake() { python3 -I "$W/fake.py" "$S" "$1" & FAKE=$!; }
unfake() { kill $FAKE; wait $FAKE 2>/dev/null; FAKE=; rm -f "$S"/ycode-desk-*; }
env YCODE_DATA_DIR="$D" YCODE_DESK_TEST_SERVICE="$S" YCODE_NO_TRAY=1 YCODE_CORE_LINGER=120 "$BIN" --core > "$W/core" 2>&1 & CORE=$!
old_is() { printf 'hello t\nsub desk\nexpectres desk 1500 "service_old":%s\n' "$1" | "$B/ycode_wireclient" --endpoint "$D/run/core.sock" --token "$(cat "$D/run/core.token")" --bridge full > /dev/null 2>&1; }
is_old() { old_is true; }
not_old() { old_is false; }
reached() { [ "$(grep -c "session process reached" "$W/core")" -ge "$1" ]; }

wait_for 10 test -S "$D/run/core.sock"; sleep 4
not_old; check "the service down: not called old" $?
fake 0; wait_for 5 reached 1; sleep 4
not_old; check "both pipes: not old" $?
unfake; fake 1.6; wait_for 6 reached 2; sleep 4
not_old; check "the platform's pipe missing for a moment: not old" $?
unfake; fake -1; wait_for 6 reached 3
wait_for 6 is_old; check "the grants' pipe alone: an older version's" $?
grant() { printf 'hello t\nsendf CMD_DESK_OPEN seq=7 i2=%s s2=t\nexpect EV_DESK 5000\n' "$1" | "$B/ycode_wireclient" --endpoint "$D/run/core.sock" --token "$(cat "$D/run/core.token")" --bridge full 2>&1 | grep "got EV_DESK"; }
perms_are() { printf 'hello t\nsub desk\nexpectres desk 1500 "perms":%s\n' "$1" | "$B/ycode_wireclient" --endpoint "$D/run/core.sock" --token "$(cat "$D/run/core.token")" --bridge full > /dev/null 2>&1; }
perms_are 383; check "... what it can let not known yet" $?
grep -q '"perms": *63' <<<"$(grant 127)"; check "... asked for the picture and the files: the picture whole, not only looking" $?
perms_are 63; check "... known from then on" $?
grep -q "core-desk-files-old" <<<"$(grant 65)"; check "... asked for the files: says to install it again" $?
grep -q "core-desk-ports-old" <<<"$(grant 257)"; check "... asked for the ports: the same, of them" $?
unfake; sleep 1
is_old; check "... that one down: still so" $?
if [ -n "${SHOTS:-}" ]; then
    mkdir -p "$SHOTS"; fake -1
    kill $CORE; wait $CORE 2>/dev/null
    (cd "$W/proj" && echo "# demo" > README.md && git init -q && git add . && git -c user.email=t@t -c user.name=t commit -qm init)
    printf '[{"id":"mock","name":"Mock agent","command":"%s","args":["-I","%s/tests/mock_acp.py"]}]' "$(command -v python3)" "$ROOT" > "$D/agents.json"
    for l in zh-CN en-US; do
        mkdir -p "$W/shots-$l"
        env YCODE_LANG=$l YCODE_WINDOW=900x700 YCODE_AGENT=mock YCODE_SELFTEST="$W/proj" YCODE_DATA_DIR="$D" YCODE_SHOT_DIR="$W/shots-$l" YCODE_NO_TRAY=1 \
            YCODE_LINK=socket YCODE_CORE_WAIT=60 YCODE_DESK_TEST_SERVICE="$S" YCODE_SELFTEST_DESKHOST=old "$BIN" > "$W/win-$l" 2>&1 & WIN=$!
        wait_for 30 grep -q "deskhost waiting" "$W/win-$l"; check "the settings' page ($l)" $?
        kill $WIN; wait $WIN 2>/dev/null; WIN=
        kill "$(cat "$D/run/core.pid")" 2>/dev/null; sleep 1
        cp "$W/shots-$l"/deskhost-settings-end.png "$SHOTS/desk-old-$l.png"
    done
    unfake
    env YCODE_DATA_DIR="$D" YCODE_DESK_TEST_SERVICE="$S" YCODE_NO_TRAY=1 YCODE_CORE_LINGER=120 "$BIN" --core >> "$W/core" 2>&1 & CORE=$!
    fake -1; wait_for 10 is_old; unfake
fi
env YREMOTE_SERVICE_DIR="$S" YCODE_DESK_TEST_SOURCE=1 YREMOTE_NO_CLIP=1 "$BIN" --service > "$W/svc.out" 2>&1 & SVC=$!
wait_for 15 not_old; check "this version's in its place: not old any more" $?
grep -q "Sanitizer" "$W"/core "$W"/svc.out && { echo "FAIL  desk-old-service: a sanitizer's report"; status=1; }
[ $status = 0 ] && { echo "desk-old-service-check ok"; cleanup; rm -rf "$W"; } || echo "logs: $W"
exit $status
