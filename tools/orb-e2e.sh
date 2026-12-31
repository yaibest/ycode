#!/bin/bash
# The remote on real Linux machines: OrbStack virtual machines made for this run and deleted after it, whatever happens
# (docs/design/remote/platform.md "测试"; plan 09 "接下来的顺序" 1). macOS with OrbStack (`orb`) only.
#
#   tools/orb-e2e.sh [ssh] [direct] [platform] [docker]     the parts to run (all by default)
#
# This Mac is the device (YCode's window, its self tests); the machines, all named ycode-e2e-* (nothing else is
# touched, the user's own machines least of all):
#   ycode-e2e-host    builds ycoded for Linux from this checkout (the same commit: the same build number) and is the
#                     host: by SSH (the window installs its build there), directly (libnpf on the LAN), and a second
#                     host inside a network namespace behind a NAT of its own, reached only through the relay
#   ycode-e2e-plat    the platform (ycode-platform, linux/arm64 from ../ycode-platform), its certificate from a CA made
#                     for this run that the host trusts (as a real domain's would be: Linux's core/net is curl)
#   ycode-e2e-relay   a relay server joined to it from the console; the platform relays nothing itself
#                     (--relay-capacity 0), so a session through the platform goes through this one
#
# YCODE_ORB_KEEP=1 keeps the machines (YCODE_ORB_REUSE=1 then runs on them again) (debugging; delete them with `orb delete -f ycode-e2e-...`). The build for Linux
# is kept in tmp/orb-e2e/cache/<build number>/ for the next run. Exit status: 0 every part passed.
set -u
export YCODE_HIDDEN=${YCODE_HIDDEN:-1}   # nothing on this computer's screen (tests/run.sh, tests/offscreen.sh)
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BIN="$ROOT/build/ycode"; YD="$ROOT/build/ycoded"; WC="$ROOT/build/ycode_wireclient"
W="$ROOT/tmp/orb-e2e"; P=ycode-e2e
PSRC=${YCODE_PLATFORM_SRC:-$ROOT/../ycode-platform}
[ -f "$PSRC/go.mod" ] || PSRC=$ROOT/../../../ycode-platform
SSHCFG="$HOME/.orbstack/ssh/config"
parts=${*:-ssh direct platform docker}
fail=0

command -v orb >/dev/null || { echo "skip  orb-e2e: OrbStack (orb) not installed"; exit 0; }
[ -f "$PSRC/go.mod" ] || { echo "skip  orb-e2e: no ycode-platform checkout (YCODE_PLATFORM_SRC)"; exit 0; }

cleanup() {
    [ "${YCODE_ORB_KEEP:-0}" = 1 ] && { echo "kept: $(orb list -q 2>/dev/null | grep "^$P-" | tr '\n' ' ')"; return; }
    for m in $(orb list -q 2>/dev/null | grep "^$P-"); do orb delete -f "$m" >/dev/null 2>&1; done
}
trap cleanup EXIT
on() { local m=$1; shift; orb -m "$P-$m" "$@"; }            # on <machine> <command...>      as the default user
root() { local m=$1; shift; orb -m "$P-$m" -u root "$@"; }   # root <machine> <command...>
ip_of() { on "$1" sh -c "ip -4 -o addr show eth0 | awk '{print \$4}' | cut -d/ -f1"; }
ok() { echo "ok    orb: $*"; }
bad() { echo "FAIL  orb: $*"; fail=1; }

rm -rf "$W/run" && mkdir -p "$W/run" "$W/cache" "$W/shots"
R="$W/run"

# ---- this Mac's build (configured again: the build number is the commit's) and the platform's ----
echo "--- building"
cmake -S "$ROOT" -B "$ROOT/build" >/dev/null && cmake --build "$ROOT/build" -j8 --target ycode ycoded ycode_wireclient >/dev/null || { echo "FAIL  orb: the build"; exit 1; }
NUM=$("$YD" --version)
(cd "$PSRC" && GOOS=linux GOARCH=arm64 CGO_ENABLED=0 go build -o "$R/ycode-platform" ./cmd/ycode-platform) || { echo "FAIL  orb: the platform's build"; exit 1; }

# ---- the machines ----
echo "--- machines (build $NUM)"
if [ "${YCODE_ORB_REUSE:-0}" != 1 ]; then   # (YCODE_ORB_REUSE=1 with YCODE_ORB_KEEP=1: the kept machines again, debugging)
    cleanup
    for m in host plat relay; do orb create ubuntu:noble "$P-$m" >/dev/null 2>&1 & done
    wait
fi
for m in host plat relay; do   # (OrbStack's parallel create misses one now and then: that one again, alone)
    for try in 1 2 3; do orb list -q | grep -qx "$P-$m" && break; orb delete -f "$P-$m" >/dev/null 2>&1; sleep 5; orb create ubuntu:noble "$P-$m" >/dev/null 2>&1; done
    orb list -q | grep -qx "$P-$m" || { echo "FAIL  orb: machine $P-$m not made"; exit 1; }
