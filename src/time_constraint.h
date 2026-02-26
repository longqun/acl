#ifndef TIME_CONSTRAINT_H
#define TIME_CONSTRAINT_H

#include <stdint.h>
#include <stdbool.h>
#include <time.h>

/**
 * 时间范围（分钟精度）
 */
struct time_range {
    uint16_t start_minutes;  // 0-1439（00:00 = 0, 23:59 = 1439）
    uint16_t end_minutes;    // 0-1439
    bool crosses_midnight;   // 跨午夜标志（如22:00-02:00）
};

/**
 * 日期范围（使用Unix时间戳，天精度）
 */
struct date_range {
    uint32_t start_timestamp;  // Unix时间戳（秒），只使用日期部分
    uint32_t end_timestamp;    // Unix时间戳（秒），只使用日期部分
};

/**
 * 时间和日期约束（可变长度结构）
 */
struct time_date_constraint {
    uint8_t time_range_count;  // 时间段数量（0=无时间约束）
    uint8_t date_range_count;  // 日期段数量（0=无日期约束）
    // 可变长度数组跟随：
    // struct time_range time_ranges[time_range_count];
    // struct date_range date_ranges[date_range_count];
};

/* 特殊值：表示不限制时间 */
#define TIME_UNLIMITED_START 0
#define TIME_UNLIMITED_END   0

/* 特殊值：表示不限制日期 */
#define DATE_UNLIMITED_START 0
#define DATE_UNLIMITED_END   0

/* ========== 访问器宏 ========== */

#define TIME_RANGES(tc) ((struct time_range*)((tc) + 1))
#define DATE_RANGES(tc) ((struct date_range*)(TIME_RANGES(tc) + (tc)->time_range_count))

/* ========== 时间转换函数 ========== */

/**
 * 将时:分转换为自午夜起的分钟数
 */
static inline uint16_t time_to_minutes(uint8_t hour, uint8_t minute) {
    return hour * 60 + minute;
}

/**
 * 将自午夜起的分钟数转换为时:分
 */
static inline void minutes_to_time(uint16_t minutes, uint8_t *hour, uint8_t *minute) {
    *hour = minutes / 60;
    *minute = minutes % 60;
}

/**
 * 将日期转换为Unix时间戳（天精度）
 * 使用标准库mktime实现
 */
uint32_t date_to_timestamp(uint16_t year, uint8_t month, uint8_t day);

/**
 * 将Unix时间戳转换为日期
 */
void timestamp_to_date(uint32_t timestamp,
                       uint16_t *year, uint8_t *month, uint8_t *day);

/**
 * 获取当前日期的时间戳（天精度）
 */
uint32_t get_current_date_timestamp(void);

/**
 * 从time_t提取时间和日期
 */
void extract_time_date_from_timestamp(time_t timestamp,
                                      uint16_t *out_minutes,
                                      uint32_t *out_date_timestamp);

/* ========== 特殊值检查函数 ========== */

/**
 * 检查是否为"不限制时间"（0:00-0:00）
 */
static inline bool is_time_unlimited(const struct time_range *range) {
    return (range->start_minutes == TIME_UNLIMITED_START &&
            range->end_minutes == TIME_UNLIMITED_END);
}

/**
 * 检查是否为"不限制日期"（0-0）
 */
static inline bool is_date_unlimited(const struct date_range *range) {
    return (range->start_timestamp == DATE_UNLIMITED_START &&
            range->end_timestamp == DATE_UNLIMITED_END);
}

/* ========== 匹配函数 ========== */

/**
 * 检查时间是否在范围内（支持跨午夜和不限制）
 */
static inline bool time_in_range(uint16_t current_minutes, const struct time_range *range) {
    // 特殊情况：0-0 表示不限制时间，始终匹配
    if (is_time_unlimited(range)) {
        return true;
    }

    if (range->crosses_midnight) {
        // 22:00-02:00: 匹配 current >= 22:00 OR current <= 02:00
        return (current_minutes >= range->start_minutes) ||
               (current_minutes <= range->end_minutes);
    } else {
        // 08:00-17:00: 匹配 current >= 08:00 AND current <= 17:00
        return (current_minutes >= range->start_minutes) &&
               (current_minutes <= range->end_minutes);
    }
}

/**
 * 检查日期是否在范围内（支持不限制）
 */
static inline bool date_in_range(uint32_t current_timestamp, const struct date_range *range) {
    // 特殊情况：0-0 表示不限制日期，始终匹配
    if (is_date_unlimited(range)) {
        return true;
    }

    return (current_timestamp >= range->start_timestamp) &&
           (current_timestamp <= range->end_timestamp);
}

/**
 * 检查时间日期约束（AND/OR语义）
 * - 多个时间段之间是OR关系（匹配任意一个即可）
 * - 多个日期段之间是OR关系（匹配任意一个即可）
 * - 时间和日期之间是AND关系（必须同时匹配）
 */
bool check_time_date_constraint(const struct time_date_constraint *constraint,
                                uint16_t current_minutes,
                                uint32_t current_date_timestamp);

/* ========== 约束创建/销毁API ========== */

/**
 * 创建时间日期约束
 */
struct time_date_constraint* time_constraint_create(
    const struct time_range *time_ranges, uint8_t time_count,
    const struct date_range *date_ranges, uint8_t date_count);

/**
 * 销毁时间日期约束
 */
void time_constraint_destroy(struct time_date_constraint *constraint);

/* ========== 解析辅助函数 ========== */

/**
 * 解析时间范围字符串
 * 示例："02:00-04:00" 或 "22:00-02:00" (跨午夜)
 * @return 成功返回true，失败返回false
 */
bool parse_time_range(const char *str, struct time_range *range);

/**
 * 解析日期范围字符串
 * 示例："2026/2/13-2026/2/23"
 * @return 成功返回true，失败返回false
 */
bool parse_date_range(const char *str, struct date_range *range);

/**
 * 获取当前时间作为查询参数
 */
void get_current_time_params(uint16_t *out_minutes, uint32_t *out_date_timestamp);

#endif // TIME_CONSTRAINT_H
