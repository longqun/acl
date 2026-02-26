#include "dimension.h"
#include "time_constraint.h"
#include <stdlib.h>
#include <string.h>

/* ========== 事件结构（与 interval_tree.c 保持一致） ========== */

struct time_event {
    uint16_t time;      // 时间点
    uint8_t type;       // 0=区间开始, 1=区间结束
    uint32_t rule_id;   // 规则ID
};

struct date_event {
    uint32_t time;      // 日期点
    uint8_t type;       // 0=区间开始, 1=区间结束
    uint32_t rule_id;   // 规则ID
};

/* ========== 源IP维度实现 ========== */

static int insert_src_ip_to_index(void *index, const struct acl_rule *rule,
                                  uint32_t rule_id, uint32_t rule_count) {
    struct trie_node **root = (struct trie_node **)index;
    return trie_insert_ip_range(root, rule->match.src_ip_start,
                                rule->match.src_ip_end, rule_id, rule_count);
}

static struct bitmap* query_src_ip_index(const void *index,
                                         const struct query_params *params,
                                         uint32_t rule_count) {
    struct trie_node * const *root = (struct trie_node * const *)index;
    return trie_query_ip(*root, params->src_ip, rule_count);
}

static void destroy_src_ip_index(void *index) {
    struct trie_node **root = (struct trie_node **)index;
    trie_destroy(*root);
}

/* ========== 目的IP维度实现 ========== */

static int insert_dst_ip_to_index(void *index, const struct acl_rule *rule,
                                  uint32_t rule_id, uint32_t rule_count) {
    struct trie_node **root = (struct trie_node **)index;
    return trie_insert_ip_range(root, rule->match.dst_ip_start,
                                rule->match.dst_ip_end, rule_id, rule_count);
}

static struct bitmap* query_dst_ip_index(const void *index,
                                         const struct query_params *params,
                                         uint32_t rule_count) {
    struct trie_node * const *root = (struct trie_node * const *)index;
    return trie_query_ip(*root, params->dst_ip, rule_count);
}

static void destroy_dst_ip_index(void *index) {
    struct trie_node **root = (struct trie_node **)index;
    trie_destroy(*root);
}

/* ========== 源端口维度实现 ========== */

static int insert_src_port_to_index(void *index, const struct acl_rule *rule,
                                    uint32_t rule_id, uint32_t rule_count) {
    struct trie_node **root = (struct trie_node **)index;
    return trie_insert_port_range(root, rule->match.src_port_start,
                                  rule->match.src_port_end, rule_id, rule_count);
}

static struct bitmap* query_src_port_index(const void *index,
                                           const struct query_params *params,
                                           uint32_t rule_count) {
    struct trie_node * const *root = (struct trie_node * const *)index;
    return trie_query_port(*root, params->src_port, rule_count);
}

static void destroy_src_port_index(void *index) {
    struct trie_node **root = (struct trie_node **)index;
    trie_destroy(*root);
}

/* ========== 目的端口维度实现 ========== */

static int insert_dst_port_to_index(void *index, const struct acl_rule *rule,
                                    uint32_t rule_id, uint32_t rule_count) {
    struct trie_node **root = (struct trie_node **)index;
    return trie_insert_port_range(root, rule->match.dst_port_start,
                                  rule->match.dst_port_end, rule_id, rule_count);
}

static struct bitmap* query_dst_port_index(const void *index,
                                           const struct query_params *params,
                                           uint32_t rule_count) {
    struct trie_node * const *root = (struct trie_node * const *)index;
    return trie_query_port(*root, params->dst_port, rule_count);
}

static void destroy_dst_port_index(void *index) {
    struct trie_node **root = (struct trie_node **)index;
    trie_destroy(*root);
}

/* ========== 协议维度实现 ========== */

static int insert_protocol_to_index(void *index, const struct acl_rule *rule,
                                    uint32_t rule_id, uint32_t rule_count) {
    struct bitmap **array = (struct bitmap **)index;

    // 遍历协议掩码的所有协议
    for (int proto = 0; proto < 256; proto++) {
        if (proto_mask_test(&rule->match.protocol_mask, proto)) {
            if (!array[proto]) {
                array[proto] = bitmap_create(rule_count);
                if (!array[proto]) return -1;
            }
            bitmap_set_bit(array[proto], rule_id);
        }
    }
    return 0;
}

static struct bitmap* query_protocol_index(const void *index,
                                           const struct query_params *params,
                                           uint32_t rule_count) {
    (void)rule_count;  // 未使用参数
    struct bitmap * const *array = (struct bitmap * const *)index;
    return array[params->protocol];  // 直接返回，不拷贝
}

