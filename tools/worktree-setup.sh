#!/bin/bash
# A new git worktree of ycode made ready to build and check: .ycode/run.json runs it once in each new one; by hand it
# runs from the worktree's own folder, any number of times.
#
# Nothing here uses the network unless it has to: a submodule comes from the main checkout's own copy of it (.git/modules),
# which also has the commits that are pinned but not pushed yet. Only when that copy lacks the commit is its address asked.
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT"
COMMON=$(cd "$(git rev-parse --git-common-dir)" && pwd)
MAIN=${YCODE_PROJECT_ROOT:-$(dirname "$COMMON")}
[ "$MAIN" != "$ROOT" ] || { echo "this is the main checkout: nothing to set up"; exit 0; }
t0=$SECONDS

git config -f .gitmodules --get-regexp '^submodule\..*\.path$' | while read -r key dir; do
    name=${key#submodule.}; name=${name%.path}
    url=$(git config -f .gitmodules "submodule.$name.url")
    pin=$(git ls-files --stage -- "$dir" | awk '$1 == "160000" { print $2 }')
    own=$COMMON/modules/$name
    [ -n "$pin" ] || continue
    [ "$(git -C "$dir" rev-parse HEAD 2>/dev/null)" = "$pin" ] && [ -e "$dir/.git" ] && continue
    if git --git-dir="$own" cat-file -e "$pin^{commit}" 2>/dev/null; then
        # (this one address is a folder of this computer, so the file protocol is let through for it alone)
        git -c protocol.file.allow=always -c "submodule.$name.url=$own" submodule --quiet update --init -- "$dir"
        git -C "$dir" remote set-url origin "$url"
    else
        echo "$dir: ${pin:0:8} is not in the main checkout, asking $url"
        git submodule --quiet update --init -- "$dir"
    fi
done

# the compiler that check-cross.sh uses is not versioned: the main checkout's, linked
for z in "$MAIN"/tools/zig-*; do
    [ -d "$z" ] && [ ! -e "tools/$(basename "$z")" ] && ln -s "$z" tools/
done
echo "code ready ($((SECONDS - t0)) s)"

log=build/worktree-setup.log
mkdir -p build
if ! { cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug -DYCODE_ASAN=ON &&
       cmake --build build -j8 --target ycode ycode_unit ycode_core_unit ycode_client_unit; } >"$log" 2>&1; then
    grep -E ' error[: ]|\*\*\*' "$log" | head -20
    echo "it did not build: the whole output is in $log"
    exit 1
fi
echo "built ($((SECONDS - t0)) s)"
