/**
 * CPPACL Basic Usage Example
 *
 * 演示如何使用CPPACL库进行基本的ACL匹配操作
 */

#include "matcher.h"
#include "dimension.h"
#include <stdio.h>
#include <stdlib.h>

int main() {
    printf("==========================================================\n");
    printf("  CPPACL Basic Usage Example\n");
    printf("==========================================================\n\n");

    // 1. 创建ACL匹配器
    printf("Step 1: Creating ACL matcher...\n");
    struct acl_matcher *matcher = acl_matcher_create();
    if (!matcher) {
        fprintf(stderr, "Failed to create matcher\n");
        return 1;
    }
    printf("✓ Matcher created successfully\n\n");

    // 2. 定义ACL规则
    printf("Step 2: Defining ACL rules...\n");
    struct acl_rule rules[3];

    // Rule 1: ALLOW 192.168.1.0/24 -> 10.0.0.1:80 (TCP) - 高优先级
    printf("  Rule 1: ALLOW 192.168.1.0/24 -> 10.0.0.1:80 TCP (priority 100)\n");
    rules[0].id = 1;
    rules[0].priority = 100;
    rules[0].action = ACL_ACTION_ALLOW;
    rules[0].match.src_ip_start = ip_str_to_uint32("192.168.1.0");
    rules[0].match.src_ip_end = ip_str_to_uint32("192.168.1.255");
    rules[0].match.dst_ip_start = ip_str_to_uint32("10.0.0.1");
    rules[0].match.dst_ip_end = ip_str_to_uint32("10.0.0.1");
    rules[0].match.src_port_start = 0;
    rules[0].match.src_port_end = 65535;
    rules[0].match.dst_port_start = 80;
    rules[0].match.dst_port_end = 80;
    rules[0].match.protocol_mask = ACL_PROTO_TCP;
    rules[0].match.time_constraint = NULL;

    // Rule 2: DENY 192.168.1.0/24 -> any - 中优先级
    printf("  Rule 2: DENY 192.168.1.0/24 -> any (priority 50)\n");
    rules[1].id = 2;
    rules[1].priority = 50;
    rules[1].action = ACL_ACTION_DENY;
    rules[1].match.src_ip_start = ip_str_to_uint32("192.168.1.0");
    rules[1].match.src_ip_end = ip_str_to_uint32("192.168.1.255");
    rules[1].match.dst_ip_start = 0;
    rules[1].match.dst_ip_end = 0xFFFFFFFF;
    rules[1].match.src_port_start = 0;
    rules[1].match.src_port_end = 65535;
    rules[1].match.dst_port_start = 0;
    rules[1].match.dst_port_end = 65535;
    rules[1].match.protocol_mask = ACL_PROTO_ANY;
    rules[1].match.time_constraint = NULL;

    // Rule 3: ALLOW any -> any - 低优先级（默认允许）
    printf("  Rule 3: ALLOW any -> any (priority 10)\n");
    rules[2].id = 3;
    rules[2].priority = 10;
    rules[2].action = ACL_ACTION_ALLOW;
    rules[2].match.src_ip_start = 0;
    rules[2].match.src_ip_end = 0xFFFFFFFF;
    rules[2].match.dst_ip_start = 0;
    rules[2].match.dst_ip_end = 0xFFFFFFFF;
    rules[2].match.src_port_start = 0;
    rules[2].match.src_port_end = 65535;
    rules[2].match.dst_port_start = 0;
    rules[2].match.dst_port_end = 65535;
    rules[2].match.protocol_mask = ACL_PROTO_ANY;
    rules[2].match.time_constraint = NULL;

    printf("✓ Rules defined\n\n");

    // 3. 构建索引
    printf("Step 3: Building index...\n");
    int ret = acl_matcher_build(matcher, rules, 3);
    if (ret != 0) {
        fprintf(stderr, "Failed to build index\n");
        acl_matcher_destroy(matcher);
        return 1;
    }
    printf("✓ Index built successfully\n\n");

    // 4. 查询匹配
    printf("Step 4: Running queries...\n");
    printf("----------------------------------------------------------\n");

    // Query 1: 192.168.1.100 -> 10.0.0.1:80 TCP（应该ALLOW，匹配Rule 1）
    printf("\nQuery 1: 192.168.1.100:12345 -> 10.0.0.1:80 TCP\n");
    struct query_params params1 = {
        .src_ip = ip_str_to_uint32("192.168.1.100"),
        .dst_ip = ip_str_to_uint32("10.0.0.1"),
        .src_port = 12345,
        .dst_port = 80,
        .protocol = 6,  // TCP
        .current_minutes = 0,
        .current_date_timestamp = 0
    };
    struct acl_rule *matched = acl_matcher_match(matcher, &params1);
    if (matched) {
        printf("  Result: %s (Rule ID: %u, Priority: %u)\n",
               matched->action == ACL_ACTION_ALLOW ? "ALLOW" : "DENY",
               matched->id, matched->priority);
    } else {
        printf("  Result: No match\n");
    }

    // Query 2: 192.168.1.100 -> 10.0.0.1:443 TCP（应该DENY，匹配Rule 2）
    printf("\nQuery 2: 192.168.1.100:12345 -> 10.0.0.1:443 TCP\n");
    struct query_params params2 = {
        .src_ip = ip_str_to_uint32("192.168.1.100"),
        .dst_ip = ip_str_to_uint32("10.0.0.1"),
        .src_port = 12345,
        .dst_port = 443,
        .protocol = 6,
        .current_minutes = 0,
        .current_date_timestamp = 0
    };
    matched = acl_matcher_match(matcher, &params2);
    if (matched) {
        printf("  Result: %s (Rule ID: %u, Priority: %u)\n",
               matched->action == ACL_ACTION_ALLOW ? "ALLOW" : "DENY",
               matched->id, matched->priority);
    } else {
        printf("  Result: No match\n");
    }

    // Query 3: 192.168.2.100 -> 10.0.0.1:80 TCP（应该ALLOW，匹配Rule 3）
    printf("\nQuery 3: 192.168.2.100:12345 -> 10.0.0.1:80 TCP\n");
    struct query_params params3 = {
        .src_ip = ip_str_to_uint32("192.168.2.100"),
        .dst_ip = ip_str_to_uint32("10.0.0.1"),
        .src_port = 12345,
        .dst_port = 80,
        .protocol = 6,
        .current_minutes = 0,
        .current_date_timestamp = 0
    };
    matched = acl_matcher_match(matcher, &params3);
    if (matched) {
        printf("  Result: %s (Rule ID: %u, Priority: %u)\n",
               matched->action == ACL_ACTION_ALLOW ? "ALLOW" : "DENY",
               matched->id, matched->priority);
    } else {
        printf("  Result: No match\n");
    }

    // 5. 获取统计信息
    printf("\n----------------------------------------------------------\n");
    printf("Step 5: Statistics\n");
    uint64_t query_count = 0;
    uint64_t avg_time = 0;
    size_t memory = 0;
    acl_matcher_get_stats(matcher, &query_count, &avg_time, &memory);
    printf("  Total queries: %lu\n", query_count);
    printf("  Average query time: %lu ns\n", avg_time);
    printf("  Memory usage: %.2f KB\n", memory / 1024.0);

    // 6. 清理
    printf("\nStep 6: Cleanup...\n");
    acl_matcher_destroy(matcher);
    printf("✓ Resources freed\n\n");

    printf("==========================================================\n");
    printf("  Example completed successfully!\n");
    printf("==========================================================\n");

    return 0;
}
