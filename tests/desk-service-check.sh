#!/bin/bash
# The remote desktop's service mode and the platform's config (docs/remote.md "服务模式"): the service (`ycode --service`
# in a temporary folder, not installed; its session process with the test picture) and a core that believes it is
# installed (YCODE_DESK_TEST_SERVICE), against a platform of its own on loopback (ycode-platform's binary, dev TLS).
# The platform's config is served by a small server here that plays an old platform first (no "yremote" model), then the
# upgraded one: the core asks again by itself, the service takes the config, starts again and enrols; the core started
# again changes nothing; another platform whose config libnpf cannot start with: the service goes back to the one it had;
# junk on the pipe is refused, and a connection that says nothing does not keep the next one out. Last, without a service:
# the core's own agent finds the upgraded platform the same way. POSIX only (Windows'
# pipes and rights are not in it). Temporary folders only, about 40 s.
# Usage: tests/desk-service-check.sh [ycode build dir]
set -u
export YCODE_HIDDEN=${YCODE_HIDDEN:-1}   # nothing on this computer's screen (tests/run.sh, tests/offscreen.sh)
ROOT=$(cd "$(dirname "$0")/.." && pwd)
B=${1:-$ROOT/build}; BIN="$B/ycode"
PBIN=${YCODE_PLATFORM_BIN:-$ROOT/../ycode-platform/bin/ycode-platform}
[ -x "$PBIN" ] || [ -n "${YCODE_PLATFORM_BIN:-}" ] || PBIN=$ROOT/../../../ycode-platform/bin/ycode-platform   # (from a worktree: beside the main checkout)
export YCP_PROBE_UDP=127.0.0.1:0   # (the platform's second probe port, a free one: its default, 3479, is one port for all, and it does not start without it)
[ -x "$PBIN" ] || { echo "skip  desk-service: no platform binary ($PBIN)"; exit 0; }
W=$(mktemp -d /tmp/ycdsvc.XXXXXX)   # (short: a socket's path has 103 bytes)
D=$W/data; S=$W/svc
mkdir -p "$D/desk" "$D/remote" "$S" "$W/pd" "$W/www"
status=0
check() { if [ "$2" = 0 ]; then echo "ok    desk-service: $1"; else echo "FAIL  desk-service: $1"; status=1; fi; }
wait_for() { local n=$1; shift; for i in $(seq $((n * 5))); do "$@" && return 0; sleep 0.2; done; return 1; }
PP=$((21000 + $$ % 900)); PU=$((PP + 1000)); PW=$((PP + 2000)); PORT=$((PP + 3000)); SPORT=$((PP + 4000))
"$PBIN" init --data "$W/pd" --public 127.0.0.1 --port $PP --udp-port $PU --name "Test platform" > /dev/null 2>&1
"$PBIN" serve --data "$W/pd" --listen 127.0.0.1:$PP --public 127.0.0.1 --port $PP --udp-port $PU --dev-tls > "$W/serve.log" 2>&1 & PSV=$!
CORE=; SVC=; WEB=
cleanup() { for p in $CORE $SVC; do kill $p 2>/dev/null; done; sleep 0.5; for p in $CORE $SVC $WEB $PSV; do kill $p 2>/dev/null; done; }
trap cleanup EXIT
# (the yremote model's part is made by the first serve: asked until it is there)
configs() { "$PBIN" config --data "$W/pd" > "$W/host.json" 2>/dev/null && "$PBIN" config --data "$W/pd" --model yremote > "$W/yremote.json" 2>/dev/null && [ -s "$W/host.json" ] && [ -s "$W/yremote.json" ]; }
wait_for 30 configs || { check "its platform is up" 1; tail -n 5 "$W/serve.log"; echo "logs: $W"; exit 1; }
python3 -I - "$W" $PW <<'PY'
import json, sys, base64, os
w, port = sys.argv[1], sys.argv[2]
host, yr = json.load(open(w + "/host.json")), json.load(open(w + "/yremote.json"))
host["server_url"] = f"ws://127.0.0.1:{port}/sig"   # (where the core asks: the server below)
json.dump(host, open(w + "/data/remote/platform.json", "w"))
other = dict(host, roots=[base64.urlsafe_b64encode(os.urandom(32)).decode().rstrip("=")])   # another platform
json.dump(other, open(w + "/other-host.json", "w"))
json.dump(dict(yr, roots=other["roots"], serverlist="AAAA"), open(w + "/other-yremote.json", "w"))
PY
cp "$D/remote/platform.json" "$W/www/host-first.json"
cp "$W/host.json" "$W/www/answer"   # the old platform: the "ycode" model's whatever is asked
python3 -I -c '
import http.server, sys
w = sys.argv[1]
class H(http.server.BaseHTTPRequestHandler):
    def do_GET(s):
        b = open(w + "/www/answer", "rb").read()
        s.send_response(200); s.send_header("Content-Length", str(len(b))); s.end_headers(); s.wfile.write(b)
    def log_message(s, *a): open(w + "/asked", "a").write(s.path + "\n")
