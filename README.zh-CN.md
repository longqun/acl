# CPPACL

[English](README.md) · **简体中文**

CPPACL 是一个独立的 C++17 ACL 分类库。它把规则编译成 Trie 索引，为输入键查找最高优先级的匹配规则。构建和查询流程参考 DPDK ACL v25.11，使用时只需链接本仓库的静态库。[DPDK ACL 开发指南](https://doc.dpdk.org/guides-25.11/prog_guide/packet_classif_access_ctrl.html)

| 接口 | 适用场景 | 查询结果 |
| --- | --- | --- |
| [`TrieMatcher`](src/trie_matcher.h) | 使用 C++ 结构体匹配 IPv4 五元组 | 内部规则副本的指针，未命中返回 `nullptr` |
| [`AclContext`](src/acl_context.h) | 直接读取网络字节序的键，匹配自定义字段、时间范围或多个类别 | 每个报文在各类别中胜出规则的 `userdata` |

两个接口共用构建器和查询内核，支持并发只读查询。GCC 或 Clang 构建的 x86-64 版本可按 CPU 能力和批次大小选择 SSE4.1、AVX2 或 AVX-512。

## 构建与测试

需要支持 C++17 的 GCC 或 Clang。以下命令使用 CMake 3.20 或更新版本，并在仓库根目录执行。

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

测试使用仓库内置的规则和报文样本，可以离线运行。配置时传入 `-DBUILD_TESTING=OFF` 可关闭回归测试目标和 CTest 用例。

## 接入 CMake 项目

将仓库放在应用的 `third_party/acl` 目录，用以下配置构建 `main.cpp`。静态库目标 `cppacl_trie` 及其别名 `cppacl` 都会公开头文件目录。

```cmake
add_subdirectory(third_party/acl EXCLUDE_FROM_ALL)
add_executable(my_app main.cpp)
target_compile_features(my_app PRIVATE cxx_std_17)
target_link_libraries(my_app PRIVATE cppacl)
```

## 快速上手

以下程序创建一条允许访问 `192.0.2.0/24` 上 TCP 443 端口的规则，然后查询目的地址为 `192.0.2.12` 的报文。命中后打印规则 ID `17`。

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

IPv4 地址和端口使用主机字节序，区间包含两个端点。调用方根据返回规则的 `action` 决定如何处理报文。批量查询使用 `TrieMatcher::classify()`。[接口文档](docs/API.md)

## 运行基准

构建 Release 版本后，可运行内置的 `acl1_100` ClassBench 用例。程序按 trace 标签逐包校验结果，并输出构建耗时、每秒百万查询数和索引字节数。

```sh
./build/benchmark_classbench benchmarks/hypersplit/rules/acl1_100 \
    benchmarks/hypersplit/traces/acl1_100_trace 5
```

## 文档

| 文档 | 内容 |
| --- | --- |
| [接口文档](docs/API.md) | 键布局、类别、规则生命周期与时间范围迁移 |
| [ClassBench 基准指南](BENCHMARK_GUIDE.md) | 逐包校验、单核及多核测量、索引大小与吞吐口径 |
| [实现结构](ARCHITECTURE.md) | Trie 构建、索引布局与批量分派 |
| [Trie 匹配图解](ACL_MATCHING_FLOW.md) | 从真实 ClassBench 规则追踪建树、归并、压缩和查询 |
| [性能实验记录](FINAL_OPTIMIZATION_REPORT.md) | DPDK v25.11 源码对照与历次专项测量 |

## 贡献

欢迎通过 Issue 报告问题，或通过 Pull Request 提交修复和文档改进。报告分类问题时，请附上能复现的规则、键布局、预期结果与实际结果。修改匹配器、构建选项、基准程序或数据时，请运行完整校验并同步基准表。[开发说明](AGENTS.md#更新基准)

## 许可证

CPPACL 使用 MIT 许可证，源自 DPDK 的部分使用 BSD-3-Clause。测试数据分别记录上游来源和许可证信息。[项目许可证](LICENSE) · [ClassBench 数据](benchmarks/hypersplit/SOURCE.md) · [DPDK 样例数据](benchmarks/dpdk/SOURCE.md)
