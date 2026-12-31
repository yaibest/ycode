#!/bin/bash
# The remote desktop's host side (plan 19 D3, docs/design/remote/desktop.md): a core with "allow" on starts its desk
# agent (the test source, no screen); a client asks for a grant (CMD_DESK_OPEN -> EV_DESK); a viewer (YRemote's lab, its
# libyremote the same) connects to the agent with it and decodes pictures; the same grant again is refused; a VIEW
# grade's grant sees only; the files are in a grant only when they are named; the phones' library asks the same way
# (ycode_clientcheck desk, client/desk.c); "allow" off ends the agent and refuses asks. POSIX only.
# Usage: tests/desk-check.sh [ycode build dir] [the lab: yremote-lab's path]
set -u
export YCODE_HIDDEN=${YCODE_HIDDEN:-1}   # nothing on this computer's screen (tests/run.sh, tests/offscreen.sh)
ROOT=$(cd "$(dirname "$0")/.." && pwd)
B=${1:-$ROOT/build}
LAB=${2:-$ROOT/../yremote/build-rel/yremote-lab}
[ -x "$LAB" ] || [ -n "${2:-}" ] || LAB=$ROOT/../../../yremote/build-rel/yremote-lab   # (from a worktree: beside the main checkout)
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
RKEY=$(openssl rand -hex 32)
printf '{"enabled":true,"direct_port":%d,"direct_host":"127.0.0.1","psk":"%s"}\n' "$((DPORT - 1))" "$RKEY" > "$D/remote/host.json"
chmod 600 "$D/remote/host.json"   # (remote on: the desk agent runs only then)
env YCODE_DATA_DIR="$D" YREMOTE_NO_CLIP=1 YREMOTE_FILES_DIR="$W/recv" YCODE_DESK_TEST_SOURCE=1 YREMOTE_TEST_OPEN_SLOW=150 YCODE_TRAY_TEST="$W/tray.txt" YCODE_CORE_LINGER=30 "$B/ycode" --core > "$W/core.out" 2>&1 &
CORE=$!
cleanup() { kill $CORE 2>/dev/null; }   # (its agent ends with it: its input closes)
trap cleanup EXIT
EP="$D/run/core.sock"
for i in $(seq 50); do [ -S "$EP" ] && [ -s "$D/run/core.token" ] && break; sleep 0.1; done
TOK=$(cat "$D/run/core.token")
WC="$B/ycode_wireclient"
status=0
sleep 1   # (the agent up: its node listening)
ask() {   # grade (full|view), the permissions (63) -> the EV_DESK line
    printf 'hello desk-test\nsendf CMD_DESK_OPEN seq=7 i2=%s s2=tester\nexpect EV_DESK 8000\n' "${2:-63}" | "$WC" --endpoint "$EP" --token "$TOK" --bridge "$1" 2>&1 | grep "got EV_DESK"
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
g=$(ask full); tok=$(field token "$g")   # (a file goes through `ycode --user-host`, started by the agent)
head -c 300000 /dev/urandom > "$W/up.bin"
view --grant "$tok" --send "$W/up.bin"
# (while this computer's screen is locked nobody is there for it, and it is refused: that is looked for then. macOS: the session's own word for it)
locked() { ioreg -n Root -d1 -a 2>/dev/null | grep -A1 CGSSessionScreenIsLocked | grep -q "<true/>"; }
if locked && grep -q "file out FAILED up.bin .*: locked" "$W/v.log"; then [ ! -e "$W/recv/up.bin" ]; check "a file sent to it is refused: this computer's screen is locked" $?
else cmp -s "$W/up.bin" "$W/recv/up.bin"; check "a file sent to it arrives (the user's process)" $?; fi
# a folder listed: the viewer asks as soon as the channel is there, before the agent has written down whose it is (YREMOTE_TEST_OPEN_SLOW
# makes that take 150 ms, for all of this check); what it asked was dropped once, and it waited for good
if ! locked; then
    mkdir -p "$W/some" && touch "$W/some/a" "$W/some/b" "$W/some/c"
    view --grant "$(field token "$(ask full 127)")" --fs-list "$W/some"
    grep -q "listed 3 entries" "$W/v.log"; check "a folder is listed, asked for in the first moment" $?
fi
g=$(ask view); [ "$(field perms "$g")" = 1 ]; check "a view client's grant sees only" $?
# the files (64): only when named, never to a view grade; everything else a grant has never (256, ports; 128, terminals)
[ "$(field perms "$(ask full 0)")" = 63 ]; check "an ask that names nothing gets no files" $?
[ "$(field perms "$(ask full 65)")" = 65 ] && [ "$(field perms "$(ask full 257)")" = 257 ] && [ "$(field perms "$(ask full 511)")" = 383 ]; check "the files and the ports when they are named, nothing past them" $?
[ "$(field perms "$(ask view 383)")" = 1 ]; check "a view client gets no files and no ports" $?
# the phones' library: over the core's own remote port, its answer what yremote-kit takes
phone() { "$B/ycode_clientcheck" desk 127.0.0.1 $((DPORT - 1)) "$RKEY" "$W/phone-$1" "$1" 2>&1 | grep "^desk"; }
if [ -x "$B/ycode_clientcheck" ]; then
    p=$(phone screen); tok=$(sed -n 's/.*token[\\":]*\([0-9a-f]\{64\}\).*/\1/p' <<<"$p")
    grep -q '"host":"127.0.0.1"' <<<"$p" && grep -q 'perms[\\":]*127' <<<"$p" && ! grep -q twice <<<"$p"; check "the phones' library gets one for the picture, once" $?
    view --grant "$tok"; decoded; check "... a viewer with it decodes pictures" $?
    grep -q 'perms[\\":]*65' <<<"$(phone files)"; check "... and one for the files only" $?
    ! grep -rq "$tok" "$W/phone-screen"; check "... nothing of it kept on the phone" $?
fi
# the tray (in the core's process; its menu as text, YCODE_TRAY_TEST): the mark while viewed, "disconnect them all" from it
for i in $(seq 100); do ! grep -q "being viewed\|正被" "$W/tray.txt" 2>/dev/null && break; sleep 0.1; done   # (the last viewer's mark gone first: else the click comes before the new one is in)
g=$(ask full); tok=$(field token "$g")
"$LAB" view --connect 127.0.0.1:$PORT --psk "$PSK" --grant "$tok" --seconds 10 --dir "$W/v3" > "$W/v3.log" 2>&1 &
VP=$!
for i in $(seq 60); do grep -q "being viewed\|正被" "$W/tray.txt" 2>/dev/null && break; sleep 0.1; done
grep -q "being viewed\|正被" "$W/tray.txt"; check "the tray's mark while viewed" $?
# (ID_DESK_DROP: the label is the system language's. Put there whole: the tray looks every 50 ms and takes the file away, and one it finds empty, not written yet, is a click lost)
echo "9" > "$W/click" && mv "$W/click" "$W/tray.txt.click"
for i in $(seq 200); do ! grep -q "being viewed\|正被" "$W/tray.txt" && break; sleep 0.1; done
! grep -q "being viewed\|正被" "$W/tray.txt" && grep -q "gone: this computer's person ended it" "$D/desk/desk-agent.log"; check "the tray's disconnect ended it" $?   # (not its own 10 s)
wait $VP 2>/dev/null
# a device revoked: the desk's key made anew, the sessions going on end, the old key gets nobody in; "allow" as it was
g=$(ask full); tok=$(field token "$g")
"$LAB" view --connect 127.0.0.1:$PORT --psk "$PSK" --grant "$tok" --seconds 7 --dir "$W/v4" > "$W/v4.log" 2>&1 &
VP=$!
sleep 2.5
dev=SHA256:test-device   # (every --bridge client of the wire client is this one)
printf 'hello local\nsendf CMD_DEVICE i1=2 s1=%s\nsend CMD_PING\nexpect EV_PONG 3000\n' "$dev" | "$WC" --endpoint "$EP" --token "$TOK" > /dev/null 2>&1
wait $VP 2>/dev/null
new=$(sed -n 's/.*"psk":"\([0-9a-f]*\)".*/\1/p' "$D/desk/desk.json")
[ -n "$dev" ] && [ ${#new} = 64 ] && [ "$new" != "$PSK" ] && grep -q "\"allow\":true,\"port\":$PORT," "$D/desk/desk.json"; check "a device revoked: a new key in desk.json, the rest as it was" $?
n=$(grep '^view .*decoded' "$W/v4.log" | sed 's/.*decoded //' | cut -d' ' -f1 | tail -2 | uniq | wc -l); decoded_max=$(grep '^view .*decoded' "$W/v4.log" | tail -1 | sed 's/.*decoded //' | cut -d' ' -f1)
[ "$n" -eq 1 ] && [ "${decoded_max:-0}" -gt 0 ]; check "... the session going on ended ($decoded_max pictures before)" $?
! ask full | grep -q token; check "... it gets no grant any more" $?
printf 'hello local\nsendf CMD_DEVICE i1=3 s1=%s\nsend CMD_PING\nexpect EV_PONG 3000\n' "$dev" | "$WC" --endpoint "$EP" --token "$TOK" > /dev/null 2>&1   # (forgotten: another device now)
for i in $(seq 16); do g=$(ask full); grep -q token <<<"$g" && break; sleep 0.5; done   # (the agent starting again)
[ "$(field psk "$g")" = "$new" ]; check "... the next grant carries the new key" $?
view --grant "$(field token "$g")"; ! decoded; check "... the old key gets nobody in" $?
PSK=$new; g=$(ask full); view --grant "$(field token "$g")"; decoded; check "... the new one does" $?
! grep -q "$tok" "$W/core.out"  "$D/desk/desk-agent.log" 2>/dev/null; check "no token in the logs" $?
printf 'hello local\nsendf CMD_DESK i1=0 i2=0\nsend CMD_PING\nexpect EV_PONG 3000\n' | "$WC" --endpoint "$EP" --token "$TOK" > /dev/null 2>&1
sleep 1.5
r=$(printf 'hello x\nsendf CMD_DESK_OPEN seq=1\nexpecti EV_DESK 0 4000\n' | "$WC" --endpoint "$EP" --token "$TOK" --bridge full 2>&1)
grep -q "got EV_DESK i1=0" <<<"$r" && grep -q "the desk agent ended" "$W/core.out"; check "allow off: asks refused, the agent ended" $?
[ ! -x "$B/ycode_clientcheck" ] || [ "$(phone screen)" = "desk no: ycc-desk-off" ]; check "... the phones' library says why" $?
grep -q '"allow":false' "$D/desk/desk.json"; check "allow off written to desk.json" $?
[ $status = 0 ] && echo "desk-check ok"
exit $status
