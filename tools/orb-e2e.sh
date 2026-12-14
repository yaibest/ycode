#!/bin/bash
# The remote on real Linux machines: OrbStack virtual machines made for this run and deleted after it, whatever happens
# (docs/design/remote/platform.md "测试"; plan 09 "接下来的顺序" 1). macOS with OrbStack (`orb`) only.
#
#   tools/orb-e2e.sh [ssh] [direct] [platform]     the parts to run (all by default)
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
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BIN="$ROOT/build/ycode"; YD="$ROOT/build/ycoded"; WC="$ROOT/build/ycode_wireclient"
W="$ROOT/tmp/orb-e2e"; P=ycode-e2e
PSRC=${YCODE_PLATFORM_SRC:-$ROOT/../ycode-platform}
[ -f "$PSRC/go.mod" ] || PSRC=$ROOT/../../../ycode-platform
SSHCFG="$HOME/.orbstack/ssh/config"
parts=${*:-ssh direct platform}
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
for m in host plat relay; do orb list -q | grep -qx "$P-$m" || { echo "FAIL  orb: machine $P-$m not made"; exit 1; }; done
HOST_IP=$(ip_of host); PLAT_IP=$(ip_of plat); RELAY_IP=$(ip_of relay)
echo "host $HOST_IP  plat $PLAT_IP  relay $RELAY_IP"
# the cache's key: the build number and what is not committed yet (the number alone is the last commit's)
DIRTY=$(cd "$ROOT" && { git diff HEAD -- src CMakeLists.txt third_party; git ls-files -o --exclude-standard src | xargs cat 2>/dev/null; } | shasum | cut -c1-10)
C="$W/cache/$NUM-$DIRTY"
pkgs="python3 git curl iproute2 iptables ca-certificates"
[ -x "$C/ycoded" ] || pkgs="$pkgs build-essential cmake pkg-config libx11-dev libxcursor-dev libxrandr-dev libxi-dev libxinerama-dev libgl-dev libfontconfig-dev"
root host sh -c "export DEBIAN_FRONTEND=noninteractive; apt-get update -qq >/dev/null && apt-get install -y -qq $pkgs >/dev/null 2>&1" || { echo "FAIL  orb: packages on the host"; exit 1; }
if [ ! -x "$C/ycoded" ]; then
    on host sh -c "git config --global --add safe.directory '*' && rm -rf /tmp/b && cmake -S '$ROOT' -B /tmp/b -DCMAKE_BUILD_TYPE=Release >/tmp/cfg.log 2>&1 && cmake --build /tmp/b -j8 --target ycoded ycode_wireclient >/tmp/build.log 2>&1" \
        || { echo "FAIL  orb: ycoded for Linux"; on host tail -20 /tmp/build.log; exit 1; }
    mkdir -p "$C" && on host cp /tmp/b/ycoded /tmp/b/ycode_wireclient "$C/"
