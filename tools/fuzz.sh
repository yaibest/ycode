#!/bin/bash
# Fuzzes the code that parses outside input (tests/fuzz). Usage:
#   tools/fuzz.sh [seconds per target] [target ...]    default: 60 s, every target
# Needs a clang with libFuzzer: Homebrew's LLVM (brew install llvm), or set CC.
# New inputs collect in build-fuzz/corpus/<target>; a crash leaves crash-* there
# and stops. To keep an input as a regression seed, copy it to tests/fuzz/corpus/<target>.
#   tools/fuzz.sh replay    runs only the seeds, once each (fast; any clang)
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
SECONDS_EACH=60
if [ "${1:-}" = replay ]; then SECONDS_EACH=0; shift; elif [[ "${1:-}" =~ ^[0-9]+$ ]]; then SECONDS_EACH=$1; shift; fi
TARGETS=("$@")
[ ${#TARGETS[@]} -eq 0 ] && TARGETS=(fuzz_jsonl fuzz_wire fuzz_bridge_banner fuzz_zc fuzz_platform fuzz_git fuzz_driver fuzz_syntax fuzz_synlang fuzz_text fuzz_docsync fuzz_search fuzz_runconfig fuzz_import fuzz_tooldetail fuzz_acpmeta fuzz_http fuzz_rx fuzz_symbols fuzz_definition fuzz_fontface fuzz_term fuzz_image fuzz_mindmap fuzz_mermaid fuzz_markdown fuzz_models fuzz_modelmeta fuzz_wtinclude fuzz_lint fuzz_checkers fuzz_cron fuzz_conflict fuzz_csv fuzz_gitpath fuzz_envfile fuzz_theme fuzz_mcpimport fuzz_cmdshim fuzz_memlines fuzz_suggest fuzz_msgcard fuzz_roles fuzz_skillmd fuzz_usage fuzz_quota fuzz_textjob fuzz_update fuzz_url fuzz_httphead fuzz_sse fuzz_llm fuzz_telegram)

CC=${CC:-}
if [ -z "$CC" ]; then
    for c in /opt/homebrew/opt/llvm/bin/clang /usr/local/opt/llvm/bin/clang clang; do command -v "$c" >/dev/null && { CC=$c; break; }; done
fi
BUILD=$ROOT/build-fuzz
cmake -S "$ROOT" -B "$BUILD" -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_COMPILER="$CC" -DYCODE_FUZZ=ON >/dev/null
cmake --build "$BUILD" -j8 --target "${TARGETS[@]}" >/dev/null
export ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=0}   # leak checking on macOS is unreliable; Linux CI can turn it on
for t in "${TARGETS[@]}"; do
    seeds=$ROOT/tests/fuzz/corpus/${t#fuzz_}
    work=$BUILD/corpus/${t#fuzz_}
    mkdir -p "$work"
    bin=$BUILD/tests/fuzz/$t
    if [ "$SECONDS_EACH" = 0 ] || ! grep -q LLVMFuzzerRunDriver "$bin" 2>/dev/null; then
        echo "== $t: replay"
        if grep -q LLVMFuzzerRunDriver "$bin"; then "$bin" -runs=0 "$seeds" 2>&1 | grep -E "^(Done [0-9]+ runs|==[0-9]+==ERROR|SUMMARY)"
        else "$bin" "$seeds"; fi
    else
        echo "== $t: $SECONDS_EACH s"
        extra=()
        # Under AddressSanitizer alone, libghostty-vt's memory use grows by tens of KB per input
        # (its own allocator shows nothing outstanding and a plain build stays flat), so the
        # terminal target runs in fork mode: a worker that fills memory is restarted, and a
        # crash still stops the run.
        [ "$t" = fuzz_term ] && extra=(-fork=1 -ignore_ooms=1 -rss_limit_mb=3072)
        (cd "$work" && "$bin" "${extra[@]+"${extra[@]}"}" -max_total_time="$SECONDS_EACH" -max_len=65536 -timeout=10 -print_final_stats=1 "$work" "$seeds" 2>&1 |
            grep -E "^(#[0-9]+ +DONE|stat::number_of_executed_units|==[0-9]+==ERROR|SUMMARY|INFO: fuzzed for|INFO: exiting)" | tail -3)
    fi
done
