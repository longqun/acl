<p align="center">
  <img src="docs/readme/cppacl-cover.webp" alt="CPPACL" width="960">
</p>

<h1 align="center">DPDK ACL 算法的 C++17 移植</h1>

<p align="center">
  为防火墙、策略网关和流量分流应用找出优先级最高的匹配规则。
</p>

<p align="center">
  <a href="#快速上手"><strong>快速试跑</strong></a> ·
  <a href="#性能与资源占用">实测吞吐与内存</a> ·
  <a href="docs/API.md">接口文档</a> ·
  <a href="README.md">English</a>
</p>

## 从 DPDK ACL 到你的应用

CPPACL 移植了 **DPDK ACL v25.11** 的规则编译、标量查询和 x86 批量分类算法。在 CMake 中链接 `cppacl` 独立静态库，应用就能在自己的进程里匹配报文，再按结果执行放行、丢弃或分流策略。

![从 DPDK ACL 的分类算法，到 CPPACL 静态库，再到防火墙、网关或流量分流程序。](docs/readme/classification-zh.svg)

| 应用场景 | CPPACL 能帮你做什么 |
| --- | --- |
| **防火墙 · IPv4 ACL** | 按源地址、目的地址、端口和协议，找出优先级最高的访问规则。 |
| **策略网关 · 自定义策略** | 可把时间范围等字段也加入规则。同一条报文可以一次拿到访问控制、流量分组等多个类别的结果。 |
| **流量分流 · 批量分类** | 单包查询和批量流量用同一套规则，多个工作线程可以共享一份编译好的规则。 |

[IPv4 与通用分类接口](docs/API.md) · [DPDK ACL 源码对照](FINAL_OPTIMIZATION_REPORT.md)

## 快速上手

用 CMake 3.20 或更新版本，以及支持 C++17 的 GCC 或 Clang，运行仓库随附的 `acl1_10K`。基准程序先对照 trace 逐包验证，再开始测量吞吐。

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target benchmark_classbench
./build/benchmark_classbench benchmarks/hypersplit/rules/acl1_10K \
    benchmarks/hypersplit/traces/acl1_10K_trace 25
```

<details>
<summary>把 CPPACL 接进自己的 C++ 项目</summary>

把 CPPACL 放在应用的 `third_party/acl` 目录，使用下面的 `CMakeLists.txt`。

```cmake
cmake_minimum_required(VERSION 3.20)
project(acl_demo LANGUAGES CXX)

add_subdirectory(third_party/acl EXCLUDE_FROM_ALL)
add_executable(my_app main.cpp)
target_compile_features(my_app PRIVATE cxx_std_17)
target_link_libraries(my_app PRIVATE cppacl)
```

将示例保存为 `main.cpp`。它查询发往 `192.0.2.12:443` 的报文，并打印命中的规则 ID `17`。

```cpp
#include "trie_matcher.h"

#include <iostream>