fi
[ "$(on host "$C/ycoded" --version)" = "$NUM" ] || { echo "FAIL  orb: the Linux build's number is not $NUM"; exit 1; }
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
selftest() {   # selftest <log> VAR=value...: the window's self test on this Mac's data folder
    local log=$1; shift
    env YCODE_NPF_NO_BYPASS=1 YCODE_AGENT=mock YCODE_SELFTEST="$R/proj" YCODE_DATA_DIR="$R/mac" YCODE_SHOT_DIR="$W/shots" "$@" "$BIN" > "$R/$log" 2>&1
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
    # the network gone for 25 s (the host's UDP port dropped on its eth0): the session times out, comes back
    drop_test direct.drop "iptables -I INPUT -i eth0 -p udp --dport 47391 -j DROP; sleep 25; iptables -D INPUT -i eth0 -p udp --dport 47391 -j DROP"
    grep -q "selftest: envgo drop dropped=1 back=1 seconds=[1-9][0-9]" "$R/direct.drop" && ok "direct: the network gone for 25 s, the window connected again by itself ($(grep -o 'drop .*seconds=[0-9.]*' "$R/direct.drop" | grep -o 'seconds=[0-9.]*'))" \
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
    root plat sh -c "pkill -x ycode-platform; rm -rf $PD"; root relay pkill -x ycode-platform
    root host sh -c "kill \$(cat $HOME_H/natdata/run/core.pid 2>/dev/null) 2>/dev/null; ip netns del nat1 2>/dev/null; ip link del veth-out 2>/dev/null; iptables -t nat -F POSTROUTING; rm -rf $HOME_H/natdata"
    root plat sh -c "while pgrep -x ycode-platform >/dev/null; do sleep 0.2; done; mkdir -p $PD && cp '$R/ycode-platform' /usr/local/bin/ycode-platform.new && mv -f /usr/local/bin/ycode-platform.new /usr/local/bin/ycode-platform && cp '$R/plat.pem' '$R/plat.key' $PD/ \
        && ycode-platform init --data $PD --public $PLAT_IP --port 443 --udp-port 3478 --name 'E2E platform' >/dev/null \
        && ycode-platform account add --data $PD --login admin@example.com --password adminpass1 --admin >/dev/null \
        && ycode-platform account add --data $PD --login me@example.com --password secret123 --name Me >/dev/null \
        && ycode-platform config --data $PD > $PD/config.json"
    on plat cat $PD/config.json > "$R/config.json"
    root plat sh -c "nohup ycode-platform serve --data $PD --listen :443 --udp :3478 --cert $PD/plat.pem --key $PD/plat.key --relay-capacity 0 > $PD/serve.log 2>&1 &"
    for i in $(seq 1 30); do curl -s --cacert "$R/ca.pem" -o /dev/null "$PB/api/me" && break; sleep 0.5; done
    login() {   # login <jar> <login> <password> -> the CSRF value
        curl -s --cacert "$R/ca.pem" -c "$1" -H 'Content-Type: application/json' -d "{\"login\":\"$2\",\"password\":\"$3\"}" "$PB/api/login" | python3 -c 'import json,sys; print(json.load(sys.stdin).get("csrf",""))'
    }
    api() { curl -s --cacert "$R/ca.pem" -b "$1" -H 'Content-Type: application/json' -H "X-CSRF: $2" -H "Origin: $PB" -d "${4:-{\}}" "$PB/api$3"; }
    AC=$(login "$R/admin.jar" admin@example.com adminpass1)
    TOKEN=$(api "$R/admin.jar" "$AC" /admin/nodes '{"name":"e2e-relay","region":"lab"}' | python3 -c 'import json,sys; print(json.load(sys.stdin).get("token",""))')
    cp "$R/ycode-platform" "$R/relay-bin"
    root relay sh -c "while pgrep -x ycode-platform >/dev/null; do sleep 0.2; done; rm -f /var/log/ycode-relay.log; cp '$R/relay-bin' /usr/local/bin/ycode-platform.new && mv -f /usr/local/bin/ycode-platform.new /usr/local/bin/ycode-platform && nohup ycode-platform relay --join '$TOKEN' --control wss://$PLAT_IP/node --public $RELAY_IP --listen :443 --port 443 --udp :3478 --udp-port 3478 --dev-tls --region lab > /var/log/ycode-relay.log 2>&1 &"
    for i in $(seq 1 60); do on relay sh -c 'grep -q "joined the platform" /var/log/ycode-relay.log 2>/dev/null' && break; sleep 0.5; done
    on relay sh -c 'grep -q "joined the platform" /var/log/ycode-relay.log' && ok "a relay server joined the platform from the console's token" || { bad "the relay server's join"; on relay tail -3 /var/log/ycode-relay.log; }

    # the NAT: namespace nat1 (10.77.0.2) behind the host's eth0 with masquerading; nothing routes back to it
    root host sh -c 'ip netns add nat1 && ip link add veth-out type veth peer name veth-in && ip link set veth-in netns nat1 \
        && ip addr add 10.77.0.1/24 dev veth-out && ip link set veth-out up \
        && ip netns exec nat1 sh -c "ip addr add 10.77.0.2/24 dev veth-in && ip link set veth-in up && ip link set lo up && ip route add default via 10.77.0.1" \
        && sysctl -qw net.ipv4.ip_forward=1 && iptables -t nat -A POSTROUTING -s 10.77.0.0/24 -o eth0 -j MASQUERADE'
    U=$(on host id -un)
    nat() { root host ip netns exec nat1 sudo -u "$U" env HOME="$HOME_H" YCODE_NO_SYSTEMD_RUN=1 YCODE_DATA_DIR="$HOME_H/natdata" YCODE_NPF_HW_INFO="nat-board|nat-disk|nat-nic" YCODE_NPF_SERIAL=nat-host "$@"; }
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
    LINK=$(nat "$LYD" remote pair --uses 3 2>&1)
    selftest platform.out YCODE_SELFTEST_PLATFORM="$R/config.json" YCODE_SELFTEST_ENVSWITCH="$LINK"
    NODE_CALLS=$(root plat cat $PD/calls.jsonl 2>/dev/null | grep -c '"node":"rn')   # (calls whose relays the relay server made)
    if grep -q "selftest: passed" "$R/platform.out" && grep -q "$SWITCHED" "$R/platform.out" \
       && [ "$NODE_CALLS" -gt 0 ]
    then ok "through the platform to a host behind a NAT: paired by a share link, through the relay server"
    else bad "through the platform ($LINK)"; grep "selftest" "$R/platform.out" | tail -4; on host tail -3 "$HOME_H/natdata/remote-host.log"; on relay tail -3 /var/log/ycode-relay.log; fi
    nat "$LYD" remote disable >/dev/null 2>&1
fi

[ $fail = 0 ] && echo "orb-e2e: all passed" || echo "orb-e2e: FAILED (logs in $R)"
exit $fail
