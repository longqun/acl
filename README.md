<p align="center">
  <img src="docs/readme/cppacl-cover.webp" alt="CPPACL" width="960">
</p>

<h1 align="center">DPDK ACL algorithms in a standalone C++17 library</h1>

<p align="center">
  Bring priority-based packet classification to a C++ firewall, policy gateway, or traffic-steering application.
</p>

<p align="center">
  <a href="#quick-start"><strong>Run ClassBench</strong></a> ·
  <a href="#benchmark-results">Performance and memory</a> ·
  <a href="docs/API.md">API</a> ·
  <a href="README.zh-CN.md">简体中文</a>
</p>

## From DPDK ACL to your application

CPPACL ports rule compilation, scalar lookups, and x86 batch classification from **DPDK ACL v25.11**. Link the `cppacl` static library from CMake and call it in your application process. Your application supplies the rules and packet fields, then applies its policy using the match results.

![CPPACL ports DPDK ACL into a C++17 static library for firewalls, gateways, and traffic-steering applications.](docs/readme/classification-en.svg)

| What your application needs | What CPPACL gives you |
| --- | --- |
| **Firewall · IPv4 ACL** | Pass the source and destination addresses, ports, and protocol to find the highest-priority access rule. |
| **Policy gateway · Custom rules** | Include fields such as time windows. One lookup can return a result for each category, such as access control and traffic grouping. |
| **Traffic steering · Batch classification** | Use the same rule set for packet-by-packet checks and batch processing. Workers can query one compiled rule set concurrently. |

[IPv4 and custom-field APIs](docs/API.md) · [DPDK ACL source comparison](FINAL_OPTIMIZATION_REPORT.md)

## Quick start

Build with CMake 3.20 or later and a C++17 compiler such as GCC or Clang. The bundled `acl1_10K` benchmark verifies each packet against the trace before measuring throughput.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target benchmark_classbench
./build/benchmark_classbench benchmarks/hypersplit/rules/acl1_10K \
    benchmarks/hypersplit/traces/acl1_10K_trace 25
```

<details>
<summary>Link CPPACL into a C++ application</summary>

Place CPPACL under `third_party/acl` in your application and use this `CMakeLists.txt`.

```cmake
cmake_minimum_required(VERSION 3.20)
project(acl_demo LANGUAGES CXX)

add_subdirectory(third_party/acl EXCLUDE_FROM_ALL)
add_executable(my_app main.cpp)
target_compile_features(my_app PRIVATE cxx_std_17)
target_link_libraries(my_app PRIVATE cppacl)
```

Save this example as `main.cpp`. It checks a packet for `192.0.2.12:443` and prints the matching rule ID, `17`.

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
    rule.match.dst_ip_start = 0xc0000200;  // 192.0.2.0
    rule.match.dst_ip_end = 0xc00002ff;    // 192.0.2.255
    rule.match.dst_port_start = rule.match.dst_port_end = 443;
    rule.match.protocol_mask = ACL_PROTO_TCP;

    cppacl::TrieMatcher matcher;
    matcher.build(&rule, 1, cppacl::choose_field_order(&rule, 1));

    query_params packet{};
    packet.dst_ip = 0xc000020c;  // 192.0.2.12
    packet.dst_port = 443;
    packet.protocol = 6;         // TCP

    const acl_rule *hit = matcher.match(packet);
    if (!hit) return 1;
    std::cout << hit->id << '\n';
}
```

From the application directory, build and run it.

```sh
cmake -S . -B build
cmake --build build --target my_app
./build/my_app
```

</details>

## Benchmark results

**19 rule sets · 827,539 packet records · offline validation**

### ACL throughput in Mpps

Each row includes its rule count and single-CPU packet classification rates. **1 Mpps** means one million packets classified per second.

![Single-CPU ACL classification throughput in Mpps for all 19 IPv4 rule sets, comparing IPv4 batch and AclContext automatic mode.](docs/readme/classbench-throughput.svg)

### Rule compilation and memory

**Peak RSS** is the maximum resident memory of the benchmark process during IPv4 rule compilation, including the loaded rules and trace. **Compiled index** is the size of the finished lookup index. **Compile time** starts after field ordering.

![Peak build RSS in MiB, compiled index size in MiB, and rule compilation time in ms for all 19 IPv4 rule sets.](docs/readme/classbench-build.svg)

The Release measurements are pinned to one logical CPU. IPv4 batch throughput includes five-tuple packing, and `AclContext` reads prepared input keys. The suite includes HyperSplit ClassBench, DPDK DTS IPv4, and a 4,096-rule source-IP case generated from Intel's example. [Full baseline and test environment](AGENTS.md#classbench-基准) · [Measurement details](BENCHMARK_GUIDE.md#指标) · [DPDK data and generated case](benchmarks/dpdk/SOURCE.md)

### TupleTree comparison

The authors’ TupleTree C++ implementation (`64e5826`) and CPPACL classified the same 17 IPv4 ClassBench traces and agreed on every packet. Both ran on logical CPU 33 of an Intel Xeon Gold 6148 with GCC 13.1 in Release mode. [TupleTree source](https://gitee.com/dave_ta/TupleTree) · [Standard ClassBench data](benchmarks/hypersplit/SOURCE.md) · [Large ClassBench data](benchmarks/classbench-large/README.md)

[![For each of the 17 ClassBench rule sets, the chart compares TupleTree and AclContext throughput in Mpps, rule compilation in milliseconds, and memory in MiB.](docs/readme/tupletree-classbench.svg)](docs/readme/tupletree-classbench.svg)

Across the 13 standard cases, `AclContext` auto achieved 3.61× TupleTree's throughput by geometric mean. On `fw1_100k`, TupleTree built in 151 ms and `AclContext` in 4.34 s, with throughputs of 6.46 and 6.83 Mpps respectively.

Throughput is the median of three samples after warm-up. Each sample replays the trace 25 times for the standard cases and five times for the four large cases. TupleTree and `AclContext` read prepared packet keys. TupleTree’s diagnostic counters and build logging were disabled. Rule compilation is timed once per case. TupleTree times `ConstructClassifier()`. `AclContext` counts `add_rules()` and `build()` after field ordering.

The memory tests loaded only the rules and used the same CPU affinity, with a fresh process for each engine and sample. RSS was measured over the rule-build window, starting with prepared rules and ending after releasing the input buffer and trimming the allocator. Peak RSS comes from Linux `VmHWM`, reset before each build. Post-build RSS comes from `VmRSS`. Both report the median of three samples.

TupleTree's reported index size is its upstream `MemSizeBytes()` estimate, using fixed widths such as four bytes per pointer and 19 per rule. `AclContext::index_bytes()` reports the size of its generated index block. The two RSS columns use the same process-level measurement for both implementations. [Complete throughput, build time, and memory data (CSV)](docs/readme/tupletree-classbench.csv)

## Documentation

- Use IPv4 lookups, custom fields, and policy categories. [API and examples in Chinese](docs/API.md)
- Measure build time, index size, and multi-core throughput. [Benchmark guide in Chinese](BENCHMARK_GUIDE.md)
- See how the classifier works. [Architecture in Chinese](ARCHITECTURE.md) · [Illustrated walkthrough in Chinese](ACL_MATCHING_FLOW.md)
- Contribute and refresh the baseline. [Development guide in Chinese](AGENTS.md)

## License

CPPACL uses the MIT license. Portions derived from DPDK use BSD-3-Clause. [Project license](LICENSE) · [ClassBench dataset sources](benchmarks/hypersplit/SOURCE.md) · [DPDK fixture sources](benchmarks/dpdk/SOURCE.md)
