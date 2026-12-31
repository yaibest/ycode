#!/bin/bash
# The remote desktop on a platform account (plan 19, the desk node in its computer's account), against a platform of its
# own on loopback (ycode-platform's binary, dev TLS; never the official one): a host on it, logged in, its desk agent
# (the test picture) enrols a second number; the core gets it a claim code and it joins the account, marked as the
# host's desk node. A window (the self test YCODE_SELFTEST_DESK) pairs with the host, opens the desktop through the
# relay only with a share code, the relayed bytes are the account's under "yremote"; the agent killed, the session is
# back by itself with a new grant. Temporary folders only, about 60 s; not in tests/run.sh (as the other desk scripts).
# Usage: tests/desk-account-check.sh [ycode build dir] [shots dir]
# On a real platform instead (after it was updated; the user agrees first; an account of its own, removed by hand after):
#   DESK_PLATFORM=ycc.yai.best DESK_LOGIN=... DESK_PASSWORD=... DESK_STATE="a command that prints its state.json"
set -u
export YCODE_HIDDEN=${YCODE_HIDDEN:-1}   # nothing on this computer's screen (tests/run.sh, tests/offscreen.sh)
ROOT=$(cd "$(dirname "$0")/.." && pwd)
B=${1:-$ROOT/build}; BIN="$B/ycode"
PBIN=${YCODE_PLATFORM_BIN:-$ROOT/../ycode-platform/bin/ycode-platform}
[ -x "$PBIN" ] || [ -n "${YCODE_PLATFORM_BIN:-}" ] || PBIN=$ROOT/../../../ycode-platform/bin/ycode-platform   # (from a worktree: beside the main checkout)
export YCP_PROBE_UDP=127.0.0.1:0   # (the platform's second probe port, a free one: its default, 3479, is one port for all, and it does not start without it)
REAL=${DESK_PLATFORM:-}
[ -n "$REAL" ] || [ -x "$PBIN" ] || { echo "skip  desk-account: no platform binary ($PBIN)"; exit 0; }
W=$(mktemp -d "${TMPDIR:-/tmp}/ycdacc.XXXXXX")
SHOTS=${2:-$W/shots}
mkdir -p "$W/pd" "$W/host/desk" "$W/win" "$W/proj" "$W/hproj" "$SHOTS"
PY=$(command -v python3)
if [ -n "$REAL" ]; then   # (a made-up computer: this one's own serial is the real YCode's, online there: refused as a clone)
    R=$(openssl rand -hex 4); export YCODE_NPF_SERIAL="ycode-test-$R" YCODE_NPF_HW_INFO="test-b-$R|test-d-$R|test-m-$R"
fi
status=0
ok() { echo "ok    desk-account: $1"; }
bad() { echo "FAIL  desk-account: $1"; status=1; }
wait_for() { local n=$1; shift; for i in $(seq $((n * 5))); do "$@" && return 0; sleep 0.2; done; return 1; }
PP=$((19000 + $$ % 900)); PU=$((PP + 1000)); PORT=$((PP + 2000)); DPORT=$((PP + 3000))
if [ -z "$REAL" ]; then
"$PBIN" init --data "$W/pd" --public 127.0.0.1 --port $PP --udp-port $PU --name "Test platform" > /dev/null 2>&1
"$PBIN" account add --data "$W/pd" --login me@example.com --password secret123 --name Me > /dev/null 2>&1
"$PBIN" serve --data "$W/pd" --listen 127.0.0.1:$PP --public 127.0.0.1 --port $PP --udp-port $PU --dev-tls > "$W/serve.log" 2>&1 &
PSV=$!
fi
cleanup() {   # the host's core, then its helper and its desk agent (they end when its pipes close; killed after 3 s)
    local pid kids
    pid=$(cat "$W/host/run/core.pid" 2>/dev/null)
    if [ -n "$pid" ]; then
        kids=$(pgrep -P "$pid"); kill "$pid" 2>/dev/null
        for i in $(seq 30); do kill -0 $kids 2>/dev/null || break; sleep 0.1; done
        [ -n "$kids" ] && kill -9 $kids 2>/dev/null
    fi
    [ -n "${WATCH:-}" ] && kill "$WATCH" 2>/dev/null
    [ -n "${PSV:-}" ] && kill $PSV 2>/dev/null
    return 0
}
trap cleanup EXIT
if [ -n "$REAL" ]; then curl -fsS -m 15 "https://$REAL/.well-known/ycode-platform.json" > "$W/config.json" || { bad "no config from $REAL"; exit 1; }
else
    # (the core would fetch the yremote model's from the platform's https address: a dev certificate this system does not trust. The first serve makes that part: asked until it is there)
    configs() { "$PBIN" config --data "$W/pd" > "$W/config.json" 2>/dev/null && "$PBIN" config --data "$W/pd" --model yremote > "$W/host/desk/platform.json" 2>/dev/null && [ -s "$W/config.json" ] && [ -s "$W/host/desk/platform.json" ]; }
    wait_for 30 configs || { bad "its platform is not up"; tail -n 5 "$W/serve.log"; exit 1; }
