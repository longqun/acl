cmake_minimum_required(VERSION 3.10)
project(cppacl LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_library(cppacl_trie STATIC
    src/acl_build.cpp
    src/acl_context.cpp
    src/acl_index.cpp
    src/acl_memory.cpp
    src/acl_scalar.cpp
    src/acl_vector_refill_x86.cpp
    src/acl_vector_small_refill_x86.cpp
    src/acl_vector_x86.cpp
    src/trie_matcher.cpp)
target_include_directories(cppacl_trie PUBLIC src)
target_compile_options(cppacl_trie PRIVATE -Wall -Wextra)
add_library(cppacl ALIAS cppacl_trie)

add_executable(benchmark_classbench examples/classbench.cpp)
find_package(Threads REQUIRED)
target_link_libraries(benchmark_classbench PRIVATE cppacl_trie Threads::Threads)
target_compile_options(benchmark_classbench PRIVATE -Wall -Wextra)

include(CTest)
if(BUILD_TESTING)
    add_test(NAME classbench_smoke COMMAND benchmark_classbench
        "${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/smoke.rules"
        "${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/smoke.trace" 1)
    set(DPDK_DATA "${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/dpdk")
    add_test(NAME dpdk_acl_ipv4_fixture COMMAND benchmark_classbench --dpdk-ipv4
        "${DPDK_DATA}/acl1v4_5_rule" "${DPDK_DATA}/acl1v4_5_trace" 1)
    set_tests_properties(dpdk_acl_ipv4_fixture PROPERTIES LABELS dpdk)
    foreach(number RANGE 1 5)
        set(case "acl${number}v4_10k")
        add_test(NAME dpdk_dts_${case} COMMAND benchmark_classbench --dpdk-ipv4 --burst=64
            "${DPDK_DATA}/dts/${case}_rule" "${DPDK_DATA}/dts/${case}_trace" 1)
        set_tests_properties(dpdk_dts_${case} PROPERTIES LABELS "classbench;dpdk")
    endforeach()
    add_test(NAME classbench_intel_src_4096 COMMAND benchmark_classbench --dpdk-ipv4 --burst=64
        "${DPDK_DATA}/intel_src_4096_rule" "${DPDK_DATA}/intel_src_4096_trace" 1)
    set_tests_properties(classbench_intel_src_4096 PROPERTIES LABELS classbench)

    add_executable(trie_matcher_regression tests/trie_matcher.cpp)
    target_link_libraries(trie_matcher_regression PRIVATE cppacl_trie)
    add_test(NAME trie_matcher_regression COMMAND trie_matcher_regression)

    set(CLASSBENCH_DATA "${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/hypersplit")
    set(CLASSBENCH_CASES acl1)
    foreach(family acl1 fw1 ipc1)
        foreach(size 100 1K 5K 10K)
            list(APPEND CLASSBENCH_CASES "${family}_${size}")
        endforeach()
    endforeach()
    foreach(case IN LISTS CLASSBENCH_CASES)
        add_test(NAME classbench_${case} COMMAND benchmark_classbench
            "${CLASSBENCH_DATA}/rules/${case}" "${CLASSBENCH_DATA}/traces/${case}_trace" 1)
        set_tests_properties(classbench_${case} PROPERTIES LABELS classbench)
    endforeach()
    add_test(NAME classbench_index_huge_pages COMMAND benchmark_classbench --index-huge-pages
        "${CLASSBENCH_DATA}/rules/fw1_1K" "${CLASSBENCH_DATA}/traces/fw1_1K_trace" 1)
    set_tests_properties(classbench_index_huge_pages PROPERTIES LABELS classbench)
endif()
