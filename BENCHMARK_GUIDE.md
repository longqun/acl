# ClassBench 基准

仓库内置 19 组 IPv4 性能用例，共 827,539 条报文记录。默认基准覆盖 13 组 HyperSplit ClassBench、5 组 DPDK DTS IPv4 和 1 组按 Intel 报告生成的源 IP 数据。单线程模式下，四种查询方式分别逐包核对线性参考结果后开始计时。[HyperSplit 数据](benchmarks/hypersplit/SOURCE.md) · [DPDK 数据和生成用例](benchmarks/dpdk/SOURCE.md) · [完整基准结果](AGENTS.md#classbench-基准)

## 快速验证

在仓库根目录构建 Release 版本，用内置的冒烟数据运行一轮。输出包含规则数、报文数、吞吐、索引字节数、Trie 数和字段顺序。遇到结果不一致时，程序报告首条异常报文及期望规则编号，并返回非零退出码。

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target benchmark_classbench
./build/benchmark_classbench benchmarks/smoke.rules benchmarks/smoke.trace 1
```

## 完整校验与基准表

```sh
cmake --build build --target benchmark_classbench trie_matcher_regression
ctest --test-dir build --output-on-failure
```

CTest 覆盖接口回归、冒烟数据、DPDK 原始 IPv4 小样例、19 组性能用例和一组大页索引测试。`ctest --test-dir build -L classbench --output-on-failure` 运行性能用例的完整 trace 校验和大页索引测试。`ctest --test-dir build -L dpdk --output-on-failure` 运行 DPDK 原始小样例及 DTS 数据。

维护者在完整校验通过后，使用 Python 3 运行 `python3 scripts/update_classbench_baseline.py`，将实测环境和结果同步写入两份开发文档。脚本使用 Release 构建，每组 trace 默认计时 25 轮。DTS 和源 IP 用例以 `--burst=64` 测量。脚本在支持 CPU 亲和性的系统上默认固定到首个可用 CPU。可通过 `--build-dir`、`--cpu` 和 `--repeats` 调整测量参数。[AGENTS.md](AGENTS.md) · [CLAUDE.md](CLAUDE.md)

## 跑单组数据

```sh
./build/benchmark_classbench benchmarks/hypersplit/rules/fw1_10K \
    benchmarks/hypersplit/traces/fw1_10K_trace 25
```

选项写在规则和 trace 文件路径之前，省略最后的轮数时默认计时 5 轮。程序在计时前选序，再把顺序传入两个入口。可用 `--order=src-ip,dst-ip,src-port,dst-port` 跳过自动选序。原生入口按指定顺序安排输入组，并在首个端口出现的位置用线序一次读取两个端口。IPv4 适配器按传入顺序构建。

公开的 ClassBench 规则和 trace 可以用 `--classbench-raw` 直接运行。该模式取 IPv4 五元组，跳过可选的 flags 字段和 trace 中用于生成报文的规则编号，按规则文件顺序线性匹配报文，再逐包校验分类结果。[大规模规则与 trace](benchmarks/classbench-large/README.md)

```sh
./build/benchmark_classbench --classbench-raw acl1_100k acl1_100k_trace 1
```

`--deduplicate-nodes` 为选序器和两个构建入口启用等价节点复用。`--ipv4-batch=128` 和 `--ipv4-batch=256` 调整 IPv4 适配器每次打包的条数。默认打包 64 条。`--burst` 控制基准提交给分类器的请求条数。

DPDK v25.11 原始样例由 `ctest --test-dir build -R '^dpdk_acl_ipv4_fixture$' --output-on-failure` 单独执行，逐包校验 5 条报文。[样例格式与直接运行命令](benchmarks/dpdk/SOURCE.md)

`--max-index-bytes` 将同一索引预算传给选序器和两个构建入口。`--max-build-bytes` 为每次构建尝试设置独立的构建池预算，默认 0 表示不限。下面使用 16 MiB 索引预算和 64 MiB 构建池预算。命令中的 CPU 编号可按进程允许的 CPU 调整。

```sh
taskset -c 0 ./build/benchmark_classbench --max-index-bytes=16777216 \
    --max-build-bytes=67108864 \
    benchmarks/hypersplit/rules/fw1_10K benchmarks/hypersplit/traces/fw1_10K_trace 25
```

固定字段顺序和批量时，可以分别比较构建峰值 RSS、最终索引与吞吐。图解附录用同一份 `fw1_10K` 测了默认、16 MiB 和 6 MiB 三种预算。[对照数据和复现命令](ACL_MATCHING_FLOW.md#c-固定字段顺序实测索引预算)

程序同时输出 `acl_scalar` 和 `acl_native`。前者指定标量，后者默认选择 CPU 支持的批量实现。`--native-algorithm` 接受 `scalar`、`sse`、`avx2`、`avx512x16`、`avx512` 和 `auto`。`avx512-idle` 与 `avx512x16-idle` 显式启用无掩码的转移表 gather。`avx512x32-pair` 启用 X32 单类别双组归并，`avx512x32-first-gather` 启用 X32 首字段 4 字节 gather。`avx512x32-qword-gather` 启用 X32 主循环的 64 位转移表 gather。可用相同的 `--burst=256` 对照 `avx512`。`avx512-refill`、`avx2-refill` 和 `sse-refill` 是对应算法的别名。指定的指令集不可用时走标量。[各批量大小的内核选择](ARCHITECTURE.md#批量分派)

`--burst=N` 为 `trie_batch` 和 `acl_native` 设置每次调用的报文数上限，最后一批可更短。单线程默认以整条 trace 为一次批量调用，`trie_single` 逐包调用，`acl_scalar` 每轮仍传入整条 trace。测量多 Trie 遍历顺序时，可用 `--burst=64` 和 `--burst=256` 比较 `acl_native`。IPv4 适配器内部以最多 64 条一批打包五元组。

## 测试索引大页

`--index-huge-pages` 为原生和 IPv4 两个运行时索引申请 Linux 透明大页。普通页对照使用默认页策略，固定相同 CPU、字段顺序、索引预算和批量大小。

```sh
taskset -c 0 ./build/benchmark_classbench --index-huge-pages --burst=256 \
    --order=src-ip,dst-ip,src-port,dst-port \
    benchmarks/hypersplit/rules/fw1_10K benchmarks/hypersplit/traces/fw1_10K_trace 100
```

基准运行期间，`/proc/<pid>/smaps` 里的 `AnonHugePages` 可核对索引的实际大页覆盖量。透明大页是否兑现取决于 Linux 内核策略和当时的可用内存。[Linux 透明大页](https://docs.kernel.org/admin-guide/mm/transhuge.html)

## 测试多核分类吞吐

Linux 下用 `--cpus` 为每个工作线程指定一个逻辑 CPU。用 `lscpu -e=CPU,CORE,SOCKET,NODE` 查看拓扑。以下编号来自专项对照的测试机，运行时应替换为当前进程允许使用的 CPU。

```sh
cpus=0,2,4,6,8,10,12,14,16,18,20,22
taskset -c "$cpus" ./build/benchmark_classbench --cpus="$cpus" \
    --max-index-bytes=16777216 \
    benchmarks/hypersplit/rules/fw1_10K benchmarks/hypersplit/traces/fw1_10K_trace 1200
```

每种接口只构建一份索引。线程共享只读索引，按批次分配 trace，默认每批 64 条。线程预热后同时开始分类，计时结束后核对逐包结果。多核模式只报告 `trie_batch` 和 `acl_native`。`ns_per_query` 是墙钟时间除以总报文数，对应合计吞吐。

## 指标

| 指标 | 测量范围 |
| --- | --- |
| `trie_single`（C++ 单条） | 每包调用一次 `TrieMatcher::match()`，含主机字节序到网络字节序的转换 |
| `trie_batch`（C++ 批量） | 使用 `TrieMatcher::classify()`，包含适配器打包字节键和返回规则指针的开销 |
| `acl_scalar` 和 `acl_native`（原生标量和原生自动） | 使用 `AclContext::classify()` 直接读取预先准备的键。输入指针位于 IPv4 协议字节，其他组偏移为 3、7、11。基准表分别使用标量和自动分派 |
| C++ 构建 | 按已选定顺序复制规则并生成最终索引，策略选序在计时前完成 |
| 原生构建 | 使用选定的输入组顺序，计时包含 `add_rules()` 和 `build()`，上下文预分配在计时前 |
| 运行时索引 MiB | 将 `TrieMatcher::index_bytes()` 从字节换算为 MiB，覆盖输入偏移、转移表和匹配记录 |

QPS 为每秒查询数，`Mqps` 以百万为单位。文件解析、线性校验、原生输入键打包和预热均在查询计时之外。逐阶段的优化测量见 [历史性能报告](FINAL_OPTIMIZATION_REPORT.md)。
