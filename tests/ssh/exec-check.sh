#!/bin/bash
# An agent on the servers (plan 22 step 2; docs/servers.md) at the core's level: ycoded with a temporary data folder, the mock
# Claude (tests/mock_claude.py "ycode ops:") calling ycode's tools over its MCP service, a real sshd (tests/ssh/lab.sh).
# The four levels, one question a command, sudo's password, jobs, input, stopping, what is left running, the limits of
# who sees what, the record. In parts at once, a core each (PART=1..4: only that). Usage: tests/ssh/exec-check.sh [build dir] [a lab dir that is up]. No docker: skipped.
set -u
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
B=${1:-$ROOT/build}
W=$(mktemp -d "${TMPDIR:-/tmp}/ycexec.XXXXXX")
LAB=${2:-}
OWN=
if [ -z "$LAB" ]; then
    LAB=$W/lab; OWN=1
    "$ROOT/tests/ssh/lab.sh" up "$LAB"; r=$?
    [ $r = 77 ] && { echo "skip  servers, an agent: no docker"; rm -rf "$W"; exit 0; }
    [ $r = 0 ] || exit 1
fi
export PATH="$PATH:/usr/local/bin:/opt/homebrew/bin"
BOX=$(cat "$LAB/container")
if [ -z "${PART:-}" ]; then   # an account with the key whose sudo wants a password (once)
    "$ROOT/tests/ssh/lab.sh" mate "$LAB" || exit 1
    pids=
    for p in 1 2 3 4; do PART=$p "$0" "$B" "$LAB" > "$W/part$p" 2>&1 & pids="$pids $!"; done
    status=0
    for p in $pids; do wait "$p" || status=1; done
    cat "$W"/part?
    [ -n "$OWN" ] && "$ROOT/tests/ssh/lab.sh" down "$LAB"
    rm -rf "$W"
    exit $status
fi
D=$W/data; P=$W/proj; PW=lab-pw-1; PORT=$(cat "$LAB/port")
PY=$(command -v python3)
TAG=yx$$   # in every command that lasts: what is left of this run there
mkdir -p "$D" "$P" "$W/ssh" "$W/trash"
(cd "$P" && echo '# demo' > README.md && git init -q && git add . && git -c user.email=t@t -c user.name=t commit -qm init)
ssh-keyscan -p "$PORT" 127.0.0.1 2>/dev/null > "$W/ssh/known_hosts"
sed "s|UserKnownHostsFile .*|UserKnownHostsFile \"$W/ssh/known_hosts\"|" "$LAB/config" > "$W/ssh/config"
printf '[{"id":"mock-claude","name":"Mock Claude","command":"%s","args":["-I","%s/tests/mock_claude.py"],"driver":"claude"}]' "$PY" "$ROOT" > "$D/agents.json"
"$PY" -I - "$D/servers.json" "$PORT" "$LAB/id_ed25519" <<'P'
import json, sys
def s(i, name, user, level, **k):
    d = dict(id=i, name=name, alias="", user=user, host="127.0.0.1", port=int(sys.argv[2]), auth=2, key=sys.argv[3], group="", jump="", tag=0, level=level,
             sudo_ask=True, write_ask=True, own_ssh=0, note="", rules=[], projects=[1])
    d.update(k); return d
json.dump(dict(version=1, servers=[
    s("lvask001", "ask", "mate", 1, note="The app is in /srv/app."), s("lvread01", "read", "mate", 2), s("lvall001", "all", "ops", 3),
    s("lvprod01", "prod", "ops", 2, tag=2), s("lvoff001", "off", "ops", 0), s("lvother1", "other", "ops", 3, projects=[99]),
    s("lvown001", "own", "ops", 1, own_ssh=1, host="own.example.com")]), open(sys.argv[1], "w"))
P
env YCODE_DATA_DIR="$D" YCODE_TRASH_DIR="$W/trash" YCODE_WORKTREES_DIR="$W/wt" YCODE_SSH_CONFIG="$W/ssh/config" YCODE_CORE_LINGER=60 \
    YCODE_SSH_FOREGROUND="${FG:-3}" "$B/ycoded" --core > "$W/core.out" 2>&1 &