static void destroy_protocol_index(void *index) {
    struct bitmap **array = (struct bitmap **)index;
    if (!array) return;

    for (int i = 0; i < 256; i++) {
        if (array[i]) {
            bitmap_destroy(array[i]);
        }
    }
    free(array);
}

/* ========== 时间维度实现 ========== */

static int insert_time_to_index(void *index, const struct acl_rule *rule,
                                uint32_t rule_id, uint32_t rule_count) {
    (void)index;
    (void)rule;
    (void)rule_id;
    (void)rule_count;
    // 废弃：现在使用 finalize_time_index 批量构建
    return 0;
}

static struct bitmap* query_time_index(const void *index,
                                       const struct query_params *params,
                                       uint32_t rule_count) {
    (void)rule_count;  // 未使用参数
    struct time_index * const *time_idx = (struct time_index * const *)index;
    if (!time_idx || !*time_idx) {
        return NULL;
    }

    return time_index_query(*time_idx, params->current_minutes);
}

static void destroy_time_index(void *index) {
    struct time_index **time_idx = (struct time_index **)index;
    if (time_idx && *time_idx) {
        time_index_destroy(*time_idx);
    }
}

/* ========== 日期维度实现 ========== */

static int insert_date_to_index(void *index, const struct acl_rule *rule,
                                uint32_t rule_id, uint32_t rule_count) {
    (void)index;
    (void)rule;
    (void)rule_id;
    (void)rule_count;
    // 废弃：现在使用 finalize_date_index 批量构建
    return 0;
}

static struct bitmap* query_date_index(const void *index,
                                       const struct query_params *params,
                                       uint32_t rule_count) {
    (void)rule_count;  // 未使用参数
    struct date_index * const *date_idx = (struct date_index * const *)index;
    if (!date_idx || !*date_idx) {
        return NULL;
    }

    return date_index_query(*date_idx, params->current_date_timestamp);
}

static void destroy_date_index(void *index) {
    struct date_index **date_idx = (struct date_index **)index;
    if (date_idx && *date_idx) {
        date_index_destroy(*date_idx);
    }
}

/* ========== 全局维度配置表 ========== */

static const struct dimension_descriptor dimension_descriptors[DIM_COUNT] = {
    [DIM_SRC_IP] = {
        .type = DIM_SRC_IP,
        .strategy = INDEX_TRIE,
        .name = "src_ip",
        .trie_levels = 4,
        .direct_size = 0,
        .insert_to_index = insert_src_ip_to_index,
        .query_index = query_src_ip_index,
        .destroy_index = destroy_src_ip_index,
    },
    [DIM_DST_IP] = {
        .type = DIM_DST_IP,
        .strategy = INDEX_TRIE,
        .name = "dst_ip",
        .trie_levels = 4,
        .direct_size = 0,
        .insert_to_index = insert_dst_ip_to_index,
        .query_index = query_dst_ip_index,
        .destroy_index = destroy_dst_ip_index,
    },
    [DIM_SRC_PORT] = {
        .type = DIM_SRC_PORT,
        .strategy = INDEX_TRIE,
        .name = "src_port",
        .trie_levels = 2,
        .direct_size = 0,
        .insert_to_index = insert_src_port_to_index,
        .query_index = query_src_port_index,
        .destroy_index = destroy_src_port_index,
    },
    [DIM_DST_PORT] = {
        .type = DIM_DST_PORT,
        .strategy = INDEX_TRIE,
        .name = "dst_port",
        .trie_levels = 2,
        .direct_size = 0,
        .insert_to_index = insert_dst_port_to_index,
        .query_index = query_dst_port_index,
        .destroy_index = destroy_dst_port_index,
    },
    [DIM_PROTOCOL] = {
        .type = DIM_PROTOCOL,
        .strategy = INDEX_ARRAY,
        .name = "protocol",
        .trie_levels = 0,
        .direct_size = 256,
        .insert_to_index = insert_protocol_to_index,
        .query_index = query_protocol_index,
        .destroy_index = destroy_protocol_index,
    },
    [DIM_TIME] = {
        .type = DIM_TIME,
        .strategy = INDEX_INTERVAL_TREE,
        .name = "time",
        .trie_levels = 0,
        .direct_size = 0,
        .insert_to_index = insert_time_to_index,
        .query_index = query_time_index,
        .destroy_index = destroy_time_index,
    },
    [DIM_DATE] = {
        .type = DIM_DATE,
        .strategy = INDEX_INTERVAL_TREE,
        .name = "date",
        .trie_levels = 0,
        .direct_size = 0,
        .insert_to_index = insert_date_to_index,
        .query_index = query_date_index,
        .destroy_index = destroy_date_index,
    },
};

