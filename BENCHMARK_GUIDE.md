# CPPACL 性能测试指南

## 快速开始

### 运行完整测试（三种策略对比）

```bash
bash scripts/compare_strategies.sh
```

这将自动编译并测试三种Trie索引策略（混合/全DENSE/全SPARSE），输出性能对比数据。

### 单独测试某个策略

```bash
# 混合模式（默认）
gcc -O3 -march=native -flto -I./src -lm -DTRIE_INDEX_STRATEGY=0 \
    -o test_hybrid test_all_100k.c src/*.c
./test_hybrid

# 全DENSE模式（最高性能）
gcc -O3 -march=native -flto -I./src -lm -DTRIE_INDEX_STRATEGY=1 \
    -o test_dense test_all_100k.c src/*.c
./test_dense

# 全SPARSE模式（最低内存）
gcc -O3 -march=native -flto -I./src -lm -DTRIE_INDEX_STRATEGY=2 \
    -o test_sparse test_all_100k.c src/*.c
./test_sparse
```

## 测试程序特性

### test_all_100k.c

该程序实现了**零I/O热路径测试**，确保最佳性能：

1. **预加载阶段**（不计入性能统计）
   - 从 `hypersplit/` 目录加载ClassBench格式规则
   - 加载对应的trace文件（真实数据包）
   - 构建ACL匹配器索引

2. **预热阶段**（不计入性能统计）
   - 遍历一次完整trace，预热CPU缓存
   - 确保后续测试处于最佳状态

3. **纯内存测试阶段**（性能关键路径）
   - 循环执行100,000次查询
   - 无任何printf/fprintf调试输出
   - 无文件I/O操作
   - 纯粹的内存到内存操作

4. **结果统计**
   - 平均延迟（纳秒级）
   - QPS吞吐量（百万级）
   - 内存占用（MB）
   - 构建时间（毫秒）

## 测试数据集

使用ClassBench标准数据集（来自HyperSplit项目）：

| 数据集 | 规则特征 | 查询特性 |
|--------|---------|---------|
| **fw1** | 防火墙规则：/24网段 + 特定端口 | 中等性能，适中内存 |
| **acl1** | 访问控制：/16网段 + 任意端口 | 最佳性能，最低内存 |
| **ipc1** | IP分类：精确IP + 任意端口/协议 | 较低性能，较高内存 |

每个数据集有4个规模：100、1K、5K、10K条规则。

## 性能指标解读

### 延迟（Lat）

- **优秀**: < 1000ns (亚微秒级)
- **良好**: 1000-3000ns (1-3微秒)
- **可接受**: 3000-5000ns (3-5微秒)

### QPS (Query Per Second)

- **高性能**: > 1.0 Million QPS
- **中等性能**: 0.5-1.0 Million QPS
- **基础性能**: 0.2-0.5 Million QPS

### 内存占用

根据规则规模：
- **100条**: < 5 MB
- **1K条**: 5-30 MB
- **5K条**: 10-80 MB
- **10K条**: 25-180 MB

## 优化建议

### 编译优化

当前脚本已包含最优编译选项：
```bash
-O3           # 最高优化级别
-march=native # 使用CPU原生指令（AVX2/SSE等）
-flto         # 链接时优化
```

### 运行环境优化

```bash
# 绑定到单个CPU核心，避免上下文切换
taskset -c 0 ./test_hybrid

# 关闭CPU频率缩放（需要root权限）
sudo cpupower frequency-set -g performance

# 禁用超线程的影响（仅使用物理核心）
# 查看物理核心：lscpu | grep "Core(s) per socket"
```

### 数据集自定义

如需测试自己的规则集：

1. 将规则文件放到 `hypersplit/HyperSplit-master/test/rules/`
2. 将trace文件放到 `hypersplit/HyperSplit-master/test/traces/`
3. 修改 `test_all_100k.c` 的 `test_names[]` 数组添加新测试

## 故障排查

### 找不到规则文件

确保 `hypersplit/` 目录结构正确：
```
hypersplit/
└── HyperSplit-master/
    └── test/
        ├── rules/
        │   ├── fw1_100
        │   ├── fw1_1K
        │   └── ...
        └── traces/
            ├── fw1_100_trace
            ├── fw1_1K_trace
            └── ...
```

### 编译错误

检查依赖：
```bash
# 需要C编译器和数学库
sudo apt-get install gcc libc-dev
```

### 性能不符合预期

1. 检查CPU是否处于性能模式
2. 关闭后台负载（浏览器、编译等）
3. 使用 `perf` 工具分析瓶颈：
   ```bash
   perf stat -e cycles,instructions,cache-misses ./test_hybrid
   ```

## 结果示例

```
=======================================================================
  CPPACL High-Performance Benchmark (HyperSplit Dataset)
=======================================================================
Configuration:
  Queries per test: 100000
  Trie strategy: ALL DENSE (256-array for all nodes)
-----------------------------------------------------------------------
Test Case       | Rules  | Build(ms) | Lat(ns) | QPS(M) | Mem(MB)
-----------------------------------------------------------------------
fw1_100         |     93 |     2.50 |   727.9 |   1.37 |   2.17
acl1_100        |     99 |     1.08 |   529.8 |   1.89 |   1.57
...
```

## 更多信息

- 项目文档: `CLAUDE.md`
- 架构设计: `docs/ARCHITECTURE.md`
- 性能报告: `PERFORMANCE_REPORT.md`
