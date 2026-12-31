#!/bin/bash
# The shared libraries as submodules (docs/design/libs/libs.md LB7): see where each one stands, push them in the
# order they depend on each other, move one to its branch's newest commit, line the two apps up.
#
#   tools/sub.sh status        each submodule: branch, changes, commits not pushed, the other app's pin
#   tools/sub.sh check         exit 1 when a pinned commit isn't on its remote (tools/hooks/pre-push runs it)
#   tools/sub.sh push          push the submodules that have commits not pushed, dependencies first
#   tools/sub.sh bump <name>   the submodule to its remote branch's newest commit, the CHANGELOG between listed
#   tools/sub.sh sync          the other app's pins: list the differences (--apply: move ours to the newer one)
#
# The other app is $YC_PEER_APP (default ../yremote). Nothing here commits the app's pointers: that stays a
# commit of its own, its message saying what changed in the library (CLAUDE.md "目录与分层").
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd)
PEER=${YC_PEER_APP:-$ROOT/../yremote}
cd "$ROOT"
ORDER="ybase cui ykit yagent libnpf libyremote yremote-kit"   # dependencies first (LB1); names as in third_party/

subs() {   # the submodules of this app, in ORDER, then any others
    local all; all=$(git config -f .gitmodules --get-regexp '^submodule\..*\.path$' | awk '{print $2}')
    local n p
    for n in $ORDER; do grep -qx "third_party/$n" <<<"$all" && echo "third_party/$n"; done
    for p in $all; do case " $ORDER " in *" ${p#third_party/} "*) ;; *) echo "$p" ;; esac; done
}
branch_of() { git config -f .gitmodules "submodule.$1.branch" || echo main; }
pin_in() { git -C "$1" ls-files --stage "$2" 2>/dev/null | awk '$1 == "160000" {print $2}'; }
on_remote() { git -C "$1" branch -r --contains "$2" 2>/dev/null | grep -q .; }

cmd_status() {
    local p b head pin peer dirty ahead
    printf '%-22s %-9s %-9s %-9s %-6s %-6s %s\n' submodule branch pinned peer dirty ahead note
    for p in $(subs); do
        b=$(branch_of "$p"); pin=$(pin_in . "$p" | cut -c1-8)
        head=$(git -C "$p" rev-parse --short=8 HEAD 2>/dev/null || echo -)
        peer=$(pin_in "$PEER" "$p" | cut -c1-8); [ -z "$peer" ] && peer=-
        dirty=$([ -n "$(git -C "$p" status --porcelain 2>/dev/null)" ] && echo yes || echo no)
        git -C "$p" fetch -q origin "$b" 2>/dev/null
        ahead=$(git -C "$p" rev-list --count "origin/$b..HEAD" 2>/dev/null || echo ?)
        local note=""
        [ "$head" != "$pin" ] && note="checked out $head, not the pin;"
        [ "$peer" != - ] && [ "$peer" != "$pin" ] && note="$note pins differ;"
        printf '%-22s %-9s %-9s %-9s %-6s %-6s %s\n' "${p#third_party/}" "$b" "$pin" "$peer" "$dirty" "$ahead" "$note"
    done
}

cmd_check() {   # every pin reachable from a remote branch (else a fresh clone can't check it out)
    local p pin bad=0
    for p in $(subs); do
        pin=$(pin_in . "$p")
        if ! on_remote "$p" "$pin"; then
            git -C "$p" fetch -q origin 2>/dev/null
            on_remote "$p" "$pin" || { echo "not pushed: $p @ ${pin:0:8} (tools/sub.sh push)"; bad=1; }
        fi
    done
    return $bad
}

cmd_push() {
    local p b n
    for p in $(subs); do
        b=$(branch_of "$p")
        n=$(git -C "$p" rev-list --count "origin/$b..HEAD" 2>/dev/null || echo 0)
        [ "$n" = 0 ] && continue
        echo "push $p: $n commit(s) to origin/$b"
        git -C "$p" push origin "HEAD:$b" || exit 1
    done
    git diff --quiet -- third_party || echo "now commit the pointers: git add <the submodules> && git commit (say what changed)"
}

cmd_bump() {
    local name=${1:?usage: tools/sub.sh bump <name>} p b old
    p=third_party/$name; [ -d "$p" ] || { echo "no submodule $p"; exit 1; }
    b=$(branch_of "$p"); old=$(git -C "$p" rev-parse HEAD)
    git -C "$p" fetch -q origin "$b" && git -C "$p" checkout -q "origin/$b" || exit 1
    echo "$name: ${old:0:8} -> $(git -C "$p" rev-parse --short=8 HEAD)"
    git -C "$p" log --oneline "$old..HEAD"
    [ -f "$p/CHANGELOG.md" ] && git -C "$p" diff "$old..HEAD" -- CHANGELOG.md | sed -n 's/^+[^+]/  /p'
}

cmd_sync() {
    local p ours peer apply=${1:-}
    [ -d "$PEER" ] || { echo "no peer app at $PEER (YC_PEER_APP)"; exit 1; }
    for p in $(subs); do
        ours=$(pin_in . "$p"); peer=$(pin_in "$PEER" "$p")
        [ -z "$peer" ] || [ "$ours" = "$peer" ] && continue
        git -C "$p" fetch -q origin 2>/dev/null
        if git -C "$p" merge-base --is-ancestor "$ours" "$peer" 2>/dev/null; then
            echo "$p: ours ${ours:0:8} is behind the peer's ${peer:0:8}"
            [ "$apply" = --apply ] && git -C "$p" checkout -q "$peer" && echo "  moved to ${peer:0:8}"
        elif git -C "$p" merge-base --is-ancestor "$peer" "$ours" 2>/dev/null; then
            echo "$p: ours ${ours:0:8} is ahead of the peer's ${peer:0:8} (move the peer: tools/sub.sh sync there)"
        else
            echo "$p: ours ${ours:0:8} and the peer's ${peer:0:8} have diverged: merge in the library first"
        fi
    done
}

case "${1:-status}" in
    status) cmd_status ;;
    check) cmd_check ;;
    push) cmd_push ;;
    bump) shift; cmd_bump "$@" ;;
    sync) shift; cmd_sync "$@" ;;
    *) sed -n '2,13p' "$0"; exit 2 ;;
esac
