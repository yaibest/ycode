cmake_minimum_required(VERSION 3.16)
project(ycode VERSION 0.8.1 LANGUAGES C)
# a preview's suffix ("beta.1": 0.3.0-beta.1), "" for a release; tools/release.sh sets both, tools/version.sh reads them
set(YCODE_PRERELEASE "")
if(YCODE_PRERELEASE)
    set(YCODE_VERSION_FULL "${PROJECT_VERSION}-${YCODE_PRERELEASE}")
    set(YCODE_VERSION_PKG "${PROJECT_VERSION}~${YCODE_PRERELEASE}")
else()
    set(YCODE_VERSION_FULL "${PROJECT_VERSION}")
    set(YCODE_VERSION_PKG "${PROJECT_VERSION}")
endif()
# the build number (docs/design/remote/remote.md "构建号"): the version and the commit it was configured at, the same on
# every platform; an SSH host runs the build whose number the client has (yc_build_number). "nogit" outside a checkout
execute_process(COMMAND git rev-parse --short=10 HEAD WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    OUTPUT_VARIABLE YCODE_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET RESULT_VARIABLE YCODE_COMMIT_RC)
if(NOT YCODE_COMMIT_RC EQUAL 0 OR NOT YCODE_COMMIT)
    set(YCODE_COMMIT "nogit")
endif()
if(MSVC)
    add_compile_options(/utf-8)   # sources are UTF-8; without it MSVC reads them in the system's code page (GBK here)
endif()
if(APPLE)
    enable_language(OBJC)
endif()

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
# only the phone apps' library (plan 17, tools/build-client.sh): for iOS and Android, where nothing else is built
option(YCODE_CLIENT_ONLY "Build only ycode_client, the phone apps' library" OFF)

