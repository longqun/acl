#ifndef INTERVAL_TREE_H
#define INTERVAL_TREE_H

#include <stdint.h>
#include <stddef.h>
#include "bitmap.h"

/**
 * 通用区间树节点（时间维度：uint16_t）
 * 用于高效查询包含指定点的所有区间
 */
struct interval_node_u16 {
    uint16_t start;              // 区间起始值
    uint16_t end;                // 区间结束值
    uint16_t max_end;            // 子树中最大的end值（用于剪枝优化）
    struct bitmap *rules_bitmap; // 匹配此区间的规则bitmap

    struct interval_node_u16 *left;
    struct interval_node_u16 *right;
    int height;                  // AVL树平衡因子
};

/**
 * 通用区间树节点（日期维度：uint32_t）
 */
struct interval_node_u32 {
    uint32_t start;
    uint32_t end;
    uint32_t max_end;
    struct bitmap *rules_bitmap;

    struct interval_node_u32 *left;
    struct interval_node_u32 *right;
    int height;
};

/**
 * 时间段（合并后的不重叠区间）
 */
struct time_segment {
    uint16_t start;                     // 区间起点（分钟，0-1439）
    uint16_t end;                       // 区间终点（分钟，0-1439）
    struct bitmap *aggregated_bitmap;   // 预聚合：所有覆盖此区间的规则
};

/**
 * 时间索引（使用合并区间数组）
 */
struct time_index {
    uint32_t segment_count;             // 合并后的区间数量
    uint32_t segment_capacity;          // 数组容量
    struct time_segment *segments;      // 有序数组（按 start 排序）
    uint32_t rule_count;                // 用于创建 bitmap
};

/**
 * 日期段（合并后的不重叠区间）
 */
struct date_segment {
    uint32_t start;                     // 区间起点（Unix时间戳）
    uint32_t end;                       // 区间终点
    struct bitmap *aggregated_bitmap;   // 预聚合：所有覆盖此区间的规则
};

/**
 * 日期索引（使用合并区间数组）
 */
struct date_index {
    uint32_t segment_count;             // 合并后的区间数量
    uint32_t segment_capacity;          // 数组容量
    struct date_segment *segments;      // 有序数组（按 start 排序）
    uint32_t rule_count;                // 用于创建 bitmap
};

/* ========== 时间索引API ========== */

/**
 * 创建时间索引
 */
struct time_index* time_index_create(uint32_t rule_count);

/**
 * 插入时间区间到索引
 * @param index 时间索引
 * @param start 起始分钟（0-1439）
 * @param end 结束分钟（0-1439）
 * @param rule_id 规则ID
 * @return 成功返回0，失败返回-1
 */
int time_index_insert(struct time_index *index,
                      uint16_t start, uint16_t end,
                      uint32_t rule_id);

/**
 * 查询包含指定时间点的所有区间（零拷贝）
 * @param index 时间索引
 * @param current_minutes 当前时间（分钟，0-1439）
 * @return 匹配的segment->aggregated_bitmap（零拷贝，不要free），无匹配返回NULL
 */
struct bitmap* time_index_query(const struct time_index *index,
                                uint16_t current_minutes);

/**
 * 销毁时间索引
 */
void time_index_destroy(struct time_index *index);

/* ========== 日期索引API ========== */

/**
 * 创建日期索引
 */
struct date_index* date_index_create(uint32_t rule_count);

/**
 * 插入日期区间到索引
 * @param index 日期索引
 * @param start 起始时间戳（天精度）
 * @param end 结束时间戳（天精度）
 * @param rule_id 规则ID
 * @return 成功返回0，失败返回-1
 */
int date_index_insert(struct date_index *index,
                      uint32_t start, uint32_t end,
                      uint32_t rule_id);

/**
 * 查询包含指定日期的所有区间（零拷贝）
 * @param index 日期索引
 * @param current_date_timestamp 当前日期时间戳（天精度）
 * @return 匹配的segment->aggregated_bitmap（零拷贝，不要free），无匹配返回NULL
 */
struct bitmap* date_index_query(const struct date_index *index,
                                uint32_t current_date_timestamp);

/**
 * 销毁日期索引
 */
void date_index_destroy(struct date_index *index);

/* ========== 内部构建函数（供 dimension.c 使用） ========== */

// 前向声明事件结构
struct time_event;
struct date_event;

/**
 * 使用扫描线算法构建合并区间（时间维度）
 * @param index 时间索引
 * @param events 时间事件数组
 * @param event_count 事件数量
 * @return 成功返回0，失败返回-1
 */
int build_merged_segments_u16(struct time_index *index,
                               struct time_event *events,
                               int event_count);

/**
 * 使用扫描线算法构建合并区间（日期维度）
 * @param index 日期索引
 * @param events 日期事件数组
 * @param event_count 事件数量
 * @return 成功返回0，失败返回-1
 */
int build_merged_segments_u32(struct date_index *index,
                               struct date_event *events,
                               int event_count);

/**
 * 计算时间索引内存占用
 * @param index 时间索引
 * @return 内存字节数
 */
size_t time_index_memory_usage(const struct time_index *index);

/**
 * 计算日期索引内存占用
 * @param index 日期索引
 * @return 内存字节数
 */
size_t date_index_memory_usage(const struct date_index *index);

#endif // INTERVAL_TREE_H