http.server.HTTPServer(("127.0.0.1", int(sys.argv[2])), H).serve_forever()' "$W" $PW & WEB=$!
printf '{"allow":true,"port":%d,"psk":"%s"}\n' $SPORT "$(openssl rand -hex 32)" > "$D/desk/desk.json"
printf '{"enabled":true,"direct_port":%d,"direct_host":"127.0.0.1","psk":"%s"}\n' $PORT "$(openssl rand -hex 32)" > "$D/remote/host.json"
echo $SPORT > "$S/port"
chmod 600 "$D"/*/*.json
env YREMOTE_SERVICE_DIR="$S" YCODE_DESK_TEST_SOURCE=1 YREMOTE_NO_CLIP=1 "$BIN" --service > "$W/svc.out" 2>&1 & SVC=$!
core() {
    env YCODE_DATA_DIR="$D" YCODE_DESK_TEST_SERVICE="$S" YCODE_DESK_PLATFORM_S=2 YCODE_NO_TRAY=1 YCODE_CORE_LINGER=60 "$BIN" --core > "$W/core.$1" 2>&1 & CORE=$!
    LOG="$W/core.$1"
    wait_for 10 grep -q "session process reached" "$LOG"
}
ask() { printf 'hello t\nsendf CMD_DESK_OPEN seq=7 i2=63 s2=t\nexpect EV_DESK 8000\n' | "$B/ycode_wireclient" --endpoint "$D/run/core.sock" --token "$(cat "$D/run/core.token")" --bridge full 2>&1 | grep "got EV_DESK"; }
number() { ask | sed -n 's/.*"number":"\{0,1\}\([0-9]*\).*/\1/p'; }
enrolled() { [ "$(number)" -gt 0 ] 2>/dev/null; }
asked() { [ "$(grep -c "model=yremote" "$W/asked" 2>/dev/null)" -ge "$1" ]; }

core 1; check "the core reaches the session process" $?
wait_for 12 asked 2; check "an old platform: asked again by itself" $?
[ ! -e "$S/platform.json" ] && [ ! -e "$D/desk/platform.json" ] && ask | grep -q '"psk"' && ! enrolled; check "... meanwhile direct only, nothing written" $?
KEY=$(cat "$S/direct-key")
cp "$W/yremote.json" "$W/www/answer"   # upgraded
wait_for 10 cmp -s "$W/yremote.json" "$S/platform.json"; check "the platform upgraded: its config is in the service's folder" $?
wait_for 25 enrolled; check "... the desk has a number there" $?
[ ! -e "$S/platform.prev" ] && [ "$(cat "$S/direct-key")" != "$KEY" ]; check "... kept, the direct key a new one" $?
N1=$(number); KEY=$(cat "$S/direct-key"); n=$(wc -l < "$W/asked")
kill $CORE; wait $CORE 2>/dev/null
core 2; wait_for 5 grep -q "is on this platform" "$LOG"; check "the core started again: the service has it already" $?
sleep 3
[ "$(cat "$S/direct-key")" = "$KEY" ] && [ "$(wc -l < "$W/asked")" = "$n" ]; check "... not started again, the platform not asked" $?

python3 -I - "$S/ycode-desk-platform" <<'PY'
import socket, sys, struct, time
def con(b):
    s = socket.socket(socket.AF_UNIX); s.settimeout(9); s.connect(sys.argv[1]); s.sendall(b); return s
r = [con(struct.pack("<I", 70000)).recv(1), con(struct.pack("<I", 0)).recv(1), con(struct.pack("<I", 9) + b"\0\xff{\"a\":1}").recv(1)]
quiet = con(b"\1"); t = time.time()
r.append(con(struct.pack("<I", 2) + b"{}").recv(1)); d = time.time() - t
print(r, "%.1f s" % d)
sys.exit(not (r == [b"R"] * 4 and d < 7))
PY
check "junk on the pipe refused, a silent connection put out" $?
cmp -s "$W/yremote.json" "$S/platform.json"; check "... the config as it was" $?

kill $CORE; wait $CORE 2>/dev/null   # another platform, whose config parses but libnpf does not start with
cp "$W/other-host.json" "$D/remote/platform.json"; cp "$W/other-yremote.json" "$W/www/answer"
core 3; wait_for 10 grep -q "took the platform's config" "$LOG"; check "another platform: its config taken" $?
wait_for 10 test -e "$S/platform.refused" && cmp -s "$W/yremote.json" "$S/platform.json"; check "... libnpf does not start with it: the one before is back" $?
wait_for 25 enrolled && [ "$(number)" = "$N1" ] && kill -0 $SVC; check "... the service runs on, the same number" $?

kill $CORE $SVC; wait $CORE $SVC 2>/dev/null; SVC=   # no service: the core's own agent, the same platform old and then upgraded
rm -f "$D/desk/platform.json"; cp "$W/www/host-first.json" "$D/remote/platform.json"; cp "$W/host.json" "$W/www/answer"; : > "$W/asked"
env YCODE_DATA_DIR="$D" YCODE_DESK_TEST_SOURCE=1 YREMOTE_NO_CLIP=1 YCODE_DESK_PLATFORM_S=2 YCODE_NO_TRAY=1 YCODE_CORE_LINGER=60 "$BIN" --core > "$W/core.4" 2>&1 & CORE=$!
wait_for 12 asked 2 && [ ! -e "$D/desk/platform.json" ]; check "no service, an old platform: asked again by itself" $?
cp "$W/yremote.json" "$W/www/answer"
wait_for 25 enrolled && cmp -s "$W/yremote.json" "$D/desk/platform.json"; check "... upgraded: the desk has a number" $?
[ $status = 0 ] && { echo "desk-service-check ok"; rm -rf "$W"; } || echo "logs: $W"
exit $status
