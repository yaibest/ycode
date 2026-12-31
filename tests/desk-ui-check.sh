#!/bin/bash
# The remote desktop in the window (plan 19 D4b): a host data folder (its remote host on 127.0.0.1, "allow the remote
# desktop" on, the desk agent's test picture) and a window (the self test YCODE_SELFTEST_DESK, the mock agent, a data
# folder of its own) that switches to it, opens the desktop and checks the page. Every data folder is a temporary one:
# never ~/.ycode. Usage: tests/desk-ui-check.sh [ycode build dir] [shots dir]
set -u
export YCODE_HIDDEN=${YCODE_HIDDEN:-1}   # nothing on this computer's screen (tests/run.sh, tests/offscreen.sh)
ROOT=$(cd "$(dirname "$0")/.." && pwd)
B=${1:-$ROOT/build}
BIN="$B/ycode"
W=$(mktemp -d "${TMPDIR:-/tmp}/ycdui.XXXXXX")
SHOTS=${2:-$W/shots}
mkdir -p "$W/host" "$W/win" "$W/proj" "$W/hproj" "$SHOTS" "$W/host/desk"
case "$W" in "$HOME/.ycode"*) echo "refusing: $W"; exit 2 ;; esac
PY=$(command -v python3)
for p in "$W/proj" "$W/hproj"; do (cd "$p" && echo "# demo" > README.md && git init -q && git add . && git -c user.email=t@t -c user.name=t commit -qm init); done
printf '[{"id":"mock","name":"Mock agent","command":"%s","args":["-I","%s/tests/mock_acp.py"]}]' "$PY" "$ROOT" > "$W/win/agents.json"
cp "$W/win/agents.json" "$W/host/"
if [ -n "${DESK_TARGET:-}" ]; then   # (another machine's host, set up there: "direct:<address>:<port>:<key>")
    out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$W/proj" YCODE_DATA_DIR="$W/win" YCODE_SHOT_DIR="$SHOTS" YCODE_NO_TRAY=1 YCODE_SELFTEST_DESK_NO_TERM=1 ${DESK_HOLD:+YCODE_SELFTEST_DESK_HOLD=$DESK_HOLD} \
          YCODE_SELFTEST_DESK="$DESK_TARGET" ${DESK_LAYOUT:+YCODE_SELFTEST_DESK_LAYOUT=$DESK_LAYOUT} "$BIN" 2>&1)
    grep "selftest: desk\|selftest: passed\|FAIL\|Sanitizer" <<<"$out" | head -12
    grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out" && { echo "desk-ui-check ok ($SHOTS)"; exit 0; }
    echo "$out" > "$W/win.log"; echo "desk-ui-check FAILED ($W/win.log)"; exit 1
fi
PORT=$((47600 + $$ % 300)); DPORT=$((PORT + 300))
printf '{"allow":true,"port":%d,"psk":"%s"}\n' "$DPORT" "$(openssl rand -hex 32)" > "$W/host/desk/desk.json"
chmod 600 "$W/host/desk/desk.json"
HENV=(YCODE_DATA_DIR="$W/host" YREMOTE_NO_CLIP=1 YCODE_DESK_TEST_SOURCE=1 YCODE_NO_TRAY=1 YCODE_CORE_LINGER=120 YCODE_AGENT=mock)
env "${HENV[@]}" "$BIN" remote enable --port $PORT --host 127.0.0.1 > "$W/enable.out" 2>&1
printf '#!/bin/sh\nexec env YCODE_DATA_DIR="%s" YREMOTE_NO_CLIP=1 YCODE_DESK_TEST_SOURCE=1 YCODE_NO_TRAY=1 YCODE_CORE_LINGER=120 "%s" --bridge\n' "$W/host" "$BIN" > "$W/ssh"
chmod +x "$W/ssh"
printf 'hello t\nsendf CMD_ADD_PROJECT s1=%s\nexpect EV_PROJECT 10000\n' "$W/hproj" | "$B/ycode_wireclient" --spawn "$W/ssh" > /dev/null 2>&1
KEY=$(env YCODE_DATA_DIR="$W/host" "$BIN" remote key)
cleanup() {   # the host's core, then its helper and its desk agent (they end when its pipes close; killed after 3 s)
    local pid kids
    pid=$(cat "$W/host/run/core.pid" 2>/dev/null) || return
    kids=$(pgrep -P "$pid")
    kill "$pid" 2>/dev/null
    for i in $(seq 30); do kill -0 $kids 2>/dev/null || break; sleep 0.1; done
    [ -n "$kids" ] && kill -9 $kids 2>/dev/null
    return 0
}
trap cleanup EXIT
for i in $(seq 100); do grep -q "desk agent: direct port" "$W/host/desk/desk-agent.log" 2>/dev/null && break; sleep 0.1; done
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$W/proj" YCODE_DATA_DIR="$W/win" YCODE_SHOT_DIR="$SHOTS" YCODE_NO_TRAY=1 \
      YCODE_SELFTEST_DESK="direct:127.0.0.1:$PORT:$KEY" ${YCODE_WINDOW:+YCODE_WINDOW=$YCODE_WINDOW} ${DESK_LAYOUT:+YCODE_SELFTEST_DESK_LAYOUT=$DESK_LAYOUT} "$BIN" 2>&1)
grep "selftest: desk\|selftest: passed\|FAIL\|Sanitizer" <<<"$out" | head -12
if grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out"; then echo "desk-ui-check ok ($SHOTS)"; exit 0; fi
echo "desk-ui-check FAILED (window log: $W/win.log)"; echo "$out" > "$W/win.log"; tail -3 "$W/host/desk/desk-agent.log"; exit 1
