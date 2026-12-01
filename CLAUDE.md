# CLAUDE.md

仓库开发约定和完整基准刷新命令见 [AGENTS.md](AGENTS.md)。公共接口见 [接口文档](docs/API.md)，构建器和查询内核见 [实现结构](ARCHITECTURE.md)。

DPDK 仅用于源码对照。将优化移植到仓库的 C++ 实现，在本仓库构建并用内存数据校验和测量。禁止编译、链接或运行 DPDK。

## ClassBench 基准

每次修改匹配器、构建选项、基准程序或数据，按 `AGENTS.md` 的命令运行完整校验，再运行 `python3 scripts/update_classbench_baseline.py`。脚本同步下表和 `AGENTS.md` 的数据，随代码一起提交。[基准指南](BENCHMARK_GUIDE.md)

CTest 覆盖接口回归、冒烟数据、DPDK v25.11 原始 IPv4 样例的 5 条报文、13 组完整 ClassBench 数据和一组大页索引校验。[样例出处](benchmarks/dpdk/SOURCE.md)

下表计时覆盖 13 组 ClassBench 数据。两个构建入口均在选序之后计时，原生构建耗时包含追加规则和生成索引。[指标口径](BENCHMARK_GUIDE.md#指标)

<!-- classbench-baseline:begin -->
Intel(R) Xeon(R) Gold 6148 CPU @ 2.40GHz（x86_64），c++ (Ubuntu 13.1.0-8ubuntu1~20.04.2) 13.1.0，Release，固定 CPU 0，每组 trace 重复 25 轮。

| 用例 | 规则 | 报文 | C++ 单条百万 QPS | C++ 批量百万 QPS | 原生标量百万 QPS | 原生自动百万 QPS | C++ 构建 ms | 原生构建 ms | C++ 运行时索引 MiB | C++ Trie 数 | 五元组顺序 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| acl1 | 753 | 8,140 | 9.70 | 29.67 | 19.90 | 39.34 | 3.75 | 3.52 | 0.28 | 1 | `proto,dst-ip,src-ip,src-port,dst-port` |
| acl1_100 | 99 | 1,000 | 7.61 | 28.24 | 23.55 | 39.83 | 0.83 | 0.76 | 0.06 | 1 | `proto,dst-ip,src-ip,src-port,dst-port` |
| acl1_1K | 917 | 9,380 | 8.77 | 27.83 | 17.25 | 36.91 | 14.89 | 6.03 | 0.47 | 1 | `proto,dst-ip,src-ip,src-port,dst-port` |
| acl1_5K | 4,415 | 45,600 | 7.65 | 26.80 | 14.92 | 35.63 | 32.94 | 35.10 | 4.40 | 1 | `proto,dst-ip,src-ip,src-port,dst-port` |
| acl1_10K | 9,603 | 97,000 | 6.32 | 23.49 | 12.30 | 30.04 | 84.16 | 86.44 | 7.03 | 1 | `proto,dst-ip,src-ip,src-port,dst-port` |
| fw1_100 | 93 | 920 | 9.97 | 25.04 | 22.37 | 33.45 | 3.79 | 4.57 | 0.24 | 1 | `proto,src-port,dst-port,dst-ip,src-ip` |
| fw1_1K | 792 | 8,050 | 7.42 | 26.44 | 16.13 | 35.88 | 44.19 | 53.01 | 10.32 | 1 | `proto,dst-ip,src-port,dst-port,src-ip` |
| fw1_5K | 4,653 | 46,700 | 6.46 | 15.25 | 8.69 | 18.41 | 185.83 | 185.54 | 26.69 | 2 | `proto,src-ip,dst-ip,src-port,dst-port` |
| fw1_10K | 9,311 | 93,250 | 4.81 | 12.47 | 6.63 | 15.04 | 585.02 | 568.63 | 87.44 | 2 | `proto,src-ip,dst-ip,src-port,dst-port` |
| ipc1_100 | 100 | 990 | 9.74 | 29.59 | 21.56 | 41.07 | 1.46 | 1.47 | 0.30 | 1 | `proto,dst-ip,src-ip,src-port,dst-port` |
| ipc1_1K | 938 | 9,380 | 8.35 | 27.37 | 16.84 | 36.14 | 27.77 | 31.22 | 4.52 | 1 | `proto,src-ip,dst-ip,src-port,dst-port` |
| ipc1_5K | 4,460 | 44,790 | 6.06 | 22.48 | 11.39 | 29.34 | 253.03 | 263.72 | 47.17 | 1 | `proto,src-ip,dst-ip,src-port,dst-port` |
| ipc1_10K | 9,037 | 90,640 | 4.86 | 14.29 | 6.39 | 16.22 | 134.57 | 142.32 | 17.35 | 2 | `proto,dst-ip,src-ip,src-port,dst-port` |
<!-- classbench-baseline:end -->

## 实现

`cppacl_trie` 是独立的 C++17 分类库。`AclContext` 按调用方定义的布局读取网络字节序的键，并返回各类别的最佳匹配。`TrieMatcher` 接受主机字节序的 IPv4 五元组，构建时由调用方传入字段顺序。二者共用构建、索引生成和查询代码。[实现结构](ARCHITECTURE.md)

查询共享只读索引。调用方负责将构建、重置和析构与查询同步。构建、测试和基准所需数据均在仓库内。[接口与构建](README.md)
