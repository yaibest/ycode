# Fuzz targets for the code that parses outside input (CLAUDE.md: JSON-RPC,
# terminal bytes, git output, font files). With a clang that has libFuzzer (Homebrew or
# upstream LLVM) each is a libFuzzer binary; with one that has not (Apple
# clang) each runs the files it is given once (replay.c). tools/fuzz.sh runs them.
include(CheckCSourceCompiles)
set(CMAKE_REQUIRED_FLAGS -fsanitize=fuzzer)
check_c_source_compiles("#include <stddef.h>
#include <stdint.h>
int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n) { (void)d; (void)n; return 0; }" YCODE_HAVE_LIBFUZZER)
unset(CMAKE_REQUIRED_FLAGS)

set(YCODE_FUZZ_SANITIZE -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined)
if(YCODE_HAVE_LIBFUZZER)
    set(YCODE_FUZZ_COMPILE ${YCODE_FUZZ_SANITIZE} -fsanitize=fuzzer-no-link)
    set(YCODE_FUZZ_LINK -fsanitize=fuzzer,address,undefined)
else()
    set(YCODE_FUZZ_COMPILE ${YCODE_FUZZ_SANITIZE})
    set(YCODE_FUZZ_LINK -fsanitize=address,undefined)
endif()

# the core, with the agent transport replaced (fake_rpc.c) and the large-file
# limits made tiny so short inputs reach every boundary
set(fuzz_core ${YCODE_CORE_SOURCES})
list(REMOVE_ITEM fuzz_core src/core/agent/acp.c)
list(TRANSFORM fuzz_core PREPEND ${PROJECT_SOURCE_DIR}/ REGEX "^src/")   # (the generated ones are absolute already)
if(APPLE)
    set_source_files_properties(${PROJECT_SOURCE_DIR}/src/os/http_mac.m ${PROJECT_SOURCE_DIR}/src/os/wss_mac.m PROPERTIES COMPILE_FLAGS "-fobjc-arc")   # (as in the app)
