# CPPACL

**English** · [简体中文](README.zh-CN.md)

CPPACL is a standalone C++17 library for access control list (ACL) classification. It compiles rules into a trie index and returns the highest-priority match for each input key. Its trie construction and lookup algorithms follow DPDK ACL v25.11. Applications link directly against the CPPACL static library. [DPDK ACL programmer's guide](https://doc.dpdk.org/guides-25.11/prog_guide/packet_classif_access_ctrl.html)

| API | Input | Result |
| --- | --- | --- |
| [`TrieMatcher`](src/trie_matcher.h) | IPv4 five-tuples in host byte order | Pointer to a stored copy of the matching rule, or `nullptr` |
| [`AclContext`](src/acl_context.h) | Network-order byte keys with caller-defined fields, including ranges | Matching rule's `userdata` for each input and category |

Both APIs share the trie builder and lookup kernels and support concurrent queries against a built index. On x86-64, builds with GCC or Clang dispatch to scalar, SSE4.1, AVX2, or AVX-512 kernels based on CPU capabilities and batch size.

## Build and test

Use GCC or Clang with C++17 support and CMake 3.20 or later to run these commands from the repository root.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

The test suite runs offline using the bundled rules and packet traces. Pass `-DBUILD_TESTING=OFF` at configure time to disable the regression test target and CTest cases.

## Use CPPACL in a CMake project

Place this repository at `third_party/acl` in your application and add the following to your `CMakeLists.txt`. The static library target `cppacl_trie` and its alias `cppacl` expose the public headers.

```cmake
add_subdirectory(third_party/acl EXCLUDE_FROM_ALL)
add_executable(my_app main.cpp)
target_compile_features(my_app PRIVATE cxx_std_17)
target_link_libraries(my_app PRIVATE cppacl)
```

## Quick start

Save this example as `main.cpp`. It defines a rule allowing traffic to TCP port 443 in `192.0.2.0/24`, then looks up a packet destined for `192.0.2.12`. The program prints the matching rule ID, `17`.

```cpp
#include "trie_matcher.h"

#include <iostream>

int main() {
    acl_rule rule{};
    rule.id = 17;
    rule.priority = 100;
    rule.action = ACL_ACTION_ALLOW;
    rule.match.src_ip_end = UINT32_MAX;    // Any source address
    rule.match.src_port_end = UINT16_MAX;  // Any source port
    rule.match.dst_ip_start = 0xc0000200;
    rule.match.dst_ip_end = 0xc00002ff;
    rule.match.dst_port_start = rule.match.dst_port_end = 443;
    rule.match.protocol_mask = ACL_PROTO_TCP;

    cppacl::TrieMatcher matcher;
    const auto order = cppacl::choose_field_order(&rule, 1);
    matcher.build(&rule, 1, order);

    query_params query{};
    query.dst_ip = 0xc000020c;
    query.dst_port = 443;
    query.protocol = 6;  // TCP
    const acl_rule *hit = matcher.match(query);
    if (!hit) return 1;
    std::cout << hit->id << '\n';
}
```

IPv4 addresses and ports use host byte order, and ranges include both endpoints. The application decides how to handle the packet based on the returned rule's `action`. Use `TrieMatcher::classify()` for batch lookups. [API reference in Simplified Chinese](docs/API.md)

## Run a benchmark

After building the Release configuration, run the bundled `acl1_100` ClassBench case. The program checks classification results against the trace labels and reports build time, throughput in millions of queries per second, and index size in bytes.

```sh
./build/benchmark_classbench benchmarks/hypersplit/rules/acl1_100 \
    benchmarks/hypersplit/traces/acl1_100_trace 5
```

## Documentation

The detailed guides are available in Simplified Chinese.

| Guide | Topics |
| --- | --- |
| [API reference](docs/API.md) | Key layouts, categories, rule lifecycle, and migrating time-range rules |
| [ClassBench benchmark guide](BENCHMARK_GUIDE.md) | Per-packet validation, single-core and multi-core measurements, and metric definitions |
| [Architecture](ARCHITECTURE.md) | Trie construction, index layout, and batch dispatch |
| [Illustrated trie walkthrough](ACL_MATCHING_FLOW.md) | Building, merging, compressing, and querying a trie with real ClassBench rules |
| [Performance experiments](FINAL_OPTIMIZATION_REPORT.md) | Comparison with DPDK v25.11 source code and results from individual experiments |

## Contributing

Open an issue to report a bug or submit a pull request with fixes or documentation improvements. For classification bugs, include the rules and key layout needed to reproduce the issue, along with expected and actual results. Changes to the matcher, build options, benchmark program, or datasets require the full test suite and an updated ClassBench baseline. [Development instructions in Simplified Chinese](AGENTS.md#更新基准)

## License

CPPACL is licensed under MIT. Portions derived from DPDK are licensed under BSD-3-Clause. See the dataset notes for upstream sources and licensing information. [Project license](LICENSE) · [ClassBench data notes in Simplified Chinese](benchmarks/hypersplit/SOURCE.md) · [DPDK fixture notes in Simplified Chinese](benchmarks/dpdk/SOURCE.md)
