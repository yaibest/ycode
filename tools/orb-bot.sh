#!/bin/bash
# A bot on a machine that is never turned off (plan 29 BR6; docs/remote.md "常驻的服务"), on a real Linux with systemd: one
# OrbStack virtual machine made for this run, ycode-e2e-bot, deleted after it. macOS with OrbStack (`orb`) only.
#
# A bot with a channel and no automation keeps its core (the core's idle time made 5 s); `ycoded service install` takes over
# from the core that runs; the core killed comes back; a later build installed by an SSH window takes over, an earlier one does
# not; the machine started again, nobody logged in: what was written meanwhile is answered; its agent signed out: its owner told
# once; uninstalled. The Telegram there is tests/mock_telegram.py, the agent tests/mock_acp.py.
#
# YCODE_ORB_KEEP=1 keeps the machine, YCODE_ORB_REUSE=1 then runs on it again. The Linux build is kept in tmp/orb-bot/<key>/.
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd)
M=ycode-e2e-bot; W="$ROOT/tmp/orb-bot"; fail=0
command -v orb >/dev/null || { echo "skip  orb-bot: OrbStack (orb) not installed"; exit 0; }
cleanup() { [ "${YCODE_ORB_KEEP:-0}" = 1 ] && { echo "kept: $M"; return; }; orb delete -f "$M" >/dev/null 2>&1; }
trap cleanup EXIT
on() { orb -m "$M" bash -lc "export XDG_RUNTIME_DIR=/run/user/\$(id -u); $1"; }
root() { orb -m "$M" -u root bash -c "$1"; }
ok() { echo "ok    orb-bot: $*"; }
bad() { echo "FAIL  orb-bot: $*"; fail=1; on 'journalctl --user -u ycode --no-pager 2>/dev/null | tail -15; tail -5 ~/.ycode/core.log'; }
until_on() { local s=$1; shift; for _ in $(seq "$s"); do on "$1" >/dev/null 2>&1 && return 0; sleep 1; done; return 1; }

mkdir -p "$W"
[ "${YCODE_ORB_REUSE:-0}" = 1 ] || { orb delete -f "$M" >/dev/null 2>&1; orb create ubuntu:noble "$M" >/dev/null 2>&1; }
orb list -q | grep -qx "$M" || { echo "FAIL  orb-bot: the machine was not made"; exit 1; }
KEY=$(cd "$ROOT" && { git rev-parse HEAD; git diff HEAD -- src CMakeLists.txt tests/wireclient.c third_party; git submodule foreach --quiet 'git diff HEAD'; git ls-files -o --exclude-standard src | xargs cat 2>/dev/null; } | shasum | cut -c1-12)
pkgs="python3 git curl ca-certificates dbus-user-session"
[ -x "$W/$KEY/ycoded" ] || pkgs="$pkgs build-essential cmake pkg-config libx11-dev libxcursor-dev libxrandr-dev libxi-dev libxinerama-dev libgl-dev libfontconfig-dev"
echo "--- packages, build"
root "export DEBIAN_FRONTEND=noninteractive; apt-get update -qq >/dev/null && apt-get install -y -qq $pkgs >/dev/null 2>&1" || { echo "FAIL  orb-bot: packages"; exit 1; }
if [ ! -x "$W/$KEY/ycoded" ]; then
    on "git config --global --add safe.directory '*' && rm -rf /tmp/b && cmake -S '$ROOT' -B /tmp/b -DCMAKE_BUILD_TYPE=Release >/tmp/cfg.log 2>&1 && cmake --build /tmp/b -j8 --target ycoded ycode_wireclient >/tmp/build.log 2>&1" \
        || { echo "FAIL  orb-bot: the build for Linux"; on "tail -20 /tmp/build.log"; exit 1; }
    mkdir -p "$W/$KEY" && on "cp /tmp/b/ycoded /tmp/b/ycode_wireclient '$W/$KEY/'"
fi
on "cp '$W/$KEY/ycode_wireclient' /tmp/wc" || exit 1

