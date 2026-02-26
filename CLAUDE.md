# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## 项目概述

CPPACL 是一个用C语言实现的高性能ACL（访问控制列表）匹配系统。它采用 **Trie + Bitmap** 架构，实现亚微秒级查询延迟（最佳情况108ns），吞吐量可达**923万QPS**。系统支持**七元组匹配**：源IP、目的IP、源端口、目的端口、协议（256位掩码）、时间约束和日期约束。

### 🏆 最新性能数据（2026-02-14）

| 场景 | 最优配置 | QPS | 延迟 | 内存 |
|------|----------|-----|------|------|
| 小规模（<1K） | 全DENSE/无SIMD | 6-9M QPS | 110-200ns | 2-6 MB |
| 大规模FW（10K） | 全DENSE/无SIMD | **3.21M QPS** | 311ns | 145 MB |
| 大规模ACL（10K） | 全DENSE/无SIMD | **4.63M QPS** | 216ns | 26 MB |
| 内存受限 | 全SPARSE/无SIMD | 2-3M QPS | 330-500ns | 4-41 MB（节省72-81%）|

**关键发现**：
- ✅ **全DENSE策略在所有场景下性能最优**
- ⚠️ **SIMD默认禁用**：大规模场景下降低20-48%性能
- 💡 **移除调试打印带来350%性能提升**

## 构建与测试命令

### 推荐的生产环境构建

```bash
# 🥇 推荐配置（全DENSE，无SIMD，AMD Zen 2优化）
mkdir -p build && cd build
cmake -DCMAKE_C_FLAGS="-DTRIE_INDEX_STRATEGY=1 -DCPPACL_ENABLE_SIMD=0" ..
make CFLAGS="-O3 -march=znver2 -mtune=znver2 -flto=auto"

# 通用生产环境构建（适用所有x86-64）
cmake -DCMAKE_C_FLAGS="-DTRIE_INDEX_STRATEGY=1 -DCPPACL_ENABLE_SIMD=0" ..
make CFLAGS="-O3 -march=native -flto"

# 内存受限场景（全SPARSE，节省70-80%内存）
cmake -DCMAKE_C_FLAGS="-DTRIE_INDEX_STRATEGY=2 -DCPPACL_ENABLE_SIMD=0" ..
make CFLAGS="-O3 -march=znver2 -mtune=znver2 -flto=auto"
```

### 策略选择（重要！）

| 策略 | 适用场景 | 性能 | 内存 | 编译标志 |
|------|---------|------|------|---------|
| **全DENSE** | **默认推荐（99%场景）** | ✅ **最优** | 中等 | `-DTRIE_INDEX_STRATEGY=1` |
| 全SPARSE | 内存受限 | 中等（-33~40%） | ✅ **节省72-81%** | `-DTRIE_INDEX_STRATEGY=2` |
| 混合模式 | 不推荐 | 劣于全DENSE | 与全DENSE相近 | `-DTRIE_INDEX_STRATEGY=0` |

**SIMD配置**：
- ✅ **默认：禁用SIMD** (`-DCPPACL_ENABLE_SIMD=0`)
- ⚠️ 仅在小规模FW场景（<1K规则）考虑启用
- ❌ 大规模场景下SIMD降低性能20-48%

### 其他构建选项

```bash
# 开发构建（包含调试符号）
cmake -DCMAKE_BUILD_TYPE=Debug ..
make

# 从源码直接编译单个测试
gcc -O3 -march=znver2 -mtune=znver2 -flto=auto -DTRIE_INDEX_STRATEGY=1 \
    -DCPPACL_ENABLE_SIMD=0 -o test_single tests/test_bitmap.c src/*.c -Isrc -lm
./test_single
```

### 运行测试

```bash
# 单元测试（从build目录执行）
./test_bitmap         # 两级稀疏位图测试
./test_trie           # Trie树测试
./test_rule           # 规则解析和IP范围分解测试
./test_matcher        # ACL匹配器集成测试
./test_complex        # 复杂多规则场景测试
./test_simd           # SIMD优化测试

# 示例程序
./basic_usage         # 基本API使用示例
./benchmark 1000 100000  # 性能基准测试（规则数，查询次数）

# 运行所有测试
make && ./test_bitmap && ./test_trie && ./test_rule && ./test_matcher
```

