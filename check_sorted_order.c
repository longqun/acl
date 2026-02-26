#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <arpa/inet.h>
#include "src/rule.h"
#include "src/matcher.h"

// Parse functions (same as before)
int parse_ip_cidr(const char *str, uint32_t *ip, uint32_t *mask) {
    char buf[64];
    strncpy(buf, str, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';

    char *slash = strchr(buf, '/');
    if (!slash) return -1;
    *slash = '\0';

    struct in_addr addr;
    if (inet_pton(AF_INET, buf, &addr) != 1) return -1;
    *ip = ntohl(addr.s_addr);

    int prefix_len = atoi(slash + 1);
    if (prefix_len == 0) {
        *mask = 0;
    } else if (prefix_len == 32) {
        *mask = 0xFFFFFFFF;
    } else {
        *mask = ~((1U << (32 - prefix_len)) - 1);
    }

    return 0;
}

protocol_mask_t parse_protocol_hypersplit(const char *proto_str) {
    protocol_mask_t mask;
    memset(&mask, 0, sizeof(mask));

    unsigned int proto, mask_val;
    if (sscanf(proto_str, "0x%x/0x%x", &proto, &mask_val) == 2) {
        if (mask_val == 0xFF) {
            proto_mask_set(&mask, proto & 0xFF);
        } else if (mask_val == 0) {
            return ACL_PROTO_ANY;
        }
    }

    return mask;
}

int main(int argc, char *argv[]) {
    if (argc != 2) {
        printf("Usage: %s <rules_file>\n", argv[0]);
        return 1;
    }

    // Load rules (same as before)
    const char *rules_file = argv[1];
    FILE *fp = fopen(rules_file, "r");
    if (!fp) {
        fprintf(stderr, "Failed to open: %s\n", rules_file);
        return 1;
    }

    char line[512];
    uint32_t count = 0;
    while (fgets(line, sizeof(line), fp)) {
        if (line[0] == '@') count++;
    }
    rewind(fp);

    struct acl_rule *rules = malloc(sizeof(struct acl_rule) * count);
    uint32_t idx = 0;

    while (fgets(line, sizeof(line), fp) && idx < count) {
        if (line[0] != '@') continue;

        char src_ip_str[64], dst_ip_str[64], proto_str[32];
        uint16_t src_port_start, src_port_end, dst_port_start, dst_port_end;

        if (sscanf(line, "@%s %s %hu : %hu %hu : %hu %s",
                   src_ip_str, dst_ip_str,
                   &src_port_start, &src_port_end,
                   &dst_port_start, &dst_port_end,
                   proto_str) != 7) {
            continue;
        }

        uint32_t src_ip, src_mask, dst_ip, dst_mask;
        if (parse_ip_cidr(src_ip_str, &src_ip, &src_mask) != 0 ||
            parse_ip_cidr(dst_ip_str, &dst_ip, &dst_mask) != 0) {
            continue;
        }

        rules[idx].id = idx + 1;  // Original ID
        rules[idx].priority = count - idx;
        rules[idx].action = ACL_ACTION_ALLOW;
        rules[idx].match.src_ip_start = src_ip & src_mask;
        rules[idx].match.src_ip_end = src_ip | ~src_mask;
        rules[idx].match.dst_ip_start = dst_ip & dst_mask;
        rules[idx].match.dst_ip_end = dst_ip | ~dst_mask;
        rules[idx].match.src_port_start = src_port_start;
        rules[idx].match.src_port_end = src_port_end;
        rules[idx].match.dst_port_start = dst_port_start;
        rules[idx].match.dst_port_end = dst_port_end;
        rules[idx].match.protocol_mask = parse_protocol_hypersplit(proto_str);
        rules[idx].match.time_constraint = NULL;
        idx++;
    }
    fclose(fp);

    printf("Before sorting:\n");
    printf("  rules[2193]: ID=%u, Priority=%u\n", rules[2193].id, rules[2193].priority);
    printf("  rules[2205]: ID=%u, Priority=%u\n", rules[2205].id, rules[2205].priority);
    printf("\n");

    // Sort by priority descending (same as acl_matcher_build)
    qsort(rules, count, sizeof(struct acl_rule), acl_rule_compare_priority_desc);

    printf("After sorting:\n");
    // Find where ID 2194 and 2206 ended up
    for (uint32_t i = 0; i < count; i++) {
        if (rules[i].id == 2194) {
            printf("  ID 2194 is now at index %u (Priority=%u)\n", i, rules[i].priority);
        }
        if (rules[i].id == 2206) {
            printf("  ID 2206 is now at index %u (Priority=%u)\n", i, rules[i].priority);
        }
    }

    printf("\nExpected behavior:\n");
    printf("  ID 2194 (Priority 2460) should come BEFORE ID 2206 (Priority 2448)\n");
    printf("  Because higher priority = earlier in sorted array\n");

    free(rules);
    return 0;
}
