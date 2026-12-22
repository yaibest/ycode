#!/bin/bash
# The remote desktop's host side (plan 19 D3, docs/design/remote/desktop.md): a core with "allow" on starts its desk
# agent (the test source, no screen); a client asks for a grant (CMD_DESK_OPEN -> EV_DESK); a viewer (YRemote's lab, its
# libyremote the same) connects to the agent with it and decodes pictures; the same grant again is refused; a VIEW
# grade's grant sees only; "allow" off ends the agent and refuses asks. POSIX only.
# Usage: tests/desk-check.sh [ycode build dir] [the lab: yremote-lab's path]
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd)
B=${1:-$ROOT/build}
LAB=${2:-$ROOT/../yremote/build-rel/yremote-lab}
[ -x "$LAB" ] || { echo "skip  desk: no yremote-lab ($LAB)"; exit 0; }
W=$(mktemp -d "${TMPDIR:-/tmp}/ycdesk.XXXXXX")
D=$W/data
mkdir -p "$D/desk"
PORT=${DESK_PORT:-47493}
PSK=$(openssl rand -hex 32)
printf '{"allow":true,"port":%d,"psk":"%s"}\n' "$PORT" "$PSK" > "$D/desk/desk.json"
chmod 600 "$D/desk/desk.json"
DPORT=$PORT
mkdir -p "$D/remote"
printf '{"enabled":true,"direct_port":%d,"direct_host":"127.0.0.1","psk":"%s"}\n' "$((DPORT - 1))" "$(openssl rand -hex 32)" > "$D/remote/host.json"
chmod 600 "$D/remote/host.json"   # (remote on: the desk agent runs only then)
env YCODE_DATA_DIR="$D" YCODE_DESK_TEST_SOURCE=1 YCODE_TRAY_TEST="$W/tray.txt" YCODE_CORE_LINGER=30 "$B/ycode" --core > "$W/core.out" 2>&1 &
CORE=$!
cleanup() { kill $CORE 2>/dev/null; }   # (its agent ends with it: its input closes)
trap cleanup EXIT
EP="$D/run/core.sock"
for i in $(seq 50); do [ -S "$EP" ] && [ -s "$D/run/core.token" ] && break; sleep 0.1; done
TOK=$(cat "$D/run/core.token")
WC="$B/ycode_wireclient"
status=0
sleep 1   # (the agent up: its node listening)
ask() {   # grade (full|view) -> the EV_DESK line
    printf 'hello desk-test\nsendf CMD_DESK_OPEN seq=7 i2=63 s2=tester\nexpect EV_DESK 8000\n' | "$WC" --endpoint "$EP" --token "$TOK" --bridge "$1" 2>&1 | grep "got EV_DESK"
}
field() { sed -n "s/.*\"$1\":\"\{0,1\}\([^\",}]*\).*/\1/p" <<<"$2"; }
view() { "$LAB" view --connect 127.0.0.1:$PORT --psk "$PSK" --seconds 4 --dir "$W/v" "$@" > "$W/v.log" 2>&1; }
decoded() { awk '/^view/ { d=$0; sub(/.*decoded /,"",d); last=d+0 } END { exit !(last>0) }' "$W/v.log"; }
check() { if [ "$2" = 0 ]; then echo "ok    desk: $1"; else echo "FAIL  desk: $1"; status=1; fi; }

g=$(ask full)
tok=$(field token "$g"); port=$(field port "$g"); psk=$(field psk "$g"); perms=$(field perms "$g")
[ ${#tok} = 64 ] && [ "$port" = "$PORT" ] && [ "$psk" = "$PSK" ] && [ "$perms" = 63 ]; check "a full client's grant (token, port, key, all permissions)" $?
view --grant "$tok"; decoded; check "the viewer with it decodes pictures" $?
view --grant "$tok"; ! decoded; check "the same grant again is refused" $?
view; ! decoded; check "no grant is refused" $?
g=$(ask view); [ "$(field perms "$g")" = 1 ]; check "a view client's grant sees only" $?
# the tray (in the core's process; its menu as text, YCODE_TRAY_TEST): the mark while viewed, "disconnect them all" from it
g=$(ask full); tok=$(field token "$g")
"$LAB" view --connect 127.0.0.1:$PORT --psk "$PSK" --grant "$tok" --seconds 10 --dir "$W/v3" > "$W/v3.log" 2>&1 &
VP=$!
for i in $(seq 60); do grep -q "being viewed\|正被" "$W/tray.txt" 2>/dev/null && break; sleep 0.1; done
grep -q "being viewed\|正被" "$W/tray.txt"; check "the tray's mark while viewed" $?
echo "9" > "$W/tray.txt.click"   # (ID_DESK_DROP: the label is the system language's)
for i in $(seq 60); do ! grep -q "being viewed\|正被" "$W/tray.txt" && break; sleep 0.1; done
! grep -q "being viewed\|正被" "$W/tray.txt" && grep -q "gone" "$D/desk/desk-agent.log"; check "the tray's disconnect ended it" $?
wait $VP 2>/dev/null
! grep -q "$tok" "$W/core.out" "$D/desk/desk-agent.log" 2>/dev/null; check "no token in the logs" $?
printf 'hello local\nsendf CMD_DESK i1=0 i2=0\nsend CMD_PING\nexpect EV_PONG 3000\n' | "$WC" --endpoint "$EP" --token "$TOK" > /dev/null 2>&1
sleep 1.5
r=$(printf 'hello x\nsendf CMD_DESK_OPEN seq=1\nexpecti EV_DESK 0 4000\n' | "$WC" --endpoint "$EP" --token "$TOK" --bridge full 2>&1)
grep -q "got EV_DESK i1=0" <<<"$r" && grep -q "the desk agent ended" "$W/core.out"; check "allow off: asks refused, the agent ended" $?
grep -q '"allow":false' "$D/desk/desk.json"; check "allow off written to desk.json" $?
[ $status = 0 ] && echo "desk-check ok"
exit $status