endif()
add_library(ycode_fuzz_core STATIC ${fuzz_core} fake_rpc.c)
set_target_properties(ycode_fuzz_core PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
target_include_directories(ycode_fuzz_core PUBLIC ${PROJECT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/third_party/wuffs ${PROJECT_SOURCE_DIR}/third_party/cui/third_party
    ${PROJECT_SOURCE_DIR}/third_party/ykit/include)   # (ykit/: ui_internal.h, theme.c; headers only, nothing of it linked)
target_compile_options(ycode_fuzz_core PRIVATE ${YCODE_FUZZ_COMPILE})
target_link_libraries(ycode_fuzz_core PUBLIC uv_a yyjson ycode_sqlite ycode_zstd ycode_xz ycode_monocypher ghostty_vt)   # ghostty_vt: Wuffs (media/image.c)
if(UNIX AND NOT APPLE)
    target_link_libraries(ycode_fuzz_core PUBLIC util)
endif()
if(APPLE)
    target_link_libraries(ycode_fuzz_core PUBLIC "-framework Foundation" "-framework Security" "-framework ApplicationServices")   # trash_mac.m; perms_mac.c (the signature, the preflights)
endif()

function(ycode_fuzz name)
    add_executable(${name} ${ARGN})
    if(NOT YCODE_HAVE_LIBFUZZER)
        target_sources(${name} PRIVATE replay.c)
    endif()
    set_target_properties(${name} PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
    target_compile_options(${name} PRIVATE ${YCODE_FUZZ_COMPILE})
    target_link_options(${name} PRIVATE ${YCODE_FUZZ_LINK})
    target_link_libraries(${name} PRIVATE ycode_fuzz_core)
endfunction()

ycode_fuzz(fuzz_jsonl fuzz_jsonl.c)
ycode_fuzz(fuzz_wire fuzz_wire.c)
ycode_fuzz(fuzz_bridge_banner fuzz_bridge_banner.c)   # remote.md: the SSH bridge's line after a shell's start-up output
ycode_fuzz(fuzz_zc fuzz_zc.c)
ycode_fuzz(fuzz_platform fuzz_platform.c)   # platform.md: a platform's config or link   # transport.md: a remote connection's compressed bytes
ycode_fuzz(fuzz_envroute fuzz_envroute.c)   # plan 17: an environment's route, a pairing link
ycode_fuzz(fuzz_browse fuzz_browse.c)   # remote.md: another machine's folders and places (RK_BROWSE)
# plan 17: the phone apps' library (commands, the read model and its views); its client/ sources on top of the core's
ycode_fuzz(fuzz_client fuzz_client.c ${PROJECT_SOURCE_DIR}/src/client/cmds.c ${PROJECT_SOURCE_DIR}/src/client/model.c
           ${PROJECT_SOURCE_DIR}/src/client/views.c ${PROJECT_SOURCE_DIR}/src/client/toolrow.c ${PROJECT_SOURCE_DIR}/src/client/viewcache.c ${PROJECT_SOURCE_DIR}/src/client/store.c ${PROJECT_SOURCE_DIR}/src/client/res.c
           ${PROJECT_SOURCE_DIR}/src/client/term.c ${PROJECT_SOURCE_DIR}/src/text/fuzzy.c)
ycode_fuzz(fuzz_git fuzz_git.c)
ycode_fuzz(fuzz_search fuzz_search.c)
ycode_fuzz(fuzz_runconfig fuzz_runconfig.c)
ycode_fuzz(fuzz_rx fuzz_rx.c ${PROJECT_SOURCE_DIR}/src/text/rx.c)
ycode_fuzz(fuzz_definition fuzz_definition.c ${PROJECT_SOURCE_DIR}/src/syntax/definition.c ${PROJECT_SOURCE_DIR}/src/text/rx.c
           ${PROJECT_SOURCE_DIR}/src/syntax/lang_table.c ${PROJECT_SOURCE_DIR}/src/syntax/lang.c ${PROJECT_SOURCE_DIR}/src/syntax/lexer.c)
ycode_fuzz(fuzz_symbols fuzz_symbols.c ${PROJECT_SOURCE_DIR}/src/syntax/symbols.c ${PROJECT_SOURCE_DIR}/src/syntax/scopes.c ${PROJECT_SOURCE_DIR}/src/text/rx.c
           ${PROJECT_SOURCE_DIR}/src/syntax/lang_table.c ${PROJECT_SOURCE_DIR}/src/syntax/lang.c)
ycode_fuzz(fuzz_driver fuzz_driver.c)
ycode_fuzz(fuzz_import fuzz_import.c)
ycode_fuzz(fuzz_usage fuzz_usage.c)
ycode_fuzz(fuzz_quota fuzz_quota.c)
ycode_fuzz(fuzz_tooldetail fuzz_tooldetail.c)
ycode_fuzz(fuzz_acpmeta fuzz_acpmeta.c)   # batch 15: ACP's _meta by meaning
ycode_fuzz(fuzz_models fuzz_models.c)
ycode_fuzz(fuzz_modelmeta fuzz_modelmeta.c)
ycode_fuzz(fuzz_image fuzz_image.c)
ycode_fuzz(fuzz_wtinclude fuzz_wtinclude.c)
ycode_fuzz(fuzz_lint fuzz_lint.c)
ycode_fuzz(fuzz_suggest fuzz_suggest.c)
ycode_fuzz(fuzz_roles fuzz_roles.c)
ycode_fuzz(fuzz_update fuzz_update.c)
ycode_fuzz(fuzz_unxz fuzz_unxz.c)   # remote.md "主机的构建": a downloaded host build's .xz
ycode_fuzz(fuzz_msgcard fuzz_msgcard.c ${PROJECT_SOURCE_DIR}/src/ui/views/msgcard_data.c)   # J60
ycode_fuzz(fuzz_skillmd fuzz_skillmd.c)
ycode_fuzz(fuzz_textjob fuzz_textjob.c)   # translation.md TR2
ycode_fuzz(fuzz_mcpimport fuzz_mcpimport.c)
ycode_fuzz(fuzz_cmdshim fuzz_cmdshim.c)
ycode_fuzz(fuzz_checkers fuzz_checkers.c)
ycode_fuzz(fuzz_mindmap fuzz_mindmap.c ${PROJECT_SOURCE_DIR}/src/diagram/mindmap.c)
ycode_fuzz(fuzz_url fuzz_url.c)             # network.md: URLs, redirects, NO_PROXY
ycode_fuzz(fuzz_httphead fuzz_httphead.c)   # network.md: a response's head (curl's include)
ycode_fuzz(fuzz_sse fuzz_sse.c)             # network.md N8: server-sent events
ycode_fuzz(fuzz_llm fuzz_llm.c)             # api-client.md: the model APIs' streams
set(fuzz_diagram ${YC_DIAGRAM})
list(TRANSFORM fuzz_diagram PREPEND ${PROJECT_SOURCE_DIR}/)
ycode_fuzz(fuzz_mermaid fuzz_mermaid.c ${fuzz_diagram})
ycode_fuzz(fuzz_http fuzz_http.c)

ycode_fuzz(fuzz_syntax fuzz_syntax.c ${PROJECT_SOURCE_DIR}/src/syntax/lang_table.c ${PROJECT_SOURCE_DIR}/src/syntax/lang.c
           ${PROJECT_SOURCE_DIR}/src/syntax/lexer.c ${PROJECT_SOURCE_DIR}/src/syntax/highlighter.c)

ycode_fuzz(fuzz_synlang fuzz_synlang.c ${PROJECT_SOURCE_DIR}/src/syntax/highlighter.c)   # (the rest of syntax/ is in the core's)

ycode_fuzz(fuzz_text fuzz_text.c ${PROJECT_SOURCE_DIR}/src/text/text.c ${PROJECT_SOURCE_DIR}/src/text/history.c ${PROJECT_SOURCE_DIR}/src/text/indent.c)

ycode_fuzz(fuzz_docsync fuzz_docsync.c ${PROJECT_SOURCE_DIR}/src/ui/editor/docsync.c ${PROJECT_SOURCE_DIR}/src/text/text.c
           ${PROJECT_SOURCE_DIR}/src/text/history.c)
target_link_libraries(fuzz_docsync PRIVATE cui::cui)

ycode_fuzz(fuzz_fontface fuzz_fontface.c ${PROJECT_SOURCE_DIR}/src/ui/look/fontface.c)

ycode_fuzz(fuzz_markdown fuzz_markdown.c)   # the preview's Markdown and HTML (CUI's cui_markdown)
target_link_libraries(fuzz_markdown PRIVATE cui::cui)

ycode_fuzz(fuzz_term fuzz_term.c)
target_include_directories(fuzz_term PRIVATE ${PROJECT_SOURCE_DIR}/third_party/wuffs)
target_link_libraries(fuzz_term PRIVATE ghostty_vt)
ycode_fuzz(fuzz_cron fuzz_cron.c)
ycode_fuzz(fuzz_memlines fuzz_memlines.c)
ycode_fuzz(fuzz_telegram fuzz_telegram.c)
ycode_fuzz(fuzz_conflict fuzz_conflict.c)
ycode_fuzz(fuzz_csv fuzz_csv.c)
ycode_fuzz(fuzz_gitpath fuzz_gitpath.c)
ycode_fuzz(fuzz_envfile fuzz_envfile.c)
ycode_fuzz(fuzz_theme fuzz_theme.c ${PROJECT_SOURCE_DIR}/third_party/ykit/src/theme.c ${PROJECT_SOURCE_DIR}/src/ui/look/themefile.c ${PROJECT_SOURCE_DIR}/src/ui/look/themes_builtin.c)
