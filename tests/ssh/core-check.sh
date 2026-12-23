#!/bin/bash
# The servers' core (plan 22 step 1; docs/servers.md) against a real sshd: ycoded with a temporary data folder and
# configuration, driven by ycode_wireclient. Adding, importing, the questions (fingerprint, password), a wrong password,
# cancelling, a changed host key, the record; and that no password is found anywhere it was not typed.
# Usage: tests/ssh/core-check.sh [build dir] [a lab dir of tests/ssh/lab.sh that is up]. No docker: skipped.
set -u
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
B=${1:-$ROOT/build}
W=$(mktemp -d "${TMPDIR:-/tmp}/ycsrv.XXXXXX")
LAB=${2:-}
OWN=
if [ -z "$LAB" ]; then
    LAB=$W/lab; OWN=1
    "$ROOT/tests/ssh/lab.sh" up "$LAB"; r=$?
    [ $r = 77 ] && { echo "skip  servers: no docker"; rm -rf "$W"; exit 0; }
    [ $r = 0 ] || exit 1
fi
D=$W/data
mkdir -p "$D"
mkdir "$W/ssh"
PW=lab-pw-1
KNOWN=$W/ssh/known_hosts
: > "$KNOWN"
sed "s|UserKnownHostsFile .*|UserKnownHostsFile \"$KNOWN\"|" "$LAB/config" > "$W/ssh/config"
PORT=$(cat "$LAB/port")
start() {
    env YCODE_DATA_DIR="$D" YCODE_SSH_CONFIG="$W/ssh/config" YCODE_CORE_LINGER=60 "$B/ycoded" --core >> "$W/core.out" 2>&1 &
    CORE=$!
    for i in $(seq 100); do [ -S "$D/run/core.sock" ] && [ -s "$D/run/core.token" ] && break; sleep 0.1; done
}
cleanup() { kill "$CORE" 2>/dev/null; [ -n "$OWN" ] && "$ROOT/tests/ssh/lab.sh" down "$LAB"; [ -n "${KEEP:-}" ] && echo "kept: $W" || rm -rf "$W"; }
trap cleanup EXIT
start
status=0
n=0
# t <what> [the grade] < script: ok when the script runs through; $OUT its output
t() {
    n=$((n + 1))
    OUT=$( { echo "hello srv-test"; cat; } | "$B/ycode_wireclient" --endpoint "$D/run/core.sock" --token "$(cat "$D/run/core.token")" ${2:+--bridge $2} 2>&1)
    r=$?
    printf '%s\n' "== $1" "$OUT" >> "$W/all.txt"
    if [ $r = 0 ]; then echo "ok    servers: $1"; else echo "FAIL  servers: $1"; echo "$OUT" | cut -c1-600 | tail -4; status=1; fi
}
check() { if [ "$2" = 0 ]; then echo "ok    servers: $1"; else echo "FAIL  servers: $1"; status=1; fi; }

