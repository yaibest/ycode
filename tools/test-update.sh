#!/bin/bash
# The in-app update end to end, on macOS (docs/releasing.md): a packaged YCode.app in a folder of its own finds a newer
# version in a manifest signed with a throwaway key and served over HTTPS from this machine, downloads it, checks it,
# and puts it in place when its window ends; the app on disk is then the new one.
#
#   tools/test-update.sh [path/to/YCode.app]     default build-release-test/dist/YCode.app, which
#                                                YCODE_PACKAGE_SELFTEST=1 tools/package-macos.sh makes: the packages
#                                                people get have no self test in them, and this drives one
#
# Needs minisign (brew install minisign), openssl and python3. Nothing of yours is touched: its own data folder, its
# own copy of the app, a server on 127.0.0.1 that ends with it.
set -euo pipefail
export YCODE_HIDDEN=${YCODE_HIDDEN:-1}   # nothing on this computer's screen (tests/run.sh, tests/offscreen.sh)
ROOT=$(cd "$(dirname "$0")/.." && pwd)
SRC=${1:-$ROOT/build-release-test/dist/YCode.app}
[ "$(uname)" = Darwin ] || { echo "macOS only" >&2; exit 2; }
[ -d "$SRC" ] || { echo "no $SRC (YCODE_PACKAGE_SELFTEST=1 tools/package-macos.sh)" >&2; exit 2; }
grep -q YCODE_SELFTEST_UPDATE "$SRC/Contents/MacOS/ycode" || { echo "$SRC has no self tests in it: YCODE_PACKAGE_SELFTEST=1 tools/package-macos.sh" >&2; exit 2; }
for t in minisign openssl python3; do command -v $t >/dev/null || { echo "needs $t" >&2; exit 2; }; done
W=$(mktemp -d "${TMPDIR:-/tmp}/ycode-update-test.XXXXXX")
SRV_PID=
cleanup() { [ -n "$SRV_PID" ] && kill "$SRV_PID" 2>/dev/null || true; }
trap cleanup EXIT
mkdir -p "$W/app" "$W/new" "$W/srv" "$W/data" "$W/shots" "$W/proj"

# the copy that runs, and the "new" one: the same app, its version marked, signed again by whoever signed it (a
# team's app takes only its team's update, src/os/selfupdate_posix.c), ad hoc when that was ad hoc
ditto "$SRC" "$W/app/YCode.app"
ditto "$SRC" "$W/new/YCode.app"
/usr/libexec/PlistBuddy -c "Set :CFBundleShortVersionString 9.9.9" "$W/new/YCode.app/Contents/Info.plist"
SIGNER=$(codesign -dv --verbose=2 "$SRC" 2>&1 | sed -n 's/^Authority=//p' | head -1)
codesign --force --sign "${SIGNER:--}" --preserve-metadata=entitlements,requirements,flags,runtime \
    "$W/new/YCode.app" >/dev/null 2>&1 || { echo "could not sign the new app as ${SIGNER:-ad hoc}" >&2; exit 2; }
ditto -c -k --keepParent "$W/new/YCode.app" "$W/srv/new.zip"
SIZE=$(stat -f %z "$W/srv/new.zip")
SHA=$(shasum -a 256 "$W/srv/new.zip" | cut -d' ' -f1)

# a throwaway key, a certificate for 127.0.0.1, the signed manifest
minisign -G -E -W -p "$W/t.pub" -s "$W/t.key" >/dev/null 2>&1
openssl req -x509 -newkey rsa:2048 -nodes -days 1 -subj /CN=localhost -addext "subjectAltName=IP:127.0.0.1,DNS:localhost" \
    -keyout "$W/cert.key" -out "$W/cert.pem" >/dev/null 2>&1
PORT=$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1])')
cat > "$W/srv/stable.json" <<EOF
{"schema":1,"version":"9.9.9","channel":"stable","date":"2026-12-10","notes":{"en":"https://code.yai.best/changelog/","zh":"https://code.yai.best/zh/changelog/"},
 "summary":{"en":"A test update.","zh":"一次测试更新。"},"rollout":100,
 "files":{"macos-arm64":{"kind":"app-zip","url":"https://127.0.0.1:$PORT/new.zip","size":$SIZE,"sha256":"$SHA"}}}
EOF
minisign -S -s "$W/t.key" -m "$W/srv/stable.json" -t "ycode 9.9.9 test" >/dev/null 2>&1
python3 -I - "$W/srv" "$W/cert.pem" "$W/cert.key" "$PORT" > "$W/server.log" 2>&1 <<'EOF' &
import http.server, ssl, sys, functools
d, cert, key, port = sys.argv[1], sys.argv[2], sys.argv[3], int(sys.argv[4])
h = functools.partial(http.server.SimpleHTTPRequestHandler, directory=d)
s = http.server.HTTPServer(("127.0.0.1", port), h)
c = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); c.load_cert_chain(cert, key)
s.socket = c.wrap_socket(s.socket, server_side=True)
s.serve_forever()
EOF
SRV_PID=$!
sleep 1

(cd "$W/proj" && printf '# demo\n' > README.md && git init -q && git add . && git -c user.email=t@t -c user.name=t commit -qm init)
# the mock agent only (tests/mock_acp.py): the self test's first steps start a thread, and a real agent would cost turns
printf '[{"id":"mock","name":"Mock agent","command":"%s","args":["-I","%s/tests/mock_acp.py"]}]' "$(command -v python3)" "$ROOT" > "$W/data/agents.json"
OUT=$(env YCODE_AGENT=mock YCODE_SELFTEST="$W/proj" YCODE_DATA_DIR="$W/data" YCODE_SHOT_DIR="$W/shots" YCODE_SELFTEST_UPDATE=1 YCODE_SELFTEST_TIMEOUT=150 \
      YCODE_UPDATE_URL="https://127.0.0.1:$PORT/stable.json" YCODE_UPDATE_PUBKEY="$(sed -n 2p "$W/t.pub")" \
      YCODE_HTTP=curl YCODE_HTTP_CACERT="$W/cert.pem" YCODE_UPDATE_FIRST_MS=1500 YCODE_CORE_DISCLAIM=0 \
      "$W/app/YCode.app/Contents/MacOS/ycode" 2>&1) || true
grep -E "selftest: (update|passed|FAILED)|ycode update" <<<"$OUT" || true
# the swap runs once the window's process is gone
for _ in $(seq 1 60); do grep -q "done\|could not\|no plan" "$W/data/update/apply.log" 2>/dev/null && break; sleep 0.5; done
cat "$W/data/update/apply.log" 2>/dev/null || true
V=$(/usr/libexec/PlistBuddy -c "Print :CFBundleShortVersionString" "$W/app/YCode.app/Contents/Info.plist")
if grep -q "selftest: passed" <<<"$OUT" && [ "$V" = 9.9.9 ] && codesign --verify --deep --strict "$W/app/YCode.app" 2>/dev/null; then
    echo "ok    in-app update: the app on disk is the new one ($V); shots in $W/shots"
    exit 0
fi
echo "FAIL  in-app update: the app on disk is $V (work folder $W)"
exit 1