### 运行单个测试

调试特定测试时，可以直接编译运行：

```bash
# 从项目根目录
gcc -O3 -march=native -g -o test_single tests/test_bitmap.c src/*.c -Isrc -lm
./test_single
```

## 核心架构

### 多维度索引系统

系统使用**维度抽象**（[dimension.h](src/dimension.h)、[dimension.c](src/dimension.c)）统一管理七个独立维度：

1. **IP维度（源/目的）**: 4层Trie树（每层8位）
2. **端口维度（源/目的）**: 2层Trie树（高8位 + 低8位）
3. **协议维度**: 直接256元素位图数组（每个协议号一个）
4. **时间维度**: 区间树，合并区间段（0-1439分钟）
5. **日期维度**: 区间树，合并区间段（Unix时间戳）

每个维度都有描述符，包含 `insert_to_index`、`query_index` 和 `destroy_index` 函数指针，实现多态行为。

### 两级稀疏位图

[bitmap.h](src/bitmap.h) / [bitmap.c](src/bitmap.c) 实现了内存高效的位图：

- **第一级**（`idxs`）：每个bit标记一个1024位块是否存在（uint64_t数组）
- **第二级**（`bits`）：仅存储非空块（uint16_t数组，16位块）
- **优化**：`popcount_prefix` 缓存实现O(1)块查找（原为O(n)）
- **内存占用**：稀疏场景下，1万条规则每个位图约330字节

查询操作使用 `bitmap_and_inplace()` 对所有维度的结果进行交集运算。通过 `bitmap_find_first_set()` 找到第一个置位的bit（最高优先级）。

### Trie树结构

[trie.h](src/trie.h) / [trie.c](src/trie.c) 提供基于前缀的索引：

- **索引策略**：通过 `TRIE_INDEX_STRATEGY` 编译时配置
  - 策略0（混合）：根节点DENSE（256元素数组），子节点SPARSE
  - 策略1（全DENSE）：所有节点使用256元素数组（最快）
  - 策略2（全SPARSE）：所有节点使用稀疏数组（最小内存）

- **累积位图**：规则插入后，`trie_build_accumulated_bitmap()` 将父节点位图向下传播到子节点。查询操作直接返回 `accumulated_bitmap`（零拷贝）。

- **范围插入**：IP/端口范围由 [rule.c](src/rule.c)::`decompose_ip_range()` 分解为CIDR前缀，然后通过递归前缀扩展插入Trie。

### 时间/日期区间树

[interval_tree.h](src/interval_tree.h) / [interval_tree.c](src/interval_tree.c) 处理时间和日期约束：

- **构建阶段**：使用**扫描线算法**将重叠区间合并为不重叠的段。每个段存储覆盖它的所有规则的预聚合位图。

- **查询阶段**：二分查找包含查询点的段，返回预聚合位图（零拷贝，O(log n)）。

- **时间约束**：支持跨午夜范围（如22:00-02:00），通过 [time_constraint.h](src/time_constraint.h) 中的 `crosses_midnight` 标志实现。

### 匹配流程

[matcher.h](src/matcher.h) / [matcher.c](src/matcher.c) 协调查询过程：

1. **构建**：`acl_matcher_build()` 按优先级降序排序规则，插入所有7个维度
2. **查询**：`acl_matcher_match()` 查询每个维度获得位图，然后执行 `bitmap_and_inplace()` 求交集
3. **优先级**：规则按优先级顺序存储；`bitmap_find_first_set()` 返回最高优先级匹配

## 协议掩码设计

[rule.h](src/rule.h) 定义 `protocol_mask_t` 为256位掩码（4 × uint64_t），支持所有IP协议号（0-255）。这替代了旧的单字节uint8_t设计，支持通配符匹配（ANY/NONE）。

辅助函数：`proto_mask_set()`、`proto_mask_test()`、`proto_mask_is_any()`。

## SIMD优化