t "added by hand, listed" <<E1
sub servers
sendf CMD_SRV i1=1 s1={"id":"labdev01","name":"lab%20dev","host":"127.0.0.1","port":$PORT,"user":"dev","auth":1,"group":"lab"}
expectres servers 4000 lab%20dev
E1
t "a host that is an option is refused" <<E1
sendf CMD_SRV i1=1 s1={"id":"badhost1","host":"-oProxyCommand=x"}
expect EV_TOAST 3000 core-srv-bad-host
E1
t "the configuration's names, one looked up" <<E1
sub sshconf
expectres sshconf 5000 lab-keyonly
sub sshaddr lab-ops
expectres sshaddr 8000 ops@127.0.0.1:$PORT
E1
t "a login: the fingerprint asked, the password asked (kept), who and which system" <<E1
sub server labdev01
expectres server 4000 labdev01
sendf CMD_SRV i1=4 s1=labdev01
ask 15000 3
sendf CMD_SRV_ANSWER seq=ask i1=1 s1=yes
ask 15000 1
sendf CMD_SRV_ANSWER seq=ask i1=1 i2=1 s1=$PW
expectres server 20000 "state":2
E1
grep -q '"who":"dev"' <<<"$OUT" && grep -q '"sudo":2' <<<"$OUT" && grep -q '"os":"Linux' <<<"$OUT" && grep -q '"keyprint":"ED25519 SHA256:' <<<"$OUT"; check "... dev, Linux, sudo asks" $?
grep -q "ssh-ed25519" "$KNOWN"; check "... its key is in known_hosts" $?
t "again: nothing asked (known, and the password in memory)" <<E1
sub server labdev01
sendf CMD_SRV i1=4 s1=labdev01
expectres server 15000 "state":1
expectres server 15000 "state":2
E1
! grep -q "^asked" <<<"$OUT"; check "... no question" $?
t "the password forgotten: asked again; a wrong one: again said so; cancelled" <<E1
sub server labdev01
sendf CMD_SRV i1=6 s1=labdev01
expectres server 3000 "password":false
sendf CMD_SRV i1=4 s1=labdev01
ask 15000 1
sendf CMD_SRV_ANSWER seq=ask i1=1 i2=1 s1=not-it-9
ask 15000 1
sendf CMD_SRV_ANSWER seq=ask i1=0
expectres server 15000 "state":0
E1
grep '^ask' <<<"$OUT" | tail -1 | grep -q '"again":true'; check "... the second question says the first answer was wrong" $?
grep '^res server' <<<"$OUT" | tail -1 | grep -q '"password":false'; check "... the wrong one is not kept" $?
t "stopped while it asks" <<E1
sub server labdev01
sendf CMD_SRV i1=4 s1=labdev01
ask 15000 1
sendf CMD_SRV i1=5 s1=labdev01
expect EV_SRV_ASK 5000
expectres server 15000 "state":0
E1
t "a client that only views may not" view <<E1
sendf CMD_SRV i1=2 s1=labdev01
sendf CMD_SRV i1=4 s1=labdev01
none EV_SRV_ASK 1500
E1
t "imported from the configuration, reached by its key" <<E1
sub servers
sendf CMD_SRV i1=3 s1=["lab-ops","lab-keyonly","lab-nope"] s2=imported
expectres servers 4000 lab-nope
E1
grep -q labdev01 <<<"$OUT"; check "... the viewer deleted nothing" $?
OPS=$(grep -o '"id":"[a-z0-9]*","name":"lab-ops"' <<<"$OUT" | tail -1 | cut -d'"' -f4)
NOPE=$(grep -o '"id":"[a-z0-9]*","name":"lab-nope"' <<<"$OUT" | tail -1 | cut -d'"' -f4)
t "... the alias's login works without a question, sudo free" <<E1
sub server $OPS
sendf CMD_SRV i1=4 s1=$OPS
expectres server 20000 "sudo":3
E1
t "through a jump server" <<E1
sendf CMD_SRV i1=1 s1={"id":"labjump1","name":"behind","host":"127.0.0.1","port":22,"user":"keyonly","jump":"$OPS"}
sub server labjump1
sendf CMD_SRV i1=4 s1=labjump1
ask 20000 3
sendf CMD_SRV_ANSWER seq=ask i1=1 s1=yes
expectres server 20000 "who":"keyonly"
E1
t "a jump server in use is not deleted" <<E1
sendf CMD_SRV i1=2 s1=$OPS
expect EV_TOAST 3000 core-srv-jump-used
E1
# the host key changed
cp "$KNOWN" "$W/known.good"
ssh-keygen -q -t ed25519 -N '' -f "$W/ssh/other"
printf '[127.0.0.1]:%s %s\n' "$PORT" "$(cut -d' ' -f1,2 "$W/ssh/other.pub")" > "$KNOWN"
t "a changed host key: refused, nothing asked" <<E1
sub server labdev01
sendf CMD_SRV i1=4 s1=labdev01
expectres server 15000 "state":3
E1
! grep -q "^asked" <<<"$OUT" && grep '^res server' <<<"$OUT" | tail -1 | grep -q '"why":3,.*"print":"SHA256:'; check "... said so, with the new fingerprint" $?
cp "$W/known.good" "$KNOWN"
t "the record: newest first" <<E1
sub srvlog
expectres srvlog 4000 lab-ops
sub srvlog server=labdev01%1fstatus=3
expectres srvlog 4000 "status":3
E1
t "deleted" <<E1
sub servers
sendf CMD_SRV i1=2 s1=$NOPE
sendf CMD_SRV i1=2 s1=labjump1
sendf CMD_SRV i1=2 s1=$OPS
pause 300
sub servers
expectres servers 4000 labdev01
E1
# restarted: the servers are there, the password is not
t "the core quits" <<E1
send CMD_QUIT
pause 300
E1
for i in $(seq 50); do kill -0 "$CORE" 2>/dev/null || break; sleep 0.1; done
kill "$CORE" 2>/dev/null; wait "$CORE" 2>/dev/null
start
t "after a restart: the servers there, no password" <<E1
sub servers
expectres servers 5000 labdev01
E1
grep '^res' <<<"$OUT" | tail -1 | grep -q '"password":false' && ! grep -q '"password":true' <<<"$OUT"; check "... none kept" $?
! grep -D skip -rq -- "$PW" "$D" "$W/core.out" && ! grep -q -- "$PW" "$W/all.txt"; check "the password is in no file, log or resource" $?
! grep -D skip -rq -- "not-it-9" "$D" "$W/core.out" "$W/all.txt"; check "... the wrong one neither" $?
[ "$(stat -f %Lp "$D/servers.json" 2>/dev/null || stat -c %a "$D/servers.json")" = 600 ]; check "servers.json is the person's only" $?
! grep -q "ERROR: AddressSanitizer\|runtime error" "$W/core.out"; check "no memory error" $?
exit $status
