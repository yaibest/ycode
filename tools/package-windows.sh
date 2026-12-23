#!/bin/sh
# Builds ycode for Windows (Release, x64) and packages it:
#   build-release-win/ycode-<version>-windows-x64-setup.exe   the installer (NSIS: packaging/windows/ycode.nsi)
#   build-release-win/ycode-<version>-windows-x64.zip         the same files, to unpack anywhere
#
# On Windows (Git Bash / MSYS2) it delegates to tools/package-windows.ps1 (Visual Studio + NSIS) unless --mingw is given.
# On macOS / Linux it cross-compiles with MinGW-w64 (packaging/windows/mingw-x64.cmake) and builds the installer with
# makensis (e.g. on macOS: brew install mingw-w64 makensis).
set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)
FORCE_MINGW=0
for a in "$@"; do
    case $a in
        --mingw) FORCE_MINGW=1 ;;
        *) echo "usage: $0 [--mingw]" >&2; exit 2 ;;
    esac
done

# On Windows, prefer the native Visual Studio + NSIS script (supports signtool / YCODE_SIGN_CERT)
if [ $FORCE_MINGW = 0 ]; then
    case "$(uname -s)" in
        MINGW*|MSYS*|CYGWIN*)
            exec powershell.exe -ExecutionPolicy Bypass -File "$ROOT/tools/package-windows.ps1"
            ;;
    esac
fi

need() {
    command -v "$1" >/dev/null 2>&1 || { echo "missing $1 ($2)" >&2; exit 1; }
}
need cmake "brew install cmake"
need x86_64-w64-mingw32-gcc "brew install mingw-w64"
need x86_64-w64-mingw32-windres "brew install mingw-w64"
need makensis "brew install makensis"
need zip "install zip"

GHOSTTY_LIB="$ROOT/third_party/libghostty-vt/lib/windows-x64/ghostty-vt-static.lib"
[ -f "$GHOSTTY_LIB" ] || { echo "missing $GHOSTTY_LIB (see tools/build-libghostty-vt.sh)" >&2; exit 1; }

VERSION=$("$ROOT/tools/version.sh")   # 0.3.0, or 0.3.0-beta.1 for a preview
NUMVERSION=$("$ROOT/tools/version.sh" --number)
[ -n "$VERSION" ] || { echo "could not read VERSION from CMakeLists.txt" >&2; exit 1; }

B="$ROOT/build-release-win"
BASE="ycode-$VERSION-windows-x64"
JOBS=$(sysctl -n hw.ncpu 2>/dev/null || getconf _NPROCESSORS_ONLN 2>/dev/null || echo 8)

# ---- build ----
cmake -S "$ROOT" -B "$B" \
    -DCMAKE_TOOLCHAIN_FILE="$ROOT/packaging/windows/mingw-x64.cmake" \
    -DCMAKE_BUILD_TYPE=Release -DYCODE_SELFTEST=$([ -n "${YCODE_PACKAGE_SELFTEST:-}" ] && echo ON || echo OFF) >/dev/null   # (T5: no self tests in what people get)
cmake --build "$B" -j"$JOBS" --target ycode

# ---- stage: exactly what the package holds (the ycode component of packaging/packaging.cmake) ----
STAGE="$B/stage"
rm -rf "$STAGE"
cmake --install "$B" --component ycode --prefix "$STAGE" --strip >/dev/null

# Verify the executable only imports standard Windows system / UCRT DLLs (no stray MinGW runtime DLLs)
if command -v x86_64-w64-mingw32-objdump >/dev/null 2>&1; then
    BAD_DLLS=$(x86_64-w64-mingw32-objdump -p "$STAGE/ycode.exe" | awk '/DLL Name:/ { print $3 }' | grep -iE '^(libgcc|libwinpthread|libstdc\+\+)' || true)
    if [ -n "$BAD_DLLS" ]; then
        echo "unexpected runtime DLL dependency in ycode.exe: $BAD_DLLS" >&2
        exit 1
    fi
fi

# ---- the installer's file lists: File lines per folder, then Delete lines and the folders deepest first ----
FILES_NSH="$B/files.nsh"
UNFILES_NSH="$B/unfiles.nsh"
# UTF-8 BOM so makensis reads the included files as UTF-8
printf '\357\273\277' > "$FILES_NSH"
printf '\357\273\277' > "$UNFILES_NSH"

DIRS=$(cd "$STAGE" && find . -type d | sed 's|^\.$||; s|^\./||' | sort)
printf '%s\n' "$DIRS" | while IFS= read -r d; do
    if [ -n "$d" ]; then
        wdir=$(printf '%s' "$d" | tr '/' '\\')
        full="$STAGE/$d"
        printf 'SetOutPath "$INSTDIR\\%s"\n' "$wdir" >> "$FILES_NSH"
    else
        wdir=""
        full="$STAGE"
        printf 'SetOutPath "$INSTDIR"\n' >> "$FILES_NSH"
    fi
    find "$full" -maxdepth 1 -type f | sort | while IFS= read -r f; do
        name=$(basename "$f")
        printf 'File "%s"\n' "$f" >> "$FILES_NSH"
        if [ -n "$wdir" ]; then
            printf 'Delete "$INSTDIR\\%s\\%s"\n' "$wdir" "$name" >> "$UNFILES_NSH"
        else
            printf 'Delete "$INSTDIR\\%s"\n' "$name" >> "$UNFILES_NSH"
        fi
    done
done
printf 'SetOutPath "$INSTDIR"\n' >> "$FILES_NSH"
# Subdirectories removed deepest-first on uninstall
printf '%s\n' "$DIRS" | awk 'NF { print length($0) "\t" $0 }' | sort -rn | cut -f2- | while IFS= read -r d; do
    wdir=$(printf '%s' "$d" | tr '/' '\\')
    printf 'RMDir "$INSTDIR\\%s"\n' "$wdir" >> "$UNFILES_NSH"
done

# ---- the installer ----
SETUP="$B/$BASE-setup.exe"
rm -f "$SETUP"
makensis -V2 -INPUTCHARSET UTF8 \
    "-DVERSION=$VERSION" \
    "-DNUMVERSION=$NUMVERSION" \
    "-DFILES=$FILES_NSH" \
    "-DUNFILES=$UNFILES_NSH" \
    "-DOUT=$SETUP" \
    "$ROOT/packaging/windows/ycode.nsi"

# ---- the zip ----
ZIP="$B/$BASE.zip"
rm -f "$ZIP"
(cd "$STAGE" && zip -q -r "$ZIP" .)

echo "$SETUP"
echo "$ZIP"
