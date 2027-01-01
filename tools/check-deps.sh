#!/bin/bash
# The layers of src/ include only what is below them (CLAUDE.md, 目录). base, text, syntax, os, media and diagram are
# ybase's (third_party/ybase, its own tools/check-deps.sh); ycode's layers include them as "base/..." and so on:
#   base < proto;
#   core: base proto text syntax media os;   client: base proto text syntax os;
#   ui: base proto text syntax media diagram os client (and CUI);   desk (the desk agent, plan 19): base proto os.
# libyremote's headers (yremote/...) by layer: see the rule further down.
# core and ui never include each other: they meet only in proto/ (messages, the link). client (plan 17) is shared by the
# window and the phone apps: never core, ui or CUI.
# Also: CUI only in ui/; the UI does not open the project's files itself (CLAUDE.md R1), except the
# files listed in R1_EXCEPTIONS, each with the reason it still does.
# Prints what breaks a rule and exits 1. tests/run.sh runs it.
cd "$(dirname "$0")/.."
status=0

allowed() {   # allowed <layer>: the include prefixes it may use
    case $1 in
    proto)  echo "base proto" ;;
    core)   echo "base proto text syntax media os core llm rpc mcp tool model present drv yremote" ;;
    client) echo "base proto text syntax os client present yremote" ;;
    ui)     echo "base proto text syntax media diagram os client ui present yremote" ;;
    desk)   echo "base proto os desk yremote" ;;
    esac
}

for layer in proto core client ui desk; do
    [ -d "src/$layer" ] || continue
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

