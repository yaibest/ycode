#!/bin/bash
# The remote desktop's host side in its window (plan 19 D5): a window on a data folder of its own whose core (its own
# process: the desk agent runs only beside one) allows the remote desktop (the test picture); the self test
# YCODE_SELFTEST_DESKHOST shows the settings' group, then waits; here a grant is asked of that core and YRemote's lab
# views with it; the window shows it in the status bar, its menu, and "disconnect all" ends it. Temporary folders only.
# Usage: tests/desk-host-check.sh [ycode build dir] [shots dir] [yremote-lab]
set -u
export YCODE_HIDDEN=${YCODE_HIDDEN:-1}   # nothing on this computer's screen (tests/run.sh, tests/offscreen.sh)
ROOT=$(cd "$(dirname "$0")/.." && pwd)
B=${1:-$ROOT/build}
BIN="$B/ycode"
LAB=${3:-$ROOT/../yremote/build-rel/yremote-lab}
[ -x "$LAB" ] || [ -n "${3:-}" ] || LAB=$ROOT/../../../yremote/build-rel/yremote-lab   # (from a worktree: beside the main checkout)
[ -x "$LAB" ] || { echo "skip  desk-host: no yremote-lab"; exit 0; }
W=$(mktemp -d "${TMPDIR:-/tmp}/ycdh.XXXXXX")
SHOTS=${2:-$W/shots}
mkdir -p "$W/win/desk" "$W/proj" "$SHOTS"
PY=$(command -v python3)
(cd "$W/proj" && echo "# demo" > README.md && git init -q && git add . && git -c user.email=t@t -c user.name=t commit -qm init)
printf '[{"id":"mock","name":"Mock agent","command":"%s","args":["-I","%s/tests/mock_acp.py"]}]' "$PY" "$ROOT" > "$W/win/agents.json"
DPORT=$((48300 + $$ % 300)); PSK=$(openssl rand -hex 32)
printf '{"allow":true,"port":%d,"psk":"%s"}\n' "$DPORT" "$PSK" > "$W/win/desk/desk.json"; chmod 600 "$W/win/desk/desk.json"
mkdir -p "$W/win/remote"
printf '{"enabled":true,"direct_port":%d,"direct_host":"127.0.0.1","psk":"%s"}\n' "$((DPORT - 1))" "$(openssl rand -hex 32)" > "$W/win/remote/host.json"
chmod 600 "$W/win/remote/host.json"   # (remote on: the desk agent runs only then)
cleanup() {
    local pid kids
    pid=$(cat "$W/win/run/core.pid" 2>/dev/null) || return 0
    kids=$(pgrep -P "$pid"); kill "$pid" 2>/dev/null
    for i in $(seq 30); do kill -0 $kids 2>/dev/null || break; sleep 0.1; done
    [ -n "$kids" ] && kill -9 $kids 2>/dev/null
    return 0
}
trap cleanup EXIT
env YCODE_AGENT=mock YCODE_SELFTEST="$W/proj" YCODE_DATA_DIR="$W/win" YCODE_SHOT_DIR="$SHOTS" YCODE_NO_TRAY=1 YCODE_LINK=socket YCODE_CORE_WAIT=60 \
    YREMOTE_NO_CLIP=1 YCODE_DESK_TEST_SOURCE=1 YCODE_SELFTEST_DESKHOST=1 "$BIN" > "$W/win.log" 2>&1 &
WIN=$!
for i in $(seq 300); do grep -q "selftest: deskhost waiting" "$W/win.log" && break; sleep 0.1; done
for i in $(seq 100); do grep -q "desk agent: direct port" "$W/win/desk/desk-agent.log" 2>/dev/null && break; sleep 0.1; done
g=$(printf 'hello t\nsendf CMD_DESK_OPEN seq=3 i2=63 s2=lab\nexpect EV_DESK 8000\n' | "$B/ycode_wireclient" --endpoint "$W/win/run/core.sock" --token "$(cat "$W/win/run/core.token")" --bridge full 2>&1 | grep "got EV_DESK")
tok=$(sed -n 's/.*"token":"\([0-9a-f]*\)".*/\1/p' <<<"$g")
"$LAB" view --connect 127.0.0.1:$DPORT --psk "$PSK" --grant "$tok" --seconds 20 --dir "$W/v" > "$W/v.log" 2>&1 &
wait $WIN
grep "selftest: deskhost\|selftest: passed\|FAIL\|Sanitizer" "$W/win.log" | head -8
if grep -q "selftest: passed" "$W/win.log" && ! grep -q Sanitizer "$W/win.log"; then echo "desk-host-check ok ($SHOTS)"; exit 0; fi
echo "desk-host-check FAILED ($W/win.log)"; exit 1