[simd_utils.h](src/simd_utils.h) 提供编译时SIMD检测：

- 自动使用AVX2或SSE2（如果可用）
- 通过 `-DCPPACL_ENABLE_SIMD=0` 禁用
- 当前用于位图操作的AND/OR加速

构建系统创建三个库变体：
- `cppacl_no_simd`：标量实现
- `cppacl_avx2`：AVX2优化
- `cppacl_auto`：自动检测最佳可用（默认）

## 性能特征

来自 [PERFORMANCE_REPORT.md](PERFORMANCE_REPORT.md)：

- **峰值QPS**：890万（全DENSE，fw1_100场景）
- **最低延迟**：112ns（全DENSE，fw1_100场景）
- **内存效率**：全SPARSE节省70-92%内存
- **可扩展性**：从100到1万条规则，性能线性衰减

**策略选择**：
- 小规模（<1K规则）：使用全DENSE获得峰值性能
- 大规模（>5K规则）：使用全SPARSE提高内存效率
- 默认：混合模式平衡两者

## 关键实现细节

### IP范围分解

[rule.c](src/rule.c)::`decompose_ip_range()` 将任意IP范围转换为CIDR前缀：

```
192.168.1.10-192.168.1.200 → [192.168.1.10/31, 192.168.1.12/30, ..., 192.168.1.200/32]
```

这是必需的，因为Trie只存储前缀，不存储范围。

### 规则优先级排序

规则在索引前使用 `acl_rule_compare_priority_desc()` 按优先级降序排序。位图位置对应排序后的规则数组索引，确保 `bitmap_find_first_set()` 返回最高优先级。

### 时间约束匹配

[time_constraint.h](src/time_constraint.h) 提供：

- **AND/OR语义**：多个时间范围之间是OR（匹配任意一个），多个日期范围之间是OR，但时间和日期必须同时匹配（AND）。
- **跨午夜**：时间范围如22:00-02:00使用 `crosses_midnight` 标志实现正确匹配逻辑。

### 内存管理

- 位图在构建阶段通过 `bitmap_create(rule_count)` 预分配
- Trie节点通过 `trie_get_or_create_child()` 延迟分配
- 查询操作使用 `bitmap_create_preallocated()` 创建临时位图，避免热路径中的malloc()
- 所有结构都有相应的 `_destroy()` 函数用于清理

## 常见开发模式

### 添加新维度

1. 在 [dimension.h](src/dimension.h) 的 `dimension_type` 中添加枚举
2. 实现 `insert_to_index`、`query_index`、`destroy_index` 函数
3. 在 [dimension.c](src/dimension.c) 的 `dimension_descriptors[]` 数组中添加描述符
4. 更新 [matcher.c](src/matcher.c) 中的 `acl_matcher_build()` 和 `acl_matcher_match()`

### 修改Trie策略

在 [trie.h](src/trie.h) 中更改 `TRIE_INDEX_STRATEGY` 或通过编译器标志传递：

```bash
gcc -DTRIE_INDEX_STRATEGY=1 ...  # 全DENSE
```

需要重新编译所有代码 - 策略影响结构体布局。

### 调试位图问题

使用 `bitmap_count()` 检查有多少位被置位。在 [bitmap.c](src/bitmap.c) 中启用调试打印来跟踪set/test操作。

### 性能分析

```bash
# 生成基准测试数据
./benchmark 10000 100000 > results.txt

# 使用perf进行详细分析
perf record -g ./benchmark 10000 100000
perf report
```

## 文件组织

- [src/bitmap.{h,c}](src/bitmap.h)：两级稀疏位图实现
- [src/trie.{h,c}](src/trie.h)：可配置索引策略的Trie树
- [src/rule.{h,c}](src/rule.h)：规则定义、IP范围分解、协议掩码
- [src/matcher.{h,c}](src/matcher.h)：主ACL匹配器，协调所有维度
- [src/dimension.{h,c}](src/dimension.h)：维度抽象层（新增）
- [src/interval_tree.{h,c}](src/interval_tree.h)：通过区间树实现时间/日期索引
- [src/time_constraint.{h,c}](src/time_constraint.h)：时间/日期约束定义
- [src/simd_utils.h](src/simd_utils.h)：SIMD特性检测和实用工具
- [tests/](tests/)：各组件的单元测试
- [examples/](examples/)：基本使用和基准测试程序