CORE=$!
cleanup() { kill "$CORE" 2>/dev/null; wait "$CORE" 2>/dev/null; [ -n "$OWN" ] && "$ROOT/tests/ssh/lab.sh" down "$LAB"; [ -n "${KEEP:-}" ] && echo "kept: $W" || rm -rf "$W"; }
trap cleanup EXIT
for i in $(seq 100); do [ -S "$D/run/core.sock" ] && [ -s "$D/run/core.token" ] && break; sleep 0.1; done
status=0
check() { if [ "$2" = 0 ]; then echo "ok    servers, an agent: $1"; else echo "FAIL  servers, an agent: $1"; status=1; [ -n "${3:-}" ] && cut -c1-900 <<<"$3" | tail -12; fi; }
wire() { "$B/ycode_wireclient" --endpoint "$D/run/core.sock" --token "$(cat "$D/run/core.token")" 2>&1; }
enc() { "$PY" -I -c 'import sys; print(sys.argv[1].replace("\n"," ").replace(" ","%20"))' "$1"; }
printf 'hello t\nsendf CMD_ADD_PROJECT s1=%s\nexpect EV_PROJECT 10000\n' "$P" | wire > /dev/null

# run <name> <config json or -> <ops json> < the steps while it goes: a conversation of its own; its answers in $R, the steps' output $OUT
N=0
run() {
    local name=$1 cfg=$2 ops=$3; N=$((N + 1)); F=ops-$N.json; R=
    OUT=$( { echo "hello t"; printf 'sendf CMD_NEW_THREAD project=1 s1=mock-claude s2=%s%s\n' "$(enc "ycode ops: $F $ops")" "$([ "$cfg" = - ] || echo " s4=$(enc "$cfg")")"
             echo "expect EV_THREAD 10000"; cat; } | wire); r=$?
    [ $r = 0 ] || check "$name (its steps)" 1 "$OUT"
    for i in $(seq 300); do [ -s "$D/$F" ] && break; [ -n "${NORESULT:-}" ] && break; sleep 0.1; done
    R=$(cat "$D/$F" 2>/dev/null)
}
# has <what> <python over r (the answers), t (their texts joined)>
has() { "$PY" -I -c '
import json, sys
r = json.loads(sys.argv[1] or "[]"); t = "\n".join(x.get("text", "") for x in r)
sys.exit(0 if (r and eval(sys.argv[2])) else 1)' "$R" "$2"; check "$1" $? "$R"; }
left() { docker exec "$BOX" sh -c "ps -eo args 2>/dev/null || ps" | grep -v "grep\|ps -eo" | grep -c -- "$1"; }

if [ $PART = 1 ]; then
run "hosts" - '[{"tool":"ssh_hosts"}]' <<<''
has "its tools are offered, the servers it may use listed with their notes, no address in it" 'len(r[0]["tools"]) == 6 and "- ask" in t and "/srv/app" in t and "- off" not in t and "- other" not in t and "127.0.0.1" not in t and "ops" not in t'

run "each time asked" - '[{"tool":"ssh_exec","ask":true,"args":{"host":"ask","command":"echo one; id -un","why":"To see who I am."}}]' <<E1
perm 10000 ask%20\$%20echo%20one
sendf CMD_PERMISSION thread=@ seq=@ s1=allow
noperm 1500
E1
has "level ask: the agent's own question answered with yes at once, one of ours, then it runs" 'r[1]["asked"] == "allow" and r[1]["asked_secs"] < 1 and "exit 0" in t and "one\nmate" in t'
grep -q '"command":"echo one; id -un"' <<<"$OUT" && grep -q '"why":"To see who I am."' <<<"$OUT" && grep -q '"login":"mate@127.0.0.1' <<<"$OUT"; check "... the request says the server, the command whole and the reason" $? "$OUT"

T1=$(sed -n 's/^perm thread=\([0-9]*\).*/\1/p' <<<"$OUT" | head -1)
run "refused" - '[{"tool":"ssh_exec","args":{"host":"ask","command":"touch /tmp/'$TAG'-no","why":"x"}}]' <<E1
perm 10000
sendf CMD_PERMISSION thread=@ seq=@ s1=deny
E1
has "refused: not run, and told so" '"The person refused this" in t'
[ "$(docker exec "$BOX" ls /tmp | grep -c "$TAG-no")" = 0 ]; check "... nothing was made there" $?

run "read" - '[{"tool":"ssh_exec","args":{"host":"read","command":"df -h /","why":"x"}},{"tool":"ssh_exec","args":{"host":"read","command":"df -h / | head -1","why":"x"}}]' <<E1
perm 10000 head
sendf CMD_PERMISSION thread=@ seq=@ s1=always
E1
has "level read: one that only reads runs at once, a pipe is asked about" 't.count("exit 0") == 2 and r[1]["secs"] < 10'
run "the rule" - '[{"tool":"ssh_exec","args":{"host":"read","command":"df -h / | head -1","why":"x"}},{"tool":"ssh_exec","args":{"host":"read","command":"df -h / | head -1","cwd":"/tmp","why":"x"}}]' <<E1
perm 10000 /tmp
sendf CMD_PERMISSION thread=@ seq=@ s1=deny
E1
has "always: that very command runs at once from now on; in another folder it is asked again" '"exit 0" in r[1]["text"] and "refused" in r[2]["text"]'

run "all" - '[{"tool":"ssh_exec","args":{"host":"all","command":"cd /tmp && echo $((40+2))","why":"x"}},{"tool":"ssh_exec","args":{"host":"all","command":"exit 7","why":"x"}},{"tool":"ssh_exec","args":{"host":"all","command":"pwd","cwd":"/no/such","why":"x"}}]' <<E1
noperm 4000
E1
has "level all: nothing asked; its exit status said; a folder that is not there" '"42" in r[1]["text"] and "exit 7" in r[2]["text"] and "exit 0" not in r[3]["text"]'
fi
if [ $PART = 2 ]; then
run "production" - '[{"tool":"ssh_exec","args":{"host":"prod","command":"echo x > /dev/null","why":"x"}}]' <<E1
perm 10000 prod
sendf CMD_PERMISSION thread=@ seq=@ s1=allow
E1
! grep -q "core-srv-allow-always" <<<"$OUT"; check "production: no \"always\" to choose" $? "$OUT"
run "hidden" - '[{"tool":"ssh_exec","args":{"host":"off","command":"id","why":"x"}},{"tool":"ssh_exec","args":{"host":"other","command":"id","why":"x"}},{"tool":"ssh_wait","args":{"job":1}}]' <<E1
noperm 1500
E1
has "a server not given, one of another project, another conversation's job: as if there were none" 't.count("no such server") == 2 and "no such job" in t'

run "not here" - '[{"tool":"ssh_exec","args":{"host":"ask","command":"id","why":"x"}},{"tool":"ssh_exec","args":{"host":"ask","command":"id","why":"x"}}]' <<E1
perm 10000
sendf CMD_PERMISSION thread=@ seq=@ s1=off
noperm 1500
E1
has "\"not in this conversation\": the next one finds no such server" '"may not use that server" in r[1]["text"] and "no such server" in r[2]["text"]'

run "its child" - '[{"tool":"ssh_exec","args":{"host":"ask","command":"id","why":"x"}},{"tool":"start_thread","args":{"task":"ycode ops: child.json [{\"tool\":\"ssh_hosts\"},{\"tool\":\"ssh_exec\",\"args\":{\"host\":\"ask\",\"command\":\"id\",\"why\":\"x\"}}]"}}]' <<E1
perm 10000
sendf CMD_PERMISSION thread=@ seq=@ s1=off
noperm 6000
E1
for i in $(seq 200); do [ -s "$D/child.json" ] && break; sleep 0.1; done
R=$(cat "$D/child.json" 2>/dev/null)
has "a conversation it starts sees no more than it does" '"- all" in r[1]["text"] and "- ask" not in r[1]["text"] and "no such server" in r[2]["text"]'

run "auto" '{"_auto":"1"}' '[{"tool":"ssh_exec","args":{"host":"ask","command":"id -un","why":"x"}}]' <<E1
perm 10000
pause 1500
sendf CMD_PERMISSION thread=@ seq=@ s1=allow
E1
has "\"YCode answers for me\" does not answer it" 'r[1]["secs"] > 1.4 and "mate" in t'
run "plan mode" '{"mode":"plan"}' '[{"tool":"ssh_exec","args":{"host":"all","command":"touch /tmp/x","why":"x"}},{"tool":"ssh_exec","args":{"host":"all","command":"uptime","why":"x"}}]' <<E1
noperm 3000
E1
has "a conversation that only reads: only what reads runs, level all or not" '"only reads" in r[1]["text"] and "exit 0" in r[2]["text"]'
fi
if [ $PART = 3 ]; then
run "sudo" - '[{"tool":"ssh_exec","args":{"host":"ask","command":"id -un; echo in: $(timeout 1 cat)","sudo":true,"why":"x"}},{"tool":"ssh_exec","args":{"host":"ask","command":"id -un","sudo":true,"why":"x"}}]' <<E1
perm 10000 sudo
sendf CMD_PERMISSION thread=@ seq=@ s1=allow
ask 15000 5
sendf CMD_SRV_ANSWER seq=ask i1=1 i2=0 s1=not-it-9
ask 15000 5
sendf CMD_SRV_ANSWER seq=ask i1=1 i2=1 s1=$PW
perm 15000 sudo
sendf CMD_PERMISSION thread=@ seq=@ s1=allow
none EV_SRV_ASK 3000
E1
has "sudo: a wrong password asked again, then root; kept for the next one; the command does not read it" 'r[1]["text"].count("root") == 1 and "\nin:\n" in r[1]["text"] and "root" in r[2]["text"] and "'$PW'" not in t and "not-it" not in t'
! grep -q "core-srv-allow-always" <<<"$OUT"; check "... no \"always\" for sudo" $? "$OUT"
run "sudo refused" - '[{"tool":"ssh_exec","args":{"host":"ask","command":"id -un","sudo":true,"why":"x"}}]' <<E1
perm 10000 sudo
sendf CMD_PERMISSION thread=@ seq=@ s1=allow
ask 15000 5
sendf CMD_SRV_ANSWER seq=ask i1=0
E1
has "... not given: not run, said so (another conversation: asked anew)" '"password was not given" in t and "root" not in t'

run "a job" - '[{"tool":"ssh_exec","args":{"host":"all","command":"echo '$TAG'-a; sleep 5; echo done; read x; echo got $x","why":"x"}},{"tool":"ssh_wait","args":{"job":"$job","timeout_seconds":3}},{"tool":"ssh_input","args":{"job":"$job","text":"hello\n"}},{"tool":"ssh_wait","args":{"job":1000}}]' <<E1
noperm 8000
E1
has "one that lasts goes on as a job; ssh_wait has only what is new; its input" '"Still running" in r[1]["text"] and "'$TAG'-a" in r[1]["text"].split("-----")[-1] and "'$TAG'-a" not in r[2]["text"].split("-----")[-1] and "done" in r[2]["text"] and "Sent" in r[3]["text"]'
fi
if [ $PART = 4 ]; then
run "stopped by itself" - '[{"tool":"ssh_exec","args":{"host":"all","command":"sleep 4'$$' & (setsid sleep 4'$$'1 &) ; trap \"\" TERM; echo '$TAG'; sleep 4'$$'","why":"x"}},{"tool":"ssh_stop","args":{"job":"$job"}}]' <<E1
noperm 6000
E1
has "ssh_stop: stopped, and nothing left in its group" '"Stopped" in r[2]["text"]'
[ "$(left "sleep 4$$\$")" = 0 ]; check "... none of it runs there" $? "$(docker exec "$BOX" ps -eo args | grep sleep)"
docker exec "$BOX" pkill -f "sleep 4${$}1" 2>/dev/null
NORESULT=1 run "stop" - '[{"tool":"ssh_exec","timeout":60,"args":{"host":"all","command":"echo '$TAG'; sleep 5'$$'","why":"x"}}]' <<E1
pause 2000
sendf CMD_CANCEL thread=@
pause 4000
E1
[ "$(left "sleep 5$$\$")" = 0 ]; check "the person's stop: the command there ends too" $? "$OUT"

run "four at a time" - '[{"tool":"ssh_exec","bg":true,"args":{"host":"all","command":"sleep 2; date +%s","why":"x"}},{"tool":"ssh_exec","bg":true,"args":{"host":"all","command":"sleep 2; date +%s","why":"x"}},{"tool":"ssh_exec","bg":true,"args":{"host":"all","command":"sleep 2; date +%s","why":"x"}},{"tool":"ssh_exec","bg":true,"args":{"host":"all","command":"sleep 2; date +%s","why":"x"}},{"tool":"ssh_exec","bg":true,"args":{"host":"all","command":"date +%s","why":"x"}}]' <<E1
noperm 6000
E1
has "four at a time on a server, the fifth waits its turn" 't.count("exit 0") == 5 and max(x["secs"] for x in r[1:5]) < 8 and r[5]["secs"] > 0.8'

run "much" - '[{"tool":"ssh_exec","args":{"host":"all","command":"seq 1 60000; echo THE-END","why":"x"}},{"tool":"ssh_output","args":{"job":"$job","offset":0}},{"tool":"ssh_output","args":{"job":"$job","offset":100000}},{"tool":"ssh_exec","args":{"host":"all","command":"printf \"\\033[2J\\033]0;x\\007\\377\\000ok\"","why":"x"}}]' <<E1
noperm 5000
E1
has "a long output: its start and end, the rest by ssh_output; no escape reaches the agent" 'len(r[1]["text"]) < 60000 and "\n1\n2\n" in r[1]["text"] and "THE-END" in r[1]["text"] and "\n1\n2\n" in r[2]["text"] and len(r[3]["text"]) > 30000 and "\x1b" not in t and "\x07" not in t and "ok" in r[4]["text"]'
run "bad" - '[{"tool":"ssh_exec","args":{"host":"all","why":"x"}},{"tool":"ssh_exec","args":{"host":"all","command":"echo '"'\\u001b[8mhid\\u202eden'"'; '"$(printf 'x%.0s' $(seq 17000))"'","why":"x"}},{"tool":"ssh_exec","args":{"host":"ask","command":"echo \u001b[8mhid\u202eden","why":"x"}}]' <<E1
perm 10000 hid
sendf CMD_PERMISSION thread=@ seq=@ s1=deny
E1
has "none, or one too long: refused" '"needed" in r[1]["text"] and "too long" in r[2]["text"]'
grep -q '\\\\x1b\[8mhid<U+202E>den' <<<"$OUT"; check "what would hide in a command is written out in the request" $? "$OUT"

run "its own ssh" - '[{"tool":"Bash","own":true,"ask":true,"args":{"command":"ssh root@own.example.com uptime"}},{"tool":"Bash","own":true,"args":{"command":"scp a ops@127.0.0.1:/tmp"}}]' <<E1
pause 2500
E1
has "its own ssh to a server set to refuse it: refused, with the reason" 'r[1]["asked"] == "deny" and "ssh_exec" in r[1]["said"]'
fi
# the record: every one of them, who let it, after the conversations are gone
if [ $PART = 1 ]; then
printf 'hello t\nsendf CMD_DELETE_THREAD thread='"$T1"'\nexpect EV_THREAD_GONE 5000\npause 500\nsub srvlog server=lvask001\nexpectres srvlog 5000 echo%%20one\nsub srvlog status=4\nexpectres srvlog 5000 "status":4\n' | wire > "$W/log.txt"
check "the record has them after the conversation is deleted, the refused ones too" $? "$(cat "$W/log.txt")"
fi
! grep -D skip -rq -- "$PW\|not-it-9" "$D" "$W/core.out"; check "no password in the data folder or the log" $? "$(grep -D skip -rl -- "$PW\|not-it-9" "$D" "$W/core.out")"
! grep -q "ERROR: AddressSanitizer\|runtime error" "$W/core.out"; check "no memory error" $? "$(grep -A12 "ERROR: Addr\|runtime error" "$W/core.out")"
exit $status
