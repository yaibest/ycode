#!/bin/bash
# Fuzzes the code that parses outside input (tests/fuzz). Usage:
#   tools/fuzz.sh [seconds per target] [target ...]    default: 60 s, every target
# Needs a clang with libFuzzer: Homebrew's LLVM (brew install llvm), or set CC.
# New inputs collect in build-fuzz/corpus/<target>; a crash leaves crash-* there
# and stops. To keep an input as a regression seed, copy it to tests/fuzz/corpus/<target>.
#   tools/fuzz.sh replay    runs only the seeds, once each (fast; any clang)
# The target "npf" is libnpf's own mutation fuzzer (third_party/libnpf/tests/fuzz: its JSON, frames, control messages,
# Noise handshakes, certificates, DNS, HTTP and WebSocket heads, UDP signaling), built standalone with ASan and UBSan in
# build-npf-fuzz: replay runs its fixed-seed pass, a time runs fresh seeds until the time is up. It is in the default list.
# Before it, npf_path_tests: the path manager's unit tests (third_party/libnpf/tests/path_tests.c).
# The target "ybase" is ybase's own fuzz targets (third_party/ybase/tools/fuzz.sh: base, text, syntax, media, diagram and
# os's parsers), built in third_party/ybase/build-fuzz with this checkout's third_party/. Also in the default list.
# The target "yagent" is YAgent's (third_party/yagent/tools/fuzz.sh: the model APIs' streams, JSON lines, tool details,
# ACP's _meta, the MCP files, the models' metadata), with this checkout's ybase. Also in the default list.
# The target "yremote" is libyremote's (third_party/libyremote/tools/fuzz.sh: the remote desktop's messages, frames,
# input, grants, files), with this checkout's third_party/ as its shared libraries. Also in the default list.
set -euo pipefail   # (pipefail: a crash behind the greps below fails the run)
ROOT=$(cd "$(dirname "$0")/.." && pwd)
SECONDS_EACH=60
if [ "${1:-}" = replay ]; then SECONDS_EACH=0; shift; elif [[ "${1:-}" =~ ^[0-9]+$ ]]; then SECONDS_EACH=$1; shift; fi
TARGETS=("$@")
NPF=0
YBASE=0
YAGENT=0
YREMOTE=0
[ ${#TARGETS[@]} -eq 0 ] && NPF=1 && YBASE=1 && YAGENT=1 && YREMOTE=1
for i in "${!TARGETS[@]}"; do [ "${TARGETS[$i]}" = npf ] && { NPF=1; unset 'TARGETS[i]'; }; done
for i in "${!TARGETS[@]}"; do [ "${TARGETS[$i]}" = ybase ] && { YBASE=1; unset 'TARGETS[i]'; }; done
for i in "${!TARGETS[@]}"; do [ "${TARGETS[$i]}" = yagent ] && { YAGENT=1; unset 'TARGETS[i]'; }; done
for i in "${!TARGETS[@]}"; do [ "${TARGETS[$i]}" = yremote ] && { YREMOTE=1; unset 'TARGETS[i]'; }; done
TARGETS=("${TARGETS[@]+"${TARGETS[@]}"}")
[ ${#TARGETS[@]} -eq 0 ] && { [ "$NPF" = 1 ] || [ "$YBASE" = 1 ] || [ "$YAGENT" = 1 ] || [ "$YREMOTE" = 1 ]; } && [ $# -gt 0 ] && TARGETS=()   # only npf / ybase asked
[ ${#TARGETS[@]} -eq 0 ] && [ $# -eq 0 ] && TARGETS=(fuzz_wire fuzz_bridge_banner fuzz_zc fuzz_platform fuzz_envroute fuzz_sshconf fuzz_readonly fuzz_sftp fuzz_browse fuzz_client fuzz_git fuzz_driver fuzz_runconfig fuzz_work fuzz_import fuzz_http fuzz_fontface fuzz_term fuzz_markdown fuzz_models fuzz_checkers fuzz_theme fuzz_memlines fuzz_msgcard fuzz_owntool fuzz_tasktext fuzz_wtlist fuzz_roles fuzz_skillmd fuzz_botpack fuzz_look fuzz_usage fuzz_quota fuzz_textjob fuzz_intro fuzz_logintext fuzz_update fuzz_telegram fuzz_feishu fuzz_channel fuzz_toolargs fuzz_evhead fuzz_wakebuf)

CC=${CC:-}
if [ -z "$CC" ]; then
    for c in /opt/homebrew/opt/llvm/bin/clang /usr/local/opt/llvm/bin/clang clang; do command -v "$c" >/dev/null && { CC=$c; break; }; done
fi
BUILD=$ROOT/build-fuzz
if [ ${#TARGETS[@]} -gt 0 ]; then
cmake -S "$ROOT" -B "$BUILD" -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_COMPILER="$CC" -DYCODE_FUZZ=ON >/dev/null
cmake --build "$BUILD" -j8 --target "${TARGETS[@]}" >/dev/null
fi
export ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=0}   # leak checking on macOS is unreliable; Linux CI can turn it on
for t in "${TARGETS[@]+"${TARGETS[@]}"}"; do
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

if [ "$NPF" = 1 ]; then   # libnpf's fuzzer (its own harness: iterations and a seed, not libFuzzer's corpus)
    NB=$ROOT/build-npf-fuzz
    cmake -S "$ROOT/tests/fuzz/npf" -B "$NB" -DCMAKE_BUILD_TYPE=Debug >/dev/null
    cmake --build "$NB" -j8 --target npf_fuzz npf_anliu_fuzz npf_path_tests >/dev/null 2>&1 || { echo "npf: the fuzzers did not build"; exit 1; }
    "$(find "$NB" -name npf_path_tests -type f -perm -u+x | head -1)" || { echo "npf: the path tests failed"; exit 1; }
    FZ=$(find "$NB" -name npf_fuzz -type f -perm -u+x | head -1)
    AZ=$(find "$NB" -name npf_anliu_fuzz -type f -perm -u+x | head -1)
    if [ "$SECONDS_EACH" = 0 ]; then
        echo "== npf: replay (fixed seed)"
        "$FZ" all 2000 1 2>&1 | tail -2
        "$AZ" 2000 1 2>&1 | tail -1
    else
        echo "== npf: $SECONDS_EACH s"
        end=$(( $(date +%s) + SECONDS_EACH )); seed=$RANDOM; runs=0
        while [ "$(date +%s)" -lt "$end" ]; do
            "$FZ" all 5000 "$seed" >/dev/null 2>"$NB/last.err" || { echo "npf_fuzz failed (seed $seed):"; tail -20 "$NB/last.err"; exit 1; }
            "$AZ" 5000 "$seed" >/dev/null 2>"$NB/last.err" || { echo "npf_anliu_fuzz failed (seed $seed):"; tail -20 "$NB/last.err"; exit 1; }
            seed=$((seed + 1)); runs=$((runs + 1))
        done
        echo "npf: $runs passes of every target, seeds from $((seed - runs)), no failure"
    fi
fi

if [ "$YBASE" = 1 ]; then   # ybase's targets, with its own script (its seeds in third_party/ybase/tests/fuzz/corpus)
    YB=$ROOT/third_party/ybase
    YBASE_DEPS_FROM=$ROOT "$YB/tools/fetch-deps.sh" >/dev/null
    if [ "$SECONDS_EACH" = 0 ]; then CC=${CC:-} "$YB/tools/fuzz.sh" replay | tail -1; else CC=${CC:-} "$YB/tools/fuzz.sh" "$SECONDS_EACH" | tail -1; fi
fi

if [ "$YAGENT" = 1 ]; then   # YAgent's targets, with its own script (its seeds in third_party/yagent/tests/fuzz/corpus)
    YA=$ROOT/third_party/yagent
    YAGENT_YBASE_FROM=$ROOT/third_party/ybase YBASE_DEPS_FROM=$ROOT "$YA/tools/fetch-deps.sh" >/dev/null
    if [ "$SECONDS_EACH" = 0 ]; then CC=${CC:-} "$YA/tools/fuzz.sh" replay | tail -1; else CC=${CC:-} "$YA/tools/fuzz.sh" "$SECONDS_EACH" | tail -1; fi
fi

if [ "$YREMOTE" = 1 ] && [ -f "$ROOT/third_party/libyremote/tools/fuzz.sh" ]; then   # libyremote's (its seeds in its tests/fuzz/corpus)
    YR=$ROOT/third_party/libyremote
    if [ "$SECONDS_EACH" = 0 ]; then YREMOTE_DEPS_DIR=$ROOT/third_party CC=${CC:-} "$YR/tools/fuzz.sh" replay | tail -1
    else YREMOTE_DEPS_DIR=$ROOT/third_party CC=${CC:-} "$YR/tools/fuzz.sh" "$SECONDS_EACH" | tail -1; fi
fi