done
HOST_IP=$(ip_of host); PLAT_IP=$(ip_of plat); RELAY_IP=$(ip_of relay)
echo "host $HOST_IP  plat $PLAT_IP  relay $RELAY_IP"
# the cache's key: the build number and what is not committed yet (the number alone is the last commit's)
DIRTY=$(cd "$ROOT" && { git diff HEAD -- src CMakeLists.txt third_party; git submodule foreach --quiet 'git diff HEAD'; git ls-files -o --exclude-standard src | xargs cat 2>/dev/null; } | shasum | cut -c1-10)
C="$W/cache/$NUM-$DIRTY"
pkgs="python3 git curl iproute2 iptables ca-certificates"
[ -x "$C/ycoded" ] || pkgs="$pkgs build-essential cmake pkg-config libx11-dev libxcursor-dev libxrandr-dev libxi-dev libxinerama-dev libgl-dev libfontconfig-dev"
root host sh -c "export DEBIAN_FRONTEND=noninteractive; apt-get update -qq >/dev/null && apt-get install -y -qq $pkgs >/dev/null 2>&1" || { echo "FAIL  orb: packages on the host"; exit 1; }
if [ ! -x "$C/ycoded" ]; then
    on host sh -c "git config --global --add safe.directory '*' && rm -rf /tmp/b && cmake -S '$ROOT' -B /tmp/b -DCMAKE_BUILD_TYPE=Release >/tmp/cfg.log 2>&1 && cmake --build /tmp/b -j8 --target ycoded ycode_wireclient >/tmp/build.log 2>&1" \
        || { echo "FAIL  orb: ycoded for Linux"; on host tail -20 /tmp/build.log; exit 1; }
    mkdir -p "$C" && on host cp /tmp/b/ycoded /tmp/b/ycode_wireclient "$C/"
fi
LV=""
for i in $(seq 1 10); do LV=$(on host "$C/ycoded" --version 2>/dev/null); [ "$LV" = "$NUM" ] && break; sleep 1; done   # (a new machine's view of this Mac's folders can lag a moment)
[ "$LV" = "$NUM" ] || { echo "FAIL  orb: the Linux build's number is $LV, not $NUM"; exit 1; }
mkdir -p "$R/ycoded-dir" && cp "$C/ycoded" "$R/ycoded-dir/ycoded-linux-arm64"
LYD="$C/ycoded"; LWC="$C/ycode_wireclient"

# the host's own data: ~/.ycode (what the SSH route uses), a project with REMOTE.md, the mock agent
HOME_H=$(on host sh -c 'echo $HOME')
on host sh -c "[ -d ~/rproj/.git ] || mkdir -p ~/.ycode ~/rproj && cd ~/rproj && [ -d .git ] || echo '# rproj' > README.md && echo remote > REMOTE.md && git init -q && git add . && git -c user.email=t@t -c user.name=t commit -qm init"
on host sh -c "printf '[{\"id\":\"mock\",\"name\":\"Mock agent\",\"command\":\"python3\",\"args\":[\"-I\",\"%s/tests/mock_acp.py\"]}]' '$ROOT' > ~/.ycode/agents.json"
on host sh -c "printf '#!/bin/sh\nexec env YCODE_CORE_LINGER=5 %s --bridge\n' '$LYD' > /tmp/bridge && chmod +x /tmp/bridge"
add_project() {   # add_project <bridge> [data dir]: tried a few times (the first core captures its login shell first)
    local mark="${2:-$HOME_H/.ycode}/.e2e-project"
    on host test -f "$mark" && return 0   # (a kept machine's, added before)
    for i in 1 2 3 4 5; do
        on host sh -c "printf 'hello t\nsendf CMD_ADD_PROJECT s1=%s/rproj\nexpect EV_PROJECT 15000\n' '$HOME_H' | env ${2:+YCODE_DATA_DIR=$2} '$LWC' --spawn $1 2>&1" | grep -q "got EV_PROJECT" && { on host touch "$mark"; return 0; }
        sleep 2
    done
    echo "FAIL  orb: the host's project not added ($1)"; return 1
}
add_project /tmp/bridge || exit 1

# this Mac: a data folder of its own that knows the mock agent, a project
mac_fresh() {
    rm -rf "$R/mac" "$R/proj" && mkdir -p "$R/mac" "$R/proj"
    (cd "$R/proj" && echo '# local' > README.md && git init -q && git add . && git -c user.email=t@t -c user.name=t commit -qm init)
    printf '[{"id":"mock","name":"Mock agent","command":"python3","args":["-I","%s/tests/mock_acp.py"]}]' "$ROOT" > "$R/mac/agents.json"
}
# YCODE_NPF_NO_BYPASS: a VPN with the default route here would have libnpf bind to the physical interface, which does
# not reach the machines' bridge (docs/known-issues.md)
fresh_mac() {   # fresh_mac <name>: a data folder of its own for this Mac's window (a first visit to the host: no tabs kept)
    rm -rf "$R/mac-$1"; mkdir -p "$R/mac-$1"; cp "$R/mac/agents.json" "$R/mac-$1/" 2>/dev/null; printf '%s' "$R/mac-$1"
}
fresh_host() {   # the NAT host's helper started again: each network case from a clean libnpf (its UDP relay not marked unreliable by the one before)
    nat "$LYD" remote disable >/dev/null 2>&1; nat "$LYD" remote enable --port 47392 >/dev/null 2>&1
    for i in $(seq 1 60); do on host sh -c "grep -q '\"online\":true' $HOME_H/natdata/remote/host-status.json" 2>/dev/null && break; sleep 0.5; done
}
selftest() {   # selftest <log> VAR=value...: the window's self test on this Mac's data folder
    local log=$1; shift
    env YCODE_NPF_NO_BYPASS=1 YCODE_NPF_DEBUG=1 YCODE_AGENT=mock YCODE_SELFTEST="$R/proj" YCODE_DATA_DIR="$R/mac" YCODE_SHOT_DIR="$W/shots" "$@" "$BIN" > "$R/$log" 2>&1
}
drop_test() {   # drop_test <log> <root command on the host> VAR=value...: the environment just added, up; broken; back?
    local log=$1 cmd=$2; shift 2
    rm -f "$R/up.mark"
    selftest "$log" YCODE_SELFTEST_ENVGO= YCODE_SELFTEST_ENVGO_DROP="$R/up.mark" "$@" &
    local sp=$!
    for i in $(seq 1 120); do [ -f "$R/up.mark" ] && break; sleep 0.5; done
    [ -f "$R/up.mark" ] && root host sh -c "$cmd"
    wait $sp
}
SWITCHED="selftest: envswitch local_tab=1 remote_tab=1 home_kept=1 settings_kept=1 switches=3"

