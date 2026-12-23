#!/bin/sh
# Builds ycode for Linux (Release) and packages it with CPack (packaging/packaging.cmake):
#   build-linux-<arch>/ycode_<version>_<debarch>.deb         Debian, Ubuntu
#   build-linux-<arch>/ycode-<version>-1.<arch>.rpm          Fedora, RHEL, openSUSE
#   build-linux-<arch>/ycode-<version>-linux-<arch>.tar.gz   anywhere (usr/bin, usr/share)
# On Linux it builds here (needs cmake, a C compiler, the libX11 headers and, for the .rpm, rpmbuild). Elsewhere, or
# with --docker, it builds in packaging/linux/Dockerfile's image (glibc 2.28, so the packages run on older systems
# too); --arch arm64 builds for 64-bit ARM (third_party/libghostty-vt has to have lib/linux-arm64 first:
# tools/build-libghostty-vt.sh linux-arm64).
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
DOCKER=0
ARCH=x64
while [ $# -gt 0 ]; do
    case $1 in
        --docker) DOCKER=1 ;;
        --arch) ARCH=$2; shift ;;
        *) echo "usage: $0 [--docker] [--arch x64|arm64]" >&2; exit 2 ;;
    esac
    shift
done
case $ARCH in
    x64) PLATFORM=linux/amd64 ;;
    arm64) PLATFORM=linux/arm64 ;;
    *) echo "unknown arch $ARCH" >&2; exit 2 ;;
esac
[ "$(uname -s)" = Linux ] || DOCKER=1
if [ -z "${YCODE_IN_DOCKER:-}" ] && [ $DOCKER = 1 ]; then
    command -v docker >/dev/null 2>&1 || { echo "needs docker (or run it on Linux)" >&2; exit 1; }
    IMAGE=ycode-linux-build:$ARCH
    docker build --platform "$PLATFORM" -t "$IMAGE" "$ROOT/packaging/linux"
    exec docker run --rm --platform "$PLATFORM" -e YCODE_IN_DOCKER=1 -e YCODE_PACKAGE_SELFTEST="${YCODE_PACKAGE_SELFTEST:-}" -u "$(id -u):$(id -g)" -e HOME=/tmp \
        -v "$ROOT:/src" -w /src "$IMAGE" sh tools/package-linux.sh --arch "$ARCH"
fi
B="$ROOT/build-linux-$ARCH"
cmake -S "$ROOT" -B "$B" -DCMAKE_BUILD_TYPE=Release -DYCODE_SELFTEST=$([ -n "${YCODE_PACKAGE_SELFTEST:-}" ] && echo ON || echo OFF) >/dev/null   # (T5: no self tests in what people get)
cmake --build "$B" -j"$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)" --target ycode ycode_unit ycoded
# batch 9: the core with no window for SSH hosts (docs/remote.md), installed beside ycode, and on its own as a release
# asset the macOS app carries (a window sends it to a host that has not this build)
cp "$B/ycoded" "$B/ycoded-linux-$ARCH" && strip "$B/ycoded-linux-$ARCH" 2>/dev/null || true
# T7: the unit tests on this system first (the only place the Linux code runs): a failure stops the packaging
unit=$("$B/ycode_unit" 2>&1); echo "$unit" | tail -1
echo "$unit" | tail -1 | grep -q " 0 failed" || { echo "$unit" | grep FAIL | head -20; echo "unit tests failed: no packages" >&2; exit 1; }
GENS="DEB;TGZ"
if command -v rpmbuild >/dev/null 2>&1; then GENS="DEB;RPM;TGZ"; else echo "no rpmbuild: skipping the .rpm" >&2; fi
(cd "$B" && cpack -G "$GENS" -C Release)
ls -1 "$B"/*.deb "$B"/*.rpm "$B"/*.tar.gz 2>/dev/null
