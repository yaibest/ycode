#!/bin/bash
# The remote desktop through a platform (plan 19 D3), on this machine and a real platform (default the test platform
# ycc.yai.best; it makes a test device there, a number of its own for this run's folder): a core whose remote host is
# on that platform fetches the "yremote" model config for its desk node, the agent enrols, a client's grant carries the
# number and a pairing code, YRemote's lab viewer gets in by them and decodes; once nobody watches (60 s after the
# grant) the code is retired and the pairing forgotten: the same code and token are refused. Not in tests/run.sh (the
# network, about 90 s; RELAYS=1: the viewer through the relay only). Each run leaves two devices of no account on the
# platform (the host, its desk node; their numbers said at the end) (it has no way to delete one: removed by hand from its state.json). Usage: tests/desk-platform-check.sh [platform address] [ycode build dir] [yremote-lab]
set -u
export YCODE_HIDDEN=${YCODE_HIDDEN:-1}   # nothing on this computer's screen (tests/run.sh, tests/offscreen.sh)
ROOT=$(cd "$(dirname "$0")/.." && pwd)
P=${1:-ycc.yai.best}
B=${2:-$ROOT/build}
LAB=${3:-$ROOT/../yremote/build-rel/yremote-lab}
[ -x "$LAB" ] || [ -n "${3:-}" ] || LAB=$ROOT/../../../yremote/build-rel/yremote-lab   # (from a worktree: beside the main checkout)
W=$(mktemp -d "${TMPDIR:-/tmp}/ycdeskp.XXXXXX"); D=$W/data
mkdir -p "$D/desk" "$D/remote"
# (a made-up computer: this one's own serial is the real YCode's, online there: refused as a clone, again and again)
R=$(openssl rand -hex 4); export YCODE_NPF_SERIAL="ycode-test-$R" YCODE_NPF_HW_INFO="test-b-$R|test-d-$R|test-m-$R"
curl -fsS -m 15 "https://$P/.well-known/ycode-platform.json" > "$D/remote/platform.json" || { echo "FAIL  desk-platform: no config from $P"; exit 1; }
curl -fsS -m 15 "https://$P/.well-known/ycode-platform.json?model=yremote" > "$W/yremote.json" || { echo "FAIL  desk-platform: no yremote model at $P"; exit 1; }
printf '{"allow":true,"port":47495,"psk":"%s"}\n' "$(openssl rand -hex 32)" > "$D/desk/desk.json"
chmod 600 "$D/desk/desk.json" "$D/remote/platform.json"
DPORT=47495
mkdir -p "$D/remote"
printf '{"enabled":true,"direct_port":%d,"direct_host":"127.0.0.1","psk":"%s"}\n' "$((DPORT - 1))" "$(openssl rand -hex 32)" > "$D/remote/host.json"
chmod 600 "$D/remote/host.json"   # (remote on: the desk agent runs only then)
env YCODE_DATA_DIR="$D" YCODE_DESK_TEST_SOURCE=1 YCODE_NO_TRAY=1 YCODE_CORE_LINGER=300 "$B/ycode" --core > "$W/core.out" 2>&1 &
CORE=$!
trap 'kill $CORE 2>/dev/null' EXIT   # (its agent ends with it: its input closes)
for i in $(seq 300); do grep -q "on the platform" "$D/desk/desk-agent.log" 2>/dev/null && break; sleep 0.1; done
sleep 6   # (enrolled, online)
g=$(printf 'hello t\nsendf CMD_DESK_OPEN seq=3 i2=63 s2=tester\nexpect EV_DESK 15000\n' | "$B/ycode_wireclient" --endpoint "$D/run/core.sock" --token "$(cat "$D/run/core.token")" --bridge full 2>&1 | grep "got EV_DESK")
f() { sed -n "s/.*\"$1\":\"\{0,1\}\([^\",}]*\).*/\1/p" <<<"$g"; }
num=$(f number); code=$(f code); tok=$(f token)
status=0
[ -n "$num" ] && [ -n "$code" ] && [ ${#tok} = 64 ] && echo "ok    desk-platform: a grant with a number ($num) and a code" || { echo "FAIL  desk-platform: no number or code in the grant"; status=1; }
"$LAB" view --platform "$W/yremote.json" --number "$num" --code "$code" --grant "$tok" --seconds 8 --dir "$W/v" ${RELAYS:+--relays-only} > "$W/v.log" 2>&1
path=$(awk '/^view/ && $3 != "-" { p=$3 } END { print p }' "$W/v.log")
awk '/^view/ { d=$0; sub(/.*decoded /,"",d); last=d+0 } END { exit !(last>0) }' "$W/v.log" && echo "ok    desk-platform: the viewer decodes (path $path)" || { echo "FAIL  desk-platform: nothing decoded"; status=1; }
# the platform knows claim_new (CONTRACT.md 4b): this host is in no account, so it says so ("unsupported_type": an older one)
printf '{"op":"claim_desk","number":"%s"}' "$num" > "$D/remote/requests/check.tmp" && mv "$D/remote/requests/check.tmp" "$D/remote/requests/check.req"
for i in $(seq 100); do [ -s "$D/remote/requests/check.out" ] && break; sleep 0.1; done
grep -q unauthenticated "$D/remote/requests/check.out" && echo "ok    desk-platform: claim_new is there (a host without an account: unauthenticated)" || { echo "FAIL  desk-platform: claim_new: $(cat "$D/remote/requests/check.out" 2>/dev/null)"; status=1; }
sleep 63
"$LAB" view --platform "$W/yremote.json" --number "$num" --code "$code" --grant "$tok" --seconds 6 --dir "$W/v2" > "$W/v2.log" 2>&1
awk '/^view/ { d=$0; sub(/.*decoded /,"",d); last=d+0 } END { exit !(last==0) }' "$W/v2.log" && echo "ok    desk-platform: the code and token again are refused" || { echo "FAIL  desk-platform: let in again"; status=1; }
echo "devices left on $P: $num $(sed -n 's/.*"number":"\([0-9]*\)".*/\1/p' "$D/remote/host-status.json")"
[ $status = 0 ] && echo "desk-platform-check ok"
exit $status