# ---- 1: SSH (the window installs its build there: none in ~/.ycode/bin yet) ----
if [[ " $parts " == *" ssh "* ]]; then
    echo "--- ssh"
    mac_fresh
    printf '#!/bin/sh\nexec ssh -F "%s" -o StrictHostKeyChecking=accept-new -o BatchMode=yes "$@"\n' "$SSHCFG" > "$R/ssh" && chmod +x "$R/ssh"
    selftest ssh.out YCODE_SSH="$R/ssh" YCODE_YCODED_DIR="$R/ycoded-dir" YCODE_SELFTEST_ENVSWITCH="$P-host@orb"
    if grep -q "selftest: passed" "$R/ssh.out" && grep -q "$SWITCHED" "$R/ssh.out" && grep -q "remote_term=1" "$R/ssh.out" \
       && [ "$(on host sh -c "~/.ycode/bin/$NUM/ycoded --version" 2>/dev/null)" = "$NUM" ]
    then ok "SSH to a Linux machine: its build installed, switched there and back, its file and terminal"
    else bad "SSH"; grep "selftest" "$R/ssh.out" | tail -4; fi
    # the connection broken (OrbStack's ssh does not go through the machine's eth0: its bridge killed instead)
    drop_test ssh.drop "pkill -f 'ycoded --bridge'" YCODE_SSH="$R/ssh" YCODE_YCODED_DIR="$R/ycoded-dir"
    grep -q "selftest: envgo drop dropped=1 back=1" "$R/ssh.drop" && ok "SSH: the connection broken, the window connected again by itself ($(grep -o 'drop .*seconds=[0-9.]*' "$R/ssh.drop" | grep -o 'seconds=[0-9.]*'))" \
        || { bad "SSH reconnecting"; grep "selftest: envgo" "$R/ssh.drop"; }
fi

# ---- 2: directly on the LAN (libnpf with no platform) ----
if [[ " $parts " == *" direct "* ]]; then
    echo "--- direct"
    mac_fresh
    on host "$LYD" remote enable --port 47391 >/dev/null 2>&1
    KEY=$(on host "$LYD" remote key 2>/dev/null)
    for i in $(seq 1 30); do on host sh -c 'grep -q "listening for direct" ~/.ycode/remote-host.log 2>/dev/null' && break; sleep 0.5; done
    selftest direct.out YCODE_SELFTEST_ENVSWITCH="direct:$HOST_IP:47391:$KEY"
    if grep -q "selftest: passed" "$R/direct.out" && grep -q "$SWITCHED" "$R/direct.out"
    then ok "directly on the LAN (libnpf, no platform)"
    else bad "direct"; grep "selftest" "$R/direct.out" | tail -4; on host tail -3 "$HOME_H/.ycode/remote-host.log"; fi
    # the network gone for 40 s (the host's UDP port dropped on its eth0): the session times out, comes back
    drop_test direct.drop "iptables -I INPUT -i eth0 -p udp --dport 47391 -j DROP; sleep 40; iptables -D INPUT -i eth0 -p udp --dport 47391 -j DROP"
    grep -q "selftest: envgo drop dropped=1 back=1 seconds=[1-9][0-9]" "$R/direct.drop" && ok "direct: the network gone for 40 s, the window connected again by itself ($(grep -o 'drop .*seconds=[0-9.]*' "$R/direct.drop" | grep -o 'seconds=[0-9.]*'))" \
        || { bad "direct reconnecting"; grep "selftest: envgo" "$R/direct.drop"; }
    on host "$LYD" remote disable >/dev/null 2>&1
fi

