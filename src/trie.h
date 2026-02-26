#ifndef TRIE_H
#define TRIE_H

#include <stdint.h>
#include <stddef.h>
#include "bitmap.h"

// 索引策略配置（编译时开关）
// 0 = 混合模式（根节点DENSE，其他SPARSE）- 默认
// 1 = 全DENSE模式（所有节点都用256元素数组）
// 2 = 全SPARSE模式（所有节点都用稀疏数组）
#ifndef TRIE_INDEX_STRATEGY
#define TRIE_INDEX_STRATEGY 0
#endif

/**
 * 子节点索引类型
 */
enum trie_child_type {
    TRIE_CHILD_SPARSE,  // 稀疏数组（适用于子节点少的情况）
    TRIE_CHILD_DENSE,   // 密集数组（适用于根节点，256元素直接索引）
};

/**
 * Trie子节点条目（用于稀疏数组）
 */
struct trie_child {
    uint8_t index;              // 子节点索引（0-255）
    struct trie_node *node;     // 子节点指针
};

/**
 * Trie树节点（用于IP和端口前缀匹配）
 *
 * 采用混合索引策略：
 * - 根节点使用密集数组（256元素），O(1)查找
 * - 其他节点使用稀疏数组，节省内存
 */
struct trie_node {
    // 本节点的策略bitmap（只包含精确匹配到该前缀的策略）
    struct bitmap *local_bitmap;

    // 累积bitmap（包含本节点及所有子节点的策略）
    // 构建完成后，查询时直接使用这个bitmap，无需OR操作
    struct bitmap *accumulated_bitmap;

    // 子节点存储：根据编译时策略选择数据结构
#if TRIE_INDEX_STRATEGY == 2
    // 全SPARSE模式：只编译稀疏数组
    struct trie_child *children_sparse;
    uint16_t child_capacity;         // children数组容量
    uint16_t child_count;            // 实际子节点数量
#elif TRIE_INDEX_STRATEGY == 1
    // 全DENSE模式：只编译密集数组
    struct trie_node *children_dense[256];
    uint16_t child_count;            // 实际子节点数量
#else
    // 混合模式（默认）：使用union支持两种方式
    union {
        // 稀疏数组
        struct {
            struct trie_child *children_sparse;
            uint16_t child_capacity;         // children数组容量
        };
        // 密集数组
        struct trie_node *children_dense[256];
    };
    enum trie_child_type child_type; // 运行时类型标记
    uint16_t child_count;            // 实际子节点数量
#endif

    uint8_t depth;                   // 当前深度
};

/**
 * 创建Trie节点
 * @param depth 深度
 * @return 新节点
 */
struct trie_node* trie_create_node(uint8_t depth);

/**
 * 销毁Trie树（递归释放所有节点）
 * @param node 根节点
 */
void trie_destroy(struct trie_node *node);

/**
 * 获取或创建子节点
 * @param parent 父节点
 * @param index 子节点索引（0-255）
 * @return 子节点
 */
struct trie_node* trie_get_or_create_child(struct trie_node *parent,
                                           uint8_t index);

/**
 * 查找子节点
 * @param parent 父节点
 * @param index 子节点索引
 * @return 子节点，NULL表示不存在
 */
struct trie_node* trie_find_child(const struct trie_node *parent,
                                  uint8_t index);

/**
 * 获取Trie树的节点数量（递归统计）
 * @param node 根节点
 * @return 节点总数
 */
uint32_t trie_node_count(const struct trie_node *node);

/**
 * 获取Trie树的内存占用（递归统计）
 * @param node 根节点
 * @return 内存字节数
 */
size_t trie_memory_usage(const struct trie_node *node);

/**
 * 插入IP范围到Trie（用于维度抽象）
 * @param root 根节点指针
 * @param ip_start 起始IP
 * @param ip_end 结束IP
 * @param rule_id 规则ID
 * @param rule_count 规则总数
 * @return 成功返回0，失败返回-1
 */
int trie_insert_ip_range(struct trie_node **root,
                        uint32_t ip_start,
                        uint32_t ip_end,
                        uint32_t rule_id,
                        uint32_t rule_count);

/**
 * 插入端口范围到Trie（用于维度抽象）
 * @param root 根节点指针
 * @param port_start 起始端口
 * @param port_end 结束端口
 * @param rule_id 规则ID
 * @param rule_count 规则总数
 * @return 成功返回0，失败返回-1
 */
int trie_insert_port_range(struct trie_node **root,
                           uint16_t port_start,
                           uint16_t port_end,
                           uint32_t rule_id,
                           uint32_t rule_count);

/**
 * 查询IP地址（用于维度抽象）
 * @param root 根节点
 * @param ip IP地址
 * @param rule_count 规则总数
 * @return 匹配的bitmap（accumulated_bitmap），不需要释放
 */
struct bitmap* trie_query_ip(const struct trie_node *root,
                             uint32_t ip,
                             uint32_t rule_count);

/**
 * 查询端口（用于维度抽象）
 * @param root 根节点
 * @param port 端口号
 * @param rule_count 规则总数
 * @return 匹配的bitmap（accumulated_bitmap），不需要释放
 */
struct bitmap* trie_query_port(const struct trie_node *root,
                              uint16_t port,
                              uint32_t rule_count);

/**
 * 构建accumulated_bitmap（从根到叶子传播）
 * @param node 当前节点
 * @param parent_bitmap 父节点的accumulated_bitmap
 * @param rule_count 规则总数
 */
void trie_build_accumulated_bitmap(struct trie_node *node,
                                  struct bitmap *parent_bitmap,
                                  uint32_t rule_count);

#endif // TRIE_H
