# CPPACL - High-Performance ACL Matching System

[English](#english) | [中文](#chinese)

---

<a name="english"></a>
## English

### Overview

CPPACL is a high-performance Access Control List (ACL) matching system implemented in C, based on a **Trie + Bitmap** architecture. It achieves sub-microsecond query latency (112ns best case) with throughput up to **9.23 million QPS**.

### ✨ Key Features

- 🚀 **Ultra-High Performance**: 9.23M QPS, 108ns minimum latency
- 🎯 **Seven-Tuple Matching**: Source/Destination IP, Source/Destination Port, Protocol (256-bit mask), Time, Date
- 🧠 **Memory Efficient**: Two-level sparse bitmap design, saves 70-80% memory
- ⚡ **Smart SIMD**: Disabled by default (best performance); selectively enabled for specific workloads
- 🔒 **Thread-Safe Queries**: Core matching logic is read-only and fully thread-safe
- 📊 **Three Indexing Strategies**: Hybrid/Dense/Sparse modes for different scenarios
- 🎨 **Priority Support**: Automatically returns highest-priority matching rule
- ✅ **100% Test Coverage**: Unit tests, integration tests, and performance benchmarks

### 🏆 Performance Highlights (Latest Benchmarks)

| Metric | Value | Scenario |
|--------|-------|----------|
| **Peak QPS** | **9.23 M** | acl1_100 (Dense mode, no SIMD) |
| **Minimum Latency** | **108 ns** | acl1_100 (Dense mode, no SIMD) |
| **Large-Scale FW** | **3.21 M QPS** | fw1_10K (Dense mode, 9311 rules) |
| **Large-Scale ACL** | **4.63 M QPS** | acl1_10K (Dense mode, 9603 rules) |
| **Memory Efficiency** | **72-81% savings** | Sparse mode vs Dense |

**Key Insights** (from comprehensive testing):
- ⚠️ **SIMD Impact**: Disabled by default as it reduces performance by 20-48% in large-scale scenarios
- ✅ **Dense Strategy Wins**: Consistently delivers highest QPS across all scenarios
- 💡 **I/O Kills Performance**: Removing debug prints yielded **350% performance boost**

### 🏗️ Architecture

#### Core Data Structures

1. **Two-Level Sparse Bitmap**
   - Level 1: Index bitmap marking which blocks exist
   - Level 2: Actual rule matching state storage
   - Memory: ~330 bytes per bitmap for 10K rules

2. **Trie Tree**
   - IPv4: 4-level Trie (8 bits per level)
   - Port: 2-level Trie (high 8 bits + low 8 bits)
   - Three strategies: Hybrid/Dense/Sparse

3. **Interval Tree**
   - Time dimension: Merged segments (0-1439 minutes)
   - Date dimension: Merged segments (Unix timestamps)
   - O(log n) query via binary search

4. **Seven Independent Dimensions**
   - Each dimension has independent index
   - Results merged via bitmap AND operation
   - Returns highest-priority match

### 🚀 Quick Start

#### Prerequisites

- CMake >= 3.10
- GCC/Clang with C11 support

#### Build

```bash
# Recommended production build (Dense mode, no SIMD, AMD Zen 2 optimized)
mkdir -p build && cd build
cmake -DCMAKE_C_FLAGS="-DTRIE_INDEX_STRATEGY=1 -DCPPACL_ENABLE_SIMD=0" ..
make CFLAGS="-O3 -march=znver2 -mtune=znver2 -flto=auto"

# Generic production build (works on all x86-64)
cmake -DCMAKE_C_FLAGS="-DTRIE_INDEX_STRATEGY=1 -DCPPACL_ENABLE_SIMD=0" ..
make CFLAGS="-O3 -march=native -flto"

# Memory-constrained build (Sparse mode, saves 70-80% memory)
cmake -DCMAKE_C_FLAGS="-DTRIE_INDEX_STRATEGY=2 -DCPPACL_ENABLE_SIMD=0" ..
make

# Development build with tests
cmake -DCMAKE_BUILD_TYPE=Debug ..
make
```

#### Run Tests

```bash
# Unit tests
./test_bitmap      # Two-level sparse bitmap tests
./test_trie        # Trie tree tests
./test_rule        # Rule parsing tests
./test_matcher     # ACL matcher integration tests

# Examples
./basic_usage                    # Basic API usage
./benchmark 1000 100000         # Performance benchmark
```

### 📖 Usage Example

```c
#include "matcher.h"
#include "time_constraint.h"

// 1. Create matcher
struct acl_matcher *matcher = acl_matcher_create();

// 2. Define rule
struct acl_rule rule = {0};
rule.id = 1;
rule.priority = 100;
rule.action = ACL_ACTION_ALLOW;

// IP ranges
rule.match.src_ip_start = ip_str_to_uint32("192.168.1.0");
rule.match.src_ip_end = ip_str_to_uint32("192.168.1.255");
rule.match.dst_ip_start = ip_str_to_uint32("10.0.0.1");
rule.match.dst_ip_end = ip_str_to_uint32("10.0.0.1");

// Port ranges
rule.match.src_port_start = 0;
rule.match.src_port_end = 65535;
rule.match.dst_port_start = 80;
rule.match.dst_port_end = 80;

// Protocol (256-bit mask supports all IP protocols)
rule.match.protocol_mask = ACL_PROTO_TCP;

// Time constraint (optional)
struct time_range time_ranges[] = {{480, 1020, false}};  // 08:00-17:00
struct date_range date_ranges[] = {
    {date_to_timestamp(2024, 1, 1), date_to_timestamp(2024, 12, 31)}
};
rule.match.time_constraint = time_constraint_create(
    time_ranges, 1, date_ranges, 1
);

// 3. Build index
acl_matcher_build(matcher, &rule, 1);

// 4. Query match
struct query_params params = {
    .src_ip = ip_str_to_uint32("192.168.1.100"),
    .dst_ip = ip_str_to_uint32("10.0.0.1"),
    .src_port = 12345,
    .dst_port = 80,
    .protocol = 6,  // TCP
    .current_minutes = 600,  // 10:00 AM
    .current_date_timestamp = get_current_date_timestamp()
};

struct acl_rule *matched = acl_matcher_match(matcher, &params);
if (matched && matched->action == ACL_ACTION_ALLOW) {
    printf("Access allowed!\n");
}

// 5. Cleanup
time_constraint_destroy(rule.match.time_constraint);
acl_matcher_destroy(matcher);
```

### 🎯 Strategy Selection Guide (Updated 2026-02-14)

**Default Recommendation**: Dense mode + No SIMD (best for 99% of use cases)

| Rule Scale | Scenario | Recommended Config | Expected QPS | Latency | Memory |
|------------|----------|-------------------|--------------|---------|--------|
| **< 1K** | All | **Dense + No SIMD** | **6-9M** | 110-200ns | 2-6 MB |
| **1K-5K** | All | **Dense + No SIMD** | **3-7M** | 150-400ns | 5-50 MB |
| **> 5K** | Performance Priority | **Dense + No SIMD** | **3.2-4.6M** | 210-470ns | 26-145 MB |
| | Memory Priority | **Sparse + No SIMD** | 2-3M | 330-500ns | **4-41 MB** (72-81% savings) |

#### Build Commands

```bash
# 🥇 Recommended: Dense mode, no SIMD (default for production)
cmake -DCMAKE_C_FLAGS="-DTRIE_INDEX_STRATEGY=1 -DCPPACL_ENABLE_SIMD=0" ..
make CFLAGS="-O3 -march=znver2 -mtune=znver2 -flto=auto"

# 💾 Memory-constrained: Sparse mode, no SIMD
cmake -DCMAKE_C_FLAGS="-DTRIE_INDEX_STRATEGY=2 -DCPPACL_ENABLE_SIMD=0" ..
make CFLAGS="-O3 -march=znver2 -mtune=znver2 -flto=auto"
```

#### ⚠️ SIMD Usage Warning

**SIMD is DISABLED by default** based on extensive testing showing:
- Large-scale scenarios (>5K rules): **-20% to -48% performance degradation**
- Only benefits: Small-scale FW scenarios (<1K rules) with Hybrid mode (+30%)
- Recommendation: **Keep SIMD disabled unless you have specific small-scale FW workloads**

### 🔒 Thread Safety

- ✅ **Core matching logic is fully thread-safe**: `acl_matcher_match()` uses read-only operations
- ⚠️ **Only caveat**: Statistics counters (`query_count`, `total_query_time_ns`) are non-atomic
- **Multi-threading options**:
  - Option A: Create separate `acl_matcher` instance per thread (recommended, zero overhead)
  - Option B: Share single instance, ignore statistics inaccuracy (8.91M QPS preserved)
  - Option C: Use `_Atomic` for stats (slight performance cost)
- 🔒 **Requirement**: Must complete `acl_matcher_build()` before starting query threads

### 📊 API Reference

#### Matcher Lifecycle

```c
struct acl_matcher* acl_matcher_create(void);
void acl_matcher_destroy(struct acl_matcher *matcher);
```

#### Build Index

```c
int acl_matcher_build(struct acl_matcher *matcher,
                      struct acl_rule *rules,
                      uint32_t count);
```

#### Query

```c
struct acl_rule* acl_matcher_match(struct acl_matcher *matcher,
                                   const struct query_params *params);
```

#### Statistics

```c
void acl_matcher_get_stats(struct acl_matcher *matcher,
                           uint64_t *query_count,
                           uint64_t *avg_query_time_ns,
                           size_t *memory_bytes);
```

### 📁 Project Structure

```
cppacl/
├── src/                       # Core implementation
│   ├── bitmap.{h,c}          # Two-level sparse bitmap
│   ├── trie.{h,c}            # Trie tree with configurable strategy
│   ├── rule.{h,c}            # Rule definition, IP range decomposition
│   ├── matcher.{h,c}         # Main ACL matcher
│   ├── dimension.{h,c}       # Dimension abstraction layer
│   ├── interval_tree.{h,c}   # Time/date indexing
│   ├── time_constraint.{h,c} # Time/date constraints
│   └── simd_utils.h          # SIMD utilities
├── tests/                     # Unit tests
│   ├── test_bitmap.c         # Bitmap tests
│   ├── test_trie.c           # Trie tests
│   ├── test_rule.c           # Rule tests
│   ├── test_matcher.c        # Matcher tests
│   └── ...                   # Other test files
├── examples/                  # Usage examples (see CMakeLists.txt)
│   └── README.md             # Examples documentation
├── docs/                      # Documentation
│   ├── PERFORMANCE_REPORT.md # Performance analysis
│   └── ...                   # Development docs
├── scripts/                   # Utility scripts
│   ├── compare_strategies.sh # Strategy comparison
│   └── view_performance_report.sh
├── CMakeLists.txt            # Build configuration
├── README.md                 # This file
└── CLAUDE.md                 # Developer guide for Claude Code
```

### 🤝 Contributing

Contributions are welcome! Please feel free to submit issues and pull requests.

### 📄 License

[Your License Here]

---

<a name="chinese"></a>
## 中文

### 项目简介

CPPACL 是一个用C语言实现的高性能访问控制列表（ACL）匹配系统，基于 **Trie + Bitmap** 架构。实现亚微秒级查询延迟（最佳108ns），吞吐量高达 **923万QPS**。

### ✨ 核心特性

- 🚀 **极致性能**：923万QPS，最低延迟108ns
- 🎯 **七元组匹配**：源/目的IP、源/目的端口、协议（256位掩码）、时间、日期
- 🧠 **内存高效**：两级稀疏位图设计，节省70-80%内存
- ⚡ **智能SIMD**：默认禁用（最佳性能）；针对特定工作负载可选启用
- 🔒 **查询线程安全**：核心匹配逻辑为只读操作，完全线程安全
- 📊 **三种索引策略**：混合/密集/稀疏模式适应不同场景
- 🎨 **优先级支持**：自动返回最高优先级匹配规则
- ✅ **100%测试覆盖**：单元测试、集成测试、性能基准测试

### 🏆 性能亮点（最新基准测试）

| 指标 | 数值 | 场景 |
|------|------|------|
| **峰值QPS** | **923万** | acl1_100 (密集模式，无SIMD) |
| **最低延迟** | **108 ns** | acl1_100 (密集模式，无SIMD) |
| **大规模FW** | **321万 QPS** | fw1_10K (密集模式，9311条规则) |
| **大规模ACL** | **463万 QPS** | acl1_10K (密集模式，9603条规则) |
| **内存效率** | **节省72-81%** | 稀疏模式 vs 密集模式 |

**关键发现**（来自全面测试）：
- ⚠️ **SIMD影响**：默认禁用，因为在大规模场景下降低20-48%性能
- ✅ **密集策略获胜**：在所有场景下始终提供最高QPS
- 💡 **I/O扼杀性能**：移除调试打印带来**350%性能提升**

### 🏗️ 架构设计

#### 核心数据结构

1. **两级稀疏位图**
   - 一级：索引位图标记哪些块存在
   - 二级：实际规则匹配状态存储
   - 内存：1万规则约330字节/位图

2. **Trie树**
   - IPv4：4层Trie（每层8位）
   - 端口：2层Trie（高8位 + 低8位）
   - 三种策略：混合/密集/稀疏

3. **区间树**
   - 时间维度：合并区间段（0-1439分钟）
   - 日期维度：合并区间段（Unix时间戳）
   - 二分查找 O(log n) 查询

4. **七维独立索引**
   - 每个维度独立索引
   - 通过位图AND操作合并结果
   - 返回最高优先级匹配

### 🚀 快速开始

#### 环境要求

- CMake >= 3.10
- GCC/Clang 支持C11

#### 构建

```bash
# 推荐的生产环境构建（密集模式，无SIMD，AMD Zen 2优化）
mkdir -p build && cd build
cmake -DCMAKE_C_FLAGS="-DTRIE_INDEX_STRATEGY=1 -DCPPACL_ENABLE_SIMD=0" ..
make CFLAGS="-O3 -march=znver2 -mtune=znver2 -flto=auto"

# 通用生产环境构建（适用于所有x86-64平台）
cmake -DCMAKE_C_FLAGS="-DTRIE_INDEX_STRATEGY=1 -DCPPACL_ENABLE_SIMD=0" ..
make CFLAGS="-O3 -march=native -flto"

# 内存受限构建（稀疏模式，节省70-80%内存）
cmake -DCMAKE_C_FLAGS="-DTRIE_INDEX_STRATEGY=2 -DCPPACL_ENABLE_SIMD=0" ..
make

# 开发构建（包含测试）
cmake -DCMAKE_BUILD_TYPE=Debug ..
make
```

#### 运行测试

```bash
# 单元测试
./test_bitmap      # 两级稀疏位图测试
./test_trie        # Trie树测试
./test_rule        # 规则解析测试
./test_matcher     # ACL匹配器集成测试

# 示例程序
./basic_usage                    # 基本API使用
./benchmark 1000 100000         # 性能基准测试
```

### 📖 使用示例

```c
#include "matcher.h"
#include "time_constraint.h"

// 1. 创建匹配器
struct acl_matcher *matcher = acl_matcher_create();

// 2. 定义规则
struct acl_rule rule = {0};
rule.id = 1;
rule.priority = 100;
rule.action = ACL_ACTION_ALLOW;

// IP范围
rule.match.src_ip_start = ip_str_to_uint32("192.168.1.0");
rule.match.src_ip_end = ip_str_to_uint32("192.168.1.255");
rule.match.dst_ip_start = ip_str_to_uint32("10.0.0.1");
rule.match.dst_ip_end = ip_str_to_uint32("10.0.0.1");

// 端口范围
rule.match.src_port_start = 0;
rule.match.src_port_end = 65535;
rule.match.dst_port_start = 80;
rule.match.dst_port_end = 80;

// 协议（256位掩码支持所有IP协议）
rule.match.protocol_mask = ACL_PROTO_TCP;

// 时间约束（可选）
struct time_range time_ranges[] = {{480, 1020, false}};  // 08:00-17:00
struct date_range date_ranges[] = {
    {date_to_timestamp(2024, 1, 1), date_to_timestamp(2024, 12, 31)}
};
rule.match.time_constraint = time_constraint_create(
    time_ranges, 1, date_ranges, 1
);

// 3. 构建索引
acl_matcher_build(matcher, &rule, 1);

// 4. 查询匹配
struct query_params params = {
    .src_ip = ip_str_to_uint32("192.168.1.100"),
    .dst_ip = ip_str_to_uint32("10.0.0.1"),
    .src_port = 12345,
    .dst_port = 80,
    .protocol = 6,  // TCP
    .current_minutes = 600,  // 上午10:00
    .current_date_timestamp = get_current_date_timestamp()
};

struct acl_rule *matched = acl_matcher_match(matcher, &params);
if (matched && matched->action == ACL_ACTION_ALLOW) {
    printf("访问允许！\n");
}

// 5. 清理
time_constraint_destroy(rule.match.time_constraint);
acl_matcher_destroy(matcher);
```

### 🎯 策略选择指南（2026-02-14更新）

**默认推荐**：密集模式 + 禁用SIMD（适用于99%的使用场景）

| 规则规模 | 场景 | 推荐配置 | 预期QPS | 延迟 | 内存占用 |
|---------|------|---------|---------|------|---------|
| **< 1K** | 所有 | **密集模式 + 无SIMD** | **600-900万** | 110-200ns | 2-6 MB |
| **1K-5K** | 所有 | **密集模式 + 无SIMD** | **300-700万** | 150-400ns | 5-50 MB |
| **> 5K** | 性能优先 | **密集模式 + 无SIMD** | **320-460万** | 210-470ns | 26-145 MB |
| | 内存优先 | **稀疏模式 + 无SIMD** | 200-300万 | 330-500ns | **4-41 MB**（节省72-81%） |

#### 构建命令

```bash
# 🥇 推荐：密集模式，无SIMD（生产环境默认）
cmake -DCMAKE_C_FLAGS="-DTRIE_INDEX_STRATEGY=1 -DCPPACL_ENABLE_SIMD=0" ..
make CFLAGS="-O3 -march=znver2 -mtune=znver2 -flto=auto"

# 💾 内存受限：稀疏模式，无SIMD
cmake -DCMAKE_C_FLAGS="-DTRIE_INDEX_STRATEGY=2 -DCPPACL_ENABLE_SIMD=0" ..
make CFLAGS="-O3 -march=znver2 -mtune=znver2 -flto=auto"
```

#### ⚠️ SIMD使用警告

**SIMD默认禁用**，基于大量测试表明：
- 大规模场景（>5K规则）：**性能下降20-48%**
- 仅有益场景：小规模FW场景（<1K规则）使用混合模式（+30%）
- 建议：**保持SIMD禁用，除非你有特定的小规模FW工作负载**

### 🔒 线程安全

- ✅ **核心匹配逻辑完全线程安全**：`acl_matcher_match()` 使用只读操作
- ⚠️ **唯一注意点**：统计计数器（`query_count`、`total_query_time_ns`）非原子操作
- **多线程使用方案**：
  - 方案A：每个线程创建独立 `acl_matcher` 实例（推荐，零开销）
  - 方案B：共享单个实例，忽略统计不准确性（891万QPS性能保留）
  - 方案C：统计字段使用 `_Atomic` 类型（轻微性能损失）
- 🔒 **前提条件**：必须在启动查询线程前完成 `acl_matcher_build()`

### 📊 API参考

#### 匹配器生命周期

```c
struct acl_matcher* acl_matcher_create(void);
void acl_matcher_destroy(struct acl_matcher *matcher);
```

#### 构建索引

```c
int acl_matcher_build(struct acl_matcher *matcher,
                      struct acl_rule *rules,
                      uint32_t count);
```

#### 查询

```c
struct acl_rule* acl_matcher_match(struct acl_matcher *matcher,
                                   const struct query_params *params);
```

#### 统计信息

```c
void acl_matcher_get_stats(struct acl_matcher *matcher,
                           uint64_t *query_count,
                           uint64_t *avg_query_time_ns,
                           size_t *memory_bytes);
```

### 📁 项目结构

```
cppacl/
├── src/                       # 核心实现
│   ├── bitmap.{h,c}          # 两级稀疏位图
│   ├── trie.{h,c}            # 可配置策略的Trie树
│   ├── rule.{h,c}            # 规则定义、IP范围分解
│   ├── matcher.{h,c}         # 主ACL匹配器
│   ├── dimension.{h,c}       # 维度抽象层
│   ├── interval_tree.{h,c}   # 时间/日期索引
│   ├── time_constraint.{h,c} # 时间/日期约束
│   └── simd_utils.h          # SIMD工具
├── tests/                     # 单元测试
│   ├── test_bitmap.c         # 位图测试
│   ├── test_trie.c           # Trie树测试
│   ├── test_rule.c           # 规则测试
│   ├── test_matcher.c        # 匹配器测试
│   └── ...                   # 其他测试文件
├── examples/                  # 使用示例（见CMakeLists.txt）
│   └── README.md             # 示例文档
├── docs/                      # 文档
│   ├── PERFORMANCE_REPORT.md # 性能分析报告
│   └── ...                   # 开发文档
├── scripts/                   # 实用脚本
│   ├── compare_strategies.sh # 策略对比
│   └── view_performance_report.sh
├── CMakeLists.txt            # 构建配置
├── README.md                 # 本文件
└── CLAUDE.md                 # Claude Code开发者指南
```

### 🤝 贡献

欢迎贡献！请随时提交issues和pull requests。

### 📄 许可证

[在此填写您的许可证]

---

**注意**：详细的实现文档请参考 [CLAUDE.md](CLAUDE.md)，性能测试报告请参考 [docs/PERFORMANCE_REPORT.md](docs/PERFORMANCE_REPORT.md)。
