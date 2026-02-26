#include "time_constraint.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

/* ========== 日期转换实现（使用标准库） ========== */

uint32_t date_to_timestamp(uint16_t year, uint8_t month, uint8_t day) {
    struct tm tm = {0};
    tm.tm_year = year - 1900;  // struct tm的年份从1900开始
    tm.tm_mon = month - 1;      // 月份0-11
    tm.tm_mday = day;           // 日期1-31
    tm.tm_hour = 0;             // 零点
    tm.tm_min = 0;
    tm.tm_sec = 0;
    tm.tm_isdst = -1;           // 让mktime自动判断夏令时

    time_t timestamp = mktime(&tm);
    return (timestamp != -1) ? (uint32_t)timestamp : 0;
}

void timestamp_to_date(uint32_t timestamp,
                       uint16_t *year, uint8_t *month, uint8_t *day) {
    time_t t = (time_t)timestamp;
    struct tm *tm = localtime(&t);
    if (tm) {
        *year = tm->tm_year + 1900;
        *month = tm->tm_mon + 1;
        *day = tm->tm_mday;
    }
}

uint32_t get_current_date_timestamp(void) {
    time_t now = time(NULL);
    struct tm *tm = localtime(&now);
    if (!tm) return 0;

    // 归零时分秒，只保留日期
    tm->tm_hour = 0;
    tm->tm_min = 0;
    tm->tm_sec = 0;

    return (uint32_t)mktime(tm);
}

void extract_time_date_from_timestamp(time_t timestamp,
                                      uint16_t *out_minutes,
                                      uint32_t *out_date_timestamp) {
    struct tm *tm = localtime(&timestamp);
    if (tm) {
        *out_minutes = tm->tm_hour * 60 + tm->tm_min;

        // 归零时分秒获取日期时间戳
        struct tm date_tm = *tm;
        date_tm.tm_hour = 0;
        date_tm.tm_min = 0;
        date_tm.tm_sec = 0;
        *out_date_timestamp = (uint32_t)mktime(&date_tm);
    }
}

/* ========== 约束匹配实现 ========== */

bool check_time_date_constraint(const struct time_date_constraint *constraint,
                                uint16_t current_minutes,
                                uint32_t current_date_timestamp) {
    if (!constraint) return true;  // 无约束=始终匹配

    // 检查时间约束（OR逻辑）
    bool time_matched = (constraint->time_range_count == 0);  // 无时间约束=匹配
    if (constraint->time_range_count > 0) {
        const struct time_range *ranges = TIME_RANGES(constraint);
        for (int i = 0; i < constraint->time_range_count; i++) {
            if (time_in_range(current_minutes, &ranges[i])) {
                time_matched = true;
                break;
            }
        }
    }

    // 检查日期约束（OR逻辑）
    bool date_matched = (constraint->date_range_count == 0);  // 无日期约束=匹配
    if (constraint->date_range_count > 0) {
        const struct date_range *ranges = DATE_RANGES(constraint);
        for (int i = 0; i < constraint->date_range_count; i++) {
            if (date_in_range(current_date_timestamp, &ranges[i])) {
                date_matched = true;
                break;
            }
        }
    }

    // AND关系：必须同时满足时间和日期约束
    return time_matched && date_matched;
}

/* ========== 约束创建/销毁 ========== */

struct time_date_constraint* time_constraint_create(
    const struct time_range *time_ranges, uint8_t time_count,
    const struct date_range *date_ranges, uint8_t date_count) {

    // 计算总大小
    size_t size = sizeof(struct time_date_constraint) +
                  time_count * sizeof(struct time_range) +
                  date_count * sizeof(struct date_range);

    struct time_date_constraint *constraint = malloc(size);
    if (!constraint) return NULL;

    constraint->time_range_count = time_count;
    constraint->date_range_count = date_count;

    // 复制时间范围
    if (time_count > 0 && time_ranges) {
        memcpy(TIME_RANGES(constraint), time_ranges,
               time_count * sizeof(struct time_range));
    }

    // 复制日期范围
    if (date_count > 0 && date_ranges) {
        memcpy(DATE_RANGES(constraint), date_ranges,
               date_count * sizeof(struct date_range));
    }

    return constraint;
}

void time_constraint_destroy(struct time_date_constraint *constraint) {
    free(constraint);
}

/* ========== 解析辅助函数 ========== */

bool parse_time_range(const char *str, struct time_range *range) {
    if (!str || !range) return false;

    int start_hour, start_min, end_hour, end_min;
    if (sscanf(str, "%d:%d-%d:%d", &start_hour, &start_min, &end_hour, &end_min) != 4) {
        return false;
    }

    // 验证合法性
    if (start_hour < 0 || start_hour > 23 || start_min < 0 || start_min > 59 ||
        end_hour < 0 || end_hour > 23 || end_min < 0 || end_min > 59) {
        return false;
    }

    range->start_minutes = time_to_minutes(start_hour, start_min);
    range->end_minutes = time_to_minutes(end_hour, end_min);

    // 检测跨午夜
    range->crosses_midnight = (range->start_minutes > range->end_minutes);

    return true;
}

bool parse_date_range(const char *str, struct date_range *range) {
    if (!str || !range) return false;

    int start_year, start_month, start_day;
    int end_year, end_month, end_day;

    if (sscanf(str, "%d/%d/%d-%d/%d/%d",
               &start_year, &start_month, &start_day,
               &end_year, &end_month, &end_day) != 6) {
        return false;
    }

    // 验证合法性
    if (start_year < 1970 || start_year > 2100 ||
        start_month < 1 || start_month > 12 ||
        start_day < 1 || start_day > 31 ||
        end_year < 1970 || end_year > 2100 ||
        end_month < 1 || end_month > 12 ||
        end_day < 1 || end_day > 31) {
        return false;
    }

    range->start_timestamp = date_to_timestamp(start_year, start_month, start_day);
    range->end_timestamp = date_to_timestamp(end_year, end_month, end_day);

    if (range->start_timestamp == 0 || range->end_timestamp == 0) {
        return false;
    }

    return true;
}

void get_current_time_params(uint16_t *out_minutes, uint32_t *out_date_timestamp) {
    time_t now = time(NULL);
    extract_time_date_from_timestamp(now, out_minutes, out_date_timestamp);
}
