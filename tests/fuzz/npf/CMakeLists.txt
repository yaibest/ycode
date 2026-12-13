# libnpf's own fuzzers (third_party/libnpf/tests/fuzz), built as ycode embeds libnpf: ycode's Monocypher as the
# "monocypher" target, libnpf added below it with its tests on. Only tools/fuzz.sh's "npf" target uses this project.
cmake_minimum_required(VERSION 3.16)
project(ycode_npf_fuzz C)
set(ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../../..)
add_library(monocypher STATIC ${ROOT}/third_party/monocypher/monocypher.c ${ROOT}/third_party/monocypher/monocypher-ed25519.c)
target_include_directories(monocypher PUBLIC ${ROOT}/third_party/monocypher)
set(NPF_BUILD_LIB OFF CACHE BOOL "" FORCE)
set(NPF_BUILD_TESTS ON CACHE BOOL "" FORCE)
set(NPF_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(NPF_SANITIZE ON CACHE BOOL "" FORCE)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
add_subdirectory(${ROOT}/third_party/libnpf libnpf)