## 重要注意事项

### ⚠️ 性能关键发现（2026-02-14更新）

- **🚫 SIMD默认禁用**：经过大量测试发现SIMD在大规模场景下**严重降低性能**
  - 大规模场景（>5K规则）：性能下降20-48%
    - fw1_10K全DENSE+SIMD：**-48.0%** （1.67M vs 3.21M QPS）
    - acl1_10K全DENSE+SIMD：**-35.9%** （2.97M vs 4.63M QPS）
  - 仅在小规模FW场景（<1K规则）使用混合模式时有轻微提升（+30%）
  - **推荐**：保持SIMD禁用（`-DCPPACL_ENABLE_SIMD=0`）
  - 详细报告见：[FINAL_PERFORMANCE_REPORT.md](FINAL_PERFORMANCE_REPORT.md)

- **🚀 全DENSE策略是默认最优选择**
  - 在所有测试场景中均提供最高QPS
  - 相比混合模式提升13-50%
  - 内存占用与混合模式相近
  - **推荐**：生产环境使用 `-DTRIE_INDEX_STRATEGY=1`

- **💾 全SPARSE适用于内存受限场景**
  - 内存节省72-81%（fw1_10K: 41MB vs 145MB）
  - 性能仅降低33-40%（仍可达2-3M QPS）
  - 性价比极高
  - **推荐**：内存受限时使用 `-DTRIE_INDEX_STRATEGY=2`

- **💡 I/O是性能杀手**
  - 移除调试打印语句带来**350%性能提升**
  - 生产代码必须零调试打印
  - 使用条件编译：`#ifdef DEBUG` 包裹所有printf
  - 关键教训：永远不要在热路径中进行I/O操作

### 线程安全

- **✅ 核心匹配流程完全线程安全**：`acl_matcher_match()` 的查询逻辑是纯只读操作，可以安全地在多线程环境中并发调用
  - 所有维度查询函数（`trie_query_ip/port`、`time_index_query`、`date_index_query`）都使用 `const` 指针，不修改任何共享数据
  - 返回的bitmap指针指向构建时预分配的只读数据（`accumulated_bitmap`、`aggregated_bitmap`）
  - 查询过程不调用任何修改bitmap的函数（如 `bitmap_set_bit`、`bitmap_and_inplace` 等）
- **⚠️ 唯一的非线程安全点**：统计信息写入（[matcher.c](src/matcher.c):271-272, 321-322, 329-330）
  - `matcher->stats.query_count++` 和 `total_query_time_ns +=` 是非原子操作
  - 多线程并发写会导致计数不准确（lost update），但不会影响匹配结果的正确性
- **📋 多线程使用建议**：
  - **推荐方案A**：为每个线程创建独立的 `acl_matcher` 实例（零同步开销，统计信息隔离）
  - **推荐方案B**：共享单个 `acl_matcher` 实例，忽略统计信息不准确性（923万QPS性能无损）
  - 可选方案C：使用原子变量（`_Atomic uint64_t`）修改 `stats` 字段，牺牲少量性能换取准确统计
- **🔒 前提条件**：必须在所有查询线程启动前完成 `acl_matcher_build()`，之后不得修改规则集

### 其他注意事项

- **字节序**：IP地址内部以主机字节序存储。使用 `ip_str_to_uint32()` 进行转换。
- **规则ID vs 优先级**：规则ID是任意的；优先级决定匹配顺序（优先级越高越先检查）。
- **构建要求**：在任何 `acl_matcher_match()` 调用之前，必须用所有规则调用一次 `acl_matcher_build()`。
- **时间格式**：时间约束使用自午夜起的分钟数（0-1439）。日期约束使用天精度的Unix时间戳。

## 性能测试报告

详细的性能测试和分析报告：

