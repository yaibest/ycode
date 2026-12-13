# ycode: only the fuzzers (tests/fuzz), for tools/fuzz.sh's "npf" target (a standalone build with NPF_BUILD_TESTS);
# libnpf's own API tests are not vendored (README.ycode.md).
add_subdirectory(fuzz)