# CUI (vendored and changed in place under third_party/cui; see its README.ycode.md)
set(CUI_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(CUI_BUILD_TESTS OFF CACHE BOOL "" FORCE)
# macOS draws with Metal (OpenGL is deprecated there and its driver holds ~60 MB more);
# CUI falls back to OpenGL, then software, when Metal is unavailable
if(APPLE)
    set(CUI_METAL ON CACHE BOOL "" FORCE)
endif()
if(NOT YCODE_CLIENT_ONLY)
    add_subdirectory(third_party/cui EXCLUDE_FROM_ALL)
endif()

# libuv: its own target, built as C11 by its own CMake
set(LIBUV_BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(LIBUV_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(LIBUV_BUILD_BENCH OFF CACHE BOOL "" FORCE)
add_subdirectory(third_party/libuv EXCLUDE_FROM_ALL)

add_library(yyjson STATIC third_party/yyjson/src/yyjson.c)
target_include_directories(yyjson PUBLIC third_party/yyjson/src)


# XZ Embedded, the decoder (third_party/xz-embedded/README.ycode.md): the SSH hosts' builds come as .xz (media/unxz.c)
add_library(ycode_xz STATIC third_party/xz-embedded/src/xz_crc32.c third_party/xz-embedded/src/xz_crc64.c
    third_party/xz-embedded/src/xz_dec_stream.c third_party/xz-embedded/src/xz_dec_lzma2.c third_party/xz-embedded/src/xz_dec_bcj.c)
target_include_directories(ycode_xz PUBLIC third_party/xz-embedded/src)
target_compile_definitions(ycode_xz PUBLIC XZ_USE_CRC64 XZ_DEC_X86 XZ_DEC_ARM64)
set_target_properties(ycode_xz PROPERTIES C_STANDARD 99)
if(MSVC)
    target_compile_options(ycode_xz PRIVATE /w)
else()
    target_compile_options(ycode_xz PRIVATE -w)
endif()
# zstd, decompression only (third_party/zstd/README.ycode.md): Codex's compressed session files for the usage statistics
add_library(ycode_zstd STATIC third_party/zstd/zstd.c)   # (compression too: the remote connections, batch 9)
target_include_directories(ycode_zstd PUBLIC third_party/zstd)
set_target_properties(ycode_zstd PROPERTIES C_STANDARD 99)
if(MSVC)
    target_compile_options(ycode_zstd PRIVATE /w)
else()
    target_compile_options(ycode_zstd PRIVATE -w)
endif()
# Monocypher (third_party/monocypher/README.ycode.md): Ed25519 and BLAKE2b, to check the update manifests' signatures
add_library(ycode_monocypher STATIC third_party/monocypher/monocypher.c third_party/monocypher/monocypher-ed25519.c)
target_include_directories(ycode_monocypher PUBLIC third_party/monocypher)
set_target_properties(ycode_monocypher PROPERTIES C_STANDARD 99)
if(MSVC)
    target_compile_options(ycode_monocypher PRIVATE /w)
else()
    target_compile_options(ycode_monocypher PRIVATE -w)
endif()

# qrcodegen 1.8.0 (third_party/qrcodegen/README.ycode.md, MIT): the share code's QR code on the settings page
add_library(ycode_qrcodegen STATIC third_party/qrcodegen/qrcodegen.c)
target_include_directories(ycode_qrcodegen PUBLIC third_party/qrcodegen)
set_target_properties(ycode_qrcodegen PROPERTIES C_STANDARD 99)

# libnpf 0.9.28 (third_party/libnpf/README.ycode.md; plan 09 step 2): the remote environments reached directly and through
# the platform. Its AnLiu and mbedTLS are its own; its Monocypher is ours (one copy in the program)
option(YCODE_NPF "Build the remote by libnpf (direct and through the platform)" ON)
if(YCODE_NPF)
    add_library(monocypher ALIAS ycode_monocypher)
    set(NPF_BUILD_LIB OFF CACHE BOOL "" FORCE)
    set(NPF_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(NPF_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    add_subdirectory(third_party/libnpf EXCLUDE_FROM_ALL)
endif()
add_library(ycode_sqlite STATIC third_party/sqlite/sqlite3.c)
target_include_directories(ycode_sqlite PUBLIC third_party/sqlite)
target_compile_definitions(ycode_sqlite PRIVATE SQLITE_THREADSAFE=1 SQLITE_DEFAULT_WAL_SYNCHRONOUS=1 SQLITE_OMIT_LOAD_EXTENSION SQLITE_ENABLE_FTS5)   # FTS5: the conversations' search (F3)

# ---- ycode's own code, one list per layer of src/ (CLAUDE.md, 目录) ----
# A layer includes only the layers below it: tools/check-deps.sh checks that (tests/run.sh runs it).

# base: owned strings, buffers, paths, the data directory
set(YC_BASE src/base/util.c src/base/cmdshim.c src/base/hist.c src/base/envfile.c src/base/pb.c src/base/sha256.c src/base/version.c src/base/url.c src/base/httphead.c)
# proto: the messages between the core and the UI, their queues, the client's link to a core
set(YC_PROTO src/proto/msg.c src/proto/browse.c src/proto/wire.c src/proto/items.c src/proto/route.c src/proto/hold.c src/proto/bridgeline.c src/proto/zc.c src/proto/chan.c src/proto/platform.c src/proto/envroute.c ${CMAKE_CURRENT_BINARY_DIR}/official_platform.c)
# the official platform (docs/remote.md "平台地址"): the config the build ships, the default a window offers; none unless
# a build names the file (its JSON or its "ycode://platform/..." link): -DYCODE_OFFICIAL_PLATFORM=<path>
set(YCODE_OFFICIAL_PLATFORM "" CACHE FILEPATH "the official platform's config shipped as the default (none: empty)")
set(YC_OFFICIAL_BYTES "")
if(YCODE_OFFICIAL_PLATFORM)
    file(READ "${YCODE_OFFICIAL_PLATFORM}" _yc_off HEX)
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," YC_OFFICIAL_BYTES "${_yc_off}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${YCODE_OFFICIAL_PLATFORM}")
endif()
configure_file(src/proto/official_platform.c.in ${CMAKE_CURRENT_BINARY_DIR}/official_platform.c @ONLY)
# the changelog compiled in (docs/releasing.md "更新内容"): changelog/<version>.<lang>.md as byte arrays, newest first, for
# the window's "What's new" (views/whatsnew.c). At most YC_CHANGELOG_BYTES of them: past it the older files are left out
# (the website keeps them all). Editing one configures again (CMAKE_CONFIGURE_DEPENDS)
set(YC_CHANGELOG_BYTES 524288)
file(GLOB _yc_cl_files CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/changelog/*.*.md)
if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.18)   # newest first (0.10.0 before 0.9.0), so the budget leaves out the oldest
    list(SORT _yc_cl_files COMPARE NATURAL ORDER DESCENDING)
else()
    list(SORT _yc_cl_files ORDER DESCENDING)
endif()
set(YC_CHANGELOG_ARRAYS "")
set(YC_CHANGELOG_TABLE "")
set(_yc_cl_total 0)
set(_yc_cl_i 0)
foreach(_f ${_yc_cl_files})
    get_filename_component(_name "${_f}" NAME)
    if(NOT _name MATCHES "^([0-9]+\\.[0-9]+\\.[0-9]+)\\.([a-z][a-z])\\.md$")
        continue()
    endif()
    set(_ver "${CMAKE_MATCH_1}")
    set(_lang "${CMAKE_MATCH_2}")
    file(SIZE "${_f}" _size)
    math(EXPR _yc_cl_total "${_yc_cl_total} + ${_size}")
    if(_yc_cl_total GREATER YC_CHANGELOG_BYTES)
        message(STATUS "changelog: ${_name} and older left out of the build (past ${YC_CHANGELOG_BYTES} bytes)")
        break()
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_f}")
    file(READ "${_f}" _hex HEX)
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," _bytes "${_hex}")
    string(APPEND YC_CHANGELOG_ARRAYS "static const unsigned char f${_yc_cl_i}[] = { ${_bytes}0 };\n")
    string(APPEND YC_CHANGELOG_TABLE "    { \"${_ver}\", \"${_lang}\", (const char *)f${_yc_cl_i}, sizeof f${_yc_cl_i} - 1 },\n")
    math(EXPR _yc_cl_i "${_yc_cl_i} + 1")
endforeach()
configure_file(src/ui/views/whatsnew_data.c.in ${CMAKE_CURRENT_BINARY_DIR}/whatsnew_data.c @ONLY)
# text, syntax: pure libraries (no threads, no files), used from any thread; the core needs some too
set(YC_TEXT_CORE src/text/rx.c src/text/regex.c src/text/searchmatch.c src/text/linediff.c src/text/ignorepat.c src/text/cron.c src/text/conflict.c src/text/csv.c src/text/gitpath.c)
set(YC_TEXT_UI src/text/text.c src/text/history.c src/text/indent.c src/text/bookmarks.c src/text/fuzzy.c src/text/changelog.c)
set(YC_SYNTAX_CORE src/syntax/lang_table.c src/syntax/lang.c src/syntax/langfile.c src/syntax/lexer.c src/syntax/definition.c src/syntax/lint.c src/syntax/lint_config.c src/syntax/lint_code.c src/syntax/lint_refs.c src/syntax/suggest.c src/syntax/editing.c src/syntax/symbols.c src/syntax/scopes.c)
set(YC_SYNTAX_UI src/syntax/highlighter.c)
# diagram: Mermaid's diagrams parsed and laid out into scenes, a pure library the UI draws from
set(YC_DIAGRAM src/diagram/mindmap.c src/diagram/scene.c src/diagram/dparse.c src/diagram/layered.c src/diagram/mermaid.c
    src/diagram/flowchart.c src/diagram/sequence.c src/diagram/class.c src/diagram/state.c src/diagram/er.c src/diagram/gantt.c
    src/diagram/pie.c src/diagram/journey.c src/diagram/timeline.c src/diagram/gitgraph.c)
# media: decoding pictures (Wuffs, inside libghostty-vt.a), a pure library the core and the UI both use
set(YC_MEDIA src/media/image.c src/media/pngwrite.c src/media/unxz.c)
# os: all that differs per platform. The core's: commands, PTYs, the login shell's environment,
# the trash. The UI's: waking its thread, the system's fonts, mapped files.
set(YC_OS_CORE src/os/fs.c src/os/machine.c src/os/env.c src/os/proc.c src/os/trash_test.c src/os/http.c src/os/http_curl.c)   # (daemon_*.c: both the core and the UI's link use it; perms_*.c: the core's probes, the UI's signature)
set(YC_OS_UI src/os/sysfont_lang.c)
if(WIN32)
    list(APPEND YC_OS_CORE src/os/win32.c src/os/volumes_win.c src/os/http_win.c src/os/wss_win.c src/os/proc_win.c src/os/pty_win.c src/os/trash_win.c src/os/daemon_win.c src/os/selfupdate_win.c src/os/perms_other.c src/os/copy_win.c src/os/memzone.c src/os/memzone_win.c)
    list(APPEND YC_OS_UI src/os/wake_win.c src/os/sysfont_win.c src/os/filemap_win.c src/os/locale_win.c src/os/notify_other.c src/os/autostart_win.c src/os/menubar_other.c src/os/tray_win.c)
elseif(APPLE)
    list(APPEND YC_OS_CORE src/os/proc_posix.c src/os/volumes_posix.c src/os/pty_posix.c src/os/trash_mac.m src/os/http_mac.m src/os/wss_mac.m src/os/daemon_posix.c src/os/selfupdate_posix.c src/os/perms_mac.c src/os/copy_posix.c src/os/memzone.c src/os/memzone_posix.c)
    list(APPEND YC_OS_UI src/os/wake_mac.m src/os/sysfont_mac.c src/os/filemap_posix.c src/os/locale_mac.c src/os/notify_mac.m src/os/autostart_posix.c src/os/menubar_mac.m src/os/tray_mac.m)
else()
    list(APPEND YC_OS_CORE src/os/proc_posix.c src/os/volumes_posix.c src/os/pty_posix.c src/os/trash_posix.c src/os/daemon_posix.c src/os/selfupdate_posix.c src/os/perms_other.c src/os/copy_posix.c src/os/memzone.c src/os/memzone_posix.c)
    if(CUI_PLATFORM STREQUAL "x11" OR NOT CUI_PLATFORM OR CUI_PLATFORM STREQUAL "auto")
        list(APPEND YC_OS_UI src/os/wake_x11.c src/os/sysfont_fc.c src/os/filemap_posix.c src/os/locale_posix.c src/os/notify_other.c src/os/autostart_posix.c src/os/menubar_other.c src/os/tray_other.c)
        set(YCODE_X11_WAKE ON)
    else()
        list(APPEND YC_OS_UI src/os/wake_other.c src/os/sysfont_fc.c src/os/filemap_posix.c src/os/locale_posix.c src/os/notify_other.c src/os/autostart_posix.c src/os/menubar_other.c src/os/tray_other.c)
    endif()
endif()
# core: the server side, on the core thread and its pool (never CUI)
set(YC_CORE
    src/core/core.c src/core/clients.c src/core/state.c src/core/projsum.c src/core/store.c src/core/sched.c src/core/res.c src/core/settings.c
    src/core/agent/agents.c src/core/agent/catalog.c src/core/agent/acp.c src/core/agent/jsonl.c src/core/agent/import.c src/core/agent/import_scan.c src/core/agent/handoff.c src/core/agent/roles.c src/core/agent/roles_json.c src/core/agent/skills.c src/core/agent/skillmd.c src/core/agent/skillinstall.c src/core/agent/skillsoff.c src/core/agent/accounts.c src/core/agent/providers.c src/core/agent/modellist.c src/core/agent/modelmeta.c src/core/agent/modelmeta_state.c src/core/agent/login.c src/core/agent/tooldetail.c src/core/agent/textjob.c src/core/agent/direct.c src/core/agent/textparse.c src/core/agent/translate.c src/core/agent/sendtr.c src/core/agent/seltr.c
    src/core/usage/uparse.c src/core/usage/udb.c src/core/usage/uindex.c src/core/usage/uquery.c src/core/usage/qparse.c src/core/usage/quota.c src/core/usage/qcli.c src/core/usage/qsign.c
    src/core/mcp/http.c src/core/mcp/mcp.c src/core/mcp/mcplib.c src/core/mcp/mcpstate.c src/core/mcp/mcptest.c src/core/mcp/mcpoauth.c
    src/core/agent/acp_meta.c src/core/agent/drv_acp.c src/core/agent/drv_claude.c src/core/agent/drv_codex.c src/core/agent/drv_pi.c
    src/core/git/gitops.c src/core/git/gitrepos.c src/core/git/jobs.c src/core/git/worktree.c src/core/git/wtname.c src/core/git/history.c src/core/git/storage.c
    src/core/bot/bot.c src/core/bot/botfiles.c src/core/bot/auto.c src/core/bot/memlines.c src/core/bot/memory.c src/core/bot/ch_telegram.c src/core/bot/chanhost.c src/core/bot/botchan.c
    src/core/fs/files.c src/core/fs/watch.c src/core/fs/backup.c src/core/fs/themes.c src/core/fs/syntaxes.c src/core/fs/attach.c src/core/fs/search.c src/core/fs/format.c src/core/fs/formatters.c src/core/fs/checkers.c src/core/fs/refs.c src/core/fs/perms.c
    src/core/term/termhost.c src/core/term/runconfig.c
    src/core/remote/bridge.c src/core/remote/envs.c src/core/remote/browse.c src/core/remote/hostcfg.c src/core/remote/hostrun.c src/core/remote/hostlink.c src/core/remote/cli.c src/core/remote/devices.c src/core/remote/platfetch.c src/core/remote/hostbuild.c
    src/core/update/manifest.c src/core/update/update.c
    src/core/net/net.c src/core/net/sse.c src/core/net/ws.c
    src/core/llm/llm.c src/core/llm/llm_codec.c src/core/llm/llm_chat.c src/core/llm/llm_messages.c src/core/llm/llm_quirks.c)
# client: what a client of a core keeps and how it reaches a remote one -- the window's, and the phone apps' (plan 17,
# docs/design/mobile/mobile.md): the copies of resources; the libnpf link is added below with YCODE_NPF
set(YC_CLIENT src/client/res.c)
# ycode_client (plan 17, docs/mobile.md): the phone apps' library, include/ycode_client.h -- base, proto, os/fs and
# src/client/ with libnpf, libuv, yyjson and zstd; no core, no CUI. Built here for its tests (ycode_client_unit,
# ycode_clientcheck); tools/build-client.sh builds it alone (YCODE_CLIENT_ONLY) for iOS and Android
set(YC_CLIENT_LIB src/client/store.c src/client/model.c src/client/views.c src/client/toolrow.c src/client/viewcache.c src/client/cmds.c src/client/term.c src/client/api.c)
if(YCODE_NPF AND NOT WIN32)
    add_library(ycode_client STATIC ${YC_BASE} ${YC_PROTO} ${YC_TEXT_CORE} src/text/fuzzy.c ${YC_SYNTAX_CORE} src/os/fs.c ${YC_CLIENT} src/client/link_npf.c ${YC_CLIENT_LIB})   # (text and syntax: the previews' colors, diffs, file search)
    set_target_properties(ycode_client PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
    target_include_directories(ycode_client PUBLIC include PRIVATE src)
    target_compile_definitions(ycode_client PRIVATE YCODE_NPF)
    target_link_libraries(ycode_client PUBLIC npf_common uv_a yyjson ycode_zstd ycode_monocypher)
    if(ANDROID)   # posix_spawn* are API 28; libuv never calls them on Android (posix_spawn_works stays 0), only names them
        target_compile_definitions(uv_a PRIVATE __ANDROID_UNAVAILABLE_SYMBOLS_ARE_WEAK__)
    endif()
    if(YCODE_ASAN)
        target_compile_options(ycode_client PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    endif()
endif()
if(YCODE_CLIENT_ONLY)
    return()
endif()
# ui: the client, on the UI thread
# the tray's icon (packaging/icons/tray), 36 x 36 RGBA, as C arrays: the resident process's menu bar item (ui/tray/tray.c)
foreach(icon template color)
    file(READ ${CMAKE_CURRENT_SOURCE_DIR}/packaging/icons/tray/${icon}.rgba hex HEX)
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," arr "${hex}")
    file(WRITE ${CMAKE_BINARY_DIR}/tray_${icon}.c "const unsigned char yc_tray_${icon}[] = {${arr}};\n")
endforeach()
set(YC_UI
    src/proto/link.c src/ui/link_socket.c src/ui/link_ssh.c src/ui/askpass.c   # the link's dispatch: it names both kinds (the core's in process, the UI's socket), so only the app has it
    src/ui/main.c src/ui/env.c src/ui/model.c src/ui/actions.c src/ui/session.c src/ui/keys.c src/ui/view.c src/ui/settings.c
    src/ui/lang/tr.c src/ui/lang/tr_table.c
    src/ui/kit/kit.c src/ui/kit/widgets.c src/ui/kit/controls.c src/ui/kit/charts.c src/ui/kit/tilefx.c src/ui/kit/tile.c src/ui/kit/loaders.c
    src/ui/look/theme.c src/ui/look/themes_builtin.c src/ui/look/look.c src/ui/look/motion.c src/ui/look/icons.c src/ui/look/stroke.c src/ui/look/brandfill.c src/ui/look/brandicons_table.c
    src/ui/look/fileicons.c src/ui/look/filekinds_table.c src/ui/look/fonts.c src/ui/look/fontface.c src/ui/look/fontlist.c
    src/ui/look/textfit.c src/ui/look/syncolor.c src/ui/look/thumbs.c src/ui/look/pictures.c
    src/ui/views/chrome.c src/ui/views/dock.c src/ui/views/sidebar.c src/ui/views/threadlist.c src/ui/views/bots.c src/ui/views/botmemory.c src/ui/views/botchannels.c src/ui/views/botpage.c src/ui/views/history.c src/ui/views/storageview.c src/ui/views/usageview.c src/ui/views/roles.c src/ui/views/skillsview.c src/ui/views/mcpview.c src/ui/look/userthemes.c src/ui/look/usersyntax.c src/ui/views/threadpage.c src/ui/layout/presets.c src/ui/layout/split.c src/ui/layout/stack.c src/ui/layout/tree.c src/ui/views/tabs.c src/ui/views/panes.c src/ui/views/chat.c src/ui/views/translate.c src/ui/views/seltr.c src/ui/views/update.c src/ui/views/whatsnew.c ${CMAKE_CURRENT_BINARY_DIR}/whatsnew_data.c src/ui/views/msgcard.c src/ui/views/msgcard_data.c
    src/ui/views/codeblock.c src/ui/views/toolview.c src/ui/views/question.c src/ui/views/composer.c src/ui/views/files.c src/ui/views/gitview.c src/ui/views/annotate.c src/ui/views/importview.c src/ui/views/envview.c src/ui/views/filepick.c src/ui/views/remoteview.c src/ui/views/platfield.c
    src/ui/views/branches.c src/ui/views/searchview.c src/ui/views/picker.c src/ui/views/settingsview.c src/ui/views/providerview.c src/ui/views/permsview.c src/ui/views/diagram.c
    src/ui/editor/editor.c src/ui/editor/find.c src/ui/editor/fold.c src/ui/editor/park.c src/ui/editor/edmenu.c src/ui/editor/analysis.c src/ui/editor/complete.c src/ui/editor/suggest.c src/ui/editor/links.c src/ui/editor/typing.c src/ui/editor/blame.c src/ui/editor/docsync.c src/ui/editor/nav.c src/ui/editor/mdpreview.c
    src/ui/term/term.c src/ui/term/termpanel.c
    src/ui/tray/tray.c ${CMAKE_BINARY_DIR}/tray_template.c ${CMAKE_BINARY_DIR}/tray_color.c   # the resident process's tray (`ycode --core`)
    src/ui/test/selftest.c src/ui/test/bench.c src/ui/test/record.c src/ui/test/scenes.c)

# the core as built (tests/fuzz builds it again with the agent transport replaced), and the rest
set(YCODE_CORE_SOURCES ${YC_BASE} ${YC_PROTO} ${YC_TEXT_CORE} ${YC_SYNTAX_CORE} ${YC_MEDIA} ${YC_OS_CORE} ${YC_CORE})
set(YCODE_UI_SOURCES ${YC_TEXT_UI} ${YC_SYNTAX_UI} ${YC_DIAGRAM} ${YC_CLIENT} ${YC_UI})
set(YCODE_PLATFORM_SOURCES ${YC_OS_UI})

# libghostty-vt: prebuilt static library, vendored by tools/build-libghostty-vt.sh
set(YCODE_GHOSTTY_LIB libghostty-vt.a)
if(WIN32)
    set(YCODE_GHOSTTY_PLAT windows-x64)
    set(YCODE_GHOSTTY_LIB ghostty-vt-static.lib)
elseif(APPLE AND CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64")
    set(YCODE_GHOSTTY_PLAT macos-arm64)
elseif(APPLE)
    set(YCODE_GHOSTTY_PLAT macos-x64)
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
    set(YCODE_GHOSTTY_PLAT linux-arm64)
else()
    set(YCODE_GHOSTTY_PLAT linux-x64)
endif()
add_library(ghostty_vt STATIC IMPORTED)
set_target_properties(ghostty_vt PROPERTIES
    IMPORTED_LOCATION ${CMAKE_CURRENT_SOURCE_DIR}/third_party/libghostty-vt/lib/${YCODE_GHOSTTY_PLAT}/${YCODE_GHOSTTY_LIB}
    INTERFACE_INCLUDE_DIRECTORIES ${CMAKE_CURRENT_SOURCE_DIR}/third_party/libghostty-vt/include
    INTERFACE_COMPILE_DEFINITIONS GHOSTTY_STATIC)
if(WIN32)
    set_property(TARGET ghostty_vt PROPERTY INTERFACE_LINK_LIBRARIES ntdll)   # Zig's std on Windows calls ntdll (NtCreateFile, RtlWaitOnAddress...)
    if(MINGW)
        # ghostty-vt-static.lib is built for x86_64-windows-msvc (__chkstk); MinGW's libgcc provides the same x64 probe as ___chkstk_ms
        set_property(TARGET ghostty_vt PROPERTY INTERFACE_LINK_OPTIONS "-Wl,-u,___chkstk_ms" "-Wl,--defsym=__chkstk=___chkstk_ms")
    endif()
endif()

add_executable(ycode ${YCODE_CORE_SOURCES} ${YCODE_UI_SOURCES} ${YCODE_PLATFORM_SOURCES})
if(WIN32)
    target_sources(ycode PRIVATE packaging/windows/ycode.rc)   # its icon (and on MinGW, ycode.manifest)
    if(MSVC)
        target_sources(ycode PRIVATE packaging/windows/ycode.manifest)   # UTF-8 as its code page
    else()
        set_source_files_properties(packaging/windows/ycode.rc PROPERTIES
            COMPILE_DEFINITIONS YCODE_EMBED_MANIFEST
            OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/packaging/windows/ycode.manifest")
    endif()
endif()
set_target_properties(ycode PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
target_include_directories(ycode PRIVATE src third_party/wuffs third_party/cui/third_party)   # (stb_image_write: media/pngwrite.c)
target_compile_definitions(ycode PRIVATE YCODE_VERSION_TEXT="${YCODE_VERSION_FULL}" YCODE_COMMIT_TEXT="${YCODE_COMMIT}")
target_link_libraries(ycode PRIVATE cui::cui uv_a yyjson ycode_sqlite ycode_zstd ycode_xz ycode_monocypher ycode_qrcodegen ghostty_vt)
if(YCODE_NPF)   # batch 9 step 2: the remote host's helper (core/remote/host.c) and the client's link (client/link_npf.c)
    target_sources(ycode PRIVATE src/core/remote/host.c src/core/remote/hostprobe.c src/client/link_npf.c)
    target_link_libraries(ycode PRIVATE npf_common)
    target_compile_definitions(ycode PRIVATE YCODE_NPF)
endif()
if(APPLE)
    set_source_files_properties(src/os/tray_mac.m PROPERTIES COMPILE_FLAGS "-fobjc-arc")
    set_source_files_properties(src/os/http_mac.m src/os/wss_mac.m PROPERTIES COMPILE_FLAGS "-fobjc-arc")   # NSURLSession's objects: ARC   # its menus built again and again: ARC frees them
    set_source_files_properties(src/os/menubar_mac.m PROPERTIES COMPILE_FLAGS "-fobjc-arc")   # (its menus built again too)
endif()
if(MSVC)   # no console window when started from Explorer or at login; main() kept. Output a parent redirects still comes
    target_link_options(ycode PRIVATE /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup)
elseif(MINGW)
    # no console window (-mwindows is set by cui_app_target); avoid depending on MinGW runtime DLLs (libgcc, libwinpthread).
    # -static, not -static-libgcc alone: thread-local variables (CUI's cui_image.c, libnpf's log, sys, api_thread) are
    # GCC's emutls on MinGW, and libgcc's emutls calls pthread_key_create and the like, which come from libwinpthread
    # (2026-12-17: libwinpthread-1.dll imported). The system's DLLs (kernel32, the UCRT) stay imports
    target_link_options(ycode PRIVATE -static)
endif()

if(APPLE)
    target_link_libraries(ycode PRIVATE "-framework Cocoa" "-framework CoreText" "-framework UserNotifications" "-framework Security" "-framework ApplicationServices")
elseif(UNIX)
    target_link_libraries(ycode PRIVATE util)   # forkpty
    if(YCODE_X11_WAKE)
        find_package(X11 REQUIRED)
        target_link_libraries(ycode PRIVATE X11::X11)
        target_compile_definitions(ycode PRIVATE YCODE_X11_WAKE)
    endif()
elseif(WIN32)
    target_link_libraries(ycode PRIVATE shell32 user32 gdi32 advapi32 winhttp crypt32)   # trash_win.c: the Recycle Bin, Explorer; tray_win.c, autostart_win.c
endif()
if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(ycode PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
endif()
cui_app_target(ycode)

option(YCODE_MACOS_BUNDLE "macOS: build ycode.app instead of a plain executable" OFF)
if(APPLE AND YCODE_MACOS_BUNDLE)
    set(YCODE_VERSION ${PROJECT_VERSION})
    configure_file(packaging/macos/Info.plist.in ${CMAKE_CURRENT_BINARY_DIR}/Info.plist @ONLY)
    set_target_properties(ycode PROPERTIES MACOSX_BUNDLE TRUE MACOSX_BUNDLE_INFO_PLIST ${CMAKE_CURRENT_BINARY_DIR}/Info.plist)
    # the app's icon (packaging/icons/README.md), into Contents/Resources
    target_sources(ycode PRIVATE packaging/icons/macos/AppIcon.icns)
    set_source_files_properties(packaging/icons/macos/AppIcon.icns PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
    # the license files (Apache-2.0 asks for its text and NOTICE with every copy; the others for theirs)
    set(YC_LICENSE_FILES LICENSE NOTICE THIRD-PARTY-LICENSES.txt)
    target_sources(ycode PRIVATE ${YC_LICENSE_FILES})
    set_source_files_properties(${YC_LICENSE_FILES} PROPERTIES MACOSX_PACKAGE_LOCATION Resources HEADER_FILE_ONLY ON)
endif()

# installing and packaging (Windows, Linux; the macOS .app is above)
include(packaging/packaging.cmake)

option(YCODE_ASAN "Build with AddressSanitizer and UBSan" OFF)
if(YCODE_ASAN)
    target_compile_options(ycode PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(ycode PRIVATE -fsanitize=address,undefined)
endif()

# unit tests of core parts (tests/run.sh runs them)
file(GLOB YCODE_UNIT_TESTS CONFIGURE_DEPENDS tests/unit/*.c)
# running commands (test_proc.c): the runner, without the rest of the core
if(WIN32)
    set(YC_UNIT_OS src/os/env.c src/os/proc.c src/os/proc_win.c src/os/win32.c src/core/sched.c src/os/memzone.c src/os/memzone_win.c)
else()
    set(YC_UNIT_OS src/os/env.c src/os/proc.c src/os/proc_posix.c src/os/pty_posix.c src/core/sched.c src/os/memzone.c src/os/memzone_posix.c)
endif()
# the network layer (test_net.c): the ways, the host, SSE
list(APPEND YC_UNIT_OS src/os/fs.c src/os/http.c src/os/http_curl.c src/core/net/net.c src/core/net/sse.c src/core/net/ws.c
     src/core/llm/llm.c src/core/llm/llm_codec.c src/core/llm/llm_chat.c src/core/llm/llm_messages.c src/core/llm/llm_quirks.c)
if(APPLE)
    list(APPEND YC_UNIT_OS src/os/http_mac.m src/os/wss_mac.m)
elseif(WIN32)
    list(APPEND YC_UNIT_OS src/os/http_win.c src/os/wss_win.c)
endif()
add_executable(ycode_unit ${YCODE_UNIT_TESTS}
               ${YC_BASE} ${YC_PROTO} ${YC_TEXT_CORE} ${YC_TEXT_UI} ${YC_SYNTAX_CORE} ${YC_SYNTAX_UI} ${YC_MEDIA} ${YC_DIAGRAM}
               src/core/store.c src/core/git/gitops.c src/core/fs/formatters.c src/core/fs/refs.c src/core/term/runconfig.c src/core/agent/import.c src/core/agent/acp_meta.c src/core/agent/tooldetail.c src/core/agent/handoff.c src/core/agent/textparse.c src/core/agent/roles_json.c src/core/agent/skillmd.c src/core/mcp/mcplib.c src/core/git/wtname.c src/core/bot/botfiles.c src/core/bot/memlines.c src/core/bot/ch_telegram.c src/core/agent/modellist.c src/core/agent/modelmeta.c src/core/usage/uparse.c src/core/usage/udb.c src/core/usage/uquery.c src/core/usage/qparse.c src/core/usage/qsign.c src/core/update/manifest.c src/core/remote/hostcfg.c $<$<NOT:$<BOOL:${WIN32}>>:src/os/autostart_posix.c> src/os/sysfont_lang.c src/ui/editor/docsync.c src/client/res.c
               src/ui/lang/tr.c src/ui/lang/tr_table.c src/ui/kit/tilefx.c
               ${YC_UNIT_OS}
               src/ui/look/fontface.c src/ui/look/theme.c src/ui/look/themes_builtin.c src/ui/look/stroke.c src/ui/look/icons.c src/ui/look/fileicons.c src/ui/look/brandfill.c src/ui/look/brandicons_table.c
               src/ui/look/filekinds_table.c src/ui/look/look.c src/ui/look/syncolor.c)
set_target_properties(ycode_unit PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
target_include_directories(ycode_unit PRIVATE src third_party/cui/third_party third_party/wuffs)
target_compile_definitions(ycode_unit PRIVATE YCODE_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_link_libraries(ycode_unit PRIVATE cui::cui uv_a yyjson ycode_sqlite ycode_zstd ycode_xz ycode_monocypher ghostty_vt)   # ghostty_vt: Wuffs (media/image.c)
if(UNIX AND NOT APPLE)
    target_link_libraries(ycode_unit PRIVATE util)   # forkpty (test_pty)
endif()
if(APPLE)
    target_link_libraries(ycode_unit PRIVATE "-framework Foundation")   # http_mac.m (test_net)
elseif(WIN32)
    target_link_libraries(ycode_unit PRIVATE winhttp crypt32)           # http_win.c (test_net)
endif()
if(YCODE_ASAN)
    target_compile_options(ycode_unit PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(ycode_unit PRIVATE -fsanitize=address,undefined)
endif()

# ycoded: the core with no window, CUI not linked (plan 09 step 0): what an SSH host runs (src/core/headless.c)
option(YCODE_HEADLESS "Build ycoded, the core with no window" ON)
if(YCODE_HEADLESS)
    add_executable(ycoded src/core/headless.c ${YCODE_CORE_SOURCES})
    set_target_properties(ycoded PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
    target_include_directories(ycoded PRIVATE src third_party/wuffs third_party/cui/third_party)
    target_compile_definitions(ycoded PRIVATE YCODE_VERSION_TEXT="${YCODE_VERSION_FULL}" YCODE_COMMIT_TEXT="${YCODE_COMMIT}" YCODE_HEADLESS)
    target_link_libraries(ycoded PRIVATE uv_a yyjson ycode_sqlite ycode_zstd ycode_xz ycode_monocypher ghostty_vt)
    if(YCODE_NPF)
        target_sources(ycoded PRIVATE src/core/remote/host.c src/core/remote/hostprobe.c)
        target_link_libraries(ycoded PRIVATE npf_common)
        target_compile_definitions(ycoded PRIVATE YCODE_NPF)
    endif()
    if(APPLE)
        set_source_files_properties(src/os/http_mac.m src/os/wss_mac.m PROPERTIES COMPILE_FLAGS "-fobjc-arc")
        target_link_libraries(ycoded PRIVATE "-framework Foundation" "-framework Security" "-framework ApplicationServices" "-framework CoreServices")
    elseif(UNIX)
        target_link_libraries(ycoded PRIVATE util pthread dl m)
    elseif(WIN32)
        target_link_libraries(ycoded PRIVATE shell32 user32 advapi32 winhttp crypt32)
    endif()
    if(YCODE_ASAN)
        target_compile_options(ycoded PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(ycoded PRIVATE -fsanitize=address,undefined)
    endif()
endif()

# tests/wireclient.c: a client that speaks frames, with no window (plan 09 step 0; tests/run.sh's remote scenarios)
if(NOT WIN32)
    add_executable(ycode_wireclient tests/wireclient.c ${YC_BASE} ${YC_PROTO})
    set_target_properties(ycode_wireclient PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
    target_include_directories(ycode_wireclient PRIVATE src)
    target_compile_definitions(ycode_wireclient PRIVATE _POSIX_C_SOURCE=200809L _DARWIN_C_SOURCE _DEFAULT_SOURCE)
    target_link_libraries(ycode_wireclient PRIVATE uv_a yyjson ycode_zstd)
endif()

# the phone apps' library's tests (ycode_client is defined with the client layer, above)
if(TARGET ycode_client)
    add_executable(ycode_client_unit tests/client/test_client.c)
    set_target_properties(ycode_client_unit PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
    target_include_directories(ycode_client_unit PRIVATE src)
    target_link_libraries(ycode_client_unit PRIVATE ycode_client)
    target_compile_definitions(ycode_client_unit PRIVATE YCODE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
    add_executable(ycode_clientcheck tests/client/clientcheck.c)
    set_target_properties(ycode_clientcheck PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
    target_link_libraries(ycode_clientcheck PRIVATE ycode_client)
    if(YCODE_ASAN)
        foreach(t ycode_client ycode_client_unit ycode_clientcheck)
            target_compile_options(${t} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
            target_link_options(${t} PRIVATE -fsanitize=address,undefined)
        endforeach()
    endif()
endif()

option(YCODE_FUZZ "Build the fuzz targets in tests/fuzz (see tools/fuzz.sh)" OFF)
if(YCODE_FUZZ)
    add_subdirectory(tests/fuzz)
endif()

