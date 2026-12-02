# CPPACL 开发说明

`cppacl_trie` 是独立 C++17 匹配器，参考 DPDK ACL 的 Trie 构建与查询流程。通用 `AclContext` 和 IPv4 `TrieMatcher` 共用构建器、标量查询及 x86 向量查询。仓库内置原始 ClassBench 规则与 trace，可离线运行。[基准指南](BENCHMARK_GUIDE.md)

DPDK 仅用于源码对照。将优化移植到仓库的 C++ 实现，在本仓库构建并用内存数据校验和测量。禁止编译、链接或运行 DPDK。

公共接口见 `src/acl_context.h` 和 `src/trie_matcher.h`。配置字段布局、选择 IPv4 字段顺序和分类的用法见 [接口文档](docs/API.md)，构建器和查询内核见 [实现结构](ARCHITECTURE.md)。

## 更新基准

每次修改匹配器、构建选项、基准程序或数据，都运行完整 ClassBench 校验和性能基准，并在同一次变更中提交更新后的 `AGENTS.md` 和 `CLAUDE.md`。刷新脚本先逐包验证各实现与 trace 标注，再计时并同步两份表。

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target benchmark_classbench trie_matcher_regression
ctest --test-dir build --output-on-failure
python3 scripts/update_classbench_baseline.py
```

## ClassBench 基准

CTest 覆盖接口回归、冒烟数据、DPDK v25.11 原始 IPv4 样例的 5 条报文、13 组完整 ClassBench 数据和一组大页索引校验。[样例出处](benchmarks/dpdk/SOURCE.md)

下表计时覆盖 13 组 ClassBench 数据。两个构建入口均在选序之后计时，原生构建耗时包含追加规则和生成索引。[指标口径](BENCHMARK_GUIDE.md#指标)

<!-- classbench-baseline:begin -->
Intel(R) Xeon(R) Gold 6148 CPU @ 2.40GHz（x86_64），c++ (Ubuntu 13.1.0-8ubuntu1~20.04.2) 13.1.0，Release，固定 CPU 38，每组 trace 重复 25 轮。

| 用例 | 规则 | 报文 | C++ 单条百万 QPS | C++ 批量百万 QPS | 原生标量百万 QPS | 原生自动百万 QPS | C++ 构建 ms | 原生构建 ms | C++ 运行时索引 MiB | C++ Trie 数 | 五元组顺序 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| acl1 | 753 | 8,140 | 11.21 | 30.79 | 19.64 | 40.88 | 3.40 | 3.00 | 0.21 | 1 | `proto,dst-ip,src-ip,src-port,dst-port` |
| acl1_100 | 99 | 1,000 | 12.18 | 27.24 | 23.85 | 39.61 | 0.56 | 0.55 | 0.05 | 1 | `proto,dst-ip,src-ip,src-port,dst-port` |
| acl1_1K | 917 | 9,380 | 9.67 | 28.11 | 15.03 | 38.91 | 5.13 | 5.67 | 0.37 | 1 | `proto,dst-ip,src-ip,src-port,dst-port` |
| acl1_5K | 4,415 | 45,600 | 8.98 | 29.76 | 16.29 | 39.31 | 30.60 | 31.24 | 3.89 | 1 | `proto,dst-ip,src-ip,src-port,dst-port` |
| acl1_10K | 9,603 | 97,000 | 8.27 | 27.25 | 15.11 | 28.64 | 78.55 | 75.70 | 5.93 | 1 | `proto,dst-ip,src-ip,src-port,dst-port` |
| fw1_100 | 93 | 920 | 11.51 | 27.12 | 23.53 | 42.62 | 2.67 | 3.03 | 0.23 | 1 | `proto,src-port,dst-port,dst-ip,src-ip` |
| fw1_1K | 792 | 8,050 | 9.40 | 29.99 | 16.68 | 40.17 | 40.79 | 42.42 | 10.23 | 1 | `proto,dst-ip,src-port,dst-port,src-ip` |
| fw1_5K | 4,653 | 46,700 | 7.52 | 14.12 | 10.11 | 21.27 | 143.70 | 143.76 | 26.16 | 2 | `proto,src-ip,dst-ip,src-port,dst-port` |
| fw1_10K | 9,311 | 93,250 | 5.55 | 14.13 | 7.24 | 17.33 | 478.93 | 494.34 | 86.37 | 2 | `proto,src-ip,dst-ip,src-port,dst-port` |
| ipc1_100 | 100 | 990 | 12.29 | 25.19 | 22.29 | 34.12 | 1.27 | 1.29 | 0.29 | 1 | `proto,dst-ip,src-ip,src-port,dst-port` |
| ipc1_1K | 938 | 9,380 | 9.23 | 26.42 | 17.34 | 35.89 | 23.57 | 24.77 | 4.41 | 1 | `proto,src-ip,dst-ip,src-port,dst-port` |
| ipc1_5K | 4,460 | 44,790 | 7.57 | 26.35 | 13.29 | 24.74 | 199.66 | 207.12 | 46.66 | 1 | `proto,src-ip,dst-ip,src-port,dst-port` |
| ipc1_10K | 9,037 | 90,640 | 5.64 | 15.87 | 7.13 | 16.14 | 118.09 | 114.51 | 16.32 | 2 | `proto,dst-ip,src-ip,src-port,dst-port` |
<!-- classbench-baseline:end -->
