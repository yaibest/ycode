#!/bin/bash
# The files and the ports of a remote environment, whole, with no window (docs/remote.md "文件和端口"): tests/toolsclient.c
# (the window's own engine) against a real core and its `--tools-host`, over the SSH bridge (a fake ssh) and over the
# remote host's helper's way (CMD_BRIDGE). Usage: tests/tools-check.sh [the program: build/ycode, build/ycoded]; about 20 s.
# Everything in a temporary folder; its core ends by itself.
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN="${1:-$ROOT/build/ycode}"
TC="${YCODE_TOOLSCLIENT:-$ROOT/build/ycode_toolsclient}"
PY="${PYTHON:-python3}"
W="$(mktemp -d "${TMPDIR:-/tmp}/ycode-tools.XXXXXX")"
fail=0
SRV=
clean() { [ -n "$SRV" ] && kill "$SRV" 2>/dev/null; wait 2>/dev/null; [ "$fail" = 0 ] && rm -rf "$W" || echo "      kept: $W"; }
trap clean EXIT
ok() { echo "ok    tools: $1"; }
bad() { echo "FAIL  tools: $1"; sed 's/^/      /' <<<"$2" | tail -12; fail=1; }

export YCODE_DATA_DIR="$W/data" YCODE_TRASH_DIR="$W/trash" YCODE_CORE_LINGER=5 YCODE_NO_TRAY=1 HOME="$W/home"
mkdir -p "$W/data" "$W/trash" "$W/home/Downloads" "$W/here/proj/sub/深" "$W/there" "$W/back" "$W/web"
printf '#!/bin/sh\necho "Welcome (motd)"\nexec "%s" --bridge\n' "$BIN" > "$W/fakessh"; chmod +x "$W/fakessh"
head -c 30000000 /dev/urandom > "$W/here/proj/sub/big.bin"
head -c 300000 /dev/urandom > "$W/here/proj/a b.bin"
: > "$W/here/proj/sub/深/空.txt"
for i in $(seq 1 300); do echo "file $i" > "$W/here/proj/sub/f$i.txt"; done
echo "a page there" > "$W/web/page.txt"

# folders and files both ways, over SSH; the connection broken off in the middle of each, taken up again
out=$( { echo "ls $W/here/proj"; echo "ls $W/nowhere"; echo "put $W/here/proj $W/there"; echo "part 3000000"; echo "again 300"; echo "done 60000"; echo stats
         echo "get $W/there/proj $W/back"; echo "part 3000000"; echo "again 300"; echo "done 60000"; echo stats; } | "$TC" --spawn "$W/fakessh" 2>&1)
if [ "$(grep -c '^task done why=0 files=303' <<<"$out")" = 2 ] && grep -q '^ls 0: .*a b.bin|' <<<"$out" && grep -q '^ls 1:' <<<"$out" \
   && diff -r "$W/here/proj" "$W/there/proj" >/dev/null && diff -r "$W/here/proj" "$W/back/proj" >/dev/null
then ok "a folder there and back over SSH, each broken off in the middle and gone on with"; else bad "a folder over SSH" "$out"; fi
grep '^stats' <<<"$out" | sed 's/^/      /'

