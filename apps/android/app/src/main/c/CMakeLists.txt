# The JNI bridge (pure C, as all of ours): libycode_jni.so, over the one static library built by tools/build-client.sh
# android (YCC_OUT: its build-client/out/android), and yremote-kit's own bridge for the engine that is in it too.
cmake_minimum_required(VERSION 3.22)
project(ycode_jni C)
set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(ROOT ${CMAKE_CURRENT_LIST_DIR}/../../../../../..)
if(NOT EXISTS "${YCC_OUT}/${ANDROID_ABI}/libyremote_engine.a")
    message(FATAL_ERROR "no ${YCC_OUT}/${ANDROID_ABI}/libyremote_engine.a: run tools/build-client.sh android first")
endif()
include(${ROOT}/third_party/yremote-kit/android/jni.cmake)
add_library(ycode_jni SHARED ycc_jni.c)
target_include_directories(ycode_jni PRIVATE "${ROOT}/include")
yremote_kit_jni(ycode_jni ENGINE "${YCC_OUT}")   # (JNI_OnLoad is ours: it calls yremote_jni_load)
