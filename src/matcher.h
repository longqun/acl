#ifndef MATCHER_H
#define MATCHER_H

#include <stdint.h>
#include <stddef.h>
#include "rule.h"
#include "dimension.h"

/**
 * ACL匹配器：管理所有维度索引
 */
struct acl_matcher {
    // 七个维度的统一管理
    struct dimension dimensions[DIM_COUNT];

    // 策略映射表（按优先级排序）
    struct acl_rule *rules;             // 策略数组（已排序）
    uint32_t rule_count;                // 策略总数
    uint32_t rule_capacity;             // 策略容量

    // 统计信息
    struct {
        uint64_t query_count;
        uint64_t total_query_time_ns;
        size_t total_memory_bytes;
    } stats;
};

/**
 * 创建ACL匹配器
 */
struct acl_matcher* acl_matcher_create(void);

/**
 * 销毁ACL匹配器
 */
void acl_matcher_destroy(struct acl_matcher *matcher);

/**
 * 构建索引（批量添加策略）
 *
 * @param matcher 匹配器
 * @param rules 策略数组（会被排序）
 * @param count 策略数量
 * @return 成功返回0，失败返回-1
 */
int acl_matcher_build(struct acl_matcher *matcher,
                      struct acl_rule *rules,
                      uint32_t count);

/**
 * 匹配七元组（五元组 + 时间 + 日期）
 *
 * @param matcher 匹配器
 * @param params 查询参数（包含五元组和时间日期）
 * @return 匹配的规则，NULL表示无匹配
 */
struct acl_rule* acl_matcher_match(struct acl_matcher *matcher,
                                   const struct query_params *params);

/**
 * 获取统计信息
 */
void acl_matcher_get_stats(struct acl_matcher *matcher,
                           uint64_t *query_count,
                           uint64_t *avg_query_time_ns,
                           size_t *memory_bytes);

/**
 * 重置统计信息
 */
void acl_matcher_reset_stats(struct acl_matcher *matcher);

#endif // MATCHER_H