int main() {
    acl_rule rule{};
    rule.id = 17;
    rule.priority = 100;
    rule.action = ACL_ACTION_ALLOW;
    rule.match.src_ip_end = UINT32_MAX;    // 任意源地址
    rule.match.src_port_end = UINT16_MAX;  // 任意源端口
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

在应用目录构建并运行。

```sh
cmake -S . -B build
cmake --build build --target my_app
./build/my_app
```

</details>

## 性能与资源占用

**19 组规则集 · 827,539 条报文记录 · 可离线逐包校验**

### ACL 吞吐（Mpps）

图中逐组列出规则条数和分类吞吐。**1 Mpps** 表示每秒完成 100 万个报文的分类。

![19 组 IPv4 规则集的单逻辑 CPU ACL 分类吞吐，单位为 Mpps，对照 IPv4 批量和 AclContext 自动模式。](docs/readme/classbench-throughput.svg)

### 规则编译与内存

**峰值 RSS** 是 IPv4 规则编译期间整个基准进程的最高驻留内存，包含已载入的规则和 trace。**编译后索引**是查询时使用的索引大小。**编译耗时**从选好字段顺序后开始计时。

![19 组 IPv4 规则集的编译峰值 RSS、编译后索引大小和规则编译耗时，单位分别为 MiB、MiB 和 ms。](docs/readme/classbench-build.svg)

Release 版本固定在一个逻辑 CPU 上测量。IPv4 批量吞吐计入五元组打包的开销，`AclContext` 读取已准备好的输入键。用例涵盖 HyperSplit ClassBench、DPDK DTS IPv4 和按 Intel 样例生成的 4,096 条源 IP 规则。[完整基准及测试环境](AGENTS.md#classbench-基准) · [测量口径](BENCHMARK_GUIDE.md#指标) · [DPDK 数据和生成用例](benchmarks/dpdk/SOURCE.md)

### TupleTree 同机对比

作者发布的 TupleTree C++ 实现（`64e5826`）和 CPPACL 跑了相同的 17 组 IPv4 ClassBench trace，逐包分类结果一致。两者都用 GCC 13.1 构建 Release 版本，固定在 Intel Xeon Gold 6148 的逻辑 CPU 33 上运行。[TupleTree 源码](https://gitee.com/dave_ta/TupleTree) · [标准 ClassBench 数据](benchmarks/hypersplit/SOURCE.md) · [大规模 ClassBench 数据](benchmarks/classbench-large/README.md)

[![17 组 ClassBench 规则集逐行对照 TupleTree 与 AclContext 的分类吞吐（Mpps）、规则编译耗时（ms）和内存占用（MiB）。](docs/readme/tupletree-classbench.svg)](docs/readme/tupletree-classbench.svg)

在 13 组标准用例上，`AclContext` 自动批量吞吐是 TupleTree 的 3.61 倍（几何平均）。在 `fw1_100k` 上，TupleTree 用 151 毫秒建表，`AclContext` 用 4.34 秒，吞吐分别是 6.46 和 6.83 Mpps。

吞吐取预热后三次测量的中位数。每次测量中，标准用例重放 trace 25 轮，4 组大规模用例重放 5 轮。TupleTree 与 `AclContext` 读取已准备好的报文键。TupleTree 关闭了诊断计数和构建日志。规则编译耗时按各组一次构建计时。TupleTree 计 `ConstructClassifier()`，`AclContext` 在字段选序完成后计 `add_rules()` 和 `build()`。

内存测试只加载规则文件，固定到相同的逻辑 CPU，每种实现、每次测量都启动新进程。准备好规则后重置 Linux 的 RSS 高水位，构建结束后释放输入缓冲区并归还分配器可释放的页面，再读取峰值 `VmHWM` 和当前 `VmRSS`。图中 RSS 取各组三次测量的中位数。

TupleTree 的索引值来自上游 `MemSizeBytes()`，按固定宽度估算，例如指针按 4 字节、规则按 19 字节。`AclContext::index_bytes()` 报告编译后索引块大小。两边的进程实际驻留内存用相同口径的两列 RSS 对照。[吞吐、编译耗时与内存明细（CSV）](docs/readme/tupletree-classbench.csv)

## 文档

- 接入 IPv4 五元组、自定义字段和策略类别。[接口与示例](docs/API.md)
- 测量构建耗时、索引大小和多核吞吐。[基准指南](BENCHMARK_GUIDE.md)
- 了解分类器的内部实现。[实现结构](ARCHITECTURE.md) · [匹配图解](ACL_MATCHING_FLOW.md)
- 提交修改和更新基准。[开发说明](AGENTS.md)

## 许可证

CPPACL 使用 MIT 许可证，源自 DPDK 的部分使用 BSD-3-Clause。[项目许可证](LICENSE) · [ClassBench 数据来源](benchmarks/hypersplit/SOURCE.md) · [DPDK 样例来源](benchmarks/dpdk/SOURCE.md)