# libyremote (docs/design/remote/desktop.md "分层"): the core only the grants' messages (it runs no engine, no libnpf
# of the desk); the client the viewer engine and the protocol; the desk agent (src/desk/) the host, the service, the
# session and the protocol; the window everything, its views (yremote/ui/) included
while IFS= read -r hit; do
    file=${hit%%:*}
    inc=$(sed -n 's/.*#include "yremote\/\([^"]*\)".*/\1/p' <<<"${hit#*:}")
    case $file in
        src/core/*)   [[ $inc == proto/grant.h || $inc == os/svc.h || $inc == os/admin.h || $inc == os/spawn.h || $inc == proto/upipe.h || $inc == proto/caps.h || $inc == session/node.h ]] && continue ;;   # (D6: the service installed? its installer elevated; remote/tools.c: the pipe to --tools-host, the grants and the channels' tags in it)
        src/client/*) [[ $inc == viewer/* || $inc == proto/* || $inc == session/node.h ]] && continue ;;
        src/desk/*)   [[ $inc == host/* || $inc == service/* || $inc == session/* || $inc == proto/* || $inc == os/* || $inc == base/* ]] && continue ;;
        src/ui/*)     continue ;;
    esac
    echo "check-deps: $hit: this layer may not include yremote/$inc (desktop.md 分层)"
    status=1
done < <(grep -rn '#include "yremote/' src --include='*.c' --include='*.h' --include='*.m')

# the tray (ui/tray/, run in the resident process `ycode --core` beside the core: batch 11): base, proto, os, ui/lang (over
# ykit/i18n.h: no CUI in it) and ykit's tray (ykit/tray.h: no CUI in it); never CUI or the window's code
# (docs/design/product/tray-resident.md)
while IFS= read -r hit; do
    case $hit in
        *'"base/'*|*'"proto/'*|*'"os/'*|*'"ui/lang/'*|*'"ui/tray/'*|*'<ykit/tray.h>'*) ;;
        *) echo "check-deps: $hit: the tray uses base, proto, os and ui/lang only"; status=1 ;;
    esac
done < <(grep -rn '#include ["<]' src/ui/tray | grep -v '#include <[a-z]*\.h>\|#include <uv.h>\|#include <yyjson.h>')

# R1: the UI asks the core for the project's files. These still read them themselves:
R1_EXCEPTIONS=(
    src/ui/look/fonts.c      # the system's font files, not the project's
    src/ui/look/fontlist.c   # the system's and the user's font folders, scanned for the font settings: not the project's
    src/ui/look/thumbs.c     # a file of this computer's dropped on a remote environment's composer, uploaded to its core
    src/ui/tray/tray.c       # the self test's menu file and its click file (YCODE_TRAY_TEST), in the data folder's place
    src/ui/link_socket.c     # the core process's token in the data folder (run/core.token): the link's own, not the project's
    src/ui/link_ssh.c        # batch 9: this program's ycoded build for an SSH host, sent through ssh (its own file, not the project's)
    src/ui/editor/park.c     # files over 1 MB, read or mapped by the editor (remote: a range resource, design 18.2)
    src/ui/test/selftest.c   # self tests
    src/ui/test/bottests.c   # self tests
    src/ui/test/rtoolstest.c # self tests: what was sent is there
    src/ui/test/bottests_chan.c # self tests
    src/ui/test/bottests_move.c # self tests
    src/ui/test/bottests_look.c # ... what the mock wrote down
    src/ui/test/introtests.c # self tests
    src/ui/test/grouptests.c # self tests
    src/ui/test/leadtests.c  # ... what the mock wrote down
    src/ui/test/knowtests.c  # ... what the mock wrote down
    src/ui/test/bench.c      # benchmarks
    src/ui/test/asktests.c   # a self test: what a form wrote into the data folder
    src/ui/test/mdlivetest.c # a self test: another program writing the file, the texts it walks through
    src/ui/test/record.c     # recording a video: frames to a FIFO or file, its size beside it (not the project's files)
)
while IFS= read -r hit; do
    file=${hit%%:*}
    skip=0
    for e in "${R1_EXCEPTIONS[@]}"; do [ "$file" = "$e" ] && skip=1; done
    [ $skip = 1 ] && continue
    echo "check-deps: $hit: the UI opens a file itself (CLAUDE.md R1)"
    status=1
done < <(grep -rnE '\b(fopen|opendir|yb_fs_read|yb_fs_read_err|yb_file_map|cui_image_load)\(|[^_a-z]stat\(' src/ui --include='*.c')

# network.md N1: only the core makes network requests; a window asks the core (remote: the data is not where the window is)
while IFS= read -r hit; do
    echo "check-deps: $hit: the UI makes no network request (docs/design/os/network.md N1)"
    status=1
done < <(grep -rn '#include "os/http.h"\|#include "os/wss.h"' src/ui --include='*.c' --include='*.h' --include='*.m')

# docs/design/os/fs.md F11: writing to the disk goes through os/fs.h (one way on every platform: Windows' "C:", junctions,
# read-only files, a file held open, a key never readable while written). Not here: os/fs.c itself, the files of one
# platform (*_posix.c, *_win.c, *_mac.*: the platform's own calls are their job), and the tests (fixtures written by hand)
while IFS= read -r hit; do
    echo "check-deps: $hit: write through os/fs.h (yc_fs_*), not the C library or libuv directly (docs/design/os/fs.md F11)"
    status=1
done < <(grep -rnE 'uv_fs_(mkdir|rename|unlink|rmdir|symlink)\(|(^|[^_a-zA-Z0-9.>])(remove|rename|unlink|rmdir|_?mkdir)\(|fopen\([^)]*"w' src --include='*.c' --include='*.m' \
    | grep -vE '^src/os/fs\.c:|^src/os/[a-z0-9]+_(posix|win|mac|x11|fc|other)\.(c|m):|^src/ui/test/' | grep -vE '^[^:]+:[0-9]+:\s*(/?\*|//)')

# A8: the core sends no English: a toast is an id (YC_T / yc_t) or an outside program's own words, never a literal
while IFS= read -r hit; do
    echo "check-deps: $hit: a toast with English in it (CLAUDE.md: core 不发英文; use YC_T)"
    status=1
done < <(grep -rnE 'yc_toast\("' src/core --include='*.c')

# UTF-8: text is never cut inside a character (a split one draws as U+FFFD; 2026-12-07). yb_snprintf takes an
# unfinished character off the end of what it wrote; a cut followed by more text uses yb_utf8_cut (base/util.h)
while IFS= read -r hit; do
    echo "check-deps: $hit: bare snprintf (use yb_snprintf: it does not leave half a UTF-8 character)"
    status=1
done < <(grep -rnE '(^|[^_a-z])snprintf\(' src --include='*.c' --include='*.m' --include='*.h' | grep -v '^src/base/util\.[ch]:')
# strtok keeps its place in one variable of the process: core's pool threads took parts of each other's lists (2026-12-31)
while IFS= read -r hit; do
    echo "check-deps: $hit: strtok (use core/parts.h yc_next_part: its place is the caller's)"
    status=1
done < <(grep -rnE '(^|[^_a-z])strtok\(' src/core --include='*.c' --include='*.h' --include='*.m')
# TRF / TRS with no variables: an empty compound literal ((yc_targ[]){ }), not C99; MSVC's Release compiler crashed on
# its zero sizeof (2026-12-15). A message with no variables is TR(id), copied with yb_snprintf if it must be in a buffer
while IFS= read -r hit; do
    echo "check-deps: $hit: TRF/TRS with no variables (use TR: an empty argument list is not C99)"
    status=1
done < <(grep -rnE '\bTRF\(([^(),]|\([^()]*\))+, ([^(),]|\([^()]*\))+, [a-z0-9_]+\)|\bTRS\([a-z0-9_]+\)' src --include='*.c')
# qsort's array must not be NULL even for no elements (glibc's nonnull; UBSan stops on Linux): yb_qsort skips fewer than two
while IFS= read -r hit; do
    echo "check-deps: $hit: bare qsort (use yb_qsort: an empty list may be NULL)"
    status=1
done < <(grep -rnE '(^|[^_a-z])qsort\(' src --include='*.c' --include='*.m' --include='*.h' | grep -v '^src/base/util\.[ch]:')

# Windows (MSVC) has no <strings.h> and no setenv/unsetenv (2026-12-10: both broke the MSVC build, and check-cross's
# MinGW headers have strings.h). strncasecmp/strcasecmp come from base/util.h on every platform; a <strings.h> is
# only allowed in a POSIX branch (the line before it an #else or a #ifndef _WIN32). setenv/unsetenv only in POSIX-only
# files or a branch of their own; the unit tests use unit_setenv/unit_unsetenv (tests/unit/unit.h)
while IFS= read -r hit; do
    file=${hit%%:*}; rest=${hit#*:}; line=${rest%%:*}
    prev=$(sed -n "$((line - 1))p" "$file")
    [[ $prev =~ ^#[[:space:]]*(else|ifndef[[:space:]]+_WIN32|if[[:space:]]+!defined\(_WIN32\)) ]] && continue
    echo "check-deps: $hit: <strings.h> outside a POSIX branch (MSVC has none; base/util.h gives strncasecmp)"
    status=1
done < <(grep -rnE '^#[[:space:]]*include[[:space:]]*<strings\.h>' src tests --include='*.c' --include='*.h')
while IFS= read -r hit; do
    file=${hit%%:*}
    grep -q '_WIN32' "$file" && continue   # (a file with its own Windows branch)
    echo "check-deps: $hit: setenv/unsetenv (Windows has neither: _putenv_s, or unit_setenv in the unit tests)"
    status=1
done < <(grep -rnE '(^|[^_a-zA-Z])(un)?setenv\(' src tests --include='*.c' --include='*.h' | grep -v '_posix\.c:\|_mac\.c:\|_mac\.m:\|^tests/unit/unit\.h:')

# Batch 14 (docs/design/product/layout-composition.md): a part of the window asks what the layout does (ui_lay()'s
# fields, src/ui/layout/layout.h), never which layout it is; only the layouts' own code and what picks one (the
# settings, the command palette's layout commands) name them
LAYOUT_PICKERS=(src/ui/settings.c src/ui/settings.h src/ui/views/settingsview.c src/ui/views/picker.c)
while IFS= read -r hit; do
    file=${hit%%:*}
    skip=0
    for e in "${LAYOUT_PICKERS[@]}"; do [ "$file" = "$e" ] && skip=1; done
    [ $skip = 1 ] && continue
    echo "check-deps: $hit: asks which layout this is (ask ui_lay() what it does)"
    status=1
done < <(grep -rnE '\bui_layout_thread\b|\bLAYOUT_(IDE|THREAD)\b|\bPREF_LAYOUT\b|ui_lay\(\)->id\b' src/ui --include='*.c' --include='*.h' | grep -v '^src/ui/layout/\|^src/ui/test/' | grep -vE ':[0-9]+:\s*(/\*|\*)')

# a dialog is one of the five sizes (KIT_DIALOG_*, docs/design/ui/surfaces.md): no width of its own; the picture's preview
# is as wide as its picture
while IFS= read -r hit; do
    case $hit in src/ui/views/composer.c:*PV.open*) continue ;; esac
    echo "check-deps: $hit: a dialog takes .size = KIT_DIALOG_*, not a width (docs/design/ui/surfaces.md)"
    status=1
done < <(grep -rnE 'kit_(dialog|modal)\(ui.*\.width' src/ui --include='*.c' | grep -v '^src/ui/test/')
# 2026-12-30 (docs/ui.md, levels): what folds has its chevron and its content where YKit puts them for its level (kit_group,
# kit_level_chevron), so that what is under what is seen the same everywhere. A chevron that turns (its angle worked out)
# drawn by hand elsewhere is such a header with a place of its own. Not one: the line over a work item's conversation, a
# button that has its chevron after its words (workhead.c); a chevron that never turns is a menu's or a path's
while IFS= read -r hit; do
    echo "check-deps: $hit: a fold's chevron placed by hand (kit_group's level, or kit_level_chevron)"
    status=1
done < <(grep -rnE 'kit_icon_chevron\(.*[A-Za-z_)] \* 1\.57' src/ui --include='*.c' | grep -v 'KIT_LEVEL_CHEVRON' | grep -v '^src/ui/views/workhead\.c:')

# a block macro (kit_dialog, cui_row, ...) is not left by a return: its end would not run (docs/design/ui/surfaces.md)
if command -v python3 >/dev/null; then
    while IFS= read -r hit; do
        echo "check-deps: $hit"
        status=1
    done < <(find src/ui -name '*.c' -print0 | xargs -0 python3 -I tools/check-blocks.py)
fi

exit $status
