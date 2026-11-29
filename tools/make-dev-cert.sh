#!/bin/sh
# Makes a code signing certificate of this Mac's own, "ycode dev", so tools/package-macos.sh signs every build
# the same way and macOS keeps the privacy permissions given to ycode.app. An ad hoc signature is the build's
# hash: new with every build, and the system forgets what it allowed (Documents, Desktop, other disks...) and
# asks again. With a certificate the app's designated requirement is its identifier and the certificate,
# the same from build to build.
#
# The certificate is self-signed and not trusted by anyone: it signs for this Mac only (Gatekeeper elsewhere
# still wants a Developer ID, YCODE_SIGN_ID). It lives in a keychain of its own, on the search list, whose
# password is written here (it holds nothing but this certificate), so neither making it nor signing with it
# asks for yours.
#   tools/make-dev-cert.sh            makes it (made already: says so)
#   tools/make-dev-cert.sh --remove   takes the keychain away again
# YCODE_DEV_KEYCHAIN: another keychain file (a test's).
set -eu
NAME="ycode dev"
KC=${YCODE_DEV_KEYCHAIN:-$HOME/Library/Keychains/ycode-dev.keychain-db}
PASS=ycode-dev

on_list() { security list-keychains -d user | tr -d '"' | sed 's/^ *//' | grep -Fxq "$KC"; }

if [ "${1:-}" = --remove ]; then
    if on_list; then
        rest=$(security list-keychains -d user | tr -d '"' | sed 's/^ *//' | grep -Fxv "$KC" || true)
        # shellcheck disable=SC2086
        security list-keychains -d user -s $rest
    fi
    [ -e "$KC" ] && security delete-keychain "$KC"
    echo "removed $KC"
    exit 0
fi

identity() { security find-identity -p codesigning "$KC" 2>/dev/null | awk -v n="\"$NAME\"" 'index($0, n) { print $2; exit }'; }

if [ -e "$KC" ] && [ -n "$(identity)" ]; then
    security unlock-keychain -p "$PASS" "$KC"
    on_list || security list-keychains -d user -s "$KC" $(security list-keychains -d user | tr -d '"')
    echo "$NAME: $(identity) (made already, in $KC)"
    exit 0
fi

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
cat > "$TMP/cert.cnf" <<EOF
[req]
distinguished_name = dn
x509_extensions = ext
prompt = no
[dn]
CN = $NAME
[ext]
basicConstraints = critical,CA:false
keyUsage = critical,digitalSignature
extendedKeyUsage = critical,codeSigning
EOF
openssl req -x509 -newkey rsa:2048 -nodes -keyout "$TMP/key.pem" -out "$TMP/cert.pem" -days 3650 -config "$TMP/cert.cnf" 2>/dev/null
# the keychain reads PKCS#12 only with the old ciphers: OpenSSL 3 needs -legacy, LibreSSL (macOS's own) has them already
openssl pkcs12 -export -legacy -inkey "$TMP/key.pem" -in "$TMP/cert.pem" -out "$TMP/id.p12" -passout pass:x -name "$NAME" 2>/dev/null ||
    openssl pkcs12 -export -inkey "$TMP/key.pem" -in "$TMP/cert.pem" -out "$TMP/id.p12" -passout pass:x -name "$NAME"

[ -e "$KC" ] || security create-keychain -p "$PASS" "$KC"
security set-keychain-settings "$KC"   # never locks by itself
security unlock-keychain -p "$PASS" "$KC"
security import "$TMP/id.p12" -k "$KC" -P x -T /usr/bin/codesign >/dev/null
security set-key-partition-list -S apple-tool:,apple:,codesign: -s -k "$PASS" "$KC" >/dev/null   # codesign uses the key without asking
on_list || security list-keychains -d user -s "$KC" $(security list-keychains -d user | tr -d '"')
echo "$NAME: $(identity) (in $KC); tools/package-macos.sh signs with it from now on"