fi
state() { if [ -n "$REAL" ]; then sleep 1; eval "$DESK_STATE" > "$W/pd/state.json"; fi; }   # (the platform's state.json here)
for p in "$W/proj" "$W/hproj"; do (cd "$p" && echo "# demo" > README.md && git init -q && git add . && git -c user.email=t@t -c user.name=t commit -qm init); done
printf '[{"id":"mock","name":"Mock agent","command":"%s","args":["-I","%s/tests/mock_acp.py"]}]' "$PY" "$ROOT" > "$W/win/agents.json"
cp "$W/win/agents.json" "$W/host/"
printf '{"allow":true,"port":%d,"psk":"%s"}\n' "$DPORT" "$(openssl rand -hex 32)" > "$W/host/desk/desk.json"
chmod 600 "$W/host/desk/"*.json
hostcmd() { env YCODE_DATA_DIR="$W/host" YCODE_DESK_TEST_SOURCE=1 YCODE_NO_TRAY=1 YCODE_CORE_LINGER=180 YCODE_AGENT=mock "$BIN" "$@"; }
hostcmd remote platform import "$W/config.json" > "$W/host.out" 2>&1
hostcmd remote enable --port $PORT --host 127.0.0.1 >> "$W/host.out" 2>&1
printf '#!/bin/sh\nexec env YCODE_DATA_DIR="%s" YCODE_DESK_TEST_SOURCE=1 YCODE_NO_TRAY=1 YCODE_CORE_LINGER=180 "%s" --bridge\n' "$W/host" "$BIN" > "$W/ssh"
chmod +x "$W/ssh"
printf 'hello t\nsendf CMD_ADD_PROJECT s1=%s\nexpect EV_PROJECT 10000\n' "$W/hproj" | "$B/ycode_wireclient" --spawn "$W/ssh" > /dev/null 2>&1
hostcmd remote login "${DESK_LOGIN:-me@example.com}" "${DESK_PASSWORD:-secret123}" >> "$W/host.out" 2>&1
# what the platform keeps of this host's desk node: "<number> <owner> <of>", "- - -" none
desk_rec() {
    state
    "$PY" -I -c '
import json, sys
try: st = json.load(open(sys.argv[1]))
except Exception: st = {}
r = next((r for r in (st.get("nodes") or {}).values() if r.get("kind") == "desk" and str(r.get("of")) == sys.argv[2]), None)
print(r["number"], r.get("owner") or "-", r.get("of")) if r else print("- - -")' "$W/pd/state.json" "$(hnum)"
}
claimed() { [ "$(desk_rec | cut -d' ' -f2)" != - ]; }
hnum() { sed -n 's/.*"number":"\([0-9]*\)".*/\1/p' "$W/host/remote/host-status.json" 2>/dev/null; }
if wait_for 40 claimed; then
    read -r num owner of <<<"$(desk_rec)"
    [ "$of" = "$(hnum)" ] && ok "the desk node $num joined the account of its computer $of" || bad "the desk node's computer ($of, not $(hnum))"
