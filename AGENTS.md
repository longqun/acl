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
| acl1 | 753 | 8,140 | 11.12 | 29.02 | 19.51 | 39.98 | 3.12 | 3.72 | 0.21 | 1 | `proto,dst-ip,src-ip,src-port,dst-port` |
| acl1_100 | 99 | 1,000 | 11.01 | 19.01 | 19.10 | 28.82 | 0.59 | 0.90 | 0.05 | 1 | `proto,dst-ip,src-ip,src-port,dst-port` |
| acl1_1K | 917 | 9,380 | 9.85 | 23.84 | 16.63 | 37.44 | 5.12 | 5.31 | 0.37 | 1 | `proto,dst-ip,src-ip,src-port,dst-port` |
| acl1_5K | 4,415 | 45,600 | 9.09 | 28.84 | 16.13 | 36.86 | 30.61 | 32.98 | 3.89 | 1 | `proto,dst-ip,src-ip,src-port,dst-port` |
| acl1_10K | 9,603 | 97,000 | 7.58 | 25.19 | 14.93 | 32.84 | 94.95 | 82.75 | 5.93 | 1 | `proto,dst-ip,src-ip,src-port,dst-port` |
| fw1_100 | 93 | 920 | 10.57 | 30.23 | 24.85 | 39.67 | 3.02 | 3.05 | 0.23 | 1 | `proto,src-port,dst-port,dst-ip,src-ip` |
| fw1_1K | 792 | 8,050 | 9.24 | 28.30 | 16.61 | 36.32 | 43.83 | 49.16 | 10.23 | 1 | `proto,dst-ip,src-port,dst-port,src-ip` |
| fw1_5K | 4,653 | 46,700 | 7.41 | 14.47 | 10.06 | 20.64 | 161.76 | 168.62 | 26.16 | 2 | `proto,src-ip,dst-ip,src-port,dst-port` |
| fw1_10K | 9,311 | 93,250 | 3.97 | 11.76 | 7.04 | 15.25 | 518.42 | 515.63 | 86.37 | 2 | `proto,src-ip,dst-ip,src-port,dst-port` |
| ipc1_100 | 100 | 990 | 11.64 | 26.39 | 22.42 | 37.15 | 1.22 | 1.26 | 0.29 | 1 | `proto,dst-ip,src-ip,src-port,dst-port` |
| ipc1_1K | 938 | 9,380 | 9.57 | 29.23 | 16.85 | 35.83 | 23.22 | 26.94 | 4.41 | 1 | `proto,src-ip,dst-ip,src-port,dst-port` |
| ipc1_5K | 4,460 | 44,790 | 7.62 | 26.71 | 13.42 | 33.00 | 216.03 | 221.99 | 46.66 | 1 | `proto,src-ip,dst-ip,src-port,dst-port` |
| ipc1_10K | 9,037 | 90,640 | 5.55 | 16.52 | 7.02 | 17.50 | 123.93 | 117.52 | 16.32 | 2 | `proto,dst-ip,src-ip,src-port,dst-port` |
<!-- classbench-baseline:end -->
