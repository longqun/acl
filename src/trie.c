#include "trie.h"
#include "rule.h"
#include <stdlib.h>
#include <string.h>
#include <arpa/inet.h>
#include <stdio.h>

#define INITIAL_CHILD_CAPACITY 4

// 索引策略配置（编译时开关）
// 0 = 混合模式（根节点DENSE，其他SPARSE）- 默认
// 1 = 全DENSE模式（所有节点都用256元素数组）
// 2 = 全SPARSE模式（所有节点都用稀疏数组）
#ifndef TRIE_INDEX_STRATEGY
#define TRIE_INDEX_STRATEGY 0
#endif

// 创建Trie节点
struct trie_node* trie_create_node(uint8_t depth) {
    struct trie_node *node = (struct trie_node*)calloc(1, sizeof(struct trie_node));
    if (!node) return NULL;

    node->local_bitmap = NULL;
    node->accumulated_bitmap = NULL;
    node->depth = depth;

    // 根据编译时策略初始化子节点存储
#if TRIE_INDEX_STRATEGY == 1
    // 全DENSE模式：children_dense 已通过 calloc 初始化为 NULL
    node->child_count = 0;
#elif TRIE_INDEX_STRATEGY == 2
    // 全SPARSE模式：初始化稀疏数组
    node->children_sparse = NULL;
    node->child_count = 0;
    node->child_capacity = 0;
#else
    // 混合模式（默认）：根据深度选择类型
    if (depth == 0) {
        node->child_type = TRIE_CHILD_DENSE;
        // children_dense 已通过 calloc 初始化为 NULL
    } else {
        node->child_type = TRIE_CHILD_SPARSE;
        node->children_sparse = NULL;
        node->child_capacity = 0;
    }
    node->child_count = 0;
#endif

    return node;
}

// 销毁Trie树
void trie_destroy(struct trie_node *node) {
    if (!node) return;

    // 根据编译时策略递归销毁所有子节点
#if TRIE_INDEX_STRATEGY == 1
    // 全DENSE模式：遍历256个槽位
    for (int i = 0; i < 256; i++) {
        if (node->children_dense[i]) {
            trie_destroy(node->children_dense[i]);
        }
    }
#elif TRIE_INDEX_STRATEGY == 2
    // 全SPARSE模式：只遍历实际存在的子节点
    for (int i = 0; i < node->child_count; i++) {
        trie_destroy(node->children_sparse[i].node);
    }
    free(node->children_sparse);
#else
    // 混合模式：运行时判断类型
    if (node->child_type == TRIE_CHILD_DENSE) {
        for (int i = 0; i < 256; i++) {
            if (node->children_dense[i]) {
                trie_destroy(node->children_dense[i]);
            }
        }
    } else {
        for (int i = 0; i < node->child_count; i++) {
            trie_destroy(node->children_sparse[i].node);
        }
        free(node->children_sparse);
    }
#endif

    // 释放资源
    bitmap_destroy(node->local_bitmap);
    bitmap_destroy(node->accumulated_bitmap);
    free(node);
}

