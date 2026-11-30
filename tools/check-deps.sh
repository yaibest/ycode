#!/bin/bash
# The layers of src/ include only what is below them (CLAUDE.md, 目录):
#   base < text < syntax;  base < proto;  base < os;  base < media;  base < diagram;
#   core: base proto text syntax media os;   ui: base proto text syntax media diagram os (and CUI).
# core and ui never include each other: they meet only in proto/ (messages, the link).
# Also: CUI only in ui/; the UI does not open the project's files itself (CLAUDE.md R1), except the
# files listed in R1_EXCEPTIONS, each with the reason it still does.
# Prints what breaks a rule and exits 1. tests/run.sh runs it.
cd "$(dirname "$0")/.."
status=0

allowed() {   # allowed <layer>: the include prefixes it may use
    case $1 in
    base)   echo "base" ;;
    proto)  echo "base proto" ;;
    text)   echo "base text" ;;
    syntax) echo "base text syntax" ;;
    os)     echo "base os" ;;
    media)  echo "base media" ;;
    diagram) echo "base diagram" ;;
    core)   echo "base proto text syntax media os core" ;;
    ui)     echo "base proto text syntax media diagram os ui" ;;
    esac
}

for layer in base proto text syntax media diagram os core ui; do
    ok=" $(allowed $layer) "
    while IFS= read -r hit; do
        file=${hit%%:*}
        rest=${hit#*:}; line=${rest%%:*}
        dep=$(sed -n 's/.*#include "\([a-z_]*\)\/.*/\1/p' <<<"$rest")
        if [[ "$ok" != *" $dep "* ]]; then
            echo "check-deps: $file:$line: $layer may not include $dep/"
            status=1
        fi
    done < <(grep -rn '#include "[a-z_]*/' "src/$layer" --include='*.c' --include='*.h' --include='*.m' --include='*.inc')
done

while IFS= read -r hit; do
    case $hit in src/ui/*) ;; *) echo "check-deps: $hit: CUI is for src/ui only"; status=1 ;; esac
done < <(grep -rn '#include <cui/' src)

# the tray (ui/tray/, its own small program ycode-tray): base, proto, os, ui/lang and the socket link; never CUI or the
# window's code (docs/design/product/tray-resident.md)
while IFS= read -r hit; do
    case $hit in
        *'"base/'*|*'"proto/'*|*'"os/'*|*'"ui/lang/'*) ;;
        *) echo "check-deps: $hit: the tray uses base, proto, os and ui/lang only"; status=1 ;;
    esac
done < <(grep -rn '#include ["<]' src/ui/tray | grep -v '#include <[a-z]*\.h>\|#include <uv.h>\|#include <yyjson.h>')

# R1: the UI asks the core for the project's files. These still read them themselves:
R1_EXCEPTIONS=(
    src/ui/look/fonts.c      # the system's font files, not the project's
    src/ui/look/fontlist.c   # the system's and the user's font folders, scanned for the font settings: not the project's
    src/ui/tray/tray.c       # the self test's menu file and its click file (YCODE_TRAY_TEST), in the data folder's place
    src/ui/link_socket.c     # the core process's token in the data folder (run/core.token): the link's own, not the project's
    src/ui/editor/park.c     # files over 1 MB, read or mapped by the editor (remote: a range resource, design 18.2)
    src/ui/views/files.c     # the image preview, decoded from its path (remote: bytes in the file resource)
    src/ui/test/selftest.c   # self tests
    src/ui/test/bench.c      # benchmarks
)
while IFS= read -r hit; do
    file=${hit%%:*}
    skip=0
    for e in "${R1_EXCEPTIONS[@]}"; do [ "$file" = "$e" ] && skip=1; done
    [ $skip = 1 ] && continue
    echo "check-deps: $hit: the UI opens a file itself (CLAUDE.md R1)"
    status=1
done < <(grep -rnE '\b(fopen|opendir|yc_read_file|yc_file_map|cui_image_load)\(|[^_a-z]stat\(' src/ui --include='*.c')

# A8: the core sends no English: a toast is an id (YC_T / yc_t) or an outside program's own words, never a literal
while IFS= read -r hit; do
    echo "check-deps: $hit: a toast with English in it (CLAUDE.md: core 不发英文; use YC_T)"
    status=1
done < <(grep -rnE 'yc_toast\("' src/core --include='*.c')

exit $status