# ---- the pretend Telegram (the machine's own service: there again after a restart), the agent, as an SSH window installs a build ----
on "systemctl --user disable --now ycode 2>/dev/null; pkill -x ycoded; rm -rf ~/.ycode ~/tg ~/.config/systemd ~/.config/environment.d; mkdir -p ~/.ycode/bin/0.10.0+one ~/tg ~/.config/environment.d; cp '$W/$KEY/ycoded' ~/.ycode/bin/0.10.0+one/ycoded; cp '$ROOT'/tests/mock_*.py ~/tg/"
H=$(on 'echo $HOME'); U=$(on 'id -un')
# (the machine's user lingers from the start, or each `orb` command would begin and end their systemd: what install says when
# they do not is not tried here)
root "loginctl enable-linger $U; printf '[Service]\nUser=$U\nExecStart=/usr/bin/python3 -I $H/tg/mock_telegram.py $H/tg 8443\nRestart=always\n[Install]\nWantedBy=multi-user.target\n' > /etc/systemd/system/mocktg.service; systemctl daemon-reload; systemctl enable --now mocktg 2>/dev/null; systemctl restart mocktg"
on "printf 'YCODE_SELFTEST=1\nYCODE_CORE_LINGER=5\nYCODE_NET_TEST_MAP=\"https://api.telegram.org=http://127.0.0.1:8443\"\n' > ~/.config/environment.d/ycode-test.conf; systemctl --user daemon-reload; systemctl --user show-environment | grep -q YCODE_CORE_LINGER" || { echo "FAIL  orb-bot: the user's environment"; exit 1; }
on "printf '[{\"id\":\"mock\",\"name\":\"Mock agent\",\"command\":\"python3\",\"args\":[\"-I\",\"%s/tg/mock_acp.py\"]}]' ~ > ~/.ycode/agents.json"
bridge() { printf '#!/bin/sh\nexec ~/.ycode/bin/%s/ycoded --bridge\n' "$1"; }
write() { local n=0; [ -n "${2:-}" ] && n=$2; on "printf '%s\n' '{\"update_id\":$n,\"message\":{\"message_id\":$n,\"date\":$(date +%s),\"from\":{\"id\":7,\"is_bot\":false,\"first_name\":\"Owner\"},\"chat\":{\"id\":7,\"type\":\"private\"},\"text\":\"$1\"}}' >> ~/tg/tg-inbox.jsonl"; }
answers() { on "grep -c '\"text\": \"Done' ~/tg/tg-sent.jsonl 2>/dev/null || true"; }   # the agent's own
answered() { local n want=$1 s=${2:-40}; for _ in $(seq "$s"); do n=$(answers); [ "${n:-0}" -ge "$want" ] && return 0; sleep 1; done; return 1; }
core() { on 'p=$(cat ~/.ycode/run/core.pid 2>/dev/null); [ -n "$p" ] && kill -0 "$p" 2>/dev/null && echo "$p"'; }
exe() { on 'readlink /proc/$(cat ~/.ycode/run/core.pid)/exe' 2>/dev/null; }

echo "--- a bot with a channel, no automation"
bridge 0.10.0+one | on 'cat > /tmp/bridge1; chmod +x /tmp/bridge1'
on 'printf "hello t\nsendf CMD_BOT_CREATE s1=Pager s2=mock\nexpect EV_BOT 20000 Pager\ndrain 3000\nsendf CMD_BOT_CHANNEL ver=@ s1={\"kind\":\"telegram\",\"fields\":{\"token\":\"123:TEST\"},\"owner\":\"7\"}\ndrain 2000\n" > /tmp/steps; for i in 1 2 3; do /tmp/wc --spawn /tmp/bridge1 < /tmp/steps > /tmp/wc.out 2>&1 && break; sleep 2; done; cat /tmp/wc.out | tail -2'
write "quick one" 1
answered 1 || bad "the first message was not answered"
sleep 25   # (its idle time is 5 s)
P1=$(core)
write "quick two" 2
if [ -n "$P1" ] && answered 2 && [ "$(core)" = "$P1" ]; then ok "a channel alone keeps the core: five times its idle time with nobody connected, then answered"; else bad "the core did not stay for its channel"; fi

