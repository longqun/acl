#include "rule.h"
#include <stdlib.h>
#include <string.h>
#include <arpa/inet.h>

/**
 * 比较函数：按优先级降序排序
 */
int acl_rule_compare_priority_desc(const void *a, const void *b) {
    const struct acl_rule *ra = (const struct acl_rule*)a;
    const struct acl_rule *rb = (const struct acl_rule*)b;

    if (ra->priority != rb->priority) {
        return rb->priority - ra->priority;  // 降序
    }
    // 优先级相同，按ID排序
    return ra->id - rb->id;
}

/**
 * 创建ACL规则
 */
struct acl_rule* acl_rule_create(uint32_t id, uint16_t priority, uint8_t action) {
    struct acl_rule *rule = malloc(sizeof(struct acl_rule));
    if (!rule) return NULL;

    rule->id = id;
    rule->priority = priority;
    rule->action = action;

    // 初始化匹配范围为全匹配
    rule->match.src_ip_start = 0;
    rule->match.src_ip_end = 0xFFFFFFFF;
    rule->match.dst_ip_start = 0;
    rule->match.dst_ip_end = 0xFFFFFFFF;
    rule->match.src_port_start = 0;
    rule->match.src_port_end = 0xFFFF;
    rule->match.dst_port_start = 0;
    rule->match.dst_port_end = 0xFFFF;
    rule->match.protocol_mask = ACL_PROTO_ANY;

    return rule;
}

/**
 * 将IP字符串转换为uint32_t（主机字节序）
 */
uint32_t ip_str_to_uint32(const char *ip_str) {
    struct in_addr addr;
    if (inet_pton(AF_INET, ip_str, &addr) != 1) {
        return 0;
    }
    return ntohl(addr.s_addr);
}

/**
 * 将uint32_t（主机字节序）转换为IP字符串
 */
void ip_uint32_to_str(uint32_t ip, char *buf, size_t buf_size) {
    struct in_addr addr;
    addr.s_addr = htonl(ip);
    inet_ntop(AF_INET, &addr, buf, buf_size);
}

/**
 * 解析CIDR格式的IP（如 "192.168.1.0/24"）
 */
bool parse_cidr(const char *cidr_str, uint32_t *ip, uint8_t *prefix_len) {
    char buffer[32];
    strncpy(buffer, cidr_str, sizeof(buffer) - 1);
    buffer[sizeof(buffer) - 1] = '\0';

    char *slash = strchr(buffer, '/');
    if (!slash) {
        // 没有斜杠，视为/32
        *ip = ip_str_to_uint32(buffer);
        *prefix_len = 32;
        return *ip != 0 || strcmp(buffer, "0.0.0.0") == 0;
    }

    *slash = '\0';
    *ip = ip_str_to_uint32(buffer);
    *prefix_len = atoi(slash + 1);

    if (*prefix_len > 32) {
        return false;
    }

    return *ip != 0 || strcmp(buffer, "0.0.0.0") == 0;
}

/**
 * 找到当前位置可以覆盖的最大前缀长度
 *
 * 算法：
 * 1. 找到current的最低1位（trailing zeros），这决定了对齐能力
 * 2. 计算从current到end的范围，找出最大可容纳的块大小
 * 3. 取两者的最小值
 */
int find_max_prefix_length(uint32_t current, uint32_t end) {
    if (current > end) {
        return 32;
    }

    // 特殊情况：如果current是0，需要特殊处理
    if (current == 0) {
        // 0可以使用任何对齐，只受end限制
        uint32_t range_size = end + 1;  // 0到end的范围大小
        if (range_size == 0) {  // 溢出：范围是整个空间
            return 0;
        }
        // 【BUG FIX】正确计算从0开始的前缀长度
        // 例如：0-7.255.255.255的范围大小是0x08000000（2^27）
        // range_size = 0x08000000 = 0b1000_0000_0000_0000_0000_0000_0000
        // __builtin_clz(0x08000000) = 4（前导零个数）
        // 最高位1在bit 27（从右数0-indexed），所以需要27位主机位
        // 前缀长度 = 32 - 27 = 5 ✓
        //
        // 公式推导：
        // leading_zeros = 4
        // highest_bit = 31 - 4 = 27
        // prefix_len = 32 - 27 = 32 - (31 - leading_zeros) = 1 + leading_zeros
        int leading_zeros = __builtin_clz(range_size);
        return 1 + leading_zeros;  // 前缀长度 = 1 + 前导零个数
    }

    // 找到current末尾有多少个0（对齐能力）
    // 例如：192.168.0.0 (0xC0A80000) 有16个trailing zeros
    int trailing_zeros = __builtin_ctz(current);

    // 计算从current开始最大可用的块大小（不超过end）
    uint32_t max_block_size = 1U << trailing_zeros;
    uint32_t block_end = current + max_block_size - 1;

    // 如果块超出了end，需要减小块大小
    while (block_end > end && trailing_zeros > 0) {
        trailing_zeros--;
        max_block_size = 1U << trailing_zeros;
        block_end = current + max_block_size - 1;
    }

    return 32 - trailing_zeros;
}

/**
 * 销毁前缀列表
 */
void prefix_list_destroy(struct prefix_list *list) {
    if (list) {
        free(list->items);
        free(list);
    }
}

/**
 * 将IP范围分解为前缀列表
 *
 * 算法：贪心法
 * 从start开始，每次找到能覆盖的最大前缀，直到覆盖到end
 *
 * 例如：192.168.1.10 - 192.168.1.200
 *   → 分解为多个CIDR前缀
 */
struct prefix_list* decompose_ip_range(uint32_t start, uint32_t end) {
    struct prefix_list *list = malloc(sizeof(struct prefix_list));
    if (!list) return NULL;

    list->count = 0;
    list->capacity = 32;  // 初始容量
    list->items = malloc(list->capacity * sizeof(struct ip_prefix));
    if (!list->items) {
        free(list);
        return NULL;
    }

    // 特殊情况：完整IP空间 0.0.0.0/0
    if (start == 0 && end == 0xFFFFFFFF) {
        list->items[0].ip = 0;
        list->items[0].len = 0;
        list->count = 1;
        return list;
    }

    uint32_t current = start;

    while (current <= end) {
        // 找到当前位置可以使用的最大前缀长度
        int prefix_len = find_max_prefix_length(current, end);

        // 扩容检查
        if (list->count >= list->capacity) {
            list->capacity *= 2;
            struct ip_prefix *new_items = realloc(list->items,
                                                   list->capacity * sizeof(struct ip_prefix));
            if (!new_items) {
                prefix_list_destroy(list);
                return NULL;
            }
            list->items = new_items;
        }

        // 添加前缀到列表
        list->items[list->count].ip = htonl(current);  // 转换为网络字节序
        list->items[list->count].len = prefix_len;
        list->count++;

        // 特殊处理：/0 prefix 覆盖整个空间
        if (prefix_len == 0) {
            break;
        }

        // 计算下一个起始位置
        uint32_t prefix_size = 1U << (32 - prefix_len);

        // 溢出检测：如果加上prefix_size会溢出，则停止
        // 特别注意：如果current == end，且已经添加了覆盖end的前缀，也应该停止
        if (current > 0xFFFFFFFF - prefix_size + 1) {
            break;
        }

        uint32_t next_current = current + prefix_size;

        // 检查是否已经超过end或者溢出
        if (next_current < current || next_current > end + 1) {
            break;
        }

        current = next_current;
    }

    return list;
}