# ---- 3: through the platform, the host behind a NAT of its own (only the relay reaches it) ----
if [[ " $parts " == *" platform "* ]]; then
    echo "--- platform"
    mac_fresh
    # a CA for this run; the platform's certificate for its address; the host trusts the CA
    openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -days 2 -subj "/CN=ycode-e2e CA" -keyout "$R/ca.key" -out "$R/ca.pem" >/dev/null 2>&1
    openssl req -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -subj "/CN=$PLAT_IP" -keyout "$R/plat.key" -out "$R/plat.csr" >/dev/null 2>&1
    printf 'subjectAltName=IP:%s\nextendedKeyUsage=serverAuth\n' "$PLAT_IP" > "$R/plat.ext"
    openssl x509 -req -in "$R/plat.csr" -CA "$R/ca.pem" -CAkey "$R/ca.key" -CAcreateserial -days 2 -extfile "$R/plat.ext" -out "$R/plat.pem" >/dev/null 2>&1
    root host sh -c "cp '$R/ca.pem' /usr/local/share/ca-certificates/ycode-e2e.crt && update-ca-certificates >/dev/null 2>&1"
    PB="https://$PLAT_IP"
    PD=/var/lib/ycode-platform
    # (a kept machine's from before: gone)
    root plat sh -c "systemctl disable --now ycode-platform 2>/dev/null; pkill -x ycode-platform; rm -rf $PD /etc/ycode-platform"
    root relay sh -c "systemctl disable --now ycode-relay 2>/dev/null; pkill -x ycode-platform; rm -rf /etc/ycode-platform /usr/local/bin/ycode-platform"
    root host sh -c "kill \$(cat $HOME_H/natdata/run/core.pid 2>/dev/null) 2>/dev/null; ip netns del nat1 2>/dev/null; ip link del veth-out 2>/dev/null; iptables -t nat -F POSTROUTING; rm -rf $HOME_H/natdata $HOME_H/c2data"
    # a release as the platform's repository makes one (deploy/build-release.sh, a key of this run's), served from
    # this Mac; the platform installed by its one line, the relay server by the console's
    openssl genpkey -algorithm ed25519 -out "$R/release.pem" 2>/dev/null
    RP=$((20000 + $$ % 5000))
    "$PSRC/deploy/build-release.sh" "$R/release" e2e "$R/release.pem" "http://host.orb.internal:$RP" >/dev/null || { echo "FAIL  orb: the release's build"; exit 1; }
    ( cd "$R/release" && exec python3 -m http.server "$RP" --bind 0.0.0.0 >/dev/null 2>&1 ) &
    HTTPD=$!
    trap 'kill $HTTPD 2>/dev/null; cleanup' EXIT
    for m in plat relay; do root $m sh -c "cp '$R/ca.pem' /usr/local/share/ca-certificates/ycode-e2e.crt && update-ca-certificates >/dev/null 2>&1"; done
    sleep 1
    root plat sh -c "curl -fsSL http://host.orb.internal:$RP/install.sh | sh -s -- --public $PLAT_IP --cert '$R/plat.pem' --key '$R/plat.key' --admin admin@example.com --name 'E2E platform' --serve-args '--relay-capacity 0'" > "$R/install-plat.out" 2>&1
    APW=$(sed -n 's/.*admin: *admin@example.com *password: *\([^ ]*\).*/\1/p' "$R/install-plat.out")
    if grep -q "ycode-platform is running" "$R/install-plat.out" && [ -n "$APW" ] && root plat systemctl is-active -q ycode-platform
    then ok "the platform installed by its one line (a signed release, a systemd service, the first administrator)"
    else bad "the platform's install"; tail -5 "$R/install-plat.out"; fi
    # a release whose files were changed after signing is refused (its SHA256SUMS made again, the signature the old one)
    mkdir -p "$R/release/bad" && cp "$R/release/SHA256SUMS.sig" "$R/release/ycode-platform-linux-amd64" "$R/release/bad/"
    cp "$R/release/ycode-platform-linux-arm64" "$R/release/bad/" && printf 'x' >> "$R/release/bad/ycode-platform-linux-arm64"
    (cd "$R/release/bad" && shasum -a 256 ycode-platform-linux-amd64 ycode-platform-linux-arm64 > SHA256SUMS)
    BADOUT=$(root relay sh -c "curl -fsSL http://host.orb.internal:$RP/install.sh | sh -s -- --base-url http://host.orb.internal:$RP/bad --public x" 2>&1)
    if grep -q "signature does not check out" <<<"$BADOUT" && ! root relay test -e /usr/local/bin/ycode-platform
    then ok "a release changed after signing is refused (nothing installed)"
    else bad "a changed release: $BADOUT"; fi
    on plat sh -c "sudo -u ycode-platform ycode-platform account add --data $PD --login me@example.com --password secret123 --name Me" >/dev/null 2>&1 \
        || root plat runuser -u ycode-platform -- ycode-platform account add --data $PD --login me@example.com --password secret123 --name Me >/dev/null
    root plat sh -c "ycode-platform config --data $PD" > "$R/config.json"
    for i in $(seq 1 30); do curl -s --cacert "$R/ca.pem" -o /dev/null "$PB/api/me" && break; sleep 0.5; done
    login() {   # login <jar> <login> <password> -> the CSRF value
        curl -s --cacert "$R/ca.pem" -c "$1" -H 'Content-Type: application/json' -d "{\"login\":\"$2\",\"password\":\"$3\"}" "$PB/api/login" | python3 -c 'import json,sys; print(json.load(sys.stdin).get("csrf",""))'
    }
    api() { curl -s --cacert "$R/ca.pem" -b "$1" -H 'Content-Type: application/json' -H "X-CSRF: $2" -H "Origin: $PB" -d "${4:-{\}}" "$PB/api$3"; }
    AC=$(login "$R/admin.jar" admin@example.com "$APW")
    LINUX=$(api "$R/admin.jar" "$AC" /admin/nodes '{"name":"e2e-relay","region":"lab"}' | python3 -c 'import json,sys; print(json.load(sys.stdin).get("linux",""))')
    root relay sh -c "$LINUX" > "$R/install-relay.out" 2>&1
    if grep -q "relay server running: joined" "$R/install-relay.out" && grep -q "as $RELAY_IP" "$R/install-relay.out"
    then ok "a relay server installed by the console's line from the platform (its address found: $RELAY_IP)"
    else bad "the relay server's install"; tail -5 "$R/install-relay.out"; fi
    # the install command again (a new token): the node let go, installed again by the new line, joined again
    NID=$(curl -s --cacert "$R/ca.pem" -b "$R/admin.jar" "$PB/api/admin/nodes" | python3 -c 'import json,sys; print([n["id"] for n in json.load(sys.stdin)["rows"] if n["name"]=="e2e-relay"][0])' 2>/dev/null)
    LINUX2=$(api "$R/admin.jar" "$AC" "/admin/nodes/$NID/token" '{}' | python3 -c 'import json,sys; print(json.load(sys.stdin).get("linux",""))')
    root relay sh -c "$LINUX2" > "$R/install-relay2.out" 2>&1
    if [ -n "$LINUX2" ] && [ "$LINUX2" != "$LINUX" ] && grep -q "relay server running: joined" "$R/install-relay2.out"
    then ok "the relay server's install command again: a new token, installed over the old one, joined again"
    else bad "the install command again ($NID)"; tail -5 "$R/install-relay2.out"; fi
    # the NAT: namespace nat1 (10.77.0.2) behind the host's eth0 with masquerading; nothing routes back to it
    root host sh -c 'ip netns add nat1 && ip link add veth-out type veth peer name veth-in && ip link set veth-in netns nat1 \
        && ip addr add 10.77.0.1/24 dev veth-out && ip link set veth-out up \
        && ip netns exec nat1 sh -c "ip addr add 10.77.0.2/24 dev veth-in && ip link set veth-in up && ip link set lo up && ip route add default via 10.77.0.1" \
        && sysctl -qw net.ipv4.ip_forward=1 && iptables -t nat -A POSTROUTING -s 10.77.0.0/24 -o eth0 -j MASQUERADE'
    U=$(on host id -un)
    nat() { root host ip netns exec nat1 sudo -u "$U" env HOME="$HOME_H" YCODE_NPF_DEBUG=1 YCODE_NO_SYSTEMD_RUN=1 YCODE_DATA_DIR="$HOME_H/natdata" YCODE_NPF_HW_INFO="nat-board|nat-disk|nat-nic" YCODE_NPF_SERIAL=nat-host "$@"; }
    on host sh -c "mkdir -p ~/natdata && cp ~/.ycode/agents.json ~/natdata/ && printf '#!/bin/sh\nexec env YCODE_DATA_DIR=%s/natdata YCODE_NO_SYSTEMD_RUN=1 YCODE_CORE_LINGER=2 %s --bridge\n' '$HOME_H' '$LYD' > /tmp/natbridge && chmod +x /tmp/natbridge"
    add_project /tmp/natbridge "$HOME_H/natdata"
    on host sh -c "kill \$(cat $HOME_H/natdata/run/core.pid 2>/dev/null) 2>/dev/null"; sleep 1   # (that core gone: the next starts inside the namespace)
    nat "$LYD" remote platform import "$R/config.json" >/dev/null 2>&1
    nat "$LYD" remote enable --port 47392 >/dev/null 2>&1
    CORE_NS=$(root host sh -c "ip netns identify \$(cat $HOME_H/natdata/run/core.pid)")
    [ "$CORE_NS" = nat1 ] || bad "the NAT host's core is not inside the namespace ($CORE_NS)"
    st() { on host cat "$HOME_H/natdata/remote/host-status.json" 2>/dev/null; }
    for i in $(seq 1 60); do st | grep -q '"online":true' && st | grep -q '"number":"[1-9]' && break; sleep 0.5; done
    # into the account by the browser: `ycode remote link` prints the page; the user allows it by the platform's API
    ( nat "$LYD" remote link > "$R/link.out" 2>&1; echo "rc=$?" >> "$R/link.out" ) &
    LP=$!
    CODE=""
    for i in $(seq 1 60); do CODE=$(grep -o 'shows the code [A-Z0-9-]*' "$R/link.out" 2>/dev/null | awk '{print $4}'); [ -n "$CODE" ] && break; sleep 0.5; done
    UC=$(login "$R/me.jar" me@example.com secret123)
    api "$R/me.jar" "$UC" "/account/link/$CODE" '{"approve":true}' >/dev/null
    wait $LP
    for i in $(seq 1 20); do st | grep -q '"owner":"[1-9]' && break; sleep 0.5; done
    if [ -n "$CODE" ] && grep -q "rc=0" "$R/link.out" && st | grep -q '"owner":"[1-9]'
    then ok "the host behind a NAT joined the account by the browser login (ycode remote link)"
    else bad "the browser login on Linux (code $CODE)"; cat "$R/link.out"; st; fi
    # the relay nodes measured from that host (hostprobe.c: UDP to the relay server through the NAT), and the user page
    # showing what that computer measured
    for i in $(seq 1 40); do on host sh -c "grep -q rtt_ms $HOME_H/natdata/remote/nodes.json" 2>/dev/null && break; sleep 0.5; done
    NJ=$(on host cat "$HOME_H/natdata/remote/nodes.json" 2>/dev/null)
    for i in $(seq 1 30); do   # (the host's report reaches the platform a little after it wrote its own file)
        UN=$(curl -s --cacert "$R/ca.pem" -b "$R/me.jar" "$PB/api/nodes")
        python3 -c 'import json,sys; u=json.loads(sys.argv[1]); assert u["computers"]' "$UN" 2>/dev/null && break
        sleep 1
    done
    if python3 -c 'import json,sys; n=json.loads(sys.argv[1]); r=[x for x in n["nodes"] if x["name"]=="e2e-relay"]; assert r and r[0]["online"] and r[0]["rtt_ms"]>=0 and r[0]["loss"]<100' "$NJ" 2>/dev/null \
       && python3 -c 'import json,sys; u=json.loads(sys.argv[1]); assert u["computers"] and any(x["rtt_ms"]>=0 for x in u["computers"][0]["results"])' "$UN" 2>/dev/null
    then ok "the relay server measured from the host behind the NAT ($(python3 -c 'import json,sys; print([str(x["rtt_ms"])+" ms" for x in json.loads(sys.argv[1])["nodes"] if x["name"]=="e2e-relay"][0])' "$NJ")), shown on the user page"
    else bad "the relay nodes measured"; echo "$NJ" | head -c 400; echo; echo "$UN" | head -c 400; echo; fi
    # the account's relay node chosen from that computer (ycode remote relay), changed on a second computer of the
    # account: the first follows (its list each minute) and says which computer changed it
    RID=$(python3 -c 'import json,sys; print([x["id"] for x in json.loads(sys.argv[1])["nodes"] if x["name"]=="e2e-relay"][0])' "$NJ" 2>/dev/null)
    nat "$LYD" remote relay "$RID" >/dev/null 2>&1
    for i in $(seq 1 20); do on host sh -c "grep -q '\"pref\":\"$RID\"' $HOME_H/natdata/remote/nodes.json" && break; sleep 0.5; done
    BYPC=$(on host sh -c "grep -o '\"pref_by\":\"[^\"]*\"' $HOME_H/natdata/remote/nodes.json")
    # the web page cannot change it; a second computer of the account (its own data on the same machine) can
    WEBST=$(curl -s -o /dev/null -w '%{http_code}' --cacert "$R/ca.pem" -b "$R/me.jar" -H 'Content-Type: application/json' -H "X-CSRF: $UC" -H "Origin: $PB" -d '{"node":""}' "$PB/api/account/relay")
    c2() { on host env YCODE_DATA_DIR="$HOME_H/c2data" YCODE_NO_SYSTEMD_RUN=1 YCODE_NPF_HW_INFO="c2-board|c2-disk|c2-nic" YCODE_NPF_SERIAL=c2-host "$LYD" remote "$@"; }
    on host sh -c "mkdir -p ~/c2data && cp ~/.ycode/agents.json ~/c2data/"
    # its platform by the address (ycode remote platform set: /.well-known/ycode-platform.json): first with a config kept
    # from before whose root differs at that address (refused without --yes), then taken with --yes
    python3 -c 'import json,sys,os,base64; c=json.load(open(sys.argv[1])); c["roots"]=[base64.urlsafe_b64encode(os.urandom(32)).decode().rstrip("=")]; print(json.dumps(c))' "$R/config.json" > "$R/old-root.json"
    on host sh -c "mkdir -p ~/c2data/remote/platforms && cat > ~/c2data/remote/platforms/0000000000000000.json" < "$R/old-root.json"
    PS1OUT=$(c2 platform set "$PB" 2>&1; echo "rc=$?")
    PS2OUT=$(c2 platform set "$PB" --yes 2>&1; echo "rc=$?")
    on host sh -c "rm -f ~/c2data/remote/platforms/0000000000000000.json"
    PID16=$(python3 -c 'import json,sys,hashlib,base64; r=json.load(open(sys.argv[1]))["roots"][0]; print(hashlib.sha256(base64.urlsafe_b64decode(r+"="*(-len(r)%4))).hexdigest()[:16])' "$R/config.json")
    if grep -q "gave another platform before" <<<"$PS1OUT" && grep -q "rc=[1-9]" <<<"$PS1OUT" && grep -q "rc=0" <<<"$PS2OUT" \
       && grep -q "platform: E2E platform, fingerprint $PID16" <<<"$PS2OUT" && c2 platform show | grep -q "($PID16)"
    then ok "a platform set by its address: its name and fingerprint shown; another root at that address refused without --yes"
    else bad "the platform by its address"; echo "$PS1OUT"; echo "$PS2OUT"; fi
    c2 enable --port 47393 >/dev/null 2>&1; c2 login me@example.com secret123 >/dev/null 2>&1
    for i in $(seq 1 60); do on host sh -c "grep -q '\"owner\":\"[1-9]' $HOME_H/c2data/remote/host-status.json" 2>/dev/null && on host sh -c "test -f $HOME_H/c2data/remote/nodes.json" && break; sleep 0.5; done
    C2NUM=$(on host sh -c "grep -o '\"number\":\"[0-9]*\"' $HOME_H/c2data/remote/host-status.json" | grep -o '[0-9]*')
    c2 relay auto >/dev/null 2>&1
    for i in $(seq 1 80); do on host sh -c "grep -q '\"pref_by\":\"computer $C2NUM\"' $HOME_H/natdata/remote/nodes.json" && break; sleep 1; done
    if [ -n "$RID" ] && [ "$WEBST" != 200 ] && grep -q '"pref_by":"computer ' <<<"$BYPC" && on host sh -c "grep -q '\"pref\":\"\".*\"pref_prev\":\"$RID\".*\"pref_by\":\"computer $C2NUM\"' $HOME_H/natdata/remote/nodes.json"
    then ok "the relay node chosen on one computer, changed on another of the account: the first followed and says which; the web page cannot change it"
    else bad "the relay node choice ($RID, $BYPC, web $WEBST, second computer $C2NUM)"; on host cat "$HOME_H/natdata/remote/nodes.json" | head -c 300; echo; fi
    c2 disable >/dev/null 2>&1; on host sh -c "kill \$(cat $HOME_H/c2data/run/core.pid 2>/dev/null) 2>/dev/null"
    LINK=$(nat "$LYD" remote pair --uses 3 2>&1)
    selftest platform.out YCODE_SELFTEST_PLATFORM="$R/config.json" YCODE_SELFTEST_ENVSWITCH="$LINK"
    NODE_CALLS=$(root plat cat $PD/calls.jsonl 2>/dev/null | grep -c '"node":"rn')   # (calls whose relays the relay server made)
    if grep -q "selftest: passed" "$R/platform.out" && grep -q "$SWITCHED" "$R/platform.out" \
       && [ "$NODE_CALLS" -gt 0 ]
    then ok "through the platform to a host behind a NAT: paired by a share link, through the relay server"
    else bad "through the platform ($LINK)"; grep "selftest" "$R/platform.out" | tail -4; on host tail -3 "$HOME_H/natdata/remote-host.log"; on relay tail -3 /var/log/ycode-relay.log; fi
    # a session moved to the WS relay mid-way (the window's UDP said gone: libnpf's NPF_TEST_WS_FILE made once the remote
    # file is open, as its terminal starts): it goes on there, its connections kept (the terminal's 2 MB, the fetch)
    WSF="$R/ws-now"; rm -f "$WSF"
    fresh_host
    LINK4=$(nat "$LYD" remote pair --uses 3 2>&1)
    selftest platform-moved.out YCODE_DATA_DIR="$(fresh_mac moved)" NPF_TEST_WS_FILE="$WSF" YCODE_SELFTEST_PLATFORM="$R/config.json" YCODE_SELFTEST_ENVSWITCH="$LINK4" &
    SP=$!
    for i in $(seq 1 240); do grep -q "remote_file drew" "$R/platform-moved.out" 2>/dev/null && break; sleep 0.5; done
    sleep 2; touch "$WSF"; wait $SP; rm -f "$WSF"
    if grep -q "selftest: passed" "$R/platform-moved.out" && grep -q "remote_term done=1" "$R/platform-moved.out" && grep -q "moves to the WS relay" "$R/platform-moved.out"
    then ok "a session moved to the WS relay mid-way (its UDP gone as its terminal starts): it went on there (the terminal's 2 MB, the fetch)"
    else bad "the session moved to the WS relay mid-way"; grep -E "selftest: (passed|FAILED|envswitch (remote_term|fetched|timeout))|moves to|WS relay" "$R/platform-moved.out" | tail -6
         echo "  the relay server:"; on relay sh -c "journalctl -u ycode-relay --since '-3min' --no-pager -o cat | grep -v 'TLS handshake' | tail -15"
         echo "  the platform:"; on plat sh -c "journalctl -u ycode-platform --since '-3min' --no-pager -o cat | grep -E 'switch|ws relay|caller side|callee side' | tail -10"; fi
    # congested but working: the NAT host's link held to 6 Mbit/s each way (tc tbf on both ends of its namespace's link).
    # The session's bulk transfers lose packets but deliver on: neither side leaves the UDP relay (libnpf patch 0003
    # counts loss only while nothing is delivered; WS would meet the same congestion; found on a home line, 2026-12-15)
    root host sh -c "ip netns exec nat1 tc qdisc add dev veth-in root tbf rate 6mbit burst 16kb latency 80ms && tc qdisc add dev veth-out root tbf rate 6mbit burst 16kb latency 80ms"
    HL0=$(on host sh -c "wc -l < $HOME_H/natdata/remote-host.log")
    fresh_host
    LINK3=$(nat "$LYD" remote pair --uses 3 2>&1)
    selftest platform-congested.out YCODE_DATA_DIR="$(fresh_mac congested)" YCODE_SELFTEST_PLATFORM="$R/config.json" YCODE_SELFTEST_ENVSWITCH="$LINK3"
    root host sh -c "ip netns exec nat1 tc qdisc del dev veth-in root; tc qdisc del dev veth-out root" 2>/dev/null
    HOST_LEFT=$(on host sh -c "tail -n +$((HL0 + 1)) $HOME_H/natdata/remote-host.log | grep -c \"loses the session's data\"")
    if grep -q "selftest: passed" "$R/platform-congested.out" && grep -q "remote_term done=1" "$R/platform-congested.out" \
       && ! grep -q "loses the session's data" "$R/platform-congested.out" && [ "${HOST_LEFT:-1}" = 0 ]
    then ok "a congested line (6 Mbit/s each way): packets lost under the bulk transfers, still delivered: the session stayed on the UDP relay ($(grep -c 'congested (' "$R/platform-congested.out") congested windows seen)"
    else bad "the congested line (left UDP: window $(grep -c "loses the session's data" "$R/platform-congested.out"), host ${HOST_LEFT:-?})"; grep -E "selftest: (passed|FAILED|envswitch (remote_term|timeout))|UDP relay" "$R/platform-congested.out" | tail -6; fi
    # UDP that carries the binds but loses the data (a proxy's TUN, an ISP's; found to Hong Kong, 2026-12-15): the NAT
    # host's UDP to the relay server dropped past 100 bytes. Its session finds the relay losing the data and moves to the
    # WS relay (libnpf patches/0003), the window's whole test passing; the platform tells the node the moved side is
    # accepted (else it stops at 64 KB)
    root host ip netns exec nat1 iptables -A OUTPUT -p udp -d "$RELAY_IP" -m length --length 100:65535 -j DROP
    fresh_host
    LINK2=$(nat "$LYD" remote pair --uses 3 2>&1)
    HL1=$(on host sh -c "wc -l < $HOME_H/natdata/remote-host.log")
    selftest platform-flap.out YCODE_DATA_DIR="$(fresh_mac flap)" YCODE_SELFTEST_PLATFORM="$R/config.json" YCODE_SELFTEST_ENVSWITCH="$LINK2"
    on host sh -c "tail -n +$((HL1 + 1)) $HOME_H/natdata/remote-host.log" > "$R/platform-flap-host.log" 2>/dev/null
    root host ip netns exec nat1 iptables -D OUTPUT -p udp -d "$RELAY_IP" -m length --length 100:65535 -j DROP
    if grep -q "selftest: passed" "$R/platform-flap.out" && grep -q "remote_term done=1" "$R/platform-flap.out" \
       && { grep -q "loses the session's data" "$R/platform-flap.out" || on host grep -q "loses the session's data" "$HOME_H/natdata/remote-host.log"; }
    then ok "UDP to the relay that passes the binds but loses the data: the session found it (the window or the host) and moved to the WS relay, the next one started there (the terminal's 2 MB came)"
    else bad "the UDP relay losing data ($LINK2)"; grep "selftest" "$R/platform-flap.out" | tail -4; on host grep -E "UDP relay|WS relay" "$HOME_H/natdata/remote-host.log" | tail -5; fi
    nat "$LYD" remote disable >/dev/null 2>&1
