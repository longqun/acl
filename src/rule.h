#ifndef RULE_H
#define RULE_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

// 前向声明
struct time_date_constraint;

// ACL动作
#define ACL_ACTION_DENY  0
#define ACL_ACTION_ALLOW 1

// 256位协议掩码类型定义
typedef struct {
    uint64_t bits[4];  // 256位 = 4 × 64位，bits[0]=协议0-63, bits[1]=64-127, bits[2]=128-191, bits[3]=192-255
} protocol_mask_t;

// 协议常量定义（使用复合字面量初始化）
#define ACL_PROTO_TCP   ((protocol_mask_t){{1ULL << 6, 0, 0, 0}})   // IPPROTO_TCP = 6
#define ACL_PROTO_UDP   ((protocol_mask_t){{1ULL << 17, 0, 0, 0}})  // IPPROTO_UDP = 17
#define ACL_PROTO_ICMP  ((protocol_mask_t){{1ULL << 1, 0, 0, 0}})   // IPPROTO_ICMP = 1
#define ACL_PROTO_GRE   ((protocol_mask_t){{1ULL << 47, 0, 0, 0}})  // IPPROTO_GRE = 47 (新增)
#define ACL_PROTO_ESP   ((protocol_mask_t){{1ULL << 50, 0, 0, 0}})  // IPPROTO_ESP = 50 (新增)
#define ACL_PROTO_AH    ((protocol_mask_t){{1ULL << 51, 0, 0, 0}})  // IPPROTO_AH = 51 (新增)
#define ACL_PROTO_ANY   ((protocol_mask_t){{~0ULL, ~0ULL, ~0ULL, ~0ULL}})  // 所有协议
#define ACL_PROTO_NONE  ((protocol_mask_t){{0, 0, 0, 0}})  // 无协议

/**
 * ACL规则定义
 */
struct acl_rule {
    uint32_t id;                    // 策略ID
    uint16_t priority;              // 优先级（数值越大优先级越高）
    uint8_t action;                 // 动作：ALLOW/DENY

    // 七元组匹配范围（五元组 + 时间 + 日期）
    struct {
        uint32_t src_ip_start;
        uint32_t src_ip_end;
        uint32_t dst_ip_start;
        uint32_t dst_ip_end;
        uint16_t src_port_start;
        uint16_t src_port_end;
        uint16_t dst_port_start;
        uint16_t dst_port_end;
        protocol_mask_t protocol_mask;  // 256位协议掩码（支持所有256个IP协议号）

        // 新增：时间日期约束（NULL=始终生效）
        struct time_date_constraint *time_constraint;
    } match;
};

/**
 * IP前缀（CIDR）
 */
struct ip_prefix {
    uint32_t ip;        // 网络地址（网络字节序）
    uint8_t len;        // 前缀长度（0-32）
};

/**
 * 前缀列表
 */
struct prefix_list {
    struct ip_prefix *items;
    int count;
    int capacity;
};

/**
 * 比较函数：按优先级降序排序
 */
int acl_rule_compare_priority_desc(const void *a, const void *b);

/**
 * 创建ACL规则
 */
struct acl_rule* acl_rule_create(uint32_t id, uint16_t priority, uint8_t action);

/**
 * 将IP范围分解为前缀列表
 *
 * 例如：192.168.1.10 - 192.168.1.200
 *   → [192.168.1.10/31, 192.168.1.12/30, ..., 192.168.1.200/32]
 *
 * @param start 起始IP（主机字节序）
 * @param end 结束IP（主机字节序）
 * @return 前缀列表
 */
struct prefix_list* decompose_ip_range(uint32_t start, uint32_t end);

/**
 * 销毁前缀列表
 */
void prefix_list_destroy(struct prefix_list *list);

/**
 * 找到当前位置可以覆盖的最大前缀长度
 */
int find_max_prefix_length(uint32_t current, uint32_t end);

/**
 * 将IP字符串转换为uint32_t（主机字节序）
 */
uint32_t ip_str_to_uint32(const char *ip_str);

/**
 * 将uint32_t（主机字节序）转换为IP字符串
 */
void ip_uint32_to_str(uint32_t ip, char *buf, size_t buf_size);

/**
 * 解析CIDR格式的IP（如 "192.168.1.0/24"）
 */
bool parse_cidr(const char *cidr_str, uint32_t *ip, uint8_t *prefix_len);

/**
 * 协议掩码操作辅助函数（内联实现以获得最佳性能）
 */

// 设置协议bit（将指定协议号对应的bit置为1）
static inline void proto_mask_set(protocol_mask_t *mask, uint8_t proto) {
    int idx = proto / 64;      // 确定在哪个uint64_t中（0-3）
    int bit = proto % 64;      // 确定在该uint64_t的哪一位（0-63）
    mask->bits[idx] |= (1ULL << bit);
}

// 测试协议bit（检查指定协议号对应的bit是否为1）
static inline bool proto_mask_test(const protocol_mask_t *mask, uint8_t proto) {
    int idx = proto / 64;
    int bit = proto % 64;
    return (mask->bits[idx] & (1ULL << bit)) != 0;
}

// 判断是否为ANY（所有256个协议的bit都是1）
static inline bool proto_mask_is_any(const protocol_mask_t *mask) {
    return mask->bits[0] == ~0ULL && mask->bits[1] == ~0ULL &&
           mask->bits[2] == ~0ULL && mask->bits[3] == ~0ULL;
}

// 判断是否为NONE（所有256个协议的bit都是0）
static inline bool proto_mask_is_none(const protocol_mask_t *mask) {
    return mask->bits[0] == 0 && mask->bits[1] == 0 &&
           mask->bits[2] == 0 && mask->bits[3] == 0;
}

// 复制协议掩码
static inline void proto_mask_copy(protocol_mask_t *dst, const protocol_mask_t *src) {
    dst->bits[0] = src->bits[0];
    dst->bits[1] = src->bits[1];
    dst->bits[2] = src->bits[2];
    dst->bits[3] = src->bits[3];
}

#endif // RULE_H
