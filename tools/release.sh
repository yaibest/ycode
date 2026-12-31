#!/bin/bash
# Makes a release (docs/releasing.md), or takes one back.
#
#   tools/release.sh 0.3.0              a release: checks, tests, the version set, a commit "Release 0.3.0", tag v0.3.0
#   tools/release.sh 0.3.0-beta.1       a preview (the update's preview channel); --quick is enough for one
#   tools/release.sh 0.3.0 --quick      the unit tests and the layer checks only, not the 10 minutes of self tests
#   tools/release.sh --pull 0.3.0       a published release taken back: made a draft again, the website told; the
#                                       update manifests go back to the release before it (installs that have it keep it)
#
# It asks before it pushes. The tag starts .github/workflows/release.yml, which builds, signs and publishes the release
# and tells the website: the download page and the app see it some minutes later (a draft instead, published by hand,
# with the repository variable RELEASE_DRAFT=true).
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT"
die() { echo "release: $*" >&2; exit 1; }
ask() { local a; read -r -p "$1 [y/N] " a; [ "$a" = y ] || [ "$a" = Y ]; }

if [ "${1:-}" = --pull ]; then
    V=${2:-}; [ -n "$V" ] || die "usage: $0 --pull X.Y.Z"
    command -v gh >/dev/null || die "needs gh"
    gh release view "v$V" >/dev/null || die "no release v$V"
    ask "Take v$V back (made a draft: the download page and the update manifests go back to the release before it)?" || exit 1
    gh release edit "v$V" --draft=true
    SITE=$(gh variable get SITE_REPO 2>/dev/null || echo yaibest/ycode-site)
    gh api "repos/$SITE/dispatches" -f event_type=ycode-release -f "client_payload[tag]=pulled-v$V" &&
        echo "release: v$V is a draft again; $SITE builds again (the manifests then name the release before it)" ||
        echo "release: v$V is a draft again; start the website's build yourself (gh workflow run -R $SITE site.yml)"
    exit 0
fi

V=${1:-}; QUICK=0
[ "${2:-}" = --quick ] && QUICK=1
[[ "$V" =~ ^([0-9]+\.[0-9]+\.[0-9]+)(-([0-9A-Za-z.-]+))?$ ]] || die "usage: $0 X.Y.Z[-beta.N] [--quick] | --pull X.Y.Z"
NUM=${BASH_REMATCH[1]}; PRE=${BASH_REMATCH[3]:-}

# ---- the libraries (a preview too): ours at releases of theirs, the forks' commits pushed; all that are not, said at once ----
echo "== the shared libraries"
LIBS=0
tools/check-lib-tags.sh || LIBS=1
tools/sub.sh check >&2 || LIBS=1
[ $LIBS = 0 ] || die "the libraries above are not at a release of theirs, or not pushed: nothing was built or changed"

[ -x "$(git rev-parse --git-path hooks)/pre-push" ] || echo "release: note: the pre-push hook is not installed (make hooks)" >&2

# ---- where we are ----
BRANCH=$(git rev-parse --abbrev-ref HEAD)
[[ "$BRANCH" = master || "$BRANCH" == release/* ]] || die "on $BRANCH: releases are made from master or release/X.Y"
[ -z "$(git status --porcelain)" ] || die "the working tree has changes: commit or stash them first"
git fetch -q origin "$BRANCH"
[ "$(git rev-parse HEAD)" = "$(git rev-parse "origin/$BRANCH")" ] || die "$BRANCH is not what origin/$BRANCH is: pull or push first"
git rev-parse -q --verify "refs/tags/v$V" >/dev/null && die "tag v$V exists"
LAST=$(git tag -l 'v*' --sort=-v:refname | head -1)
if [ -n "$LAST" ]; then
    python3 -I - "$V" "${LAST#v}" <<'EOF' || die "$V is not after the last release ${LAST#v}"
import re, sys
def key(v):
    m = re.fullmatch(r'(\d+)\.(\d+)\.(\d+)(?:-([0-9A-Za-z.-]+))?', v)
    pre = m.group(4)
    ids = [(0, int(x), '') if x.isdigit() else (1, 0, x) for x in pre.split('.')] if pre else []
    return (int(m.group(1)), int(m.group(2)), int(m.group(3)), 0 if pre else 1, ids)
sys.exit(0 if key(sys.argv[1]) > key(sys.argv[2]) else 1)
EOF
fi

# ---- the changelog (a preview's is its release's, still marked not released) ----
for l in en zh; do
    f="changelog/$NUM.$l.md"
    [ -f "$f" ] || die "no $f (changelog/README.md says what goes in it)"
    D=$(sed -n 's/^date: *\([0-9-]*\).*/\1/p' "$f")
    [ -n "$D" ] || die "$f has no date"
done

# ---- the gates ----
echo "== build and unit tests"
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug -DYCODE_ASAN=ON >/dev/null
cmake --build build -j8 >/dev/null
build/ycode_unit | tail -1 | grep -q " 0 failed" || die "unit tests failed (build/ycode_unit)"
tools/check-deps.sh >/dev/null || die "tools/check-deps.sh"
python3 -I tools/gen-third-party-licenses.py --check >/dev/null || die "THIRD-PARTY-LICENSES.txt is out of date (tools/gen-third-party-licenses.py)"
echo "== fuzz seeds"
tools/fuzz.sh replay >/dev/null 2>&1 || die "tools/fuzz.sh replay"
if [ $QUICK = 0 ]; then
    echo "== self tests (about 10 minutes)"
    tests/run.sh || die "tests/run.sh failed (docs/testing.md lists the known failures)"
fi

# ---- the version, the commit, the tag ----
sed -i.bak -E "s/^project\(ycode VERSION [0-9.]+ /project(ycode VERSION $NUM /" CMakeLists.txt
sed -i.bak -E "s/^set\(YCODE_PRERELEASE \"[^\"]*\"\)/set(YCODE_PRERELEASE \"$PRE\")/" CMakeLists.txt
rm -f CMakeLists.txt.bak
[ "$(tools/version.sh)" = "$V" ] || die "CMakeLists.txt did not take $V (tools/version.sh says $(tools/version.sh))"
if [ -z "$PRE" ]; then   # a release: its changelog is released, dated today
    for l in en zh; do
        f="changelog/$NUM.$l.md"
        sed -i.bak -E "s/^released: .*/released: true/; s/^date: .*/date: $(date +%Y-%m-%d)/" "$f" && rm -f "$f.bak"
    done
fi
git add CMakeLists.txt changelog/
git commit -q -m "Release $V"
git tag -a "v$V" -m "YCode $V"
echo "release: committed and tagged v$V"
git --no-pager show --stat HEAD | tail -5
if ask "Push $BRANCH and v$V (starts the release build)?"; then
    git push -q origin "$BRANCH" "v$V"
    echo "release: pushed. .github/workflows/release.yml builds, signs and publishes it, then the website (gh run watch)."
else
    echo "release: not pushed. To push later: git push origin $BRANCH v$V   To undo: git tag -d v$V && git reset --hard HEAD~1"
fi
