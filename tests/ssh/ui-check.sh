#!/bin/bash
# The servers in the window (plan 22; docs/servers.md): the self test YCODE_SELFTEST_SERVERS, "many" (140 servers in a
# small window), "plain" (20 imported ones, no group), "lab" (from an empty list against a real sshd), "term" (a terminal there), "env" (an SSH
# environment on it), "exec" (an agent's commands there, their requests), "files" (its files). Everything in a temporary folder.
# Usage: tests/ssh/ui-check.sh [build dir] [a lab dir that is up, or -] [a folder for the shots] [many|plain|lab|term|env|exec|files: only that]
# WINDOW=1100x600 the window's size; BIG=300 the MB of the file "files" sends (a debug build's speed); YCODE_LANG=zh-CN, YCODE_DARK=1 as everywhere. No docker: only "many" and "plain".
set -u
export YCODE_HIDDEN=${YCODE_HIDDEN:-1}   # nothing on this computer's screen (tests/run.sh, tests/offscreen.sh)
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
B=${1:-$ROOT/build}; LAB=${2:--}; SHOTS=${3:-}; ONLY=${4:-}
PY=$(command -v python3)
W=$(mktemp -d "${TMPDIR:-/tmp}/ycsrvui.XXXXXX")
OWN=
cleanup() { [ -n "$OWN" ] && "$ROOT/tests/ssh/lab.sh" down "$LAB"; [ -n "${KEEP:-}" ] && echo "kept: $W" || rm -rf "$W"; }
trap cleanup EXIT
export PATH="$PATH:/usr/local/bin:/opt/homebrew/bin"
[ -n "$SHOTS" ] || SHOTS=$W/shots
mkdir -p "$SHOTS"
status=0
fresh() {   # fresh <dir>
    mkdir -p "$1/proj" "$1/data" "$1/trash" "$1/ssh"
    (cd "$1/proj" && echo '# demo' > README.md && git init -q && git add . && git -c user.email=t@t -c user.name=t commit -qm init)
    printf '[{"id":"mock","name":"Mock agent","command":"%s","args":["-I","%s/tests/mock_acp.py"]},{"id":"mock-claude","name":"Mock Claude","command":"%s","args":["-I","%s/tests/mock_claude.py"],"driver":"claude"}]' "$PY" "$ROOT" "$PY" "$ROOT" > "$1/data/agents.json"
}
ui() {   # ui <dir> <mode> [VAR=value ...]
    local d=$1 m=$2; shift 2
    env YCODE_WINDOW="${WINDOW:-900x700}" YCODE_AGENT=mock YCODE_SELFTEST="$d/proj" YCODE_DATA_DIR="$d/data" YCODE_TRASH_DIR="$d/trash" \
        YCODE_WORKTREES_DIR="$d/worktrees" YCODE_SHOT_DIR="$SHOTS" YCODE_SSH_CONFIG="$d/ssh/config" YCODE_SELFTEST_REUSE=1 YCODE_UPDATE=off \
        YCODE_SELFTEST_SERVERS="$m" "$@" "$B/ycode" > "$d/out.txt" 2>&1
    if grep -q "selftest: passed" "$d/out.txt" && ! grep -q Sanitizer "$d/out.txt"; then echo "ok    servers in the window: $m"; grep "files many=" "$d/out.txt"
    else echo "FAIL  servers in the window: $m"; grep "selftest: \|Sanitizer\|ERROR\|    #[0-7] " "$d/out.txt" | tail -${LINES_OUT:-14}; status=1; fi
}
many() {
    local d=$W/many
    fresh "$d"
    "$PY" -I - "$d" <<'P'
import json, sys
d = sys.argv[1]
groups = ["acme-prod", "acme-staging", "homelab", "customers", ""]
out = []
for i in range(140):
    g = groups[i * 5 // 140]
    out.append(dict(id="many%04d" % i, name=("a server with a rather long name that has to be cut " if i % 17 == 3 else "web-") + "%03d" % i,
        user="deploy", host=("ec2-203-0-113-%d.ap-northeast-1.compute.amazonaws.example.com" % i) if i % 9 == 4 else "192.0.2.%d" % (i + 1),
        port=2222 if i % 7 == 0 else 22, auth=i % 4, key="~/.ssh/deploy", group=g, tag=[2, 1, 0, 2, 0][i * 5 // 140], level=i % 3,
        sudo_ask=True, write_ask=True, own_ssh=0, alias="", jump="", note="", rules=[], projects=[], last_at=1766400000 - i * 5000 if i % 3 else 0))
out[0]["note"] = "nginx in front of two app servers; deploys go through /srv/app/current. Ask before restarting the database. " * 3
out[0]["rules"] = ["systemctl status nginx", "journalctl -u app -n 200", "docker compose ps"]
json.dump(dict(version=1, servers=out), open(d + "/data/servers.json", "w"))
with open(d + "/ssh/config", "w") as f:
    for i in range(90): f.write("Host box-%02d\n  HostName 198.51.100.%d\n  User ops\n" % (i, i + 1))
P
    ui "$d" many
}
plain() {
    local d=$W/plain
    fresh "$d"
    "$PY" -I - "$d" <<'P'
import json, sys
names = ["102windev", "115", "115-dev-trtionserver", "116", "116-dev-ai", "117", "4x5090", "67-server", "hk-2h4g"] + ["box-%02d" % i for i in range(11)]
out = [dict(id="plain%03d" % i, name=n if i != 5 else "117 test", alias=n if i != 5 else "", user="" if i != 5 else "sxc", host="" if i != 5 else "192.0.2.117", port=0 if i != 5 else 22,
    auth=0 if i != 5 else 1, group="", tag=0, level={2: 2, 5: 3}.get(i, 0), projects=[1] if i == 5 else [], last_at=1766400000 - i * 90000 if i % 3 else 0) for i, n in enumerate(names)]
json.dump(dict(version=1, servers=out), open(sys.argv[1] + "/data/servers.json", "w"))
open(sys.argv[1] + "/ssh/config", "w").write("".join("Host %s\n  HostName 198.51.100.%d\n" % (n, i + 1) for i, n in enumerate(names)))
P
    ui "$d" plain
}
lab_up() {   # the sshd, once
    if [ "$LAB" = - ]; then
        LAB=$W/lab; OWN=1
        "$ROOT/tests/ssh/lab.sh" up "$LAB"; r=$?
        [ $r = 77 ] && { OWN=; echo "skip  servers in the window: with a real sshd (no docker)"; exit $status; }
        [ $r = 0 ] || exit 1
    fi
}
real() {   # real <mode>: against it
    local d=$W/run-$1
    fresh "$d"
    [ "$1" = lab ] || printf '{"version":1,"servers":[{"id":"labdev01","name":"lab dev","alias":"","user":"dev","host":"127.0.0.1","port":%s,"auth":1,"group":"lab","tag":1,"level":0}]}' "$(cat "$LAB/port")" > "$d/data/servers.json"
    : > "$d/ssh/known_hosts"
    sed "s|UserKnownHostsFile .*|UserKnownHostsFile \"$d/ssh/known_hosts\"|" "$LAB/config" > "$d/ssh/config"
    [ "$1" = env ] && far "$d"
    [ "$1" = files ] && mate
    if [ "$1" = files ]; then   # (a folder of many there; here one of the same name, a large one)
        docker exec -u mate "$(cat "$LAB/container")" sh -c 'd=/tmp/ycode-ui-files; rm -rf $d; mkdir -p $d && cd $d && mkdir .config backup current logs shared uploads &&
            for i in $(seq 1 120); do head -c $((i * 977)) /dev/zero > access-$(printf %03d $i).log; done; printf "PORT=80\n" > app.env; printf "#!/bin/sh\n" > deploy.sh; ln -s logs latest; ln -s app.env settings;
            touch "a very long name of an export from the nightly job 2026-12-22T03-00-00Z full with attachments and more.sql.zst";
            [ -d /tmp/ycode-ui-many ] || { mkdir /tmp/ycode-ui-many && cd /tmp/ycode-ui-many && seq -f "row-%05g.csv" 1 10000 | xargs touch; }'
        dd if=/dev/zero of="$d/proj/release-2026-12-23.tar.gz" bs=1048576 count=0 seek="${BIG:-300}" 2>/dev/null
        printf 'PORT=8080\n' > "$d/proj/app.env"; echo hello > "$d/proj/notes with a rather long name, to be cut in the middle in a small window.txt"
    fi
    if [ "$1" = exec ] || [ "$1" = files ]; then   # (an account with the key whose sudo asks; the host's key known)
        mate
        printf '{"version":1,"servers":[{"id":"webone01","name":"web-1","user":"mate","host":"127.0.0.1","port":%s,"auth":2,"key":"%s","level":2,"sudo_ask":true,"projects":[1]},{"id":"dbone001","name":"db-1","user":"mate","host":"127.0.0.1","port":%s,"auth":2,"key":"%s","level":1,"tag":2,"sudo_ask":true,"projects":[1]}]}' \
            "$(cat "$LAB/port")" "$LAB/id_ed25519" "$(cat "$LAB/port")" "$LAB/id_ed25519" > "$d/data/servers.json"
        ssh-keyscan -p "$(cat "$LAB/port")" 127.0.0.1 2>/dev/null > "$d/ssh/known_hosts"
        export YCODE_SSH_FOREGROUND=2
    fi
    ui "$d" "$1" YCODE_SELFTEST_SRV_PORT="$(cat "$LAB/port")" ${SSHPROG:+YCODE_SSH="$SSHPROG"}
    grep -rqs "lab-pw-1" "$d/data" "$d/out.txt" && { echo "FAIL  servers in the window: a password in the data folder"; status=1; }
}
mate() { "$ROOT/tests/ssh/lab.sh" mate "$LAB"; }
far() {   # far <dir>: the machine there. The lab has no ycoded of its own kind: the real ssh logs in to it (the questions and
    # their answers the real ones), then the bridge runs here, on a data folder and a project of its own
    local r=$1/far
    mkdir -p "$r/data" "$r/farproj"
    (cd "$r/farproj" && echo far > FAR.md && git init -q && git add . && git -c user.email=t@t -c user.name=t commit -qm init)
    cp "$1/data/agents.json" "$r/data/"
    printf '#!/bin/sh\nexec env -u YCODE_ASKPASS_RUN YCODE_DATA_DIR="%s" YCODE_CORE_LINGER=3 "%s" --bridge\n' "$r/data" "$B/ycoded" > "$r/bridge"
    cat > "$r/ssh" <<'S'
#!/bin/bash
for a; do [ "$a" = -G ] && exec ssh "$@"; done
n=$#; ssh "${@:1:n-1}" true || exit
exec "$(dirname "$0")/bridge"
S
    chmod +x "$r/bridge" "$r/ssh"
    printf 'hello t\nsendf CMD_ADD_PROJECT s1=%s\nexpect EV_PROJECT 10000\n' "$r/farproj" | "$B/ycode_wireclient" --spawn "$r/bridge" > /dev/null 2>&1
    SSHPROG=$r/ssh
}
# the modes at once, each in its own folder (their output whole, in turn)
modes=${ONLY:-many plain lab term env exec files}
case "$modes" in many|plain|"many plain") ;; *) lab_up ;; esac
for m in $modes; do ( case $m in many|plain) $m ;; *) real "$m" ;; esac; exit $status ) > "$W/$m.txt" 2>&1 & pids="${pids:-} $!"; done
for p in $pids; do wait "$p" || status=1; done
for m in $modes; do cat "$W/$m.txt"; done
exit $status