// 获取或创建子节点
struct trie_node* trie_get_or_create_child(struct trie_node *parent,
                                           uint8_t index) {
    if (!parent) return NULL;

#if TRIE_INDEX_STRATEGY == 1
    // 全DENSE模式：直接访问和创建
    if (parent->children_dense[index]) {
        return parent->children_dense[index];
    }

    struct trie_node *child = trie_create_node(parent->depth + 1);
    if (!child) return NULL;

    parent->children_dense[index] = child;
    parent->child_count++;
    return child;

#elif TRIE_INDEX_STRATEGY == 2
    // 全SPARSE模式：稀疏数组逻辑
    // 先查找是否已存在
    for (int i = 0; i < parent->child_count; i++) {
        if (parent->children_sparse[i].index == index) {
            return parent->children_sparse[i].node;
        }
    }

    // 创建新子节点
    struct trie_node *child = trie_create_node(parent->depth + 1);
    if (!child) return NULL;

    // 扩展children数组（如果需要）
    if (parent->child_count >= parent->child_capacity) {
        uint16_t new_capacity = (parent->child_capacity == 0) ?
                                INITIAL_CHILD_CAPACITY :
                                parent->child_capacity * 2;

        struct trie_child *new_children = (struct trie_child*)realloc(
            parent->children_sparse,
            new_capacity * sizeof(struct trie_child)
        );

        if (!new_children) {
            trie_destroy(child);
            return NULL;
        }

        parent->children_sparse = new_children;
        parent->child_capacity = new_capacity;
    }

    // 添加子节点（保持按index排序）
    int insert_pos = parent->child_count;
    for (int i = 0; i < parent->child_count; i++) {
        if (parent->children_sparse[i].index > index) {
            insert_pos = i;
            break;
        }
    }

    // 移动后续元素
    if (insert_pos < parent->child_count) {
        memmove(&parent->children_sparse[insert_pos + 1],
                &parent->children_sparse[insert_pos],
                (parent->child_count - insert_pos) * sizeof(struct trie_child));
    }

    parent->children_sparse[insert_pos].index = index;
    parent->children_sparse[insert_pos].node = child;
    parent->child_count++;

    return child;

#else
    // 混合模式：运行时判断类型
    if (parent->child_type == TRIE_CHILD_DENSE) {
        if (parent->children_dense[index]) {
            return parent->children_dense[index];
        }

        struct trie_node *child = trie_create_node(parent->depth + 1);
        if (!child) return NULL;

        parent->children_dense[index] = child;
        parent->child_count++;
        return child;

    } else {
        // 稀疏数组逻辑
        for (int i = 0; i < parent->child_count; i++) {
            if (parent->children_sparse[i].index == index) {
                return parent->children_sparse[i].node;
            }
        }

        struct trie_node *child = trie_create_node(parent->depth + 1);
        if (!child) return NULL;

        if (parent->child_count >= parent->child_capacity) {
            uint16_t new_capacity = (parent->child_capacity == 0) ?
                                    INITIAL_CHILD_CAPACITY :
                                    parent->child_capacity * 2;

            struct trie_child *new_children = (struct trie_child*)realloc(
                parent->children_sparse,
                new_capacity * sizeof(struct trie_child)
            );

            if (!new_children) {
                trie_destroy(child);
                return NULL;
            }

            parent->children_sparse = new_children;
            parent->child_capacity = new_capacity;
        }

        int insert_pos = parent->child_count;
        for (int i = 0; i < parent->child_count; i++) {
            if (parent->children_sparse[i].index > index) {
                insert_pos = i;
                break;
            }
        }

        if (insert_pos < parent->child_count) {
            memmove(&parent->children_sparse[insert_pos + 1],
                    &parent->children_sparse[insert_pos],
                    (parent->child_count - insert_pos) * sizeof(struct trie_child));
        }

        parent->children_sparse[insert_pos].index = index;
        parent->children_sparse[insert_pos].node = child;
        parent->child_count++;

        return child;
    }
#endif
}

// 查找子节点
struct trie_node* trie_find_child(const struct trie_node *parent,
                                  uint8_t index) {
    if (!parent) return NULL;

#if TRIE_INDEX_STRATEGY == 1
    // 全DENSE模式：O(1) 直接访问
    return parent->children_dense[index];

#elif TRIE_INDEX_STRATEGY == 2
    // 全SPARSE模式：二分查找
    if (parent->child_count == 0) return NULL;

    int left = 0;
    int right = parent->child_count - 1;

    while (left <= right) {
        int mid = (left + right) / 2;
        if (parent->children_sparse[mid].index == index) {
            return parent->children_sparse[mid].node;
        } else if (parent->children_sparse[mid].index < index) {
            left = mid + 1;
        } else {
            right = mid - 1;
        }
    }

    return NULL;

#else
    // 混合模式：运行时判断类型
    if (parent->child_type == TRIE_CHILD_DENSE) {
        return parent->children_dense[index];
    } else {
        if (parent->child_count == 0) return NULL;

        int left = 0;
        int right = parent->child_count - 1;

        while (left <= right) {
            int mid = (left + right) / 2;
            if (parent->children_sparse[mid].index == index) {
                return parent->children_sparse[mid].node;
            } else if (parent->children_sparse[mid].index < index) {
                left = mid + 1;
            } else {
                right = mid - 1;
            }
        }

        return NULL;
    }
#endif
}