const struct dimension_descriptor* get_dimension_descriptors(void) {
    return dimension_descriptors;
}

/* ========== 维度实例管理 ========== */

int dimension_init(struct dimension *dim, enum dimension_type type, uint32_t rule_count) {
    if (!dim || type >= DIM_COUNT) return -1;

    memset(dim, 0, sizeof(*dim));
    dim->desc = &dimension_descriptors[type];

    switch (dim->desc->strategy) {
        case INDEX_TRIE:
            dim->index.trie_root = trie_create_node(0);  // 创建根节点
            if (!dim->index.trie_root) return -1;
            break;

        case INDEX_ARRAY:
            dim->index.array_bitmaps = calloc(dim->desc->direct_size, sizeof(struct bitmap*));
            if (!dim->index.array_bitmaps) return -1;
            break;

        case INDEX_INTERVAL_TREE:
            if (type == DIM_TIME) {
                dim->index.time_index = time_index_create(rule_count);
                if (!dim->index.time_index) return -1;
            } else if (type == DIM_DATE) {
                dim->index.date_index = date_index_create(rule_count);
                if (!dim->index.date_index) return -1;
            }
            break;

        default:
            return -1;
    }

    return 0;
}

void dimension_destroy(struct dimension *dim) {
    if (!dim || !dim->desc) return;

    if (dim->desc->destroy_index) {
        switch (dim->desc->strategy) {
            case INDEX_TRIE:
                dim->desc->destroy_index(&dim->index.trie_root);
                break;
            case INDEX_ARRAY:
                dim->desc->destroy_index(dim->index.array_bitmaps);
                break;
            case INDEX_INTERVAL_TREE:
                if (dim->desc->type == DIM_TIME) {
                    dim->desc->destroy_index(&dim->index.time_index);
                } else if (dim->desc->type == DIM_DATE) {
                    dim->desc->destroy_index(&dim->index.date_index);
                }
                break;
        }
    }

    memset(dim, 0, sizeof(*dim));
}

/* ========== 批量构建时间/日期索引 ========== */

/**
 * 批量构建时间索引（使用扫描线算法）
 * @param dim 时间维度
 * @param rules 所有规则数组
 * @param rule_count 规则数量
 * @return 成功返回0，失败返回-1
 */
int finalize_time_index(struct dimension *dim,
                       const struct acl_rule *rules,
                       uint32_t rule_count) {
    if (!dim || dim->desc->type != DIM_TIME) return -1;

    struct time_index *time_idx = dim->index.time_index;
    if (!time_idx) return -1;

    // 分配事件数组（最多 rule_count * 最大时间范围数 * 2）
    // 保守估计：每条规则最多10个时间范围，每个范围2个事件
    int max_events = rule_count * 10 * 2;
    struct time_event *events = malloc(max_events * sizeof(struct time_event));
    if (!events) return -1;

    int event_count = 0;

    // 收集所有时间事件
    for (uint32_t i = 0; i < rule_count; i++) {
        const struct acl_rule *rule = &rules[i];

        // 无时间约束 → 作为全天区间 [0, 1439] 插入
        if (!rule->match.time_constraint) {
            events[event_count].time = 0;
            events[event_count].type = 0;  // start
            events[event_count].rule_id = i;
            event_count++;

            events[event_count].time = 1440;  // 结束在1440
            events[event_count].type = 1;  // end
            events[event_count].rule_id = i;
            event_count++;
            continue;
        }

        const struct time_date_constraint *tc = rule->match.time_constraint;
        if (tc->time_range_count == 0) {
            // 无时间范围 → 作为全天区间 [0, 1439] 插入
            events[event_count].time = 0;
            events[event_count].type = 0;  // start
            events[event_count].rule_id = i;
            event_count++;

            events[event_count].time = 1440;
            events[event_count].type = 1;  // end
            events[event_count].rule_id = i;
            event_count++;
            continue;
        }

        const struct time_range *ranges = TIME_RANGES(tc);

        for (int j = 0; j < tc->time_range_count; j++) {
            const struct time_range *range = &ranges[j];

            // 特殊值：0:00-0:00 表示不限制 → 作为全天区间 [0, 1439] 插入
            if (is_time_unlimited(range)) {
                events[event_count].time = 0;
                events[event_count].type = 0;  // start
                events[event_count].rule_id = i;
                event_count++;

                events[event_count].time = 1440;
                events[event_count].type = 1;  // end
                events[event_count].rule_id = i;
                event_count++;
                continue;
            }

            // 优化：全天 [0, 1439] 识别为 unlimited
            if (range->start_minutes == 0 && range->end_minutes == 1439 &&
                !range->crosses_midnight) {
                events[event_count].time = 0;
                events[event_count].type = 0;  // start
                events[event_count].rule_id = i;
                event_count++;

                events[event_count].time = 1440;
                events[event_count].type = 1;  // end
                events[event_count].rule_id = i;
                event_count++;
                continue;
            }

            // 跨午夜：拆分为两个事件对
            if (range->crosses_midnight) {
                // [start, 1439]
                events[event_count].time = range->start_minutes;
                events[event_count].type = 0;  // start
                events[event_count].rule_id = i;
                event_count++;

                events[event_count].time = 1440;  // 结束在1440（下一天0点）
                events[event_count].type = 1;  // end
                events[event_count].rule_id = i;
                event_count++;

                // [0, end]
                events[event_count].time = 0;
                events[event_count].type = 0;  // start
                events[event_count].rule_id = i;
                event_count++;

                events[event_count].time = range->end_minutes + 1;
                events[event_count].type = 1;  // end
                events[event_count].rule_id = i;
                event_count++;
            } else {
                // 普通区间 [start, end]
                events[event_count].time = range->start_minutes;
                events[event_count].type = 0;  // start
                events[event_count].rule_id = i;
                event_count++;

                events[event_count].time = range->end_minutes + 1;
                events[event_count].type = 1;  // end
                events[event_count].rule_id = i;
                event_count++;
            }
        }
    }

    // 构建合并区间
    int ret = 0;
    if (event_count > 0) {
        ret = build_merged_segments_u16(time_idx, events, event_count);
    }

    free(events);
    return ret;
}

