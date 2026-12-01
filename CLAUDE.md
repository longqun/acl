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
| acl1 | 753 | 8,140 | 9.61 | 27.92 | 19.28 | 41.69 | 3.49 | 4.14 | 0.28 | 1 | `proto,dst-ip,src-ip,src-port,dst-port` |
| acl1_100 | 99 | 1,000 | 9.33 | 31.63 | 21.10 | 40.59 | 0.99 | 0.87 | 0.06 | 1 | `proto,dst-ip,src-ip,src-port,dst-port` |
| acl1_1K | 917 | 9,380 | 8.76 | 28.05 | 16.95 | 38.41 | 5.83 | 5.91 | 0.47 | 1 | `proto,dst-ip,src-ip,src-port,dst-port` |
| acl1_5K | 4,415 | 45,600 | 7.45 | 28.34 | 14.83 | 34.12 | 28.57 | 29.60 | 4.40 | 1 | `proto,dst-ip,src-ip,src-port,dst-port` |
| acl1_10K | 9,603 | 97,000 | 6.41 | 24.96 | 12.38 | 31.10 | 86.89 | 79.41 | 7.03 | 1 | `proto,dst-ip,src-ip,src-port,dst-port` |
| fw1_100 | 93 | 920 | 9.64 | 29.64 | 25.46 | 35.29 | 3.51 | 3.80 | 0.24 | 1 | `proto,src-port,dst-port,dst-ip,src-ip` |
| fw1_1K | 792 | 8,050 | 8.29 | 29.13 | 15.85 | 39.07 | 35.64 | 38.03 | 10.32 | 1 | `proto,dst-ip,src-port,dst-port,src-ip` |
| fw1_5K | 4,653 | 46,700 | 6.47 | 15.28 | 8.85 | 19.95 | 185.41 | 165.34 | 26.69 | 2 | `proto,src-ip,dst-ip,src-port,dst-port` |
| fw1_10K | 9,311 | 93,250 | 4.89 | 12.59 | 6.50 | 15.41 | 583.92 | 561.95 | 87.44 | 2 | `proto,src-ip,dst-ip,src-port,dst-port` |
| ipc1_100 | 100 | 990 | 10.36 | 29.54 | 22.39 | 40.52 | 1.50 | 1.65 | 0.30 | 1 | `proto,dst-ip,src-ip,src-port,dst-port` |
| ipc1_1K | 938 | 9,380 | 8.78 | 28.68 | 17.74 | 39.98 | 21.12 | 23.94 | 4.52 | 1 | `proto,src-ip,dst-ip,src-port,dst-port` |
| ipc1_5K | 4,460 | 44,790 | 6.25 | 24.53 | 11.47 | 30.22 | 250.44 | 226.86 | 47.17 | 1 | `proto,src-ip,dst-ip,src-port,dst-port` |
| ipc1_10K | 9,037 | 90,640 | 4.85 | 13.79 | 6.39 | 15.45 | 136.37 | 189.72 | 17.35 | 2 | `proto,dst-ip,src-ip,src-port,dst-port` |
<!-- classbench-baseline:end -->

## 实现

`cppacl_trie` 是独立的 C++17 分类库。`AclContext` 按调用方定义的布局读取网络字节序的键，并返回各类别的最佳匹配。`TrieMatcher` 接受主机字节序的 IPv4 五元组，构建时由调用方传入字段顺序。二者共用构建、索引生成和查询代码。[实现结构](ARCHITECTURE.md)

查询共享只读索引。调用方负责将构建、重置和析构与查询同步。构建、测试和基准所需数据均在仓库内。[接口与构建](README.md)
