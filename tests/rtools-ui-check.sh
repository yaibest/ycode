#!/bin/bash
# A remote environment's files and ports in the window (docs/remote.md "文件和端口"; the self test YCODE_SELFTEST_RTOOLS,
# src/ui/test/rtoolstest.c): the far side a data folder and a home of its own, over the SSH bridge (a fake ssh) or straight
# through libnpf, or through a platform's relay only (plat: ycode-platform's binary, one of its own on loopback; skipped
# without it). Every data folder is a temporary one: never ~/.ycode.
# Usage: tests/rtools-ui-check.sh [build dir] [shots dir] [what...]   what: ssh npf plat view old light dark (default: all); about a minute (side by side)
set -u
export YCODE_HIDDEN=${YCODE_HIDDEN:-1}   # nothing on this computer's screen (tests/run.sh, tests/offscreen.sh)
unset YCODE_DATA_DIR YCODE_TRASH_DIR
ROOT=$(cd "$(dirname "$0")/.." && pwd)
B=${1:-$ROOT/build}
BIN="$B/ycode"
W=$(mktemp -d "${TMPDIR:-/tmp}/ycrtui.XXXXXX")
SHOTS=${2:-$W/shots}
shift $(( $# < 2 ? $# : 2 ))
WHAT=${*:-ssh npf plat view old light dark}
PY=${PYTHON:-$(command -v python3)}
PBIN=${YCODE_PLATFORM_BIN:-$ROOT/../ycode-platform/bin/ycode-platform}
[ -x "$PBIN" ] || [ -n "${YCODE_PLATFORM_BIN:-}" ] || PBIN=$ROOT/../../../ycode-platform/bin/ycode-platform   # (from a worktree: beside the main checkout)
fail=0
clean() {
    for c in "$W"/*/web.pid; do [ -f "$c" ] && kill "$(cat "$c")" 2>/dev/null; done
    [ -f "$W/platform.pid" ] && kill "$(cat "$W/platform.pid")" 2>/dev/null
    for c in "$W"/*/there/run/core.pid; do [ -f "$c" ] && kill "$(cat "$c")" 2>/dev/null; done
    wait 2>/dev/null
    [ "$fail" = 0 ] && [ -z "${KEEP:-}" ] && { sleep 0.5; rm -rf "$W"; } || echo "      kept: $W"
}
trap clean EXIT
# a free one below those the system gives out: the system's next is another run's too, asked at the same moment
free_port() { "$PY" -I -c 'import random,socket
while True:
    p=random.randrange(20000,32000); s=socket.socket()
    try: s.bind(("127.0.0.1",p))
    except OSError: continue
    print(p); break'; }

mkdir -p "$SHOTS" "$W/web" "$W/from/a folder/in" "$W/from/many/sub" "$W/from2/many"
echo "a page there" > "$W/web/page.txt"
# ports nobody listens on (the system's: the port here has another number, as the far side is this same computer), one a run: side by
# side they would take each other's 8000 and something here (any of its 300: another checkout's tests may run meanwhile)
nobody() { "$PY" -I -c "import random,socket,sys;k=81+300*int(sys.argv[1]);print(random.choice([p for p in range(k,k+300) if all(socket.socket().connect_ex(('127.0.0.1',q)) for q in (p,8000+p))]))" "$1"; }
head -c 200000 /dev/urandom > "$W/from/a folder/a b.txt"
for i in $(seq 1 20); do echo "x $i" > "$W/from/a folder/in/x$i.txt"; done
for i in $(seq 1 120); do echo "many $i" > "$W/from/many/report-$i.txt"; echo "newer $i" > "$W/from2/many/report-$i.txt"; done
head -c 60000000 /dev/urandom > "$W/from/big.bin"
# (plat's is small: a platform gives an account on its free plan 15 s of a call at full speed through its relay, then 128 kbit/s;
# 60 MB took longer than that on a busy computer, and what was left would have needed half an hour)
mkdir -p "$W/from/plat" && head -c 15000000 "$W/from/big.bin" > "$W/from/plat/big.bin"

one() {   # one <name> <ssh|npf> [VAR=value ...]: a far side and a window of its own
    local name=$1 way=$2 d="$W/$1" target out nobody web; shift 2
    case $way in ssh) nobody=$(nobody 0) ;; npf) nobody=$(nobody 1) ;; *) nobody=$(nobody 2) ;; esac
    mkdir -p "$d/there" "$d/win" "$d/home/Downloads" "$d/farhome/Documents" "$d/farhome/Pictures" "$d/proj" "$d/hproj/docs" "$d/hproj/src" "$SHOTS/$name"
    web=$(free_port)   # (a page there, one a run too: on one port for all, a run away from its environment would lose its port here to another)
    "$PY" -I -m http.server "$web" --bind 127.0.0.1 --directory "$W/web" >/dev/null 2>&1 & echo $! > "$d/web.pid"
    for i in $(seq 1 60); do echo "note $i" > "$d/farhome/Documents/note-$i.md"; done
    echo notes > "$d/hproj/docs/notes.md"
    for p in "$d/proj" "$d/hproj"; do (cd "$p" && echo "# demo" > README.md && git init -q && git add . && git -c user.email=t@t -c user.name=t commit -qm init); done
    printf '[{"id":"mock","name":"Mock agent","command":"%s","args":["-I","%s/tests/mock_acp.py"]}]' "$PY" "$ROOT" > "$d/win/agents.json"
    cp "$d/win/agents.json" "$d/there/"
    # (the bridge's pid said, so that it can be broken off)
    printf '#!/bin/sh\necho $$ > "%s"\nexec env HOME="%s" YCODE_DATA_DIR="%s" YCODE_TRASH_DIR="%s" YCODE_NO_TRAY=1 YCODE_CORE_LINGER=15 %s "%s" --bridge\n' "$d/ssh.pid" "$d/farhome" "$d/there" "$d/trash" "${FAR_ENV:-}" "$BIN" > "$d/ssh"
    chmod +x "$d/ssh"
    target=fake-host
    if [ "$way" = plat ]; then   # the far computer on a platform of this test's, the window by its pairing link; no direct way
        local pp up dp far="env HOME=$d/farhome YCODE_DATA_DIR=$d/there YCODE_NO_TRAY=1 YCODE_CORE_LINGER=60 NPF_TEST_PUNCH_FAIL=1"
        pp=$(free_port); up=$(free_port); dp=$(free_port)
        export YCP_PROBE_UDP=127.0.0.1:0
        mkdir -p "$d/pd"
        "$PBIN" init --data "$d/pd" --public 127.0.0.1 --port $pp --udp-port $up --name "Test platform" > /dev/null 2>&1
        "$PBIN" account add --data "$d/pd" --login me@example.com --password secret123 --name Me > /dev/null 2>&1
        "$PBIN" serve --data "$d/pd" --listen 127.0.0.1:$pp --public 127.0.0.1 --port $pp --udp-port $up --dev-tls > "$d/serve.log" 2>&1 & echo $! > "$W/platform.pid"
        for _ in $(seq 1 100); do "$PBIN" config --data "$d/pd" > "$d/config.json" 2>/dev/null && [ -s "$d/config.json" ] && break; sleep 0.1; done
        { $far "$BIN" remote platform import "$d/config.json"; $far "$BIN" remote enable --port $dp --host 127.0.0.1; $far "$BIN" remote login me@example.com secret123; } > "$d/enable.out" 2>&1
        for _ in $(seq 1 300); do grep -q '"online":true,"owner":"[^"]' "$d/there/remote/host-status.json" 2>/dev/null && break; sleep 0.2; done
        for _ in 1 2 3; do   # (right after the login a busy computer's platform refuses one now and then)
            target=$($far "$BIN" remote pair --uses 1 2>&1 | tee -a "$d/enable.out" | grep -o 'ycode://pair/[^ ]*' | head -1)
            [ -n "$target" ] && break; sleep 2
        done
        [ -n "$target" ] || { echo "FAIL  rtools: $name: not on its platform"; cat "$d/there/remote/host-status.json"; tail -n 5 "$d/serve.log" "$d/enable.out" "$d/there/remote-host.log"; fail=1; return; }
        set -- "$@" YCODE_SELFTEST_PLATFORM="$d/config.json" NPF_TEST_PUNCH_FAIL=1
    fi
    if [ "$way" = npf ]; then
        local port; port=$(free_port)
        env HOME="$d/farhome" YCODE_DATA_DIR="$d/there" YCODE_NO_TRAY=1 YCODE_CORE_LINGER=60 ${FAR_ENV:-} "$BIN" remote enable --port $port --host 127.0.0.1 > "$d/enable.out" 2>&1
        target="direct:127.0.0.1:$port:$(env YCODE_DATA_DIR="$d/there" "$BIN" remote key)"
    fi
    printf 'hello t\nsendf CMD_ADD_PROJECT s1=%s\nexpect EV_PROJECT 10000\n' "$d/hproj" | "$B/ycode_wireclient" --spawn "$d/ssh" > "$d/add.out" 2>&1
    if [ -n "${CUT:-}" ]; then   # the connection broken off when the window asks for it
        ( for _ in $(seq 1 1200); do
              if [ -f "$d/cut" ]; then
                  if [ "$CUT" = view ]; then   # this device's grade there: only looking, from now on
                      local dev; dev=$(grep -o '"key": *"device-[^"]*"' "$d/there/remote/devices.json" | head -1 | sed 's/.*: *"//; s/"$//')
                      printf 'hello local\nsendf CMD_DEVICE i1=1 i2=1 s1=%s\nsend CMD_PING\nexpect EV_PONG 3000\n' "$dev" | "$B/ycode_wireclient" --endpoint "$d/there/run/core.sock" --token "$(cat "$d/there/run/core.token")" > "$d/lower.out" 2>&1
                  fi
                  if [ "$way" != ssh ]; then kill -9 $(ps -axo pid=,ppid=,args= | awk -v c="$(cat "$d/there/run/core.pid")" '$2 == c && /--remote-host/ { print $1 }')
                  else kill -9 "$(cat "$d/ssh.pid")"; fi
                  break
              fi
              sleep 0.05
          done ) &
    fi
    out=$(env HOME="$d/home" YCODE_AGENT=mock YCODE_SELFTEST="$d/proj" YCODE_DATA_DIR="$d/win" YCODE_TRASH_DIR="$d/trash" YCODE_SHOT_DIR="$SHOTS/$name" YCODE_NO_TRAY=1 YCODE_SSH="$d/ssh" \
          YCODE_SELFTEST_RTOOLS="$target" YCODE_RTOOLS_DROP="$W/from/a folder" YCODE_RTOOLS_PORTS="$web,$nobody" YCODE_RTOOLS_DOWN="$d/home/Downloads" \
          YCODE_RTOOLS_LINK2="http://127.0.0.1:$web/page.txt?again" ${CUT:+YCODE_RTOOLS_CUT="$d/cut" YCODE_RTOOLS_BIG="$W/from$([ "$way" = plat ] && echo /plat)/big.bin"} "$@" "$BIN" 2>&1; echo "exit=$?")
    echo "$out" > "$d/win.log"
    grep "selftest: rtools" <<<"$out" | sed 's/^/      /'
    if [ "$way" = plat ]; then   # (never straight: every byte went through the relay)
        grep -o "ycode npf link: up in.*path [a-z0-9 ]*" <<<"$out" | sed 's/ (.*path/, path/; s/^/      /'
        grep -q "path \(udp relay\|ws relay\)" <<<"$out" && ! grep -q "path \(p2p\|direct\)" <<<"$out" || { echo "FAIL  rtools: not through the relay"; fail=1; }
    fi
    if grep -q "selftest: passed" <<<"$out" && ! grep -q "Sanitizer" <<<"$out"; then echo "ok    rtools: $name"
    else echo "FAIL  rtools: $name"; grep "selftest:\|Sanitizer\|ERROR" <<<"$out" | tail -4; tail -1 <<<"$out"; fail=1; fi
}

