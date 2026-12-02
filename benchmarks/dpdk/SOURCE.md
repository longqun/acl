# DPDK ACL IPv4 测试数据

## v25.11 原始小样例

这对原始文件来自 DPDK v25.11（`ed957165eadbe60a47d5ec223578cdd1c13d0bd9`）的 `app/test-acl/input`，以 BSD-3-Clause 发布。[上游数据目录](https://github.com/DPDK/dpdk/tree/v25.11/app/test-acl/input)

trace 含 5 条 IPv4 报文，地址以 `0x` 开头。期望编号从 0 开始，0 表示第一条规则。`benchmark_classbench --dpdk-ipv4` 将 trace 编号加 1，再与本仓库的线性匹配和编译后的查询结果比对。 [解析实现](../../examples/classbench.cpp#L134) · [上游编号逻辑](https://github.com/DPDK/dpdk/blob/v25.11/app/test-acl/main.c#L911-L950)

构建本仓库后，可从根目录直接运行样例。

```sh
./build/benchmark_classbench --dpdk-ipv4 \
    benchmarks/dpdk/acl1v4_5_rule benchmarks/dpdk/acl1v4_5_trace 1
```

该命令也由 CTest 的 `dpdk_acl_ipv4_fixture` 用例执行。 [基准指南](../../BENCHMARK_GUIDE.md)

## DTS IPv4 规则与 trace

`dts/` 中的五组规则和 trace 从 DPDK ACL 测试计划列出的 `dep/test-acl-input.tar.gz` 提取。归档镜像固定在 `d47801b705f9a7769511379d198bca17c39aea8e`，SHA-256 为 `cf8cb1199dc2ceabcd49ba88c6dcfd37811d0aa9b479dffb8f0f5fa6234cb1d5`。规则、报文顺序和换行均保留原样。五组共 367,603 条报文记录。[DPDK ACL 测试计划](https://doc.dpdk.org/dts/test_plans/acl_test_plan.html) · [归档镜像](https://github.com/akihikodaki/dts/blob/d47801b705f9a7769511379d198bca17c39aea8e/dep/test-acl-input.tar.gz)

CPPACL 和 DPDK `test-acl` 都读取规则和报文头的 IPv4 五元组。`--dpdk-ipv4` 跳过可选的 flags 字段，保留 trace 最后一列从 0 开始的期望规则编号。程序先核对线性匹配，再核对四条查询路径。以下命令测量其中一组，`ctest --test-dir build -L dpdk --output-on-failure` 校验全部五组以及 v25.11 小样例。[DPDK 输入解析](https://github.com/DPDK/dpdk/blob/v25.11/app/test-acl/main.c#L382-L445) · [DPDK 标注校验](https://github.com/DPDK/dpdk/blob/v25.11/app/test-acl/test-acl.sh#L54-L66)

```sh
./build/benchmark_classbench --dpdk-ipv4 --burst=64 \
    benchmarks/dpdk/dts/acl2v4_10k_rule benchmarks/dpdk/dts/acl2v4_10k_trace 25
```

## 4,096 条源 IP 规则

`intel_src_4096_rule` 和 `intel_src_4096_trace` 按 Intel 报告公开的规则结构生成。`10.0.0.0/20` 中每个源地址对应一条 `/32` 规则，目的 IP、两个端口和协议均为通配。规则和报文顺序用种子 `20210328` 依次打乱。每个源地址生成一条 UDP 记录，trace 标注从 0 开始。[Intel 技术报告，第 16 页](https://cdrdv2-public.intel.com/633930/IntelAVX-512_InstructionSetForPacketProcessing_TechGuide_633930v3.pdf#page=16)

```sh
./build/benchmark_classbench --dpdk-ipv4 --burst=64 \
    benchmarks/dpdk/intel_src_4096_rule benchmarks/dpdk/intel_src_4096_trace 25
```

这六组数据均纳入默认性能基准和 CTest。从仓库根目录校验所有数据文件。

```sh
(cd benchmarks/dpdk && sha256sum -c SHA256SUMS)
```