else
    bad "the desk node never joined the account ($W)"
    tail -n 4 "$W/host/desk/desk-agent.log" "$W/host/remote-host.log" "$W/host/core.log" 2>/dev/null
    exit 1
fi
if grep -qE '[2-9A-HJKMNP-Z]{4}-[2-9A-HJKMNP-Z]{4}-[2-9A-HJKMNP-Z]{4}' "$W"/host/desk/*.log "$W"/host/*.log; then bad "a claim code in a log"; else ok "no claim code in the logs"; fi
LINK=$(hostcmd remote pair --uses 1 2>&1 | grep -o 'ycode://pair/[^ ]*' | head -1)
( for i in $(seq 600); do [ -f "$W/drop" ] && break; sleep 0.2; done   # the agent killed once the window says so
  [ -f "$W/drop" ] && pkill -9 -P "$(cat "$W/host/run/core.pid")" -f -- --desk-agent ) &
WATCH=$!
out=$(env YCODE_AGENT=mock YCODE_SELFTEST="$W/proj" YCODE_DATA_DIR="$W/win" YCODE_SHOT_DIR="$SHOTS" YCODE_NO_TRAY=1 YCODE_TRACE_DESK=1 YREMOTE_RELAYS_ONLY=1 \
      YCODE_SELFTEST_PLATFORM="$W/config.json" YCODE_SELFTEST_DESK="$LINK" YCODE_SELFTEST_DESK_DROP="$W/drop" "$BIN" 2>&1)
echo "$out" > "$W/win.log"
grep "selftest: desk\|trace: desk grant\|trace: desk slot" <<<"$out" | head -14
grep -q "trace: desk grant slot=-1 number=$num code=1" <<<"$out" && ok "the grant names its number and a code" || bad "the grant's number and code"
grep -q "selftest: desk live=[1-9]" <<<"$out" && ok "the desktop live, through the relay only" || bad "never live"
grep -q "selftest: desk again live=[1-9]" <<<"$out" && ok "the agent killed: live again by itself" || bad "not back by itself"
grep -q "selftest: passed" <<<"$out" && ! grep -q Sanitizer <<<"$out" && ok "the window's self test" || bad "the window's self test ($W/win.log)"
[ -n "$REAL" ] || grep -q -- "-> $num (pake, share code)" "$W/serve.log" && ok "got in by a share code" || bad "not by a share code"
billed() {   # the account's relayed bytes of the yremote model
    state
    "$PY" -I -c '
import json, sys
def look(v):
    if isinstance(v, dict):
        m = v.get("by_model")
        if isinstance(m, dict) and m.get("yremote", 0) > 0: print(m["yremote"]); sys.exit(0)
        for x in v.values(): look(x)
    elif isinstance(v, list):
        for x in v: look(x)
st = json.load(open(sys.argv[1]))
look({k: (v.get(sys.argv[2], {}) if isinstance(v, dict) and sys.argv[2] in v else {}) for k, v in st.items()}); sys.exit(1)' "$W/pd/state.json" "$owner" 2>/dev/null
}
wait_for 15 billed > "$W/billed" && ok "its relayed bytes are the account's, under yremote ($(tail -1 "$W/billed"))" || bad "nothing billed to the account under yremote"
# the settings page on the host itself: the state row's words (a shot to look at)
env YCODE_LINK=socket YCODE_CORE_WAIT=60 YCODE_AGENT=mock YCODE_SELFTEST="$W/hproj" YCODE_DATA_DIR="$W/host" YCODE_SHOT_DIR="$SHOTS" YCODE_NO_TRAY=1 YCODE_SELFTEST_REMOTEPAGE=desk "$BIN" 2>&1 | grep -q "selftest: passed" \
    && ok "the settings page (shot remote-page-desk)" || bad "the settings page"
[ $status = 0 ] && echo "desk-account-check ok ($SHOTS)" || echo "desk-account-check FAILED ($W)"
exit $status