echo "--- the service"
OUT=$(on '~/.ycode/bin/0.10.0+one/ycoded service install' 2>&1); echo "$OUT" | sed 's/^/      /'
until_on 20 'systemctl --user show ycode -p MainPID --value | grep -qx "$(cat ~/.ycode/run/core.pid)"'
P2=$(core)
write "quick three" 3
if [ -n "$P2" ] && [ "$P2" != "$P1" ] && answered 3 && grep -q "takes over once" <<<"$OUT" && [ "$(on 'readlink ~/.ycode/current')" = "bin/0.10.0+one" ]
then ok "service install: it took over from the core that ran"; else bad "the service did not take over ($P1 -> $P2)"; fi
sleep 12
[ "$(core)" = "$P2" ] || bad "the service's core ended by itself"
on 'kill -9 $(cat ~/.ycode/run/core.pid)'; sleep 1
write "quick four" 4
if answered 4 && [ "$(core)" != "$P2" ]; then ok "the core killed: started again, the message answered"; else bad "the core was not started again"; fi

echo "--- another build"
on 'mkdir -p ~/.ycode/bin/0.11.0+two ~/.ycode/bin/0.9.0+old; cp ~/.ycode/bin/0.10.0+one/ycoded ~/.ycode/bin/0.11.0+two/; cp ~/.ycode/bin/0.10.0+one/ycoded ~/.ycode/bin/0.9.0+old/'
bridge 0.11.0+two | on 'cat > /tmp/bridge2; chmod +x /tmp/bridge2'; bridge 0.9.0+old | on 'cat > /tmp/bridge0; chmod +x /tmp/bridge0'
on 'printf "hello t\ndrain 500\n" | /tmp/wc --spawn /tmp/bridge0 >/dev/null 2>&1'; sleep 6
E0=$(exe)
on 'printf "hello t\ndrain 500\n" | /tmp/wc --spawn /tmp/bridge2 >/dev/null 2>&1'
until_on 20 'readlink /proc/$(cat ~/.ycode/run/core.pid)/exe | grep -q 0.11.0+two'
write "quick five" 5
if [[ "$E0" == */0.10.0+one/ycoded && "$(exe)" == */0.11.0+two/ycoded ]] && answered 5; then ok "a later build takes over by itself, an earlier one does not"; else bad "the builds: $E0, then $(exe)"; fi

echo "--- the machine started again"
orb restart "$M" >/dev/null 2>&1
root "printf '%s\n' '{\"update_id\":6,\"message\":{\"message_id\":6,\"date\":$(date +%s),\"from\":{\"id\":7,\"is_bot\":false,\"first_name\":\"Owner\"},\"chat\":{\"id\":7,\"type\":\"private\"},\"text\":\"quick six\"}}' >> $H/tg/tg-inbox.jsonl"
for _ in $(seq 60); do N=$(root "grep -c '\"text\": \"Done' $H/tg/tg-sent.jsonl"); [ "${N:-0}" -ge 6 ] && break; sleep 1; done
if [ "${N:-0}" -ge 6 ]; then ok "started again, nobody logged in: the message answered"; else bad "after a restart nothing was answered ($N)"; fi

echo "--- its agent signed out"
failed() { until_on 30 "[ \$(grep -c 'Something went wrong' ~/tg/tg-sent.jsonl) -ge $1 ]"; }
write "signed out" 7; failed 1
write "signed out again" 8; failed 2; sleep 3
T=$(on "grep -c 'is not signed in on $M' ~/tg/tg-sent.jsonl")
if [ "$T" = 1 ]; then ok "its agent signed out: its owner told, once"; else bad "signed out: said $T times"; on "tail -4 ~/tg/tg-sent.jsonl"; fi

echo "--- uninstalled"
OUT=$(on '~/.ycode/bin/0.11.0+two/ycoded service status; ~/.ycode/bin/0.11.0+two/ycoded service uninstall; ~/.ycode/bin/0.11.0+two/ycoded service status' 2>&1)
if grep -q "service: on" <<<"$OUT" && [ "$(tail -2 <<<"$OUT" | tr '\n' ' ')" = "service: off core: not running " ] && ! on 'ls ~/.config/systemd/user/ycode.service 2>/dev/null'
then ok "uninstalled: ended, nothing left"; else bad "uninstall: $OUT"; fi
exit $fail
