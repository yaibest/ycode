#!/bin/bash
# The command as it is sent (core/ssh/sshwrap.c), against the lab's six login shells at once: `shells.sh <lab dir> <ycode_sshwrap>`
# (ycode_sshwrap: tests/ssh/wrapcli.c, prints the wrapped form of its standard input).
set -u
dir=$1 wrap=$2 fails=$(mktemp)
[ -x "$wrap" ] || { echo "ssh shells: no $wrap"; exit 2; }
ask() { # name shell script expected
    got=$(ssh -F "$dir/config" -o BatchMode=yes -o LogLevel=ERROR -o ControlPath=none "lab-s_$2" "$(printf '%s' "$3" | "$wrap")" 2>/dev/null </dev/null; echo "rc$?")
    [ "$got" = "$4" ] || { echo "$2: $1: got <${got:0:120}> wanted <${4:0:120}>" >> "$fails"; }
}
long=$(head -c 30000 /dev/zero | tr '\0' x)
one() {
    ask quotes "$1" "echo 'a b' \"c'd\"" $'a b c\'d\nrc0'
    ask newline "$1" $'echo a\necho b\n' $'a\nb\nrc0'
    ask bang "$1" "echo 'x!y' !! '!'" $'x!y !! !\nrc0'
    ask backslash "$1" "printf '%s\\n' 'a\\\\b\\n' \\\\" $'a\\\\b\\n\n\\\nrc0'
    ask dollar "$1" 'x=3; echo $x "$x" '"'"'$x'"'"' `echo t` $((x+1))' $'3 3 $x t 4\nrc0'
    ask utf8 "$1" "echo '中文 ñ'" $'中文 ñ\nrc0'
    ask heredoc "$1" $'cat <<\'EOF\'\nit\'s $HOME \\n !x\nEOF' $'it\'s $HOME \\n !x\nrc0'
    ask percent "$1" "echo 100%d '%s' %b" $'100%d %s %b\nrc0'
    ask long "$1" "echo '$long' | wc -c | tr -d ' '" $'30001\nrc0'
    ask status "$1" 'exit 7' 'rc7'
}
for s in bash dash zsh fish tcsh ash; do one $s & done; wait
n=$(grep -c ': got <' "$fails"); head -8 "$fails"; rm -f "$fails"
echo "ssh shells: $((60 - n)) ok, $((n)) failed"; [ "$n" -eq 0 ]
