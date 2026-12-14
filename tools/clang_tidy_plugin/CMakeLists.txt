# Project-specific clang-tidy checks, built as a plugin loaded with
# `clang-tidy --load=<plugin>` (see tools/clang_tidy.sh). Standalone project:
# it is NOT part of the main build and needs the LLVM/Clang development headers
# of the exact clang-tidy version that loads it.
#
#   cmake -S tools/clang_tidy_plugin -B cmake-build-tidy-plugin -G Ninja \
#         -DLLVM_CONFIG=/opt/local/libexec/llvm-17/bin/llvm-config
#   cmake --build cmake-build-tidy-plugin
cmake_minimum_required(VERSION 3.16)
project(url_shortener_clang_tidy_plugin CXX)

find_program(LLVM_CONFIG NAMES llvm-config llvm-config-17 llvm-config-mp-17
    DOC "llvm-config of the LLVM matching the clang-tidy that loads the plugin")
if(NOT LLVM_CONFIG)
    message(FATAL_ERROR "llvm-config not found; pass -DLLVM_CONFIG=/path/to/llvm-config")
endif()

execute_process(COMMAND "${LLVM_CONFIG}" --includedir
    OUTPUT_VARIABLE llvm_include_dir OUTPUT_STRIP_TRAILING_WHITESPACE)
execute_process(COMMAND "${LLVM_CONFIG}" --version
    OUTPUT_VARIABLE llvm_version OUTPUT_STRIP_TRAILING_WHITESPACE)
message(STATUS "Building clang-tidy plugin against LLVM ${llvm_version} (${llvm_include_dir})")

add_library(url_shortener_tidy MODULE prefer_using_namespace_check.cpp)
target_include_directories(url_shortener_tidy SYSTEM PRIVATE "${llvm_include_dir}")
target_compile_features(url_shortener_tidy PRIVATE cxx_std_17)
# Must match how LLVM itself is built: no RTTI.
target_compile_options(url_shortener_tidy PRIVATE -fno-rtti)
if(APPLE)
    # clang-tidy symbols are resolved from the host executable at load time.
    target_link_options(url_shortener_tidy PRIVATE -undefined dynamic_lookup)
endif()