fi

# ---- the container (this Mac's Docker: OrbStack's): the first start makes the keys and the administrator ----
if [[ " $parts " == *" docker "* ]]; then
    echo "--- docker"
    if docker version >/dev/null 2>&1; then
        IMG=ycode-e2e-platform:test; CN=ycode-e2e-docker; DP=$((25000 + $$ % 5000))
        docker rm -f $CN >/dev/null 2>&1
        if docker build -q -t $IMG "$PSRC" >/dev/null 2>&1; then
            docker run -d --name $CN -p 127.0.0.1:$DP:443 -e YCP_PUBLIC=127.0.0.1 -e YCP_DEV_TLS=1 -e YCP_ADMIN=admin@example.com $IMG >/dev/null
            for i in $(seq 1 40); do docker logs $CN 2>&1 | grep -q "first administrator:" && curl -sk -o /dev/null "https://127.0.0.1:$DP/healthz" && break; sleep 0.5; done
            DPW=$(docker logs $CN 2>&1 | sed -n 's/.*first administrator: admin@example.com *password: *\([^ ]*\).*/\1/p')
            DST=$(curl -sk -o /dev/null -w '%{http_code}' -H 'Content-Type: application/json' -d "{\"login\":\"admin@example.com\",\"password\":\"$DPW\"}" "https://127.0.0.1:$DP/api/login")
            docker restart $CN >/dev/null && sleep 2
            AGAIN=$(docker logs $CN 2>&1 | grep -c "first administrator:")
            if [ -n "$DPW" ] && [ "$DST" = 200 ] && [ "$AGAIN" = 1 ]
            then ok "the container: keys and the first administrator at its first start, its login works, kept over a restart"
            else bad "the container (login $DST, administrators logged $AGAIN)"; docker logs $CN 2>&1 | tail -5; fi
        else bad "the container's build"; fi
        docker rm -f -v $CN >/dev/null 2>&1; docker rmi $IMG >/dev/null 2>&1   # (-v: its own anonymous volume, nothing else)
    else echo "skip  orb: no Docker here"; fi
fi

[ $fail = 0 ] && echo "orb-e2e: all passed" || echo "orb-e2e: FAILED (logs in $R)"
exit $fail