# a port: a server there reached here; nobody listening there; ycode's own port not reached; the rule kept over a break
PORT=$("$PY" -I -c 'import socket;s=socket.socket();s.bind(("127.0.0.1",0));print(s.getsockname()[1])')
LOCAL=$("$PY" -I -c 'import socket;s=socket.socket();s.bind(("127.0.0.1",0));print(s.getsockname()[1])')
"$PY" -I -m http.server "$PORT" --bind 127.0.0.1 --directory "$W/web" >/dev/null 2>&1 & SRV=$!
mkfifo "$W/go"
( "$TC" --spawn "$W/fakessh" < "$W/go" > "$W/port.out" 2>&1; echo "rc=$?" >> "$W/port.out" ) &
exec 7> "$W/go"
echo "port 0 $LOCAL $PORT" >&7; echo "wait 0 1" >&7
get() { curl -s --noproxy '*' -m 8 "http://localhost:$LOCAL/page.txt"; }
for _ in $(seq 1 50); do grep -q "^port 0 state=1" "$W/port.out" && break; sleep 0.1; done
one=$(get)
listens=$(lsof -nP -iTCP:"$LOCAL" -sTCP:LISTEN 2>/dev/null | tail -n +2 | awk '{print $9}' | sort -u | tr '\n' ' ')
echo "again 300" >&7; echo "wait 0 1" >&7; sleep 1.2
two=$(get)
kill "$SRV"; wait "$SRV" 2>/dev/null; SRV=
three=$(get)
echo "wait 0 1 5" >&7; echo "port 0 off" >&7; exec 7>&-
for _ in $(seq 1 100); do grep -q "^rc=" "$W/port.out" && break; sleep 0.1; done
out=$(cat "$W/port.out")
if [ "$one" = "a page there" ] && [ "$two" = "a page there" ] && [ -z "$three" ] && grep -q "rc=0" <<<"$out"
then ok "a port over SSH: reached, again after the connection broke, and said when nobody listens there"; else bad "a port ($one/$two/$three)" "$out"; fi
if [[ -z "$listens" || "$listens" =~ ^(127\.0\.0\.1:$LOCAL\ |\[::1\]:$LOCAL\ )+$ ]]; then ok "a port: listened on at this computer only ($listens)"; else bad "a port: listened on at $listens" ""; fi

# who may only look; the grade enforced there, whatever the client thinks
printf 'ls /\nsleep 400\n' | "$TC" --spawn "$W/fakessh" >/dev/null 2>&1 & keep=$!
sleep 0.3
EP="$W/data/run/core.sock"; TOK=$(cat "$W/data/run/core.token")
o1=$(printf 'ls /\n' | "$TC" --endpoint "$EP" --token "$TOK" --bridge view 2>&1)
o2=$(printf 'ls /\nput %s /\ndone\n' "$W/web" | TOOLS_ASK_ANYWAY=1 "$TC" --endpoint "$EP" --token "$TOK" --bridge view 2>&1)
o3=$(printf 'ls %s\n' "$W/web" | "$TC" --endpoint "$EP" --token "$TOK" --bridge full 2>&1)
wait $keep
if grep -q '^ls 22: $' <<<"$o1" && grep -q '^ls 22: $' <<<"$o2" && grep -q "^task failed" <<<"$o2" && grep -q '^ls 0: page.txt|' <<<"$o3"
then ok "a device that may only look: refused here and there; one that may do all: not"; else bad "grades" "$o1$o2$o3"; fi

# a core with none of it (an older version): known by what it says it can
o1=$(printf 'ls /\n' | YCODE_REMOTE_CAPS=15 YCODE_DATA_DIR="$W/data2" "$TC" --spawn env YCODE_REMOTE_CAPS=15 YCODE_DATA_DIR="$W/data2" "$BIN" --bridge 2>&1)
if grep -q '^hello can=0' <<<"$o1" && grep -q '^ls 25: $' <<<"$o1"; then ok "a computer whose ycode has none of it: said so"; else bad "an older one" "$o1"; fi

# the helper killed while it works: another one is started, the task goes on
printf 'put %s %s/there2\npart 2000000\nsleep 1500\ndone 60000\nls /\n' "$W/here/proj" "$W" > "$W/s"; mkdir -p "$W/there2"
( sleep 0.1; for _ in $(seq 1 400); do p=$(pgrep -f -- "$BIN --tools-host" | head -1); [ -n "$p" ] && [ -d "$W/there2/proj/sub" ] && { kill -9 $(pgrep -P "$(cat "$W/data/run/core.pid" 2>/dev/null || echo 1)" -f tools-host) 2>/dev/null || kill -9 "$p"; break; }; sleep 0.02; done ) &
out=$("$TC" --spawn "$W/fakessh" < "$W/s" 2>&1)
if grep -q "ended (status 0, signal 9)" "$W/data/core.log" && grep -q '^task done' <<<"$out" && diff -r "$W/here/proj" "$W/there2/proj" >/dev/null
then ok "the process there killed: another one, and the task went on"; else bad "the process there killed" "$out"; fi
grep -h "Sanitizer\|runtime error" "$W/data/core.log" "$W/data2/core.log" && { bad "a sanitizer's report" ""; }
sleep 0.2
exit $fail
