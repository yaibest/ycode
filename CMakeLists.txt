cmake_minimum_required(VERSION 3.16)
project(ycode VERSION 0.11.0 LANGUAGES C)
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
if(CMAKE_SYSTEM_NAME MATCHES "^(Android|iOS)$")
    set(YCODE_PHONE ON)
else()
    set(YCODE_PHONE OFF)
endif()
option(YCODE_CLIENT_ONLY "Build only what the phone apps link: ycode_client and the remote desktop's engine" ${YCODE_PHONE})

# CUI (a submodule: yaibest/CUI's yaibest branch; see its README.ycode.md)
set(CUI_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(CUI_BUILD_TESTS OFF CACHE BOOL "" FORCE)
# macOS draws with Metal (OpenGL is deprecated there and its driver holds ~60 MB more);
# CUI falls back to OpenGL, then software, when Metal is unavailable
if(APPLE)
    set(CUI_METAL ON CACHE BOOL "" FORCE)
endif()
if(NOT YCODE_CLIENT_ONLY)
    add_subdirectory(third_party/cui EXCLUDE_FROM_ALL)
    # ykit (yaibest/ykit): the components, looks and layout parts over CUI that ycode and YRemote share
    set(YKIT_EDITOR ON)            # (ykit_editor: ybase is added below)
    set(YKIT_GHOSTTY ghostty_vt)   # (ykit_term: the terminal; ghostty_vt is defined below, an IMPORTED GLOBAL target)
    add_subdirectory(third_party/ykit EXCLUDE_FROM_ALL)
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

# ybase (yaibest/ybase, a submodule; docs/design/libs/libs.md): base, os, text, syntax, media and diagram, yb_ names.
# It gets uv_a and yyjson (above), for ymedia XZ, Wuffs (the declarations here, the code in libghostty-vt.a) and
# stb_image_write (CUI's), and the sanitizers or the fuzzing instrumentation the build asks for. YB_APP: proto/app.c
option(YCODE_FUZZ "Build the fuzz targets in tests/fuzz (see tools/fuzz.sh)" OFF)
if(YCODE_FUZZ)
    include(tests/fuzz/flags.cmake)   # YCODE_FUZZ_COMPILE, YCODE_FUZZ_LINK: every library instrumented
    set(YBASE_COMPILE_OPTIONS ${YCODE_FUZZ_COMPILE})
    set(YBASE_LINK_OPTIONS -fsanitize=address,undefined)   # (what links ybase links the sanitizers' runtime)
endif()
option(YCODE_ASAN "Build with AddressSanitizer and UBSan" OFF)
option(YCODE_SELFTEST "Build the self tests, the benches and the recorder into ycode (the packages: OFF)" ON)
if(YCODE_ASAN AND NOT YCODE_FUZZ)
    set(YBASE_COMPILE_OPTIONS -fsanitize=address,undefined -fno-omit-frame-pointer)
    set(YBASE_LINK_OPTIONS -fsanitize=address,undefined)
endif()
if(NOT YCODE_CLIENT_ONLY)
    set(YBASE_XZ ycode_xz)
    set(YBASE_WUFFS_INCLUDE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/wuffs)
    set(YBASE_WUFFS_LINK ghostty_vt)
    set(YBASE_STB_INCLUDE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/cui/third_party)
endif()
add_subdirectory(third_party/ybase EXCLUDE_FROM_ALL)
# YAgent (yaibest/yagent, a submodule): the model APIs, JSON-RPC to the agents, the MCP library, tool details, the
# models' metadata (yagent), what a client shows of a tool call (yagent_present); ya_ names. With ybase's options
set(YAGENT_COMPILE_OPTIONS ${YBASE_COMPILE_OPTIONS})
set(YAGENT_LINK_OPTIONS ${YBASE_LINK_OPTIONS})
add_subdirectory(third_party/yagent EXCLUDE_FROM_ALL)
set(YC_YBASE_CORE yagent yagent_present yos ymedia ysyntax ytext ybase)   # what the core links of ybase and YAgent
set(YC_YBASE_UI yos_desktop ydiagram)              # and what the window adds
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
# libyremote (yaibest/libyremote, a submodule; docs/design/remote/desktop.md, plan 19): the remote desktop's engine and
# control page. It takes the targets above (uv_a, yyjson, ybase, yos_*, monocypher, npf_common, cui, ykit) and ycode's
# zstd (one copy of its symbols); its Opus is its own. Not in ycoded, not in the mobile client. macOS and Windows only:
# libyremote has no screen, codec or input for Linux yet, where the window then has no remote desktop section at all.
# Its files and ports without the picture (yr_tools, yr_tools_host, yremote_tools_ui; docs/remote.md "文件和端口") are in
# every build with libnpf, ycoded and Linux too
if(APPLE OR WIN32)
    option(YCODE_DESK "Build the remote desktop (libyremote)" ON)
else()
    option(YCODE_DESK "Build the remote desktop (libyremote)" OFF)
endif()
if(YCODE_NPF AND NOT YCODE_CLIENT_ONLY)
    set(YREMOTE_ZSTD_TARGET ycode_zstd CACHE STRING "" FORCE)
    set(YREMOTE_LIB_TESTS OFF CACHE BOOL "" FORCE)
    set(YREMOTE_LIB_UI ON CACHE BOOL "" FORCE)
    add_subdirectory(third_party/libyremote EXCLUDE_FROM_ALL)
    set(YC_DESK ${YCODE_DESK})
endif()
# ycoded as a computer that allows its remote desktop, for the phone's tests in CI (tests/phone-desk.sh android): Linux has no
# picture to send, its files and its answers are the real ones. Never in what is given out
option(YCODE_HEADLESS_DESK "Tests only: the remote desktop's host side in ycoded too" OFF)
add_library(ycode_sqlite STATIC third_party/sqlite/sqlite3.c)
target_include_directories(ycode_sqlite PUBLIC third_party/sqlite)
target_compile_definitions(ycode_sqlite PRIVATE SQLITE_THREADSAFE=1 SQLITE_DEFAULT_WAL_SYNCHRONOUS=1 SQLITE_OMIT_LOAD_EXTENSION SQLITE_ENABLE_FTS5)   # FTS5: the conversations' search (F3)

# ---- ycode's own code, one list per layer of src/ (CLAUDE.md, 目录) ----
# A layer includes only the layers below it: tools/check-deps.sh checks that (tests/run.sh runs it).

# proto: the messages between the core and the UI, their queues, the client's link to a core
set(YC_PROTO src/proto/app.c src/proto/wtname.c src/proto/envname.c src/proto/msg.c src/proto/browse.c src/proto/wire.c src/proto/items.c src/proto/route.c src/proto/hold.c src/proto/bridgeline.c src/proto/zc.c src/proto/chan.c src/proto/toolflow.c src/proto/platform.c src/proto/envroute.c src/proto/sshtext.c src/proto/evhead.c src/proto/cronsay.c src/proto/trees.c ${CMAKE_CURRENT_BINARY_DIR}/official_platform.c)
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
# core: the server side, on the core thread and its pool (never CUI)
set(YC_CORE
    src/core/core.c src/core/clients.c src/core/state.c src/core/shrun.c src/core/projsum.c src/core/spaces.c src/core/store.c src/core/storewt.c src/core/storetask.c src/core/storesearch.c src/core/storeturns.c src/core/storelook.c src/core/storelead.c src/core/lanes.c src/core/res.c src/core/settings.c
    src/core/agent/agents.c src/core/agent/catalog.c src/core/agent/import.c src/core/agent/yahost.c src/core/agent/import_scan.c src/core/agent/handoff.c src/core/agent/modes.c src/core/agent/roles.c src/core/agent/knows.c src/core/agent/sessfiles.c src/core/agent/roles_json.c src/core/agent/skills.c src/core/agent/skillmd.c src/core/agent/skillinstall.c src/core/agent/skillsoff.c src/core/agent/accounts.c src/core/agent/isolate.c src/core/agent/isocheck.c src/core/agent/logintext.c src/core/agent/providers.c src/core/agent/modellist.c src/core/agent/modelmeta_state.c src/core/agent/login.c src/core/agent/textjob.c src/core/agent/errand.c src/core/agent/tasks.c src/core/agent/tasktext.c src/core/agent/intro.c src/core/agent/introtext.c src/core/group/group.c src/core/group/grouptext.c src/core/lead/pushrule.c src/core/lead/workstep.c src/core/lead/said.c src/core/lead/workargs.c src/core/lead/workjson.c src/core/lead/leadtext.c src/core/lead/ran.c src/core/lead/uncommitted.c src/core/lead/works.c src/core/lead/commit.c src/core/lead/push.c src/core/lead/land.c src/core/lead/lead.c src/core/lead/keeper.c src/core/lead/woke.c src/core/lead/handover.c src/core/agent/direct.c src/core/agent/textparse.c src/core/agent/translate.c src/core/agent/sendtr.c src/core/agent/seltr.c
    src/core/usage/uparse.c src/core/usage/udb.c src/core/usage/uindex.c src/core/usage/uquery.c src/core/usage/qparse.c src/core/usage/quota.c src/core/usage/qcli.c src/core/usage/qsign.c
    src/core/mcp/http.c src/core/mcp/mcp.c src/core/mcp/leadtool.c src/core/mcp/tasktool.c src/core/mcp/owncall.c src/core/mcp/treetool.c src/core/mcp/errandtool.c src/core/mcp/searchtool.c src/core/mcp/mcpstate.c src/core/mcp/mcptest.c src/core/mcp/mcpoauth.c
    src/core/git/gitops.c src/core/git/gitrepos.c src/core/git/jobs.c src/core/git/worktree.c src/core/git/wttrees.c src/core/git/turnback.c src/core/git/turnfolders.c src/core/git/wtfound.c src/core/git/wtparse.c src/core/git/history.c src/core/git/storage.c
    src/core/bot/bot.c src/core/bot/botfiles.c src/core/bot/botpack.c src/core/bot/botmove.c src/core/bot/look.c src/core/bot/lookrule.c src/core/bot/autocheck.c src/core/bot/toolargs.c src/core/bot/wakebuf.c src/core/bot/watch.c src/core/bot/hook.c src/core/bot/auto.c src/core/bot/autotool.c src/core/bot/asks.c src/core/bot/memlines.c src/core/bot/memory.c src/core/bot/skillrule.c src/core/bot/botskill.c src/core/bot/channels.c src/core/bot/ch_telegram.c src/core/bot/ch_feishu.c src/core/bot/ch_feishu_card.c src/core/bot/ch_feishu_sign.c src/core/bot/ch_test.c src/core/bot/chanhost.c src/core/bot/chansign.c src/core/bot/botchan.c src/core/bot/chanfiles.c src/core/bot/bothome.c
    src/core/fs/files.c src/core/fs/watch.c src/core/fs/backup.c src/core/fs/themes.c src/core/fs/syntaxes.c src/core/fs/attach.c src/core/fs/search.c src/core/fs/format.c src/core/fs/formatters.c src/core/fs/checkers.c src/core/fs/refs.c src/core/fs/perms.c
    src/core/term/termhost.c src/core/term/runconfig.c
    src/core/remote/bridge.c src/core/remote/envs.c src/core/remote/browse.c src/core/remote/hostcfg.c src/core/remote/hostrun.c src/core/remote/hostlink.c src/core/remote/cli.c src/core/remote/service.c src/core/remote/servicetext.c src/core/remote/devices.c src/core/remote/platfetch.c src/core/remote/hostbuild.c
    src/core/ssh/servers.c src/core/ssh/sshconf.c src/core/ssh/sshwrap.c src/core/ssh/sshrun.c src/core/ssh/sshask.c src/core/ssh/askpass.c src/core/ssh/srvlink.c src/core/ssh/srvlog.c src/core/ssh/readonly.c src/core/ssh/ownssh.c src/core/ssh/srvperm.c src/core/ssh/sshjob.c src/core/ssh/srvtools.c src/core/ssh/sftp.c src/core/ssh/sshsftp.c src/core/ssh/sshfile.c
    src/core/update/manifest.c src/core/update/update.c
    )
# client: what a client of a core keeps and how it reaches a remote one -- the window's, and the phone apps' (plan 17,
# docs/design/mobile/mobile.md): the copies of resources; the libnpf link is added below with YCODE_NPF
set(YC_CLIENT src/client/res.c src/client/spaces.c src/client/owntool.c src/client/ownsay.c src/client/ownask.c src/client/msgcard.c)
# ycode_client (plan 17, docs/mobile.md): the phone apps' library, include/ycode_client.h -- base, proto, os/fs and
# src/client/ with libnpf, libuv, yyjson and zstd; no core, no CUI. Built here for its tests (ycode_client_unit,
# ycode_clientcheck); tools/build-client.sh builds it alone (YCODE_CLIENT_ONLY) for iOS and Android
set(YC_CLIENT_LIB src/client/store.c src/client/model.c src/client/views.c src/client/viewcache.c src/client/cmds.c src/client/term.c src/client/desk.c src/client/api.c)
if(YCODE_NPF AND NOT WIN32)
    add_library(ycode_client STATIC ${YC_PROTO} ${YC_CLIENT} src/client/link_npf.c ${YC_CLIENT_LIB})   # (ybase's text and syntax: the previews' colors, diffs, file search)
    set_target_properties(ycode_client PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
    target_include_directories(ycode_client PUBLIC include PRIVATE src)
    target_compile_definitions(ycode_client PRIVATE YCODE_NPF)
    target_link_libraries(ycode_client PUBLIC yagent_present ysyntax ytext yos_files ybase npf_common uv_a yyjson ycode_zstd ycode_monocypher)
    if(ANDROID)   # posix_spawn* are API 28; libuv never calls them on Android (posix_spawn_works stays 0), only names them
        target_compile_definitions(uv_a PRIVATE __ANDROID_UNAVAILABLE_SYMBOLS_ARE_WEAK__)
    endif()
    if(YCODE_ASAN)
        target_compile_options(ycode_client PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    endif()
endif()
if(CMAKE_SYSTEM_NAME MATCHES "^(Android|iOS)$")
    # the remote desktop's and the files' engine for the phones (third_party/yremote-kit, docs/mobile.md "远程桌面和文件"):
    # in one build with ycode_client, so that libnpf, libuv, yyjson, ybase, zstd and Monocypher are in the app once
    include(third_party/yremote-kit/engine/kit.cmake)
    yremote_kit(yremote_kit IDENT apps/engine/ident.c ZSTD ycode_zstd)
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
    src/proto/link.c src/ui/link_socket.c src/ui/link_ssh.c   # the link's dispatch: it names both kinds (the core's in process, the UI's socket), so only the app has it
    src/ui/main.c src/ui/waker.c src/ui/env.c src/ui/model.c src/ui/actions.c src/ui/session.c src/ui/spaces.c src/ui/groups.c src/ui/leads.c src/ui/trees.c src/ui/keys.c src/ui/view.c src/ui/settings.c
    src/ui/lang/tr.c src/ui/lang/tr_table.c
    src/ui/look/themes_builtin.c src/ui/look/themefile.c src/ui/look/brandmarks.c src/ui/look/kithost.c src/ui/look/brandfill.c src/ui/look/brandicons_table.c
    src/ui/look/fileicons.c src/ui/look/filekinds_table.c src/ui/look/fonts.c src/ui/look/fontface.c src/ui/look/fontlist.c
    src/ui/look/syncolor.c src/ui/look/thumbs.c src/ui/look/pictures.c
    src/ui/views/chrome.c src/ui/views/dock.c src/ui/views/dockdrop.c src/ui/views/dockdrag.c src/ui/views/dockpanel.c src/ui/views/docklive.c src/ui/views/statemark.c src/ui/views/dockhint.c src/ui/views/spacedlg.c src/ui/views/projpick.c src/ui/views/introview.c src/ui/views/groupview.c src/ui/views/grouplist.c src/ui/views/groupcommit.c src/ui/views/turnsview.c src/ui/views/sidebar.c src/ui/views/threadlist.c src/ui/views/activity.c src/ui/views/bots.c src/ui/views/botmemory.c src/ui/views/botcards.c src/ui/views/bothome.c src/ui/views/botchannels.c src/ui/views/botskills.c src/ui/views/askbody.c src/ui/views/sidepage.c src/ui/views/botpage.c src/ui/views/leadpanel.c src/ui/views/leadlist.c src/ui/views/workcards.c src/ui/views/workhead.c src/ui/views/workview.c src/ui/views/leadlog.c src/ui/views/leadset.c src/ui/views/leaddlg.c src/ui/views/history.c src/ui/views/storageview.c src/ui/views/usageview.c src/ui/views/roles.c src/ui/views/roleform.c src/ui/views/botsettings.c src/ui/views/botmove.c src/ui/views/skillsview.c src/ui/views/mcpview.c src/ui/look/userthemes.c src/ui/look/usersyntax.c src/ui/views/threadpage.c src/ui/layout/presets.c src/ui/layout/tree.c src/ui/views/tabs.c src/ui/views/panes.c src/ui/views/chat.c src/ui/views/ownrow.c src/ui/views/wokerow.c src/ui/views/treecard.c src/ui/views/translate.c src/ui/views/seltr.c src/ui/views/update.c src/ui/views/whatsnew.c ${CMAKE_CURRENT_BINARY_DIR}/whatsnew_data.c src/ui/views/msgcard.c
    src/ui/views/reswait.c src/ui/views/mdtext.c src/ui/views/codeblock.c src/ui/views/toolview.c src/ui/views/question.c src/ui/views/srvask.c src/ui/views/ownask.c src/ui/views/ownsrv.c src/ui/views/ownbot.c src/ui/views/ownwork.c src/ui/views/composer.c src/ui/views/files.c src/ui/views/gitview.c src/ui/views/annotate.c src/ui/views/importview.c src/ui/views/envview.c src/ui/views/serversview.c src/ui/views/serverdlg.c src/ui/views/serverfiles.c src/ui/views/filepick.c src/ui/views/remoteview.c src/ui/views/qr.c src/ui/views/platfield.c
    src/ui/views/branches.c src/ui/views/searchview.c src/ui/views/picker.c src/ui/views/settingsview.c src/ui/views/providerview.c src/ui/views/permsview.c src/ui/views/diagram.c
    src/ui/editor/edhost.c src/ui/editor/park.c src/ui/editor/edmenu.c src/ui/editor/links.c src/ui/editor/blame.c src/ui/editor/nav.c src/ui/editor/mdpreview.c src/ui/editor/mdlive.c src/ui/editor/mdwrite.c src/ui/editor/mdinsert.c src/ui/editor/mdtools.c src/ui/editor/mdpaste.c
    src/ui/desk/deskpage.c src/ui/desk/rtools.c
    src/ui/term/term.c src/ui/term/termpanel.c
    src/ui/tray/tray.c ${CMAKE_BINARY_DIR}/tray_template.c ${CMAKE_BINARY_DIR}/tray_color.c)   # the resident process's tray (`ycode --core`)
if(YCODE_SELFTEST)
    list(APPEND YC_UI src/ui/test/selftest.c src/ui/test/servers_test.c src/ui/test/rtoolstest.c src/ui/test/mdlivetest.c src/ui/test/bottests.c src/ui/test/bottests_chan.c src/ui/test/bottests_move.c src/ui/test/bottests_look.c src/ui/test/spacetests.c src/ui/test/owntests.c src/ui/test/looktests.c src/ui/test/introtests.c src/ui/test/grouptests.c src/ui/test/treetests.c src/ui/test/leadtests.c src/ui/test/leadpaneltests.c src/ui/test/listtests.c src/ui/test/asktests.c src/ui/test/knowtests.c src/ui/test/bench.c src/ui/test/record.c src/ui/test/scenes.c)
else()
    list(APPEND YC_UI src/ui/test/none.c)
endif()

# the core as built (tests/fuzz builds it again with the agent transport replaced), and the rest
set(YCODE_CORE_SOURCES ${YC_PROTO} ${YC_CORE})
set(YCODE_UI_SOURCES ${YC_CLIENT} ${YC_UI})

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
add_library(ghostty_vt STATIC IMPORTED GLOBAL)   # (GLOBAL: ybase's ymedia links it, from its own directory)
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

add_executable(ycode ${YCODE_CORE_SOURCES} ${YCODE_UI_SOURCES})
if(WIN32)
    # its icon, its version resource (and on MinGW, ycode.manifest)
    set(YCODE_VER_FLAGS 0)
    if(YCODE_PRERELEASE)
        set(YCODE_VER_FLAGS VS_FF_PRERELEASE)
    endif()
    configure_file(packaging/windows/ycode_version.h.in ${CMAKE_CURRENT_BINARY_DIR}/winres/ycode_version.h @ONLY)
    target_sources(ycode PRIVATE packaging/windows/ycode.rc)
    set_source_files_properties(packaging/windows/ycode.rc PROPERTIES
        INCLUDE_DIRECTORIES ${CMAKE_CURRENT_BINARY_DIR}/winres
        OBJECT_DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/winres/ycode_version.h;${CMAKE_CURRENT_SOURCE_DIR}/packaging/windows/ycode.manifest")
    if(MSVC)
        target_sources(ycode PRIVATE packaging/windows/ycode.manifest)   # UTF-8 as its code page
    else()
        set_source_files_properties(packaging/windows/ycode.rc PROPERTIES COMPILE_DEFINITIONS YCODE_EMBED_MANIFEST)
    endif()
endif()
set_target_properties(ycode PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
target_include_directories(ycode PRIVATE src)
target_compile_definitions(ycode PRIVATE YCODE_VERSION_TEXT="${YCODE_VERSION_FULL}" YCODE_COMMIT_TEXT="${YCODE_COMMIT}")
target_link_libraries(ycode PRIVATE ykit_editor ykit_term ykit cui::cui ${YC_YBASE_UI} ${YC_YBASE_CORE} uv_a yyjson ycode_sqlite ycode_zstd ycode_xz ycode_monocypher ycode_qrcodegen)
# (libghostty-vt comes with ykit_term and ymedia, once: named here too it is twice on the link line, and Ubuntu 24.04's MinGW
# linker (binutils 2.41) then takes its compiler_rt.obj twice, "multiple definition")
if(YCODE_NPF)   # batch 9 step 2: the remote host's helper (core/remote/host.c) and the client's link (client/link_npf.c)
    target_sources(ycode PRIVATE src/core/remote/host.c src/core/remote/hostprobe.c src/client/link_npf.c)
    target_link_libraries(ycode PRIVATE npf_common)
    target_compile_definitions(ycode PRIVATE YCODE_NPF)
    target_sources(ycode PRIVATE src/core/remote/tools.c src/desk/tools.c src/client/rtools.c)   # the files and the ports of a remote environment
    target_link_libraries(ycode PRIVATE yr_tools_host yremote_tools_ui)
    target_compile_definitions(ycode PRIVATE YC_HAVE_TOOLS)
    if(YC_DESK)   # plan 19: the remote desktop's host side (core/remote/desk.c, src/desk/) on libyremote
        target_sources(ycode PRIVATE src/core/remote/desk.c src/desk/agent.c src/desk/service.c src/desk/platpipe.c src/desk/platcfg.c src/ui/desk/deskui.c)
        target_link_libraries(ycode PRIVATE yremote_core yremote_ui)
        target_compile_definitions(ycode PRIVATE YC_HAVE_DESK)
    else()
        target_sources(ycode PRIVATE src/ui/desk/deskui_none.c)
    endif()
else()
    target_sources(ycode PRIVATE src/ui/desk/deskui_none.c)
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
elseif(WIN32)
    target_link_libraries(ycode PRIVATE shell32 user32 gdi32 advapi32 winhttp crypt32)   # trash_win.c: the Recycle Bin, Explorer; tray_win.c, autostart_win.c
endif()
if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(ycode PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
endif()
cui_app_target(ycode)
if(CMAKE_BUILD_TYPE STREQUAL "Release")   # what nothing calls left out (SC23; in a package the tests' hooks in the views too)
    if(APPLE)
        target_link_options(ycode PRIVATE -Wl,-dead_strip)
    elseif(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_options(ycode PRIVATE -ffunction-sections -fdata-sections)
        target_link_options(ycode PRIVATE -Wl,--gc-sections)
    endif()
endif()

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

if(YCODE_ASAN)
    target_compile_options(ycode PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(ycode PRIVATE -fsanitize=address,undefined)
endif()

# unit tests of core parts (tests/run.sh runs them)
file(GLOB YCODE_UNIT_TESTS CONFIGURE_DEPENDS tests/unit/*.c)
# the scheduler's lanes, the network layer (test_net.c): the ways, the host, SSE
set(YC_UNIT_OS src/core/lanes.c
     )
add_executable(ycode_unit ${YCODE_UNIT_TESTS}
               ${YC_PROTO}
               src/core/bot/lookrule.c src/core/store.c src/core/storewt.c src/core/storetask.c src/core/storesearch.c src/core/storeturns.c src/core/storelook.c src/core/storelead.c src/core/git/gitops.c src/core/git/turnback.c src/core/fs/formatters.c src/core/fs/refs.c src/core/term/runconfig.c src/core/agent/import.c src/core/agent/handoff.c src/core/agent/textparse.c src/core/agent/tasktext.c src/core/agent/introtext.c src/core/agent/isolate.c src/core/agent/logintext.c src/core/remote/servicetext.c src/core/group/grouptext.c src/core/lead/pushrule.c src/core/lead/workstep.c src/core/lead/said.c src/core/lead/workargs.c src/core/lead/workjson.c src/core/lead/uncommitted.c src/core/lead/leadtext.c src/core/lead/ran.c src/core/agent/roles_json.c src/core/agent/skillmd.c src/core/git/wtparse.c src/core/bot/botfiles.c src/core/bot/botpack.c src/core/bot/autocheck.c src/core/bot/toolargs.c src/core/bot/wakebuf.c src/core/bot/memlines.c src/core/bot/skillrule.c src/core/bot/channels.c src/core/bot/ch_telegram.c src/core/bot/ch_feishu.c src/core/bot/ch_feishu_card.c src/core/bot/ch_feishu_sign.c src/core/bot/ch_test.c src/core/agent/modellist.c src/core/usage/uparse.c src/core/ssh/sshconf.c src/core/ssh/sshwrap.c src/core/ssh/readonly.c src/core/ssh/ownssh.c src/core/ssh/sftp.c src/core/usage/udb.c src/core/usage/uquery.c src/core/usage/qparse.c src/core/usage/qsign.c src/core/update/manifest.c src/core/remote/hostcfg.c src/desk/platcfg.c src/client/res.c src/client/spaces.c src/client/owntool.c src/client/ownsay.c src/client/ownask.c src/client/msgcard.c
               src/ui/lang/tr.c src/ui/lang/tr_table.c
               ${YC_UNIT_OS}
               src/ui/look/fontface.c src/ui/look/themes_builtin.c src/ui/look/themefile.c src/ui/look/fileicons.c src/ui/look/brandmarks.c src/ui/look/brandfill.c src/ui/look/brandicons_table.c
               src/ui/look/filekinds_table.c src/ui/look/syncolor.c src/ui/views/dockdrop.c)
set_target_properties(ycode_unit PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
target_include_directories(ycode_unit PRIVATE src third_party/cui/third_party)   # (stb_image.h: test_icons)
target_compile_definitions(ycode_unit PRIVATE YCODE_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_link_libraries(ycode_unit PRIVATE ykit cui::cui ${YC_YBASE_UI} ${YC_YBASE_CORE} uv_a yyjson ycode_sqlite ycode_zstd ycode_xz ycode_monocypher ghostty_vt)   # ghostty_vt: Wuffs (media/image.c)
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
    # one build of the core for both: ycoded, and its tests that need all of it (tests/core/)
    # (OBJECT, not STATIC: its files are on each link line themselves. GNU ld goes over the libraries once, and YAgent, after
    # this one, wants YB_APP out of it: "undefined reference" on Linux, 12-23)
    add_library(ycode_headless OBJECT ${YCODE_CORE_SOURCES})
    set_target_properties(ycode_headless PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
    target_include_directories(ycode_headless PUBLIC src)
    target_compile_definitions(ycode_headless PUBLIC YCODE_VERSION_TEXT="${YCODE_VERSION_FULL}" YCODE_COMMIT_TEXT="${YCODE_COMMIT}" YCODE_HEADLESS)
    target_link_libraries(ycode_headless PUBLIC ${YC_YBASE_CORE} uv_a yyjson ycode_sqlite ycode_zstd ycode_xz ycode_monocypher ghostty_vt)
    if(YCODE_NPF)
        target_sources(ycode_headless PRIVATE src/core/remote/host.c src/core/remote/hostprobe.c)
        target_link_libraries(ycode_headless PUBLIC npf_common)
        target_compile_definitions(ycode_headless PUBLIC YCODE_NPF)
        target_sources(ycode_headless PRIVATE src/core/remote/tools.c src/desk/tools.c)
        target_link_libraries(ycode_headless PUBLIC yr_tools_host)
        target_compile_definitions(ycode_headless PUBLIC YC_HAVE_TOOLS)
        if(YCODE_HEADLESS_DESK)
            target_sources(ycode_headless PRIVATE src/core/remote/desk.c src/desk/agent.c src/desk/service.c src/desk/platpipe.c src/desk/platcfg.c)
            target_link_libraries(ycode_headless PUBLIC yremote_core)
            target_compile_definitions(ycode_headless PUBLIC YC_HAVE_DESK)
            if(NOT APPLE AND NOT WIN32)
                target_sources(ycode_headless PRIVATE tests/desk_none.c)
            endif()
        endif()
    endif()
    if(APPLE)
        target_link_libraries(ycode_headless PUBLIC "-framework Foundation" "-framework Security" "-framework ApplicationServices" "-framework CoreServices")
        target_link_libraries(ycode_headless PUBLIC yos_desktop)   # os/autostart.h: `ycoded service` (Linux: systemd, nothing of it)
    elseif(UNIX)
        target_link_libraries(ycode_headless PUBLIC util pthread dl m)
    elseif(WIN32)
        target_link_libraries(ycode_headless PUBLIC shell32 user32 advapi32 winhttp crypt32)
    endif()
    if(YCODE_ASAN)
        target_compile_options(ycode_headless PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(ycode_headless PUBLIC -fsanitize=address,undefined)
    endif()
    add_executable(ycoded src/core/headless.c)
    add_executable(ycode_core_unit tests/core/test_core.c tests/core/test_tasks.c)
    foreach(t ycoded ycode_core_unit)
        set_target_properties(${t} PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
        target_link_libraries(${t} PRIVATE ycode_headless)
    endforeach()
endif()

# tests/winwatch.m: what of the tests is seen on this computer's screen while they run (tests/run.sh, tests/offscreen.sh)
if(APPLE AND NOT IOS)
    add_executable(ycode_winwatch tests/winwatch.m)
    set_source_files_properties(tests/winwatch.m PROPERTIES COMPILE_FLAGS -fobjc-arc)
    target_link_libraries(ycode_winwatch PRIVATE "-framework AppKit")
endif()

# tests/wireclient.c: a client that speaks frames, with no window (plan 09 step 0; tests/run.sh's remote scenarios)
if(NOT WIN32)
    add_executable(ycode_wireclient tests/wireclient.c ${YC_PROTO})
    set_target_properties(ycode_wireclient PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
    target_include_directories(ycode_wireclient PRIVATE src)
    target_compile_definitions(ycode_wireclient PRIVATE _POSIX_C_SOURCE=200809L _DARWIN_C_SOURCE _DEFAULT_SOURCE)
    target_link_libraries(ycode_wireclient PRIVATE ybase uv_a yyjson ycode_zstd)
    if(YCODE_NPF)   # tests/toolsclient.c: a remote environment's files and ports with no window (tests/tools-check.sh)
        add_executable(ycode_toolsclient tests/toolsclient.c src/client/rtools.c ${YC_PROTO})
        set_target_properties(ycode_toolsclient PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
        target_include_directories(ycode_toolsclient PRIVATE src)
        target_compile_definitions(ycode_toolsclient PRIVATE _POSIX_C_SOURCE=200809L _DARWIN_C_SOURCE _DEFAULT_SOURCE)
        target_link_libraries(ycode_toolsclient PRIVATE yr_tools ybase uv_a yyjson ycode_zstd)
        if(YCODE_ASAN)
            target_compile_options(ycode_toolsclient PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
            target_link_options(ycode_toolsclient PRIVATE -fsanitize=address,undefined)
        endif()
    endif()
    add_executable(ycode_sshwrap tests/ssh/wrapcli.c src/core/ssh/sshwrap.c src/proto/app.c)   # tests/ssh/shells.sh
    set_target_properties(ycode_sshwrap PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
    target_include_directories(ycode_sshwrap PRIVATE src)
    target_link_libraries(ycode_sshwrap PRIVATE ybase uv_a)
endif()

# the phone apps' library's tests (ycode_client is defined with the client layer, above). proto/app.c is theirs too: GNU ld
# reads the archives once, in order, and ybase, after ycode_client, is what needs YB_APP
if(TARGET ycode_client)
    add_executable(ycode_client_unit tests/client/test_client.c src/proto/app.c)
    set_target_properties(ycode_client_unit PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
    target_include_directories(ycode_client_unit PRIVATE src)
    target_link_libraries(ycode_client_unit PRIVATE ycode_client)
    target_compile_definitions(ycode_client_unit PRIVATE YCODE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
    add_executable(ycode_clientcheck tests/client/clientcheck.c src/proto/app.c)
    set_target_properties(ycode_clientcheck PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
    target_link_libraries(ycode_clientcheck PRIVATE ycode_client)
    if(YCODE_ASAN)
        foreach(t ycode_client ycode_client_unit ycode_clientcheck)
            target_compile_options(${t} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
            target_link_options(${t} PRIVATE -fsanitize=address,undefined)
        endforeach()
    endif()
endif()

if(YCODE_FUZZ)
    add_subdirectory(tests/fuzz)
endif()

