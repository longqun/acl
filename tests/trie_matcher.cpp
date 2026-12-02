#include "acl_context.h"
#include "trie_matcher.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <vector>

namespace {

constexpr cppacl::FieldOrder wire_order{cppacl::TupleField::SourceIp, cppacl::TupleField::DestinationIp,
                                        cppacl::TupleField::SourcePort, cppacl::TupleField::DestinationPort};

void require(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}

acl_rule any_rule(uint32_t id, uint16_t priority) {
    acl_rule rule{};
    rule.id = id;
    rule.priority = priority;
    rule.action = ACL_ACTION_ALLOW;
    rule.match.src_ip_end = UINT32_MAX;
    rule.match.dst_ip_end = UINT32_MAX;
    rule.match.src_port_end = UINT16_MAX;
    rule.match.dst_port_end = UINT16_MAX;
    rule.match.protocol_mask = ACL_PROTO_ANY;
    return rule;
}

void rule_semantics() {
    auto active = any_rule(UINT32_MAX - 1, 200);
    active.action = ACL_ACTION_DENY;
    active.match.src_ip_start = 0x01fffeff;
    active.match.src_ip_end = 0x02000102;
    active.match.dst_port_start = 255;
    active.match.dst_port_end = 257;
    active.match.protocol_mask = ACL_PROTO_NONE;
    for (unsigned i = 0; i < 256; i += 3) proto_mask_set(&active.match.protocol_mask, i);
    auto equal = active;
    equal.id = 0;
    auto impossible = any_rule(2, 300);
    impossible.match.protocol_mask = ACL_PROTO_NONE;
    auto fallback = any_rule(4, 10);
    fallback.match.src_ip_end = 0x02000102;
    acl_rule rules[] = {fallback, active, impossible, equal};

    cppacl::TrieMatcher trie;
    query_params query{0x02000000, UINT32_MAX, 80, 256, 255};
    require(!trie.match(query), "unbuilt matcher must miss");
    trie.build(rules, 4, wire_order);
    rules[3].action = ACL_ACTION_ALLOW;
    require(trie.trie_count() == 1 && trie.index_bytes() > 0, "build index");
    require(trie.match(query) && trie.match(query)->id == 0 &&
            trie.match(query)->action == ACL_ACTION_DENY,
            "tie break, wildcard suffix, range boundaries and owned rule");

    std::vector<query_params> queries;
    std::vector<uint32_t> expected;
    for (unsigned proto = 0; proto < 256; ++proto) {
        for (uint16_t port : {254, 255, 256, 257, 258}) {
            auto q = query;
            q.protocol = proto;
            q.dst_port = port;
            queries.push_back(q);
            expected.push_back(proto % 3 == 0 && port >= 255 && port <= 257 ? 0 : 4);
        }
    }
    std::vector<const acl_rule *> matches(queries.size());
    trie.classify(queries.data(), matches.data(), matches.size());
    for (std::size_t i = 0; i < matches.size(); ++i) {
        require((matches[i] ? matches[i]->id : UINT32_MAX) == expected[i], "batch differs from oracle");
    }
    for (uint32_t ip : {0x01fffeffu, 0x01ffff00u, 0x02000102u}) {
        query.src_ip = ip;
        require(trie.match(query) && trie.match(query)->id == 0, "inclusive IPv4 range");
    }
    query.src_ip = 0x02000103;
    require(!trie.match(query), "IPv4 range excludes next address");
    query.src_ip = 0x01fffefe;
    require(trie.match(query) && trie.match(query)->id == 4, "IPv4 range excludes preceding address");
    query.src_ip = 0x02000000;
    query.dst_port = 258;
    require(trie.match(query) && trie.match(query)->id == 4, "port range excludes next port");

    auto invalid = fallback;
    invalid.match.src_port_start = 20;
    invalid.match.src_port_end = 10;
    try {
        trie.build(&invalid, 1, wire_order);
        throw std::runtime_error("reversed range accepted");
    } catch (const std::invalid_argument &) {
        require(trie.match(query) && trie.match(query)->id == 4, "failed build invalidates index");
    }
    trie.build(nullptr, 0, wire_order);
    require(!trie.match(query) && trie.trie_count() == 0, "empty rebuild must clear index");
    trie.classify(nullptr, nullptr, 0);
}

void overlapping_protocol_edges() {
    auto higher = any_rule(1, 20);
    auto lower = any_rule(2, 10);
    auto lowest = any_rule(3, 5);
    higher.match.protocol_mask = ACL_PROTO_NONE;
    lower.match.protocol_mask = ACL_PROTO_NONE;
    lowest.match.protocol_mask = ACL_PROTO_NONE;
    higher.match.dst_port_start = 250;
    higher.match.dst_port_end = 257;
    lower.match.dst_port_start = 255;
    lower.match.dst_port_end = 263;
    lowest.match.dst_port_start = 253;
    lowest.match.dst_port_end = 260;
    for (unsigned proto = 0; proto < 256; ++proto) {
        if (proto % 3 == 0 || (proto >= 61 && proto <= 67)) {
            proto_mask_set(&higher.match.protocol_mask, proto);
        }
        if (proto % 5 == 0 || (proto >= 63 && proto <= 69)) {
            proto_mask_set(&lower.match.protocol_mask, proto);
        }
        if (proto % 7 == 0) proto_mask_set(&lowest.match.protocol_mask, proto);
    }

    const acl_rule rules[] = {lowest, lower, higher};
    cppacl::TrieMatcher trie;
    trie.build(rules, 3, wire_order);
    for (unsigned proto = 0; proto < 256; ++proto) {
        for (unsigned port = 249; port <= 264; ++port) {
            const query_params query{0, 0, 0, static_cast<uint16_t>(port),
                                     static_cast<uint8_t>(proto)};
            const bool high_match = (proto % 3 == 0 || (proto >= 61 && proto <= 67)) &&
                                    port >= 250 && port <= 257;
            const bool low_match = (proto % 5 == 0 || (proto >= 63 && proto <= 69)) &&
                                   port >= 255 && port <= 263;
            const bool lowest_match = proto % 7 == 0 && port >= 253 && port <= 260;
            auto expected = lowest_match ? lowest.id : 0;
            if (low_match) expected = lower.id;
            if (high_match) expected = higher.id;
            const auto *match = trie.match(query);
            require((match ? match->id : 0) == expected,
                    "successive partial edge updates must preserve priority and untouched bytes");
        }
    }
}

void batch_across_tries() {
    std::vector<acl_rule> rules;
    for (uint32_t i = 0; i < 1400; ++i) {
        auto rule = any_rule(i + 1, i == 1 ? 19 : 20);
        rule.match.protocol_mask = ACL_PROTO_TCP;
        rule.match.src_ip_start = rule.match.src_ip_end = (i << 16) | 0x0102;
        rule.match.dst_port_start = rule.match.dst_port_end = 80;
        rules.push_back(rule);
    }
    // The fallback creates an extra destination path for each source while
    // the original port-80 paths remain reachable.
    auto fallback = any_rule(1401, 20);
    fallback.match.protocol_mask = ACL_PROTO_TCP;
    fallback.match.dst_ip_start = fallback.match.dst_ip_end = 0xabcdef01;
    rules.push_back(fallback);
    for (uint32_t i = 0; i < 32; ++i) {
        auto rule = any_rule(1402 + i, 5);
        rule.match.protocol_mask = ACL_PROTO_UDP;
        rule.match.src_ip_start = rule.match.src_ip_end = i;
        rules.push_back(rule);
    }

    cppacl::TrieMatcher trie;
    using Field = cppacl::TupleField;
    const cppacl::FieldOrder order{Field::DestinationIp, Field::SourceIp,
                                   Field::SourcePort, Field::DestinationPort};
    trie.build(rules.data(), rules.size(), order);
    require(trie.trie_count() > 1, "batch test needs more than one Trie");
    const auto compact_bytes = trie.index_bytes();
    trie.build(rules.data(), rules.size(), order, std::numeric_limits<std::size_t>::max());
    require(trie.trie_count() == 1 && trie.index_bytes() > compact_bytes,
            "a larger merge can trade index size for fewer roots");
    trie.build(rules.data(), rules.size(), order, compact_bytes);
    require(trie.index_bytes() <= compact_bytes && trie.trie_count() > 1,
            "size-limited build must retry with smaller Tries");

    const query_params early{0x0102, 0xabcdef01, 0, 80, 6};
    const query_params later_wins{0x10102, 0xabcdef01, 0, 80, 6};
    const query_params late{UINT32_MAX, 0xabcdef01, 0, 0, 6};
    const query_params udp{3, 0, 0, 0, 17};
    const query_params miss{0, 0, 0, 0, 1};
    const query_params patterns[] = {late, early, miss, udp, later_wins, early, miss};
    const uint32_t expected[] = {1401, 1, 0, 1405, 1401, 1, 0};
    std::array<query_params, 265> queries;
    for (std::size_t i = 0; i < queries.size(); ++i) queries[i] = patterns[i % std::size(patterns)];
    std::array<const acl_rule *, queries.size() + 1> results;
    for (std::size_t batch : {64, 128, 256}) {
        for (std::size_t count : {1, 2, 3, 4, 5, 6, 7, 8, 9, 32, 33, 63, 64, 65, 127, 128, 129, 255, 256, 257, 265}) {
            results.fill(&rules.front());
            trie.classify(queries.data(), results.data(), count, batch);
            for (std::size_t i = 0; i < count; ++i) {
                require((results[i] ? results[i]->id : 0) == expected[i % std::size(expected)],
                        "batch slots must preserve priority, misses, and result order");
            }
            for (std::size_t i = count; i < std::size(results); ++i) {
                require(results[i] == &rules.front(), "batch must only write the requested results");
            }
        }
    }

    using Type = cppacl::FieldType;
    using Algorithm = cppacl::AclAlgorithm;
    const cppacl::AclConfig config{{{Type::Bitmask, 1, 0, 0, 0}, {Type::Range, 4, 1, 1, 1},
                                    {Type::Range, 4, 2, 2, 5}, {Type::Range, 2, 3, 3, 9},
                                    {Type::Range, 2, 4, 3, 11}}, 16};
    std::vector<cppacl::AclRuleFor<5>> native_rules;
    native_rules.reserve(rules.size());
    for (const auto &rule : rules) {
        const auto &match = rule.match;
        const uint32_t categories = rule.id < fallback.id ? 0x5555u : rule.id == fallback.id ? 0xfffeu : 0x8000u;
        const auto priority = int32_t{rule.priority} * 2048 - static_cast<int32_t>(rule.id);
        native_rules.emplace_back(rule.id, categories, priority);
        native_rules.back().fields = {{{rule.id <= fallback.id ? 6u : 17u, 255},
                                       {match.dst_ip_start, match.dst_ip_end}, {match.src_ip_start, match.src_ip_end},
                                       {match.src_port_start, match.src_port_end}, {match.dst_port_start, match.dst_port_end}}};
    }
    cppacl::AclContext context(native_rules.size(), 5);
    context.add_rules(native_rules.data(), native_rules.size());
    context.build(config);
    require(context.trie_count() > 1, "category test needs multiple Tries");

    std::array<std::array<uint8_t, 13>, queries.size()> wire;
    std::array<const uint8_t *, queries.size()> keys;
    for (std::size_t i = 0; i < queries.size(); ++i) {
        const auto &query = queries[i];
        auto &packet = wire[i];
        const auto put = [&](unsigned offset, unsigned width, uint32_t value) {
            for (unsigned j = 0; j < width; ++j) packet[offset + j] = uint8_t(value >> (8 * (width - 1 - j)));
        };
        packet[0] = query.protocol;
        put(1, 4, query.dst_ip);
        put(5, 4, query.src_ip);
        put(9, 2, query.src_port);
        put(11, 2, query.dst_port);
        keys[i] = packet.data();
    }
    for (const unsigned categories : {1, 4, 8, 12, 16}) {
        std::vector<uint32_t> scalar(keys.size() * categories);
        context.classify(keys.data(), scalar.data(), keys.size(), categories, Algorithm::Scalar);
        if (categories > 1) {
            require(scalar[categories] == 1 && scalar[categories + 1] == fallback.id,
                    "each category must select its own winning rule");
        }
        std::vector<uint32_t> actual(scalar.size() + 1);
        for (const auto algorithm : {Algorithm::Automatic, Algorithm::Avx512, Algorithm::Avx512X16,
                                     Algorithm::Avx512Idle, Algorithm::Avx512X16Idle,
                                     Algorithm::Avx512X32Pair, Algorithm::Avx512X32FirstGather,
                                     Algorithm::Avx512X32QwordGather,
                                     Algorithm::Avx512Refill, Algorithm::Avx2, Algorithm::Avx2Refill,
                                     Algorithm::Sse, Algorithm::SseRefill}) {
            for (const unsigned count : {3, 4, 7, 8, 12, 15, 16, 17, 31, 32, 33, 47, 63, 64, 65, 255, 256, 257, 265}) {
                const auto used = count * categories;
                const std::vector<const uint8_t *> batch(keys.begin(), keys.begin() + count);
                std::fill(actual.begin(), actual.end(), UINT32_MAX);
                if (algorithm == Algorithm::Automatic) {
                    context.classify(batch.data(), actual.data(), count, categories);
                } else {
                    context.classify(batch.data(), actual.data(), count, categories, algorithm);
                }
                require(std::equal(actual.begin(), actual.begin() + used, scalar.begin()),
                        "vector categories and refilled slots must match scalar results");
                require(actual[used] == UINT32_MAX, "classification must leave the tail untouched");
            }
        }
    }
}

void index_memory_limit() {
    cppacl::TrieMatcher trie;
    const auto rule = any_rule(17, 20);
    const auto other = any_rule(91, 20);
    const query_params query{};
    trie.build(&rule, 1, wire_order);
    const auto bytes = trie.index_bytes();
    trie.build(&rule, 1, wire_order, bytes, cppacl::IndexPagePolicy::PreferHugePages);
    require(trie.index_bytes() == bytes, "index limit includes offset, transition, and result tables");

    try {
        trie.build(&other, 1, wire_order, bytes - 1, cppacl::IndexPagePolicy::PreferHugePages);
        throw std::runtime_error("index larger than the memory limit was accepted");
    } catch (const std::length_error &) {
        require(trie.match(query) && trie.match(query)->id == rule.id,
                "failed size-limited build must preserve the previous snapshot");
    }
}

void deduplicate_native_index() {
    using Type = cppacl::FieldType;
    using Rule = cppacl::AclRuleFor<2>;
    cppacl::AclConfig config{{{Type::Bitmask, 1, 0, 0, 0}, {Type::Mask, 4, 1, 1, 1}}, 4};
    const Rule rules[]{
        {17, 5, 10, {{{6, 255}, {42, 32}}}},
        {17, 5, 10, {{{17, 255}, {42, 32}}}},
        {17, 5, 30, {{{9, 255}, {42, 32}}}},
        {99, 3, 20, {{{0, 0}, {42, 32}}}},
    };
    cppacl::AclContext acl(std::size(rules), 2);
    acl.add_rules(rules, std::size(rules));
    acl.build(config);
    const auto original_bytes = acl.index_bytes();
    config.deduplication = cppacl::IndexDeduplication::Enabled;
    acl.build(config);
    require(acl.index_bytes() < original_bytes, "equivalent subtrees must share index entries");

    config.max_index_bytes = acl.index_bytes();
    config.max_build_bytes = 8192;
    acl.build(config);
    const uint8_t bytes[][5]{{6, 0, 0, 0, 42}, {17, 0, 0, 0, 42}, {9, 0, 0, 0, 42},
                             {9, 0, 0, 0, 41}};
    const std::array<uint32_t, 16> expected{99, 99, 17, 0, 99, 99, 17, 0, 17, 99, 17, 0, 0, 0, 0, 0};
    std::array<const uint8_t *, 32> keys;
    for (std::size_t i = 0; i < keys.size(); ++i) keys[i] = bytes[i % std::size(bytes)];
    for (auto algorithm : {cppacl::AclAlgorithm::Scalar, cppacl::AclAlgorithm::Automatic}) {
        std::array<uint32_t, keys.size() * 4> results{};
        acl.classify(keys.data(), results.data(), keys.size(), 4, algorithm);
        for (std::size_t i = 0; i < results.size(); ++i) {
            require(results[i] == expected[i % expected.size()],
                    "equivalent transitions must preserve category priorities and misses");
        }
    }
}

void build_pool_memory_limit() {
    constexpr std::size_t budget = 1024;
    constexpr std::size_t too_small = 128;
    const auto rule = any_rule(17, 20);
    const auto other = any_rule(91, 20);
    const query_params query{};
    cppacl::TrieMatcher trie;
    const auto pages = cppacl::IndexPagePolicy::Default;
    const auto order = cppacl::choose_field_order(&rule, 1, 0, budget);
    trie.build(&rule, 1, order, 0, pages, budget);
    const auto bytes = trie.index_bytes();
    require(bytes > budget, "the build pool budget must exclude the runtime index");
    try {
        trie.build(&other, 1, order, bytes, pages, too_small);
        throw std::runtime_error("IPv4 build accepted an insufficient build pool budget");
    } catch (const std::length_error &) {
        require(trie.match(query) && trie.match(query)->id == rule.id,
                "build pool exhaustion must preserve the previous IPv4 snapshot");
    }
    try {
        cppacl::choose_field_order(&rule, 1, 0, too_small);
        throw std::runtime_error("field order selection accepted an insufficient build pool budget");
    } catch (const std::length_error &) {
    }

    using cppacl::FieldType;
    cppacl::AclConfig config{{{FieldType::Bitmask, 1, 0, 0, 0}}};
    const cppacl::AclRuleFor<1> native_rule{17, 1, 20, {{{0, 0}}}};
    cppacl::AclContext native(1, 1);
    native.add_rules(&native_rule, 1);
    config.max_build_bytes = too_small;
    try {
        native.build(config);
        throw std::runtime_error("native build accepted an insufficient build pool budget");
    } catch (const std::length_error &) {
    }
    config.max_build_bytes = budget;
    native.build(config);
    const uint8_t key[]{6};
    const uint8_t *keys[]{key};
    uint32_t result = 0;
    native.classify(keys, &result, 1);
    require(result == native_rule.userdata, "native build must be reusable after build pool exhaustion");
}

void field_order_semantics() {
    using Field = cppacl::TupleField;
    auto exact = any_rule(42, 200);
    exact.match.src_ip_start = exact.match.src_ip_end = 0x12345678;
    exact.match.dst_ip_start = exact.match.dst_ip_end = 0x87654321;
    exact.match.src_port_start = exact.match.src_port_end = 0x1234;
    exact.match.dst_port_start = exact.match.dst_port_end = 0x4321;
    exact.match.protocol_mask = ACL_PROTO_TCP;

    const query_params key{0x12345678, 0x87654321, 0x1234, 0x4321, 6};
    cppacl::TrieMatcher trie;
    cppacl::FieldOrder order{Field::SourceIp, Field::DestinationIp,
                            Field::SourcePort, Field::DestinationPort};
    do {
        trie.build(&exact, 1, order);
        require(trie.field_order() == order, "snapshot must expose the supplied field order");
        require(trie.match(key) && trie.match(key)->id == 42, "field order must preserve a hit");
        auto miss = key;
        ++miss.src_ip;
        require(!trie.match(miss), "permuted source IP must still be checked");
        miss = key;
        ++miss.dst_ip;
        require(!trie.match(miss), "permuted destination IP must still be checked");
        miss = key;
        ++miss.src_port;
        require(!trie.match(miss), "permuted source port must still be checked");
        miss = key;
        ++miss.dst_port;
        require(!trie.match(miss), "permuted destination port must still be checked");
        const query_params batch[] = {miss, key, key, miss, key};
        const acl_rule *results[std::size(batch)]{};
        trie.classify(batch, results, std::size(batch));
        require(!results[0] && results[1] && results[2] && !results[3] && results[4],
                "permuted keys must preserve batch hits, misses and the tail");
    } while (std::next_permutation(order.begin(), order.end()));

    const auto valid_order = trie.field_order();
    auto invalid_order = valid_order;
    invalid_order[1] = invalid_order[0];
    try {
        trie.build(&exact, 1, invalid_order);
        throw std::runtime_error("duplicate tuple field accepted");
    } catch (const std::invalid_argument &) {
        require(trie.field_order() == valid_order && trie.match(key), "invalid order must keep snapshot");
    }

    auto sparse = exact;
    sparse.match.dst_ip_start = 0;
    sparse.match.dst_ip_end = UINT32_MAX;
    sparse.match.src_port_start = 0;
    sparse.match.src_port_end = UINT16_MAX;
    trie.build(&sparse, 1, wire_order);
    const auto fixed_bytes = trie.index_bytes();
    const auto picked = cppacl::choose_field_order(&sparse, 1);
    trie.build(&sparse, 1, picked);
    require(trie.index_bytes() == fixed_bytes && trie.match(key),
            "unrestricted fields should have no transitions regardless of field order");
    require(picked[0] == Field::SourceIp && picked[1] == Field::SourcePort &&
            picked[2] == Field::DestinationPort,
            "automatic selection should keep the two ports in one wire-order group");
    auto different = key;
    ++different.dst_port;
    require(!trie.match(different), "calculated layout must preserve misses");
    require(cppacl::choose_field_order(&sparse, 1) == picked, "automatic selection must be reproducible");

    const auto fallback = any_rule(7, 100);
    trie.build(&fallback, 1, wire_order);
    require(trie.index_bytes() == 8240,
            "catch-all index should contain the dense root, idle entries and match records");
    auto last_protocol = key;
    last_protocol.protocol = UINT8_MAX;
    require(trie.match(last_protocol) && trie.match(last_protocol)->id == fallback.id,
            "the last entry of a dense wildcard root must resolve to the fallback");

}

void native_schedule_ranges() {
    using Type = cppacl::FieldType;
    const cppacl::AclConfig config{{
        {Type::Bitmask, 1, 0, 0, 0},
        {Type::Range, 4, 1, 1, 1},
        {Type::Range, 4, 2, 2, 5},
    }};
    using Rule = cppacl::AclRuleFor<3>;
    const Rule rules[] = {
        {17, 1, 100, {{{6, 255}, {1320, 1439}, {10, 30}}}},
        {17, 1, 100, {{{6, 255}, {0, 120}, {10, 30}}}},
        {4, 1, 10, {{{0, 0}, {0, UINT32_MAX}, {0, UINT32_MAX}}}},
    };
    cppacl::AclContext acl(std::size(rules), 3);
    acl.add_rules(rules, std::size(rules));
    acl.build(config);

    const uint8_t keys[][9] = {
        {6, 0, 0, 5, 40, 0, 0, 0, 10},  // 22:00, first day
        {6, 0, 0, 0, 120, 0, 0, 0, 30}, // 02:00, last day
        {6, 0, 0, 5, 159, 0, 0, 0, 20}, // 23:59
        {6, 0, 0, 0, 0, 0, 0, 0, 20},   // 00:00
        {6, 0, 0, 5, 39, 0, 0, 0, 20},
        {6, 0, 0, 0, 121, 0, 0, 0, 20},
        {6, 0, 0, 5, 40, 0, 0, 0, 31},
        {17, 0, 0, 5, 40, 0, 0, 0, 20},
    };
    std::array<const uint8_t *, std::size(keys)> data{};
    for (std::size_t i = 0; i < data.size(); ++i) data[i] = keys[i];
    std::array<uint32_t, data.size()> results{};
    acl.classify(data.data(), results.data(), data.size());
    require(results == decltype(results){17, 17, 17, 17, 4, 4, 4, 4},
            "generic ranges must combine schedule windows with other fields");
}

void native_signed_byte_ranges() {
    using Type = cppacl::FieldType;
    using Algorithm = cppacl::AclAlgorithm;
    std::array<std::array<uint8_t, 5>, 256> keys{};
    std::array<const uint8_t *, keys.size()> data{};
    for (unsigned byte = 0; byte < keys.size(); ++byte) {
        keys[byte] = {6, 0, 0, 0, static_cast<uint8_t>(byte)};
        data[byte] = keys[byte].data();
    }
    const auto check = [&](Type type, cppacl::FieldValue field, auto matches) {
        const cppacl::AclConfig config{{{Type::Bitmask, 1, 0, 0, 0}, {type, 4, 1, 1, 1}}, 3};
        const cppacl::AclRuleFor<2> rule{17, 5, 1, {{{6, 255}, field}}};
        cppacl::AclContext acl(1, 2);
        acl.add_rules(&rule, 1);
        acl.build(config);
        std::array<std::array<uint32_t, 4>, keys.size()> expected{};
        for (unsigned byte = 0; byte < keys.size(); ++byte) {
            if (matches(byte)) expected[byte] = {17, 0, 17, 0};
        }
        for (const auto algorithm : {Algorithm::Scalar, Algorithm::Automatic}) {
            std::array<uint32_t, keys.size() * 4> results{};
            acl.classify(data.data(), results.data(), keys.size(), 4, algorithm);
            for (unsigned byte = 0; byte < keys.size(); ++byte) {
                require(std::equal(expected[byte].begin(), expected[byte].end(), results.begin() + byte * 4),
                        "signed QRANGE boundaries must preserve hits, misses and all result categories");
            }
        }
    };
    check(Type::Range, {0x70, 0x9f}, [](unsigned byte) { return byte >= 0x70 && byte <= 0x9f; });
    check(Type::Bitmask, {0, 0x40}, [](unsigned byte) { return (byte & 0x40) == 0; });
}

void native_scalar_categories() {
    using Type = cppacl::FieldType;
    const cppacl::AclConfig config{{
        {Type::Bitmask, 1, 2, 0, 2},
        {Type::Range, 2, 3, 1, 4},
        {Type::Bitmask, 2, 0, 1, 6},
        {Type::Mask, 8, 1, 2, 8},
    }, 3};

    cppacl::AclRuleFor<4> a{};
    a.userdata = 11;
    a.priority = 80;
    a.category_mask = 5;
    a.fields[2] = {6, 255};
    a.fields[3] = {255, 257};
    a.fields[0] = {0x1200, 0xff00};
    a.fields[1] = {UINT64_C(0x123456789abcdef0), 36};
    auto b = a;
    b.userdata = 22;
    b.priority = 90;
    b.category_mask = 3;
    const cppacl::AclRuleFor<4> rules[]{a, b};

    cppacl::AclContext acl(2, 4, cppacl::acl_socket_any);
    acl.add_rules(rules, std::size(rules));
    acl.build(config);
    const std::array<uint8_t, 16> hit{
        0, 0, 6, 0, 1, 0, 0x12, 0x34, 0x12, 0x34, 0x56, 0x78, 0x9f, 0, 0, 0};
    auto wrong_prefix = hit;
    wrong_prefix[12] = 0x8f;
    auto out_of_range = hit;
    out_of_range[5] = 2;
    auto wrong_bits = hit;
    wrong_bits[6] = 0x13;
    const uint8_t *keys[]{hit.data(), wrong_prefix.data(), out_of_range.data(), wrong_bits.data(), hit.data()};
    uint32_t results[20];
    acl.classify(keys, results, std::size(keys), 4);
    const uint32_t expected[]{22, 22, 11, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 22, 22, 11, 0};
    require(std::equal(std::begin(results), std::end(results), std::begin(expected)),
            "network-order keys, 64-bit prefix and category priorities");
    uint32_t result;
    acl.reset_rules();
    acl.classify(keys, &result, 1);
    require(result == 22, "reset rules preserves the built index");
    try {
        acl.build(config);
        throw std::runtime_error("build without active rules succeeded");
    } catch (const std::invalid_argument &) {
        acl.classify(nullptr, &result, 1);
        require(result == 0 && acl.trie_count() == 0, "empty build clears the old index");
    }
}

void native_wide_range() {
    using Type = cppacl::FieldType;
    const cppacl::AclConfig config{{
        {Type::Bitmask, 1, 0, 0, 0},
        {Type::Range, 8, 1, 1, 1},
    }};
    cppacl::AclRuleFor<2> rule{};
    rule.userdata = 7;
    rule.priority = 1;
    rule.category_mask = 1;
    rule.fields[1] = {1, UINT64_MAX - 4096};
    cppacl::AclContext acl(1, 2);
    acl.add_rules(&rule, 1);
    acl.build(config);
    alignas(uint32_t) std::array<uint8_t, 9> key{}; // Both four-byte groups start unaligned.
    const auto *data = key.data();
    uint32_t match;
    acl.classify(&data, &match, 1);
    require(match == 0, "64-bit range lower boundary");
    key[8] = 1;
    acl.classify(&data, &match, 1);
    require(match == 7, "64-bit range includes its low endpoint");
    key.fill(255);
    key[7] = 0xef;
    acl.classify(&data, &match, 1);
    require(match == 7, "64-bit range includes its high endpoint");
    key[7] = 0xf0;
    key[8] = 0;
    acl.classify(&data, &match, 1);
    require(match == 0, "64-bit range excludes the next value");

    // The v25.11 double computation rounds this width to 100 percent.
    acl.reset_rules();
    rule.fields[1] = {1, UINT64_MAX - 1};
    acl.add_rules(&rule, 1);
    acl.build(config);
    key.fill(0);
    acl.classify(&data, &match, 1);
    require(match == 7, "v25.11 prunes an input group whose range rounds to 100 percent");
    key.fill(255);
    acl.classify(&data, &match, 1);
    require(match == 7, "pruned 64-bit group also covers the highest input");
}

void native_wide_prefix() {
    using Type = cppacl::FieldType;
    const cppacl::FieldDef protocol{Type::Bitmask, 1, 0, 0, 0};
    const cppacl::FieldDef prefix{Type::Mask, 8, 1, 1, 1};
    const cppacl::AclConfig wide_config{{protocol, prefix, {Type::Mask, 4, 2, 2, 9}}};
    const cppacl::AclConfig split_config{{protocol, {Type::Mask, 4, 1, 1, 1},
                                        {Type::Mask, 4, 2, 2, 5}, {Type::Mask, 4, 3, 3, 9}}};
    constexpr uint64_t address = 0xabcdef0198765432ULL;
    std::array<cppacl::AclRuleFor<3>, 3> rules{{
        {11, 1, 10, {{{6, 255}, {address, 32}, {1, 32}}}},
        {33, 2, 20, {{{6, 255}, {address, 33}, {1, 32}}}},
        {44, 2, 30, {{{6, 255}, {address, 64}, {1, 32}}}},
    }};
    const cppacl::AclRuleFor<4> split_rule{11, 1, 10, {{{6, 255}, {address >> 32, 32}, {0, 0}, {1, 32}}}};
    cppacl::AclContext wide(rules.size(), 3);
    cppacl::AclContext split(1, 4);
    wide.add_rules(rules.data(), rules.size());
    split.add_rules(&split_rule, 1);
    wide.build(wide_config);
    split.build(split_config);
    require(wide.index_bytes() == split.index_bytes(), "a wildcard prefix suffix must prune like an explicit group");

    const uint8_t exact[]{6, 0xab, 0xcd, 0xef, 1, 0x98, 0x76, 0x54, 0x32, 0, 0, 0, 1};
    const uint8_t longer[]{6, 0xab, 0xcd, 0xef, 1, 0x80, 0, 0, 0, 0, 0, 0, 1};
    const uint8_t shorter[]{6, 0xab, 0xcd, 0xef, 1, 0x7f, 255, 255, 255, 0, 0, 0, 1};
    const uint8_t wrong_group[]{6, 0xab, 0xcd, 0xef, 1, 0x98, 0x76, 0x54, 0x32, 0, 0, 0, 2};
    const uint8_t wrong_prefix[]{6, 0xab, 0xcd, 0xef, 2};
    const uint8_t *keys[]{exact, longer, shorter, wrong_group, wrong_prefix};
    std::array<uint32_t, std::size(keys)> results{};
    wide.classify(keys, results.data(), results.size());
    require(results == std::array<uint32_t, 5>{11, 11, 11, 0, 0},
            "a pruned suffix must preserve offsets for following groups");

    wide.reset_rules();
    for (auto &rule : rules) rule.category_mask = 1;
    wide.add_rules(rules.data(), rules.size());
    wide.build(wide_config);
    wide.classify(keys, results.data(), results.size());
    require(results == std::array<uint32_t, 5>{44, 33, 11, 0, 0},
            "longer prefixes must keep the suffix and respect priority");

    const cppacl::AclRuleFor<2> short_rule{11, 1, 10, {{{6, 255}, {address, 32}}}};
    cppacl::AclContext short_key(1, 2);
    short_key.add_rules(&short_rule, 1);
    short_key.build({{protocol, prefix}});
    const uint8_t high_word[]{6, 0xab, 0xcd, 0xef, 1};
    const uint8_t *data = high_word;
    short_key.classify(&data, results.data(), 1);
    require(results[0] == 11, "a pruned final suffix must never be read");
}

void native_vector_batches() {
    using Algorithm = cppacl::AclAlgorithm;
    using Type = cppacl::FieldType;
    const cppacl::AclConfig config{{{Type::Bitmask, 1, 0, 0, 0}, {Type::Range, 8, 1, 1, 1}}};
    const cppacl::AclRuleFor<2> rule{91, 1, 5, {{{6, 255}, {128, 257}}}};
    cppacl::AclContext acl(1, 2);
    acl.add_rules(&rule, 1);
    acl.build(config);

    alignas(uint32_t) const uint8_t hit[]{6, 0, 0, 0, 0, 0, 0, 1, 1};
    alignas(uint32_t) const uint8_t late_miss[]{6, 0, 0, 0, 0, 0, 0, 1, 2};
    const uint8_t group_miss[]{6, 128, 1, 255, 0};
    const uint8_t early_miss = 17;
    const uint8_t *const patterns[]{hit, &early_miss, group_miss, late_miss};
    std::array<const uint8_t *, 549> keys;
    for (unsigned i = 0; i < keys.size(); ++i) {
        keys[i] = patterns[i % std::size(patterns)];
    }
    for (const auto algorithm : {Algorithm::Scalar, Algorithm::Sse, Algorithm::SseRefill, Algorithm::Avx2,
                                 Algorithm::Avx2Refill, Algorithm::Avx512X16, Algorithm::Avx512,
                                 Algorithm::Avx512Idle, Algorithm::Avx512X16Idle, Algorithm::Avx512X32Pair,
                                 Algorithm::Avx512X32QwordGather,
                                 Algorithm::Avx512Refill, Algorithm::Automatic, static_cast<Algorithm>(UINT8_MAX)}) {
        for (const unsigned count : {3, 4, 7, 8, 15, 16, 17, 24, 31, 32, 33, 47, 64, 255, 256, 257, 549}) {
            std::array<uint32_t, 550> results;
            results.fill(UINT32_MAX);
            acl.classify(keys.data(), results.data(), count, 1, algorithm);
            for (unsigned i = 0; i < count; ++i) {
                require(results[i] == (keys[i] == hit ? 91u : 0u), "vector batch changed a scalar classification");
            }
            require(results[count] == UINT32_MAX, "vector tail wrote beyond the last key");
        }
        for (const unsigned categories : {4, 8, 12, 16}) {
            std::vector<uint32_t> results(keys.size() * categories + 1, UINT32_MAX);
            acl.classify(keys.data(), results.data(), keys.size(), categories, algorithm);
            for (unsigned i = 0; i < keys.size(); ++i) {
                const auto first = results.begin() + i * categories;
                require(first[0] == (keys[i] == hit ? 91u : 0u) &&
                        std::all_of(first + 1, first + categories, [](uint32_t value) { return value == 0; }),
                        "single-category indexes must pad additional result categories with zero");
            }
            require(results.back() == UINT32_MAX, "category padding wrote beyond the last key");
        }
    }
}

void native_refill_offsets() {
    using Algorithm = cppacl::AclAlgorithm;
    using Type = cppacl::FieldType;
    const cppacl::AclConfig config{{{Type::Bitmask, 1, 0, 0, 0}, {Type::Mask, 4, 1, 1, 9},
                                    {Type::Mask, 4, 2, 2, 1}}};
    std::array<cppacl::AclRuleFor<3>, 16> rules;
    for (unsigned i = 0; i < rules.size(); ++i) {
        rules[i] = {i + 1, 1, 1, {{{6, 255}, {20 + i, 32}, {100 + i, 32}}}};
    }
    cppacl::AclContext acl(rules.size(), 3);
    acl.add_rules(rules.data(), rules.size());
    acl.build(config);

    const uint8_t early_miss[]{17, 0, 0, 0};
    std::array<std::array<uint8_t, 13>, 265> wire{};
    std::array<const uint8_t *, wire.size()> keys;
    std::array<uint32_t, wire.size()> expected;
    for (unsigned i = 0; i < keys.size(); ++i) {
        const auto tag = (7 * i + i / 5) % rules.size();
        const bool root_miss = i % 7 == 0;
        const bool first_group_miss = i % 5 == 0;
        const bool second_group_miss = i % 11 == 0;
        wire[i][0] = 6;
        wire[i][12] = first_group_miss ? 255 : uint8_t(20 + tag);
        wire[i][4] = second_group_miss ? 255 : uint8_t(100 + tag);
        keys[i] = root_miss ? early_miss : wire[i].data();
        expected[i] = root_miss || first_group_miss || second_group_miss ? 0 : uint32_t(tag + 1);
    }

    // A miss in the first group restarts its slot at offset 9 while another slot reads offset 1.
    for (auto algorithm : {Algorithm::Avx512X16, Algorithm::Avx512, Algorithm::Avx512X16Idle,
                           Algorithm::Avx512Idle, Algorithm::Avx512X32Pair, Algorithm::Avx512X32FirstGather,
                           Algorithm::Avx512X32QwordGather}) {
        for (unsigned count : {16, 17, 32, 33, 63, 64, 65, 255, 256, 257, 265}) {
            std::array<uint32_t, keys.size() + 1> actual;
            actual.fill(UINT32_MAX);
            acl.classify(keys.data(), actual.data(), count, 1, algorithm);
            require(std::equal(actual.begin(), actual.begin() + count, expected.begin()),
                    "refilled vector slots must read their own group offsets");
            require(actual[count] == UINT32_MAX, "refilled vector slots must leave the result tail untouched");
        }
    }
}

class RecordingResource : public std::pmr::memory_resource {
public:
    const std::byte *last_block = nullptr;
    std::size_t last_bytes = 0;
    std::size_t last_alignment = 0;
    unsigned outstanding = 0;
    unsigned char fill_byte = 0xa5;

private:
    void *do_allocate(std::size_t bytes, std::size_t alignment) override {
        auto *block = std::pmr::new_delete_resource()->allocate(bytes, alignment);
        std::memset(block, fill_byte, bytes);
        ++outstanding;
        last_block = static_cast<const std::byte *>(block);
        last_bytes = bytes;
        last_alignment = alignment;
        return block;
    }

