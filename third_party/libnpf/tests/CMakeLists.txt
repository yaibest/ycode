# ycode: only the fuzzers (tests/fuzz), for tools/fuzz.sh's "npf" target (a standalone build with NPF_BUILD_TESTS);
# libnpf's own API tests are not vendored (README.ycode.md).
add_subdirectory(fuzz)

# ycode: the path manager's unit tests (patch 0003's rules: unit/test_path_health.c, unit/test_path_decide.c), in the
# same build; tools/fuzz.sh's "npf" target runs them first
add_executable(npf_path_tests path_tests.c unit/test_path_health.c unit/test_path_decide.c)
target_link_libraries(npf_path_tests PRIVATE npf_common)
target_include_directories(npf_path_tests PRIVATE ${NPF_LIB_INTERNAL_DIRS})
npf_target_options(npf_path_tests)