### 最新报告（2026-02-14）
- **[FINAL_PERFORMANCE_REPORT.md](FINAL_PERFORMANCE_REPORT.md)** - 最终性能报告（移除I/O后的完整测试）
  - 发现I/O带来350%性能提升
  - 全DENSE策略在所有场景下最优
  - SIMD在大规模场景下降低20-48%性能
  - 包含所有策略和SIMD组合的详细数据

### 历史报告
- **[ZNVER2_OPTIMIZATION_REPORT.md](ZNVER2_OPTIMIZATION_REPORT.md)** - AMD Zen 2编译优化报告
  - 对比通用优化和架构特定优化
  - 全SPARSE SIMD性能从-11%提升到0%
  - 某些场景出现42个百分点的改善

- **[SIMD_STRATEGY_ANALYSIS.md](SIMD_STRATEGY_ANALYSIS.md)** - 初始SIMD和策略分析
  - 第一轮测试结果（包含I/O开销）
  - SIMD在所有策略下的性能影响
  - 根本原因分析

### 执行摘要
- **[SIMD_STRATEGY_EXECUTIVE_SUMMARY.md](SIMD_STRATEGY_EXECUTIVE_SUMMARY.md)** - 2页执行摘要
- **[PERFORMANCE_SUMMARY.txt](PERFORMANCE_SUMMARY.txt)** - ASCII可视化总结

### 性能矩阵
- **[PERFORMANCE_MATRIX_REPORT.md](PERFORMANCE_MATRIX_REPORT.md)** - 不同策略在各规模下的性能矩阵

## 快速参考

### 生产环境推荐配置

```bash
# 🥇 99%场景的默认选择
cmake -DCMAKE_C_FLAGS="-DTRIE_INDEX_STRATEGY=1 -DCPPACL_ENABLE_SIMD=0" ..
make CFLAGS="-O3 -march=znver2 -mtune=znver2 -flto=auto"

# 预期性能：
# - 小规模（<1K）：6-9M QPS
# - 大规模（10K）：3.2-4.6M QPS
```

### 内存受限配置

```bash
# 💾 节省72-81%内存
cmake -DCMAKE_C_FLAGS="-DTRIE_INDEX_STRATEGY=2 -DCPPACL_ENABLE_SIMD=0" ..
make CFLAGS="-O3 -march=znver2 -mtune=znver2 -flto=auto"

# 预期性能：
# - 大规模（10K）：2-3M QPS
# - 内存占用：4-41MB（vs 26-145MB）
```

### 性能优化检查清单

开发和生产环境部署时的必查项：

- [ ] ✅ 使用全DENSE策略（`-DTRIE_INDEX_STRATEGY=1`）
- [ ] ✅ 禁用SIMD（`-DCPPACL_ENABLE_SIMD=0`）
- [ ] ✅ 移除所有调试打印语句（或用`#ifdef DEBUG`包裹）
- [ ] ✅ 使用优化编译选项（`-O3 -march=znver2 -flto=auto`）
- [ ] ✅ 在查询前完成`acl_matcher_build()`
- [ ] ✅ 避免热路径中的I/O操作
- [ ] ⚠️ 注意统计信息的线程安全问题（如需精确统计）

### 性能调试

如果遇到性能问题，按以下顺序排查：

1. **检查编译配置**
   ```bash
   # 确认使用了正确的策略和SIMD设置
   gcc -DTRIE_INDEX_STRATEGY=1 -DCPPACL_ENABLE_SIMD=0 ...
   ```

2. **检查I/O操作**
   ```bash
   # 搜索代码中的printf/fprintf
   grep -r "printf\|fprintf" src/
   # 应该没有任何输出（或都被#ifdef DEBUG包裹）
   ```

3. **性能分析**
   ```bash
   # 使用perf找出热点
   perf record -g ./benchmark 10000 100000
   perf report
   ```

4. **对比基准**
   ```bash
   # 运行标准基准测试，对比预期性能
   ./benchmark 10000 100000
   # 预期：FW场景 3.2M QPS，ACL场景 4.6M QPS
   ```

---

**最后更新**: 2026-02-14
**关键突破**: 移除I/O打印带来350%性能提升
**默认推荐**: 全DENSE + 无SIMD
