#!/bin/sh
# An SSH host's build (ycoded) packed as its release asset (docs/remote.md "主机的构建"):
#   tools/pack-hostbuild.sh <ycoded> <machine>     ->  <dir of ycoded>/ycoded-<machine>.xz
# xz -9e with the executable filter of that machine (x86 for x64, ARM64 for arm64: a few percent smaller), a 32 MiB
# dictionary (more than the file: as small as 64 MiB, less memory to unpack), CRC64. The window keeps it as it comes,
# sends it as it is to a host whose xz unpacks it (the ARM64 filter needs xz 5.4) and unpacks it itself for the others
# (core/remote/hostbuild.c's filter_of / xz_min_of say the same). Needs xz 5.4 or newer here.
set -eu
[ $# -eq 2 ] || { echo "usage: $0 <ycoded> <machine: linux-x64, linux-arm64, macos-arm64>" >&2; exit 2; }
IN=$1
M=$2
command -v xz >/dev/null 2>&1 || { echo "needs xz (5.4 or newer)" >&2; exit 1; }
V=$(xz --version | sed -n '1s/^xz (XZ Utils) //p')
case $V in 5.[4-9]*|5.[1-9][0-9]*|[6-9]*) ;; *) echo "needs xz 5.4 or newer (this is ${V:-unknown})" >&2; exit 1 ;; esac
case $M in
    *-x64) F=--x86 ;;
    *-arm64) F=--arm64 ;;
    *) echo "unknown machine $M" >&2; exit 2 ;;
esac
OUT="$(dirname "$IN")/ycoded-$M.xz"
xz --format=xz --check=crc64 $F --lzma2=preset=9e,dict=32MiB -c "$IN" > "$OUT.tmp"
xz -t "$OUT.tmp"
mv "$OUT.tmp" "$OUT"
printf '%s: %s -> %s bytes\n' "$OUT" "$(wc -c < "$IN" | tr -d ' ')" "$(wc -c < "$OUT" | tr -d ' ')"