    void do_deallocate(void *block, std::size_t bytes, std::size_t alignment) override {
        --outstanding;
        std::pmr::new_delete_resource()->deallocate(block, bytes, alignment);
    }

    bool do_is_equal(const std::pmr::memory_resource &other) const noexcept override {
        return this == &other;
    }
};

void native_index_initializes_dirty_memory() {
    using Type = cppacl::FieldType;
    cppacl::AclConfig config{{{Type::Bitmask, 1, 0, 0, 0}, {Type::Mask, 4, 1, 1, 1}}};
    const cppacl::AclRuleFor<2> rule{41, 5, 17, {{{6, 255}, {0x01020304, 32}}}};
    const uint8_t hit[]{6, 1, 2, 3, 4};
    const uint8_t miss = 17;
    const uint8_t *keys[]{hit, &miss};

    RecordingResource memory;
    cppacl::AclContext acl(1, 2, &memory);
    acl.add_rules(&rule, 1);
    for (const unsigned categories : {1u, 3u}) {
        config.categories = categories;
        memory.fill_byte = 0xa5;
        acl.build(config);
        const std::vector<std::byte> expected(memory.last_block, memory.last_block + memory.last_bytes);
        memory.fill_byte = 0x5a;
        acl.build(config);
        require(memory.last_bytes == expected.size() &&
                    std::equal(expected.begin(), expected.end(), memory.last_block),
                "the entire runtime index must be independent of previous allocation contents");

        if (categories == 1) {
            std::array<uint32_t, 2> results;
            acl.classify(keys, results.data(), std::size(keys), 1);
            require(results == std::array<uint32_t, 2>{41, 0},
                    "compact results must initialize hits and misses");
        } else {
            std::array<uint32_t, 8> results;
            acl.classify(keys, results.data(), std::size(keys), 4);
            require(results == std::array<uint32_t, 8>{41, 0, 41, 0, 0, 0, 0, 0},
                    "full results must initialize misses and unused categories");
        }
    }
}

void compact_native_rules_and_wire_offsets() {
    using Type = cppacl::FieldType;
    using CompactRule = cppacl::AclRuleFor<5>;
    const cppacl::AclConfig config{{
        {Type::Bitmask, 1, 0, 0, 0},
        {Type::Mask, 4, 2, 2, 7},
        {Type::Range, 2, 3, 3, 11},
        {Type::Range, 2, 4, 3, 13},
        {Type::Mask, 4, 1, 1, 3},
    }};
    static_assert(offsetof(CompactRule, category_mask) == 0);
    static_assert(offsetof(CompactRule, priority) == 4);
    static_assert(offsetof(CompactRule, userdata) == 8);
    static_assert(sizeof(CompactRule) == offsetof(CompactRule, fields) + 5 * sizeof(cppacl::FieldValue));
    static_assert(sizeof(cppacl::FieldDef) == 8 && offsetof(cppacl::FieldDef, offset) == 4);
    CompactRule rule{41, 1, 17};
    rule.fields = {{{6, 255}, {0xc0000200, 24}, {0xc6336401, 32}, {255, 257}, {443, 443}}};
    try {
        cppacl::AclContext invalid_socket(1, 5, -2);
        throw std::runtime_error("invalid socket ID accepted");
    } catch (const std::invalid_argument &) {
    }
    RecordingResource memory;
    {
        cppacl::AclContext acl(1, 5, &memory);
        acl.add_rules(&rule, 1);
        require(memory.last_bytes > sizeof(rule) && memory.last_alignment == 64 && memory.outstanding == 1,
                "context and compact rule must share one aligned allocation");
        require(std::memcmp(memory.last_block + memory.last_bytes - sizeof(rule), &rule, sizeof(rule)) == 0,
                "the fixed-capacity rule follows the context header");
        const uint8_t packet[]{
            0x45, 0, 0, 24, 0, 0, 0, 0, 64, 6, 0, 0, 192, 0, 2, 8, 198, 51, 100, 1, 1, 0, 1, 187
        };
        const uint8_t *keys[]{packet + 9};
        uint32_t result = 0;
        acl.build(config);
        require(memory.last_alignment == 64 && memory.last_bytes == acl.index_bytes() && memory.outstanding == 2,
                "runtime table must be one allocation from the supplied resource");
        acl.classify(keys, &result, 1);
        require(result == 41, "ACL must read directly from the IPv4 protocol byte");
        try {
            acl.add_rules(&rule, 1);
            throw std::runtime_error("fixed-capacity context accepted an extra rule");
        } catch (const std::length_error &) {
        }
        acl.reset_rules();
        const cppacl::AclRule wide{42, 1, 18};
        try {
            acl.add_rules(&wide, 1);
            throw std::runtime_error("configured context accepted a different rule width");
        } catch (const std::invalid_argument &) {
        }
        auto replacement = rule;
        replacement.userdata = 42;
        acl.add_rules(&replacement, 1);
        auto group_start_offsets = config;
        group_start_offsets.fields[3].offset = 0;
        group_start_offsets.index_pages = cppacl::IndexPagePolicy::PreferHugePages;
        acl.build(group_start_offsets);
        require(memory.last_bytes == acl.index_bytes() && memory.outstanding == 2,
                "an index smaller than a huge page still uses the supplied resource");
        acl.classify(keys, &result, 1);
        require(result == 42, "reset reuses capacity and reads both ports from the group start offset");
        acl.reset();
        require(memory.outstanding == 1 && acl.index_bytes() == 0,
                "reset releases the runtime index and keeps the context and rules block");
    }
    require(memory.outstanding == 0, "destroy the context through its configured resource");
}

} // namespace

int main() {
    try {
        rule_semantics();
        overlapping_protocol_edges();
        batch_across_tries();
        index_memory_limit();
        deduplicate_native_index();
        build_pool_memory_limit();
        field_order_semantics();
        native_schedule_ranges();
        native_signed_byte_ranges();
        native_scalar_categories();
        native_wide_range();
        native_wide_prefix();
        native_vector_batches();
        native_refill_offsets();
        native_index_initializes_dirty_memory();
        compact_native_rules_and_wire_offsets();
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
