# Fuzz targets for the code that parses outside input (CLAUDE.md: JSON-RPC,
# terminal bytes, git output, font files). With a clang that has libFuzzer (Homebrew or
# upstream LLVM) each is a libFuzzer binary; with one that has not (Apple
# clang) each runs the files it is given once (replay.c). tools/fuzz.sh runs them.
# (YCODE_HAVE_LIBFUZZER, YCODE_FUZZ_COMPILE, YCODE_FUZZ_LINK: flags.cmake, included by CMakeLists.txt before ybase)

# the core, with the agent transport replaced (fake_rpc.c) and the large-file
# limits made tiny so short inputs reach every boundary
set(fuzz_core ${YCODE_CORE_SOURCES})
# (YAgent's acp.c, the JSON-RPC transport, is replaced by fake_rpc.c: linked first, the archive's is not pulled in)
list(TRANSFORM fuzz_core PREPEND ${PROJECT_SOURCE_DIR}/ REGEX "^src/")   # (the generated ones are absolute already)
add_library(ycode_fuzz_core STATIC ${fuzz_core} fake_rpc.c)
set_target_properties(ycode_fuzz_core PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
target_include_directories(ycode_fuzz_core PUBLIC ${PROJECT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}
    ${PROJECT_SOURCE_DIR}/third_party/ykit/include)   # (ykit/: ui_internal.h, theme.c; headers only, nothing of it linked)
target_compile_options(ycode_fuzz_core PRIVATE ${YCODE_FUZZ_COMPILE})
target_link_libraries(ycode_fuzz_core PUBLIC ${YC_YBASE_UI} ${YC_YBASE_CORE} uv_a yyjson ycode_sqlite ycode_zstd ycode_xz ycode_monocypher ghostty_vt)   # ghostty_vt: Wuffs (media/image.c)
if(UNIX AND NOT APPLE)
    target_link_libraries(ycode_fuzz_core PUBLIC util)
endif()
if(APPLE)
    target_link_libraries(ycode_fuzz_core PUBLIC "-framework Foundation" "-framework Security" "-framework ApplicationServices")   # trash_mac.m; perms_mac.c (the signature, the preflights)
endif()

function(ycode_fuzz name)
    # (proto/app.c of its own: GNU ld goes over the libraries once, and ybase and YAgent, after the core, want YB_APP)
    add_executable(${name} ${ARGN} ${PROJECT_SOURCE_DIR}/src/proto/app.c)
    if(NOT YCODE_HAVE_LIBFUZZER)
        target_sources(${name} PRIVATE replay.c)
    endif()
    set_target_properties(${name} PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
    target_compile_options(${name} PRIVATE ${YCODE_FUZZ_COMPILE})
    target_link_options(${name} PRIVATE ${YCODE_FUZZ_LINK})
    target_link_libraries(${name} PRIVATE ycode_fuzz_core)
endfunction()

ycode_fuzz(fuzz_wire fuzz_wire.c)
ycode_fuzz(fuzz_bridge_banner fuzz_bridge_banner.c)   # remote.md: the SSH bridge's line after a shell's start-up output
ycode_fuzz(fuzz_zc fuzz_zc.c)
ycode_fuzz(fuzz_platform fuzz_platform.c)   # platform.md: a platform's config or link   # transport.md: a remote connection's compressed bytes
ycode_fuzz(fuzz_envroute fuzz_envroute.c)   # plan 17: an environment's route, a pairing link
ycode_fuzz(fuzz_readonly fuzz_readonly.c)   # plan 22: a command that only reads, an agent's own ssh
ycode_fuzz(fuzz_sftp fuzz_sftp.c)   # plan 22: SFTP's answers, the stream cut into packets
ycode_fuzz(fuzz_sshconf fuzz_sshconf.c)   # plan 22: the ssh configuration, ssh -G, its questions and failures, the address field
ycode_fuzz(fuzz_browse fuzz_browse.c)   # remote.md: another machine's folders and places (RK_BROWSE)
# plan 17: the phone apps' library (commands, the read model and its views); its client/ sources on top of the core's
ycode_fuzz(fuzz_client fuzz_client.c ${PROJECT_SOURCE_DIR}/src/client/cmds.c ${PROJECT_SOURCE_DIR}/src/client/model.c
           ${PROJECT_SOURCE_DIR}/src/client/views.c ${PROJECT_SOURCE_DIR}/src/client/viewcache.c ${PROJECT_SOURCE_DIR}/src/client/store.c ${PROJECT_SOURCE_DIR}/src/client/res.c
           ${PROJECT_SOURCE_DIR}/src/client/term.c ${PROJECT_SOURCE_DIR}/src/client/owntool.c ${PROJECT_SOURCE_DIR}/src/client/ownsay.c
           ${PROJECT_SOURCE_DIR}/src/client/ownask.c ${PROJECT_SOURCE_DIR}/src/client/msgcard.c ${PROJECT_SOURCE_DIR}/src/client/desk.c)
ycode_fuzz(fuzz_git fuzz_git.c)
ycode_fuzz(fuzz_runconfig fuzz_runconfig.c)
ycode_fuzz(fuzz_work fuzz_work.c)   # plan 30: set_work's arguments, the person's words looked up, an item's row read back
ycode_fuzz(fuzz_driver fuzz_driver.c)
ycode_fuzz(fuzz_import fuzz_import.c)
ycode_fuzz(fuzz_usage fuzz_usage.c)
ycode_fuzz(fuzz_quota fuzz_quota.c)
ycode_fuzz(fuzz_models fuzz_models.c)
ycode_fuzz(fuzz_roles fuzz_roles.c)
ycode_fuzz(fuzz_update fuzz_update.c)
ycode_fuzz(fuzz_msgcard fuzz_msgcard.c ${PROJECT_SOURCE_DIR}/src/client/msgcard.c)   # J60
ycode_fuzz(fuzz_owntool fuzz_owntool.c ${PROJECT_SOURCE_DIR}/src/client/owntool.c
           ${PROJECT_SOURCE_DIR}/src/client/ownsay.c ${PROJECT_SOURCE_DIR}/src/client/ownask.c)   # plan 25: a row of ycode's own tools, a request to call one
ycode_fuzz(fuzz_tasktext fuzz_tasktext.c)   # plan 30: what a background task's command printed
ycode_fuzz(fuzz_wtlist fuzz_wtlist.c)   # plan 25: git's worktrees, EV_TREES
ycode_fuzz(fuzz_skillmd fuzz_skillmd.c)
ycode_fuzz(fuzz_botpack fuzz_botpack.c)   # plan 29: a bot from another computer
ycode_fuzz(fuzz_look fuzz_look.c)   # plan 29: what a bot's look says
ycode_fuzz(fuzz_logintext fuzz_logintext.c)   # plan 28: what the CLIs' login commands print
ycode_fuzz(fuzz_intro fuzz_intro.c)   # plan 26: an intro's answer, a README, a repository's list
ycode_fuzz(fuzz_textjob fuzz_textjob.c)   # translation.md TR2
ycode_fuzz(fuzz_checkers fuzz_checkers.c)
ycode_fuzz(fuzz_http fuzz_http.c)





ycode_fuzz(fuzz_fontface fuzz_fontface.c ${PROJECT_SOURCE_DIR}/src/ui/look/fontface.c)

ycode_fuzz(fuzz_markdown fuzz_markdown.c)   # the preview's Markdown and HTML (CUI's cui_markdown)
target_link_libraries(fuzz_markdown PRIVATE cui::cui)

ycode_fuzz(fuzz_term fuzz_term.c ${PROJECT_SOURCE_DIR}/third_party/ykit/src/term_link.c)
target_include_directories(fuzz_term PRIVATE ${PROJECT_SOURCE_DIR}/third_party/wuffs)
target_link_libraries(fuzz_term PRIVATE ghostty_vt cui::cui)
ycode_fuzz(fuzz_memlines fuzz_memlines.c)
ycode_fuzz(fuzz_wakebuf fuzz_wakebuf.c)
ycode_fuzz(fuzz_telegram fuzz_telegram.c)
ycode_fuzz(fuzz_feishu fuzz_feishu.c)
ycode_fuzz(fuzz_channel fuzz_channel.c)
ycode_fuzz(fuzz_toolargs fuzz_toolargs.c)
ycode_fuzz(fuzz_evhead fuzz_evhead.c)
ycode_fuzz(fuzz_theme fuzz_theme.c ${PROJECT_SOURCE_DIR}/third_party/ykit/src/theme.c ${PROJECT_SOURCE_DIR}/src/ui/look/themefile.c ${PROJECT_SOURCE_DIR}/src/ui/look/themes_builtin.c)