/**
 * 批量构建日期索引（使用扫描线算法）
 * @param dim 日期维度
 * @param rules 所有规则数组
 * @param rule_count 规则数量
 * @return 成功返回0，失败返回-1
 */
int finalize_date_index(struct dimension *dim,
                       const struct acl_rule *rules,
                       uint32_t rule_count) {
    if (!dim || dim->desc->type != DIM_DATE) return -1;

    struct date_index *date_idx = dim->index.date_index;
    if (!date_idx) return -1;

    // 分配事件数组（最多 rule_count * 最大日期范围数 * 2）
    // 保守估计：每条规则最多10个日期范围，每个范围2个事件
    int max_events = rule_count * 10 * 2;
    struct date_event *events = malloc(max_events * sizeof(struct date_event));
    if (!events) return -1;

    int event_count = 0;

    // 收集所有日期事件
    for (uint32_t i = 0; i < rule_count; i++) {
        const struct acl_rule *rule = &rules[i];

        // 无日期约束 → 作为全日期区间 [0, UINT32_MAX] 插入
        if (!rule->match.time_constraint) {
            events[event_count].time = 0;
            events[event_count].type = 0;  // start
            events[event_count].rule_id = i;
            event_count++;

            // 使用 UINT32_MAX，不会溢出
            events[event_count].time = UINT32_MAX;
            events[event_count].type = 1;  // end
            events[event_count].rule_id = i;
            event_count++;
            continue;
        }

        const struct time_date_constraint *tc = rule->match.time_constraint;
        if (tc->date_range_count == 0) {
            // 无日期范围 → 作为全日期区间 [0, UINT32_MAX] 插入
            events[event_count].time = 0;
            events[event_count].type = 0;  // start
            events[event_count].rule_id = i;
            event_count++;

            events[event_count].time = UINT32_MAX;
            events[event_count].type = 1;  // end
            events[event_count].rule_id = i;
            event_count++;
            continue;
        }

        const struct date_range *ranges = DATE_RANGES(tc);

        for (int j = 0; j < tc->date_range_count; j++) {
            const struct date_range *range = &ranges[j];

            // 特殊值：0-0 表示不限制 → 作为全日期区间 [0, UINT32_MAX] 插入
            if (is_date_unlimited(range)) {
                events[event_count].time = 0;
                events[event_count].type = 0;  // start
                events[event_count].rule_id = i;
                event_count++;

                events[event_count].time = UINT32_MAX;
                events[event_count].type = 1;  // end
                events[event_count].rule_id = i;
                event_count++;
                continue;
            }

            // 普通日期区间 [start, end]
            events[event_count].time = range->start_timestamp;
            events[event_count].type = 0;  // start
            events[event_count].rule_id = i;
            event_count++;

            events[event_count].time = range->end_timestamp + 1;  // 结束在下一天
            events[event_count].type = 1;  // end
            events[event_count].rule_id = i;
            event_count++;
        }
    }

    // 构建合并区间
    int ret = 0;
    if (event_count > 0) {
        ret = build_merged_segments_u32(date_idx, events, event_count);
    }

    free(events);
    return ret;
}
