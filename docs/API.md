# CPPACL 接口文档

`TrieMatcher` 接受主机字节序的 IPv4 五元组。`AclContext` 接受按调用方定义的布局排列的网络字节序键，并按类别返回分类结果。[IPv4 快速上手](../README.zh-CN.md#快速上手) · [公共头文件](../src/acl_context.h)

两个接口都支持对同一个已构建索引并发查询。调用方需将规则变更、构建、重置和析构与查询同步。

## IPv4 五元组

`acl_rule` 的地址和端口都是闭区间。通配源地址可用 `[0, UINT32_MAX]`，通配源端口可用 `[0, UINT16_MAX]`。协议集合可以使用 `ACL_PROTO_TCP` 等常量，也可以从 `ACL_PROTO_NONE` 开始用 `proto_mask_set()` 逐个添加协议号。

`TrieMatcher::build(rules, count, order)` 接受源地址、目的地址、源端口和目的端口各出现一次的 `FieldOrder`，协议总在首位。可在构建之前调用 `choose_field_order(rules, count)` 为当前规则集计算顺序。自动选序把两个端口作为一组，源端口在前。[选序实现](../ARCHITECTURE.md#ipv4-选序和构建)

`match()` 查询一条，`classify()` 批量查询并按输入顺序写入结果。命中时返回最高优先级规则，同优先级取规则 ID 较小的一条。未命中返回 `nullptr`。构建会复制输入规则，构建失败会保留先前的索引。返回的规则指针有效至下一次成功构建或析构。[IPv4 接口](../src/trie_matcher.h)

## 通用分类

`AclContext(max_rules, rule_fields)` 预留固定数量和宽度的规则记录。追加规则时使用 `AclRuleFor<rule_fields>` 对应的类型。单参数构造使用有 64 个字段的 `AclRule` 类型。规则记录头按 `category_mask`、`priority`、`userdata` 排列。构造函数的位置参数顺序为 `userdata`、`category_mask`、`priority`。

### 字段与输入组

`AclConfig::fields` 按查询访问顺序列出字段，最多 64 个。每个 `FieldDef` 依次指定类型、字节数、规则字段下标 `field_index`、输入组编号 `input_index` 和相对于查询指针的字节偏移 `offset`。规则值以主机字节序整数填写。

| `FieldType` | `FieldValue::value` | `FieldValue::mask_range` |
| --- | --- | --- |
| `Mask` | 前缀值 | 前缀位数 |
| `Range` | 最小值 | 最大值，包含端点 |
| `Bitmask` | 待比较值 | 位掩码，匹配时对输入和规则值应用同一掩码 |

首字段必须为 1 字节且独占一组。其余字段可为 1、2、4 或 8 字节。同组字段必须相邻列出，合计 4 字节。一个 8 字节字段独占一组，查询按 4 字节分两次读取。构建 8 字节 `Mask` 字段时，如果一棵 Trie 中的所有前缀长度都至多为 32，构建器会裁剪该字段的低 4 字节，只需读取一次。规则仍以一个 64 位值和一个前缀长度填写。每组从组首字段的 `offset` 开始连续读取，调用方应保证缓冲区覆盖读取范围。标量内核按小端主机的字节顺序处理四字节输入组。[DPDK 输入组配置](https://doc.dpdk.org/guides-25.11/prog_guide/packet_classif_access_ctrl.html#rule-definition)

下面的完整示例匹配 TCP 协议和 IPv4 目的地址前缀。查询键共 5 字节，协议在偏移 0，地址在偏移 1。

```cpp
#include "acl_context.h"

#include <iostream>

int main() {
    using namespace cppacl;
    const AclConfig config{{
        {FieldType::Bitmask, 1, 0, 0, 0},
        {FieldType::Mask, 4, 1, 1, 1},
    }};
    const AclRuleFor<2> rule{17, 1, 100, {{{6, 255}, {0xc0000200, 24}}}};

    AclContext acl(1, 2);
    acl.add_rules(&rule, 1);
    acl.build(config);

    const uint8_t key[]{6, 192, 0, 2, 12};
    const uint8_t *keys[]{key};
    uint32_t result{};
    acl.classify(keys, &result, 1);
    std::cout << result << '\n';  // 17
}
```

通配度计算沿用 DPDK v25.11 的浮点计算。几乎覆盖全部取值的 64 位 `Range` 可能被舍入到 100%，并在整个输入组均被判断为通配时随该组裁剪。

### 类别与规则生命周期

`AclConfig::categories` 可配置 1 到 16 个类别。`category_mask` 的第 0 位对应第一个类别。规则优先级范围是 1 到 `acl_max_priority`，数值越大优先级越高。查询可请求前 1、4、8、12 或 16 个类别，调用方需为每条输入预留相应数量的结果。结果按 `results[packet * categories + category]` 排列。同类别、同优先级的胜者由实现决定。

每项结果为该类别胜出规则的 `userdata`。无匹配或超出已配置类别时结果为 0。用非零 `userdata` 表示有效匹配，便可区分命中和未命中。

`add_rules()` 和 `reset_rules()` 操作待构建规则，当前索引继续提供查询。`reset()` 清空规则和索引。`build()` 通过布局校验后先清空旧索引再编译规则。编译阶段抛出异常后查询结果为 0。[通用接口](../src/acl_context.h)

## 匹配时间和日期

旧版的 `time_constraint.h`、`time_constraint_create()` 和 `time_constraint_destroy()` 已移除，`acl_rule` 与 `query_params` 也移除了对应字段，升级后需要重新编译调用方。需要匹配时间和日期时，可通过 `AclContext` 为键加入分钟数和日期字段，使用 `FieldType::Range` 编译规则。应用负责根据所用时区计算午夜起算分钟数（0–1439），并用同一个日期边界约定归一化规则和键中的时间戳。

同一条规则的各字段必须同时满足。要匹配多个时段或日期区间，可为有效组合各添加一条规则，使用相同的优先级、类别掩码和 `userdata`。以下例子匹配指定 UTC 日期内的 TCP 流量，每天覆盖 `22:00–23:59` 和 `00:00–02:00`。示例按查询所在日期判断日期范围。若凌晨段应归到前一天，应用可以按策略调整该段规则的日期区间。

```cpp
#include "acl_context.h"

#include <iostream>

int main() {
    using namespace cppacl;
    constexpr uint32_t first_day = 1735689600;           // 2025-01-01 UTC
    constexpr uint32_t last_day = first_day + 30 * 86400; // 2025-01-31 UTC
    const AclConfig config{{
        {FieldType::Bitmask, 1, 0, 0, 0},  // Protocol
        {FieldType::Range, 4, 1, 1, 1},    // Minute of day, encoded as uint32_t
        {FieldType::Range, 4, 2, 2, 5},    // Timestamp at the start of the UTC day
    }};
    const AclRuleFor<3> windows[]{
        {17, 1, 100, {{{6, 255}, {1320, 1439}, {first_day, last_day}}}},
        {17, 1, 100, {{{6, 255}, {0, 120}, {first_day, last_day}}}},
    };

    AclContext acl(2, 3);
    acl.add_rules(windows, 2);
    acl.build(config);

    const auto store_be32 = [](uint8_t *out, uint32_t value) {
        for (unsigned i = 0; i < 4; ++i) {
            out[i] = static_cast<uint8_t>(value >> (24 - 8 * i));
        }
    };
    uint8_t key[9]{6};
    store_be32(key + 1, 90);  // 01:30 UTC
    store_be32(key + 5, first_day);
    const uint8_t *keys[]{key};
    uint32_t result{};
    acl.classify(keys, &result, 1);
    std::cout << result << '\n';  // 17
}
```

## 内存与批量查询

两种接口都提供 `index_bytes()` 和 `trie_count()`。`AclConfig::max_index_bytes` 和 `TrieMatcher::build()` 的第四个参数用于限制逻辑索引字节数，传 0 表示不设字节上限。IPv4 自动选序可使用相同预算。索引统计覆盖输入元数据、转移表和匹配记录。[索引构建](../ARCHITECTURE.md#索引和查询)

`AclConfig::max_build_bytes`、`TrieMatcher::build()` 的第六个参数和 `choose_field_order()` 的第四个参数为每次尝试设置独立的构建池预算，默认为 0，表示不限。预算按构建池向分配器请求的块大小累计，包含块头以及压紧时同时存在的两个池。输入规则、调用方缓冲区、运行时索引和分配器的页对齐开销在池外计量。指定索引预算时，构建池超限会触发更低阈值的分裂重试。仍无法完成时抛出 `std::length_error`。自动选序将构建池预算应用于采样和全量候选，预算可能改变候选的可行性和最终选序。

`AclConfig::deduplication`、`TrieMatcher::build()` 的第七个参数和 `choose_field_order()` 的第五个参数接受 `IndexDeduplication::Enabled`。使用 IPv4 自动选序时，将相同的策略传给选序和构建。索引预算按去重后的大小计算，构建预算覆盖去重字典的额外分配。

在 Linux 上，`AclContext(max_rules, rule_fields, socket_id)` 可指定用于内部上下文、规则和索引的 NUMA 节点。`acl_socket_any` 使用默认分配。也可传入自定义 `std::pmr::memory_resource`，其生命周期须覆盖上下文。通过 `AclConfig::index_pages` 或 `TrieMatcher::build()` 的第五个参数传入 `IndexPagePolicy::PreferHugePages`，可为大型索引申请 Linux 透明大页。小索引或映射失败时使用常规分配，独立映射也应用显式指定的 NUMA 策略。[大页基准](../BENCHMARK_GUIDE.md#测试索引大页)

`TrieMatcher::match()` 使用标量查询，`classify()` 默认每次最多打包 64 条再自动分派。第四个参数可显式指定 64、128 或 256 条。`AclContext::classify()` 可通过 `AclAlgorithm` 指定算法。`Avx512Idle` 和 `Avx512X16Idle` 可显式启用无掩码的转移表 gather，分别对应常规 AVX-512 和固定 X16 批量分派。`Avx512X32Pair` 在 X32 单类别路径每轮归并两组结果。`Avx512X32FirstGather` 允许 X32 用一次向量 gather 读取各报文的首字段。选择该算法时，每个键从首字段偏移起必须有连续 4 字节可读，包括首字段立即未命中的键。`Avx512X32QwordGather` 在 X32 主循环中按 64 位读取转移表，报文键的可读字节要求与 `Avx512` 相同。`Avx512Refill`、`Avx2Refill` 和 `SseRefill` 是相应入口的别名。请求的指令集不可用或批次小于 4 条时使用标量。各向量路径均支持 1、4、8、12 和 16 个类别。[批量分派](../ARCHITECTURE.md#批量分派)
