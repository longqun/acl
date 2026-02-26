/**
 * CPPACL Performance Benchmark
 *
 * 性能基准测试工具，支持自定义规则数量和查询次数
 * 用法: ./benchmark <rule_count> <query_count>
 */

#include "matcher.h"
#include "dimension.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <sys/time.h>

// 获取当前时间（微秒）
static uint64_t get_time_us() {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (uint64_t)tv.tv_sec * 1000000 + tv.tv_usec;
}

// 生成随机IP地址
static uint32_t random_ip() {
    return ((uint32_t)rand() << 16) | (rand() & 0xFFFF);
}

// 生成随机端口
static uint16_t random_port() {
    return (uint16_t)(rand() % 65536);
}

// 生成随机协议
static uint8_t random_protocol() {
    uint8_t protocols[] = {6, 17, 1};  // TCP, UDP, ICMP
    return protocols[rand() % 3];
}

int main(int argc, char *argv[]) {
    // 解析命令行参数
    uint32_t rule_count = 1000;
    uint32_t query_count = 100000;

    if (argc >= 2) {
        rule_count = atoi(argv[1]);
        if (rule_count == 0 || rule_count > 100000) {
            fprintf(stderr, "Error: rule_count must be between 1 and 100000\n");
            return 1;
        }
    }

    if (argc >= 3) {
        query_count = atoi(argv[2]);
        if (query_count == 0) {
            fprintf(stderr, "Error: query_count must be > 0\n");
            return 1;
        }
    }

    printf("==========================================================\n");
    printf("  CPPACL Performance Benchmark\n");
    printf("==========================================================\n");
    printf("Configuration:\n");
    printf("  Rules: %u\n", rule_count);
    printf("  Queries: %u\n", query_count);
    printf("----------------------------------------------------------\n\n");

    srand(time(NULL));

    // 1. 创建匹配器
    printf("[1/4] Creating matcher...\n");
    struct acl_matcher *matcher = acl_matcher_create();
    if (!matcher) {
        fprintf(stderr, "Failed to create matcher\n");
        return 1;
    }

    // 2. 生成随机规则
    printf("[2/4] Generating %u random rules...\n", rule_count);
    struct acl_rule *rules = malloc(sizeof(struct acl_rule) * rule_count);
    if (!rules) {
        fprintf(stderr, "Failed to allocate rules\n");
        acl_matcher_destroy(matcher);
        return 1;
    }

    for (uint32_t i = 0; i < rule_count; i++) {
        rules[i].id = i + 1;
        rules[i].priority = rule_count - i;  // 优先级递减
        rules[i].action = (rand() % 2) ? ACL_ACTION_ALLOW : ACL_ACTION_DENY;

        // 生成随机IP范围（/24 网段）
        uint32_t base_ip = random_ip() & 0xFFFFFF00;
        rules[i].match.src_ip_start = base_ip;
        rules[i].match.src_ip_end = base_ip + 255;

        base_ip = random_ip() & 0xFFFFFF00;
        rules[i].match.dst_ip_start = base_ip;
        rules[i].match.dst_ip_end = base_ip + 255;

        // 随机端口范围
        if (rand() % 3 == 0) {
            // 特定端口
            uint16_t port = random_port();
            rules[i].match.src_port_start = port;
            rules[i].match.src_port_end = port;
            port = random_port();
            rules[i].match.dst_port_start = port;
            rules[i].match.dst_port_end = port;
        } else {
            // 任意端口
            rules[i].match.src_port_start = 0;
            rules[i].match.src_port_end = 65535;
            rules[i].match.dst_port_start = 0;
            rules[i].match.dst_port_end = 65535;
        }

        // 随机协议
        if (rand() % 2 == 0) {
            // 特定协议
            uint8_t proto = random_protocol();
            rules[i].match.protocol_mask = ACL_PROTO_NONE;
            proto_mask_set(&rules[i].match.protocol_mask, proto);
        } else {
            // 任意协议
            rules[i].match.protocol_mask = ACL_PROTO_ANY;
        }

        rules[i].match.time_constraint = NULL;
    }

    // 3. 构建索引
    printf("[3/4] Building index...\n");
    uint64_t build_start = get_time_us();
    int ret = acl_matcher_build(matcher, rules, rule_count);
    uint64_t build_time = get_time_us() - build_start;

    if (ret != 0) {
        fprintf(stderr, "Failed to build index\n");
        free(rules);
        acl_matcher_destroy(matcher);
        return 1;
    }

    printf("  Build time: %.2f ms\n", build_time / 1000.0);

    // 获取内存使用情况
    uint64_t tmp_count = 0;
    uint64_t tmp_time = 0;
    size_t memory = 0;
    acl_matcher_get_stats(matcher, &tmp_count, &tmp_time, &memory);
    printf("  Memory usage: %.2f MB\n\n", memory / (1024.0 * 1024.0));

    // 4. 执行查询
    printf("[4/4] Running %u queries...\n", query_count);

    // 生成随机查询
    struct query_params *queries = malloc(sizeof(struct query_params) * query_count);
    if (!queries) {
        fprintf(stderr, "Failed to allocate queries\n");
        free(rules);
        acl_matcher_destroy(matcher);
        return 1;
    }

    for (uint32_t i = 0; i < query_count; i++) {
        queries[i].src_ip = random_ip();
        queries[i].dst_ip = random_ip();
        queries[i].src_port = random_port();
        queries[i].dst_port = random_port();
        queries[i].protocol = random_protocol();
        queries[i].current_minutes = 0;
        queries[i].current_date_timestamp = 0;
    }

    // 执行查询并计时
    uint64_t query_start = get_time_us();
    uint32_t match_count = 0;
    uint32_t allow_count = 0;
    uint32_t deny_count = 0;

    for (uint32_t i = 0; i < query_count; i++) {
        struct acl_rule *matched = acl_matcher_match(matcher, &queries[i]);
        if (matched) {
            match_count++;
            if (matched->action == ACL_ACTION_ALLOW) {
                allow_count++;
            } else {
                deny_count++;
            }
        }
    }

    uint64_t query_time = get_time_us() - query_start;

    // 5. 输出结果
    printf("\n==========================================================\n");
    printf("  Benchmark Results\n");
    printf("==========================================================\n");
    printf("Build Performance:\n");
    printf("  Build time: %.2f ms\n", build_time / 1000.0);
    printf("  Rules/sec: %.2f K\n", (rule_count * 1000000.0 / build_time) / 1000.0);
    printf("\n");

    printf("Query Performance:\n");
    printf("  Total queries: %u\n", query_count);
    printf("  Total time: %.2f ms\n", query_time / 1000.0);
    printf("  Avg latency: %.2f ns\n", (double)query_time * 1000.0 / query_count);
    printf("  Throughput: %.2f M QPS\n", query_count / (double)query_time);
    printf("\n");

    printf("Match Statistics:\n");
    printf("  Matches: %u (%.1f%%)\n", match_count, match_count * 100.0 / query_count);
    printf("  ALLOW: %u (%.1f%%)\n", allow_count, allow_count * 100.0 / query_count);
    printf("  DENY: %u (%.1f%%)\n", deny_count, deny_count * 100.0 / query_count);
    printf("  No match: %u (%.1f%%)\n", query_count - match_count,
           (query_count - match_count) * 100.0 / query_count);
    printf("\n");

    printf("Memory Usage:\n");
    printf("  Total: %.2f MB\n", memory / (1024.0 * 1024.0));
    printf("  Per rule: %.2f KB\n", memory / (1024.0 * rule_count));
    printf("==========================================================\n");

    // 清理
    free(queries);
    free(rules);
    acl_matcher_destroy(matcher);

    return 0;
}
