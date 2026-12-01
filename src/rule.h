#ifndef RULE_H
#define RULE_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// ACL动作
#define ACL_ACTION_DENY  0
#define ACL_ACTION_ALLOW 1

// 256位协议掩码类型定义
typedef struct {
    uint64_t bits[4];  // 256位 = 4 × 64位，bits[0]=协议0-63, bits[1]=64-127, bits[2]=128-191, bits[3]=192-255
} protocol_mask_t;

// C11 compound literals and C++17 aggregate initialization.
#ifdef __cplusplus
#define CPPACL_PROTOCOL_MASK(...) (protocol_mask_t{{__VA_ARGS__}})
#else
#define CPPACL_PROTOCOL_MASK(...) ((protocol_mask_t){{__VA_ARGS__}})
#endif

#define ACL_PROTO_TCP   CPPACL_PROTOCOL_MASK(1ULL << 6, 0, 0, 0)
#define ACL_PROTO_UDP   CPPACL_PROTOCOL_MASK(1ULL << 17, 0, 0, 0)
#define ACL_PROTO_ICMP  CPPACL_PROTOCOL_MASK(1ULL << 1, 0, 0, 0)
#define ACL_PROTO_GRE   CPPACL_PROTOCOL_MASK(1ULL << 47, 0, 0, 0)
#define ACL_PROTO_ESP   CPPACL_PROTOCOL_MASK(1ULL << 50, 0, 0, 0)
#define ACL_PROTO_AH    CPPACL_PROTOCOL_MASK(1ULL << 51, 0, 0, 0)
#define ACL_PROTO_ANY   CPPACL_PROTOCOL_MASK(~0ULL, ~0ULL, ~0ULL, ~0ULL)
#define ACL_PROTO_NONE  CPPACL_PROTOCOL_MASK(0, 0, 0, 0)

/**
 * ACL规则定义
 */
struct acl_rule {
    uint32_t id;                    // 策略ID
    uint16_t priority;              // 优先级（数值越大优先级越高）
    uint8_t action;                 // 动作：ALLOW/DENY

    // IPv4 五元组匹配范围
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
    } match;
};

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

#ifdef __cplusplus
}
#endif

#endif // RULE_H