what() {
    case $1 in
    ssh) CUT=1 one ssh ssh ;;
    npf) CUT=1 one npf npf YCODE_LINK_PING_MS=2000 ;;   # (a host that went is found out in 6 s, not in 45)
    plat) if [ -x "$PBIN" ]; then CUT=1 one plat plat YCODE_LINK_PING_MS=2000; else echo "skip  rtools: plat (no ycode-platform binary: YCODE_PLATFORM_BIN)"; fi ;;
    view) CUT=view one view ssh YCODE_RTOOLS_ONLY=lowered YCODE_RTOOLS_SHOT=rtools-view ;;
    old) FAR_ENV="YCODE_REMOTE_CAPS=15" one old ssh YCODE_RTOOLS_ONLY=no YCODE_RTOOLS_SHOT=rtools-old ;;
    light) one light ssh YCODE_RTOOLS_ONLY=shots YCODE_RTOOLS_DROP="$W/from/many" YCODE_RTOOLS_DROP2="$W/from2/many" YCODE_RTOOLS_DARK=0 YCODE_WINDOW=1100x600 ;;
    dark) one dark ssh YCODE_RTOOLS_ONLY=shots YCODE_RTOOLS_DROP="$W/from/many" YCODE_RTOOLS_DROP2="$W/from2/many" YCODE_RTOOLS_DARK=1 YCODE_WINDOW=900x700 ;;
    esac
    return $fail
}
# each on its own, side by side: what each says is said when all are over
pids=
for w in $WHAT; do ( trap - EXIT; what $w > "$W/$w.said" 2>&1 ) & pids="$pids $!"; done
for p in $pids; do wait $p || fail=1; done
for w in $WHAT; do cat "$W/$w.said"; done
[ "$fail" = 0 ] && echo "rtools-ui-check ok ($SHOTS)" || echo "rtools-ui-check FAILED"
exit $fail