// 统计节点数量
uint32_t trie_node_count(const struct trie_node *node) {
    if (!node) return 0;

    uint32_t count = 1;  // 当前节点

    // 根据编译时策略递归统计子节点
#if TRIE_INDEX_STRATEGY == 1
    // 全DENSE模式：遍历256个槽位
    for (int i = 0; i < 256; i++) {
        if (node->children_dense[i]) {
            count += trie_node_count(node->children_dense[i]);
        }
    }
#elif TRIE_INDEX_STRATEGY == 2
    // 全SPARSE模式：只遍历实际存在的子节点
    for (int i = 0; i < node->child_count; i++) {
        count += trie_node_count(node->children_sparse[i].node);
    }
#else
    // 混合模式：运行时判断类型
    if (node->child_type == TRIE_CHILD_DENSE) {
        for (int i = 0; i < 256; i++) {
            if (node->children_dense[i]) {
                count += trie_node_count(node->children_dense[i]);
            }
        }
    } else {
        for (int i = 0; i < node->child_count; i++) {
            count += trie_node_count(node->children_sparse[i].node);
        }
    }
#endif

    return count;
}

// 统计内存占用
size_t trie_memory_usage(const struct trie_node *node) {
    if (!node) return 0;

    size_t usage = sizeof(struct trie_node);

    // 根据编译时策略统计子节点数组内存
#if TRIE_INDEX_STRATEGY == 1
    // 全DENSE模式：256个指针已包含在sizeof(struct trie_node)中
    // 递归统计子节点
    for (int i = 0; i < 256; i++) {
        if (node->children_dense[i]) {
            usage += trie_memory_usage(node->children_dense[i]);
        }
    }
#elif TRIE_INDEX_STRATEGY == 2
    // 全SPARSE模式：实际分配的容量
    usage += node->child_capacity * sizeof(struct trie_child);
    // 递归统计子节点
    for (int i = 0; i < node->child_count; i++) {
        usage += trie_memory_usage(node->children_sparse[i].node);
    }
#else
    // 混合模式：运行时判断类型
    if (node->child_type == TRIE_CHILD_DENSE) {
        // 256个指针已包含在sizeof中
        for (int i = 0; i < 256; i++) {
            if (node->children_dense[i]) {
                usage += trie_memory_usage(node->children_dense[i]);
            }
        }
    } else {
        usage += node->child_capacity * sizeof(struct trie_child);
        for (int i = 0; i < node->child_count; i++) {
            usage += trie_memory_usage(node->children_sparse[i].node);
        }
    }
#endif

    // local_bitmap
    if (node->local_bitmap) {
        usage += sizeof(struct bitmap);
        usage += node->local_bitmap->idx_num * sizeof(uint64_t);
        usage += node->local_bitmap->bits_count * sizeof(uint16_t);
    }

    // accumulated_bitmap
    if (node->accumulated_bitmap) {
        usage += sizeof(struct bitmap);
        usage += node->accumulated_bitmap->idx_num * sizeof(uint64_t);
        usage += node->accumulated_bitmap->bits_count * sizeof(uint16_t);
    }

    return usage;
}

/* ========== 维度抽象接口实现 ========== */

/**
 * 插入IP范围到Trie
 */
