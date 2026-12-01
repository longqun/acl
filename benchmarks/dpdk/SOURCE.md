# DPDK ACL IPv4 测试数据

这对原始文件来自 DPDK v25.11（`ed957165eadbe60a47d5ec223578cdd1c13d0bd9`）的 `app/test-acl/input`，以 BSD-3-Clause 发布。[上游数据目录](https://github.com/DPDK/dpdk/tree/v25.11/app/test-acl/input)

trace 含 5 条 IPv4 报文，地址以 `0x` 开头。期望编号从 0 开始，0 表示第一条规则。`benchmark_classbench --dpdk-ipv4` 将 trace 编号加 1，再与本仓库的线性匹配和编译后的查询结果比对。 [解析实现](../../examples/classbench.cpp#L134) · [上游编号逻辑](https://github.com/DPDK/dpdk/blob/v25.11/app/test-acl/main.c#L911-L950)

构建本仓库后，可从根目录直接运行样例。

```sh
./build/benchmark_classbench --dpdk-ipv4 \
    benchmarks/dpdk/acl1v4_5_rule benchmarks/dpdk/acl1v4_5_trace 1
```

该命令也由 CTest 的 `dpdk_acl_ipv4_fixture` 用例执行。 [基准指南](../../BENCHMARK_GUIDE.md)
