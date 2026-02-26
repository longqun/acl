#ifndef DIMENSION_H
#define DIMENSION_H

#include <stdint.h>
#include <stdbool.h>
#include "bitmap.h"
#include "trie.h"
#include "interval_tree.h"
#include "rule.h"

/**
 * 维度类型枚举
 */
enum dimension_type {
    DIM_SRC_IP,      // 源IP（4层Trie）
    DIM_DST_IP,      // 目的IP（4层Trie）
    DIM_SRC_PORT,    // 源端口（2层Trie）
    DIM_DST_PORT,    // 目的端口（2层Trie）
    DIM_PROTOCOL,    // 协议（直接数组）
    DIM_TIME,        // 时间（区间树）
    DIM_DATE,        // 日期（区间树）
    DIM_COUNT        // 维度总数
};

/**
 * 维度索引策略类型
 */
enum index_strategy {
    INDEX_TRIE,          // Trie索引（IP、端口）
    INDEX_ARRAY,         // 直接数组索引（协议）
    INDEX_INTERVAL_TREE, // 区间树索引（时间、日期）
};

/**
 * 查询参数结构（用于传递查询值）
 */
struct query_params {
    uint32_t src_ip;
    uint32_t dst_ip;
    uint16_t src_port;
    uint16_t dst_port;
    uint8_t protocol;
    uint16_t current_minutes;         // 当前时间（分钟，0-1439）
    uint32_t current_date_timestamp;  // 当前日期时间戳（天精度）
};

/**
 * 维度描述符（编译时配置）
 */
struct dimension_descriptor {
    enum dimension_type type;
    enum index_strategy strategy;
    const char *name;
    uint8_t trie_levels;     // Trie层数（0=不使用Trie）
    uint32_t direct_size;    // 直接数组大小（0=不使用数组）

    // 函数指针：插入规则到索引
    int (*insert_to_index)(void *index, const struct acl_rule *rule,
                          uint32_t rule_id, uint32_t rule_count);

    // 函数指针：查询索引
    struct bitmap* (*query_index)(const void *index,
                                  const struct query_params *params,
                                  uint32_t rule_count);

    // 函数指针：销毁索引
    void (*destroy_index)(void *index);
};

/**
 * 维度实例（运行时）
 */
struct dimension {
    const struct dimension_descriptor *desc;
    union {
        struct trie_node *trie_root;      // Trie索引（IP/端口）
        struct bitmap **array_bitmaps;    // 数组索引（协议）
        struct time_index *time_index;    // 时间区间树
        struct date_index *date_index;    // 日期区间树
    } index;
};

/**
 * 获取全局维度配置表
 */
const struct dimension_descriptor* get_dimension_descriptors(void);

/**
 * 初始化维度实例
 */
int dimension_init(struct dimension *dim, enum dimension_type type, uint32_t rule_count);

/**
 * 销毁维度实例
 */
void dimension_destroy(struct dimension *dim);

/**
 * 批量构建时间索引（在所有规则插入完成后调用）
 */
int finalize_time_index(struct dimension *dim,
                       const struct acl_rule *rules,
                       uint32_t rule_count);

/**
 * 批量构建日期索引（在所有规则插入完成后调用）
 */
int finalize_date_index(struct dimension *dim,
                       const struct acl_rule *rules,
                       uint32_t rule_count);

#endif // DIMENSION_H
