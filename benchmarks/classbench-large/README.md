# 大规模 ClassBench 数据

规则和报文头以 gzip 压缩存放。解压后保留原文件的内容和顺序。每对文件使用相同的用例名。

| 目录 | 规则集 | Trace |
| --- | --- | --- |
| `jia` | `acl1_100k`、`fw1_100k` | 上游发布 |
| `adapttree` | `ipc1_100k` | 上游发布 |
| `neurocuts` | `acl1_100k` 至 `acl5_100k`、`fw1_100k` 至 `fw5_100k`、`ipc1_100k` 和 `ipc2_100k` | 用 ClassBench Trace Generator 针对每份规则生成 |
| `generated` | `acl1_200k` | 用 ClassBench Trace Generator 针对全部 200,000 条规则生成 |

- `jia` 取自 JiaChangGit 的 `network-packet-classification`，固定到 `7b3f1b9dc9fda56b474a7ded49c058b13aa9b6f8`。其中 `acl1_100k-Orobin` 和 NeuroCuts 的 `acl1_100k` 逐字节相同，随附的 `acl1_100k_trace_Orobin` 和 `jia/acl1_100k` 的 trace 逐字节相同。[上游数据目录](https://github.com/JiaChangGit/network-packet-classification/tree/7b3f1b9dc9fda56b474a7ded49c058b13aa9b6f8/classbench_set)
- `adapttree` 取自 AdaptTree，固定到 `6fddcd8308c78ad1efa6149c5a7317d1e5919a20`。[上游数据目录](https://github.com/ExtinctATMO/AdaptTree/tree/6fddcd8308c78ad1efa6149c5a7317d1e5919a20/data)
- `neurocuts` 的规则取自 NeuroCuts，固定到 `09abcf20c0b7b18893585d3b82c66b97f9936b54`。生成的 trace 使用 Pareto 参数 `a=1`、`b=0` 和 `scale=1`，报文数与规则数相同。[上游规则](https://github.com/neurocuts/neurocuts/tree/09abcf20c0b7b18893585d3b82c66b97f9936b54/classbench) · [ClassBench Trace Generator](https://www.arl.wustl.edu/classbench/)
- `generated/acl1_200k` 用 ClassBench Filter Set Generator 及 `acl1_seed` 生成。参数是 `-bc acl1_seed 210000 0 0 0`，去冗余后得到 209,100 条，取前 200,000 条。将 Trace Generator 的读入上限提高至 200,000，使用 `a=1`、`b=0` 和 `scale=1` 生成 200,000 条报文头。[ClassBench 生成器与种子](https://www.arl.wustl.edu/classbench/)

## 复现

从仓库根目录运行。示例测量恰好 100,000 条规则的 `ipc2_100k`，最后一个参数是计时轮数。可按本机 CPU 亲和性设置 `taskset`。

```sh
(cd benchmarks/classbench-large && sha256sum -c SHA256SUMS)
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target benchmark_classbench
case_path=benchmarks/classbench-large/neurocuts/ipc2_100k
mkdir -p build/classbench-large
gzip -cd "$case_path.rules.gz" > build/classbench-large/ipc2.rules
gzip -cd "$case_path.trace.gz" > build/classbench-large/ipc2.trace
taskset -c 0 ./build/benchmark_classbench --classbench-raw \
    build/classbench-large/ipc2.rules build/classbench-large/ipc2.trace 1
```

基准用原始报文头的 IPv4 五元组，按文件顺序线性匹配生成期望结果，再逐包核对四条查询路径。规则构建时间采用 [基准指南](../../BENCHMARK_GUIDE.md#指标) 的计时口径。

## 实测

在 Intel Xeon Gold 6148、GCC 13.1.0、Release 下测量。每个用例固定到一个逻辑 CPU，计时一轮，部分用例在不同 CPU 上并行运行。CSV 记录每组的 CPU、实际规则和报文数、两种构建耗时、四条查询路径吞吐、索引大小和字段顺序。[16 组实测结果](results.csv)
