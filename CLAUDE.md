# CLAUDE.md

仓库开发约定和完整基准刷新命令见 [AGENTS.md](AGENTS.md)。公共接口见 [接口文档](docs/API.md)，构建器和查询内核见 [实现结构](ARCHITECTURE.md)。

DPDK 仅用于源码对照。将优化移植到仓库的 C++ 实现，在本仓库构建并用内存数据校验和测量。禁止编译、链接或运行 DPDK。

## ClassBench 基准

每次修改匹配器、构建选项、基准程序或数据，按 `AGENTS.md` 的命令运行完整校验，再运行 `python3 scripts/update_classbench_baseline.py`。脚本同步下表和 `AGENTS.md` 的数据，随代码一起提交。[基准指南](BENCHMARK_GUIDE.md)

CTest 覆盖接口回归、冒烟数据、DPDK v25.11 原始 IPv4 小样例、19 组性能用例和一组大页索引校验。[样例出处](benchmarks/dpdk/SOURCE.md)

下表覆盖 13 组 HyperSplit ClassBench 数据、5 组 DPDK DTS IPv4 数据和 1 组按 Intel 报告生成的源 IP 数据。DTS 和源 IP 用例的 C++ 批量和原生自动每批最多处理 64 包。两个构建入口均在选序之后计时，原生构建耗时包含追加规则和生成索引。[指标口径](BENCHMARK_GUIDE.md#指标)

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
| dts_acl1v4_10k | 9,785 | 97,850 | 8.77 | 28.42 | 15.68 | 33.72 | 86.66 | 86.92 | 5.44 | 1 | `proto,dst-ip,src-ip,src-port,dst-port` |
| dts_acl2v4_10k | 9,784 | 9,783 | 5.60 | 14.81 | 6.62 | 15.89 | 172.74 | 177.30 | 16.08 | 2 | `proto,src-ip,dst-ip,src-port,dst-port` |
| dts_acl3v4_10k | 9,510 | 95,100 | 6.08 | 13.06 | 6.92 | 16.21 | 61.99 | 59.38 | 5.89 | 2 | `proto,dst-ip,src-ip,src-port,dst-port` |
| dts_acl4v4_10k | 9,449 | 94,490 | 6.04 | 14.81 | 7.17 | 16.33 | 63.07 | 61.90 | 5.76 | 2 | `proto,dst-ip,src-ip,src-port,dst-port` |
| dts_acl5v4_10k | 7,038 | 70,380 | 8.64 | 28.45 | 14.75 | 35.25 | 30.21 | 30.77 | 2.76 | 1 | `proto,src-port,dst-port,src-ip,dst-ip` |
| intel_src_4096 | 4,096 | 4,096 | 30.73 | 51.66 | 64.00 | 95.15 | 10.00 | 7.53 | 0.07 | 1 | `proto,src-ip,dst-ip,src-port,dst-port` |
<!-- classbench-baseline:end -->

## 实现

`cppacl_trie` 是独立的 C++17 分类库。`AclContext` 按调用方定义的布局读取网络字节序的键，并返回各类别的最佳匹配。`TrieMatcher` 接受主机字节序的 IPv4 五元组，构建时由调用方传入字段顺序。二者共用构建、索引生成和查询代码。[实现结构](ARCHITECTURE.md)

查询共享只读索引。调用方负责将构建、重置和析构与查询同步。构建、测试和基准所需数据均在仓库内。[接口与构建](README.md)