int trie_insert_ip_range(struct trie_node **root,
                        uint32_t ip_start,
                        uint32_t ip_end,
                        uint32_t rule_id,
                        uint32_t rule_count) {
    if (!root || !*root) return -1;

    // 将IP范围分解为前缀列表
    struct prefix_list *prefixes = decompose_ip_range(ip_start, ip_end);
    if (!prefixes) return -1;

    for (int i = 0; i < prefixes->count; i++) {
        uint32_t prefix_ip = ntohl(prefixes->items[i].ip);  // 转回主机字节序
        uint8_t prefix_len = prefixes->items[i].len;

        uint8_t octets[4];
        octets[0] = (prefix_ip >> 24) & 0xFF;
        octets[1] = (prefix_ip >> 16) & 0xFF;
        octets[2] = (prefix_ip >> 8) & 0xFF;
        octets[3] = prefix_ip & 0xFF;

        // 计算需要下降几层（每8位一层）
        int depth = prefix_len / 8;
        if (depth > 4) depth = 4;

        // 计算该前缀覆盖的范围
        uint32_t mask = prefix_len == 0 ? 0 : (~0U << (32 - prefix_len));
        uint32_t prefix_start = prefix_ip & mask;
        uint32_t prefix_end = prefix_ip | ~mask;

        // 递归插入：为所有匹配该前缀的路径设置bitmap
        struct trie_node *node = *root;
        for (int d = 0; d < depth; d++) {
            node = trie_get_or_create_child(node, octets[d]);
            if (!node) {
                prefix_list_destroy(prefixes);
                return -1;
            }
        }

        // 如果prefix_len是8的倍数，在depth层节点设置bitmap
        if (prefix_len % 8 == 0) {
            if (!node->local_bitmap) {
                node->local_bitmap = bitmap_create(rule_count);
                if (!node->local_bitmap) {
                    prefix_list_destroy(prefixes);
                    return -1;
                }
            }
            bitmap_set_bit(node->local_bitmap, rule_id);
        } else if (depth < 4) {
            // prefix_len不是8的倍数，需要在下一层创建所有匹配的子节点
            uint32_t next_byte_start = (prefix_start >> (24 - depth * 8)) & 0xFF;
            uint32_t next_byte_end = (prefix_end >> (24 - depth * 8)) & 0xFF;

            for (uint32_t byte_val = next_byte_start; byte_val <= next_byte_end; byte_val++) {
                struct trie_node *child = trie_get_or_create_child(node, (uint8_t)byte_val);
                if (!child) {
                    prefix_list_destroy(prefixes);
                    return -1;
                }

                if (!child->local_bitmap) {
                    child->local_bitmap = bitmap_create(rule_count);
                    if (!child->local_bitmap) {
                        prefix_list_destroy(prefixes);
                        return -1;
                    }
                }
                bitmap_set_bit(child->local_bitmap, rule_id);
            }
        }
    }

    prefix_list_destroy(prefixes);
    return 0;
}

/**
 * 插入端口范围到Trie
 */
int trie_insert_port_range(struct trie_node **root,
                           uint16_t port_start,
                           uint16_t port_end,
                           uint32_t rule_id,
                           uint32_t rule_count) {
    if (!root || !*root) return -1;

    // 特殊情况：全端口范围，直接在根节点设置
    if (port_start == 0 && port_end == 65535) {
        if (!(*root)->local_bitmap) {
            (*root)->local_bitmap = bitmap_create(rule_count);
            if (!(*root)->local_bitmap) return -1;
        }
        bitmap_set_bit((*root)->local_bitmap, rule_id);
        return 0;
    }

    // 按高8位分组处理
    uint8_t high_start = (port_start >> 8) & 0xFF;
    uint8_t high_end = (port_end >> 8) & 0xFF;

    for (uint16_t high = high_start; high <= high_end; high++) {
        // 计算当前high byte覆盖的端口范围
        uint16_t range_start = (high == high_start) ? port_start : (high << 8);
        uint16_t range_end = (high == high_end) ? port_end : ((high << 8) | 0xFF);

        uint8_t low_start = range_start & 0xFF;
        uint8_t low_end = range_end & 0xFF;

        // 第1层：高8位
        struct trie_node *node = trie_get_or_create_child(*root, (uint8_t)high);
        if (!node) return -1;

        // 如果覆盖整个low byte范围，在high层设置
        if (low_start == 0 && low_end == 255) {
            if (!node->local_bitmap) {
                node->local_bitmap = bitmap_create(rule_count);
                if (!node->local_bitmap) return -1;
            }
            bitmap_set_bit(node->local_bitmap, rule_id);
        } else {
            // 否则，需要在low层设置
            for (uint16_t low = low_start; low <= low_end; low++) {
                struct trie_node *leaf = trie_get_or_create_child(node, (uint8_t)low);
                if (!leaf) return -1;

                if (!leaf->local_bitmap) {
                    leaf->local_bitmap = bitmap_create(rule_count);
                    if (!leaf->local_bitmap) return -1;
                }
                bitmap_set_bit(leaf->local_bitmap, rule_id);
            }
        }
    }

    return 0;
}

