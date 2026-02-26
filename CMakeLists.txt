cmake_minimum_required(VERSION 3.10)
project(cppacl C)

set(CMAKE_C_STANDARD 11)
# GCC 最佳优化选项
set(CMAKE_C_FLAGS_BASE -Wall -Wextra -O3 -march=native -mtune=native -ffast-math -funroll-loops -g)

include(CheckCCompilerFlag)

# 源文件
set(SOURCES
    src/bitmap.c
    src/trie.c
    src/rule.c
    src/matcher.c
    src/interval_tree.c
    src/time_constraint.c
    src/dimension.c
)

# 1. 无 SIMD 优化版本 (标量版本)
add_library(cppacl_no_simd STATIC ${SOURCES})
target_compile_options(cppacl_no_simd PRIVATE ${CMAKE_C_FLAGS_BASE})
target_compile_definitions(cppacl_no_simd PRIVATE CPPACL_ENABLE_SIMD=0)
target_include_directories(cppacl_no_simd PUBLIC src)
message(STATUS "Creating no-SIMD library: cppacl_no_simd")

# 2. AVX2 优化版本
check_c_compiler_flag("-mavx2" COMPILER_SUPPORTS_AVX2)
if(COMPILER_SUPPORTS_AVX2)
    add_library(cppacl_avx2 STATIC ${SOURCES})
    target_compile_options(cppacl_avx2 PRIVATE ${CMAKE_C_FLAGS_BASE} -mavx2)
    target_compile_definitions(cppacl_avx2 PRIVATE CPPACL_ENABLE_SIMD=1)
    target_include_directories(cppacl_avx2 PUBLIC src)
    message(STATUS "Creating AVX2 library: cppacl_avx2")
else()
    message(WARNING "AVX2 not supported by compiler, skipping cppacl_avx2")
endif()

# 3. 自动检测 SIMD 版本（SSE2 回退）
check_c_compiler_flag("-msse2" COMPILER_SUPPORTS_SSE2)
add_library(cppacl_auto STATIC ${SOURCES})
if(COMPILER_SUPPORTS_AVX2)
    target_compile_options(cppacl_auto PRIVATE ${CMAKE_C_FLAGS_BASE} -mavx2)
    target_compile_definitions(cppacl_auto PRIVATE CPPACL_ENABLE_SIMD=1)
    message(STATUS "Creating auto-detect library (AVX2): cppacl_auto")
elseif(COMPILER_SUPPORTS_SSE2)
    target_compile_options(cppacl_auto PRIVATE ${CMAKE_C_FLAGS_BASE} -msse2)
    target_compile_definitions(cppacl_auto PRIVATE CPPACL_ENABLE_SIMD=1)
    message(STATUS "Creating auto-detect library (SSE2): cppacl_auto")
else()
    target_compile_options(cppacl_auto PRIVATE ${CMAKE_C_FLAGS_BASE})
    target_compile_definitions(cppacl_auto PRIVATE CPPACL_ENABLE_SIMD=0)
    message(STATUS "Creating auto-detect library (no SIMD): cppacl_auto")
endif()
target_include_directories(cppacl_auto PUBLIC src)

# 默认库（兼容性，指向 auto 版本）
add_library(cppacl ALIAS cppacl_auto)

# 简单测试程序
add_executable(test_bitmap tests/test_bitmap.c)
target_link_libraries(test_bitmap cppacl)

add_executable(test_trie tests/test_trie.c)
target_link_libraries(test_trie cppacl)

# 重新启用已修复的测试
add_executable(test_rule tests/test_rule.c)
target_link_libraries(test_rule cppacl)

add_executable(test_matcher tests/test_matcher.c)
target_link_libraries(test_matcher cppacl)

add_executable(test_complex tests/test_complex.c)
target_link_libraries(test_complex cppacl)

# 示例程序
add_executable(basic_usage examples/basic_usage.c)
target_link_libraries(basic_usage cppacl)

add_executable(benchmark examples/benchmark.c)
target_link_libraries(benchmark cppacl)

# add_executable(test_complex_simple tests/test_complex_simple.c)
# target_link_libraries(test_complex_simple cppacl)

add_executable(test_simd tests/test_simd.c)
target_link_libraries(test_simd cppacl)

# HyperSplit 验证测试
add_executable(test_hypersplit_verify test_hypersplit_verify.c)
target_link_libraries(test_hypersplit_verify cppacl)

add_executable(test_hypersplit_debug test_hypersplit_debug.c)
target_link_libraries(test_hypersplit_debug cppacl)

add_executable(test_specific_match test_specific_match.c)
target_link_libraries(test_specific_match cppacl)

add_executable(test_simple_mismatch test_simple_mismatch.c)
target_link_libraries(test_simple_mismatch cppacl)

add_executable(test_debug_dims test_debug_dims.c)
target_link_libraries(test_debug_dims cppacl)

add_executable(test_check_bitmap_rules test_check_bitmap_rules.c)
target_link_libraries(test_check_bitmap_rules cppacl)

# Test bitmap_or_inplace with large-scale data
add_executable(test_bitmap_or_large tests/test_bitmap_or_large.c)
target_link_libraries(test_bitmap_or_large cppacl)

# Test trie bitmap scenario (copy + OR)
add_executable(test_trie_bitmap_scenario tests/test_trie_bitmap_scenario.c)
target_link_libraries(test_trie_bitmap_scenario cppacl)

# Test real trie bug scenario
add_executable(test_real_trie_bug tests/test_real_trie_bug.c)
target_link_libraries(test_real_trie_bug cppacl)

# Test simple trie insert
add_executable(test_simple_trie_insert tests/test_simple_trie_insert.c)
target_link_libraries(test_simple_trie_insert cppacl)
