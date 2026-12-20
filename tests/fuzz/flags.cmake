# YCODE_FUZZ (CMakeLists.txt includes this before ybase, so its libraries are instrumented too): libFuzzer when the
# compiler has it (Homebrew or upstream LLVM), else sanitizers only and each target replays the files it is given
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