/**
 * 查询IP地址
 */
struct bitmap* trie_query_ip(const struct trie_node *root,
                             uint32_t ip,
                             uint32_t rule_count) {
    (void)rule_count;  // 未使用参数
    if (!root) return NULL;

    uint8_t octets[4];
    octets[0] = (ip >> 24) & 0xFF;
    octets[1] = (ip >> 16) & 0xFF;
    octets[2] = (ip >> 8) & 0xFF;
    octets[3] = ip & 0xFF;

    const struct trie_node *node = root;
    const struct trie_node *last_matched = root;

    // 沿路径下降，记录最深匹配的节点
    int depth_reached = 0;
    for (int depth = 0; depth < 4; depth++) {
        const struct trie_node *child = trie_find_child(node, octets[depth]);
        if (!child) break;

        node = child;
        last_matched = node;
        depth_reached = depth + 1;
    }

    // 直接返回最深匹配节点的accumulated_bitmap
    return last_matched ? last_matched->accumulated_bitmap : NULL;
}

/**
 * 查询端口
 */
struct bitmap* trie_query_port(const struct trie_node *root,
                              uint16_t port,
                              uint32_t rule_count) {
    (void)rule_count;  // 未使用参数
    if (!root) return NULL;

    uint8_t high = (port >> 8) & 0xFF;
    uint8_t low = port & 0xFF;

    const struct trie_node *node = root;
    const struct trie_node *last_matched = root;

    // 第1层：高8位
    const struct trie_node *child = trie_find_child(node, high);
    if (child) {
        node = child;
        last_matched = node;

        // 第2层：低8位
        child = trie_find_child(node, low);
        if (child) {
            last_matched = child;
        }
    }

    // 直接返回最深匹配节点的accumulated_bitmap
    return last_matched ? last_matched->accumulated_bitmap : NULL;
}

/**
 * 构建accumulated_bitmap（从根到叶子传播）
 */
void trie_build_accumulated_bitmap(struct trie_node *node,
                                  struct bitmap *parent_bitmap,
                                  uint32_t rule_count) {
    if (!node) return;

    // 创建当前节点的accumulated_bitmap
    node->accumulated_bitmap = bitmap_create(rule_count);
    if (!node->accumulated_bitmap) return;

    // 首先继承父节点的accumulated_bitmap
    if (parent_bitmap) {
        bitmap_copy(node->accumulated_bitmap, parent_bitmap);
    }

    // 然后OR上当前节点的local_bitmap
    if (node->local_bitmap) {
        bitmap_or_inplace(node->accumulated_bitmap, node->local_bitmap);
    }

    // 根据编译时策略递归处理所有子节点
#if TRIE_INDEX_STRATEGY == 1
    // 全DENSE模式
    for (int i = 0; i < 256; i++) {
        if (node->children_dense[i]) {
            trie_build_accumulated_bitmap(node->children_dense[i],
                                        node->accumulated_bitmap,
                                        rule_count);
        }
    }
#elif TRIE_INDEX_STRATEGY == 2
    // 全SPARSE模式
    for (int i = 0; i < node->child_count; i++) {
        trie_build_accumulated_bitmap(node->children_sparse[i].node,
                                    node->accumulated_bitmap,
                                    rule_count);
    }
#else
    // 混合模式
    if (node->child_type == TRIE_CHILD_DENSE) {
        for (int i = 0; i < 256; i++) {
            if (node->children_dense[i]) {
                trie_build_accumulated_bitmap(node->children_dense[i],
                                            node->accumulated_bitmap,
                                            rule_count);
            }
        }
    } else {
        for (int i = 0; i < node->child_count; i++) {
            trie_build_accumulated_bitmap(node->children_sparse[i].node,
                                        node->accumulated_bitmap,
                                        rule_count);
        }
    }
#endif
}
