#include "trie_matcher.h"
#include "acl_internal.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <stdexcept>

namespace cppacl {
namespace {

constexpr FieldOrder default_order{
    TupleField::SourceIp, TupleField::DestinationIp, TupleField::SourcePort, TupleField::DestinationPort
};
constexpr std::array<unsigned, 4> field_widths{4, 4, 2, 2};
constexpr std::array<uint32_t, 4> wire_offsets{3, 7, 11, 13};
constexpr unsigned reversed_ports_offset = 15;
using WireKey = std::array<uint8_t, reversed_ports_offset + 4>;

struct Range {
    uint64_t first;
    uint64_t last;
};

std::array<Range, 4> tuple_ranges(const acl_rule &rule) {
    const auto &match = rule.match;
    return {{{match.src_ip_start, match.src_ip_end}, {match.dst_ip_start, match.dst_ip_end},
             {match.src_port_start, match.src_port_end}, {match.dst_port_start, match.dst_port_end}}};
}

void store_value(uint8_t *out, uint32_t value, unsigned size) {
    for (unsigned i = size; i > 0; --i) {
        out[i - 1] = static_cast<uint8_t>(value);
        value >>= 8;
    }
}

bool reversed_ports(const FieldOrder &order) {
    for (std::size_t i = 1; i < order.size(); ++i) {
        if (order[i - 1] == TupleField::DestinationPort && order[i] == TupleField::SourcePort) {
            return true;
        }
    }
    return false;
}

// Offsets are relative to the protocol byte of a 20-byte IPv4 header.
WireKey pack(const query_params &query, bool reverse_ports) {
    WireKey key{};
    key[0] = query.protocol;
    store_value(key.data() + wire_offsets[0], query.src_ip, 4);
    store_value(key.data() + wire_offsets[1], query.dst_ip, 4);
    store_value(key.data() + wire_offsets[2], query.src_port, 2);
    store_value(key.data() + wire_offsets[3], query.dst_port, 2);
    if (reverse_ports) {
        store_value(key.data() + reversed_ports_offset, query.dst_port, 2);
        store_value(key.data() + reversed_ports_offset + 2, query.src_port, 2);
    }
    return key;
}

detail::Layout make_layout(const FieldOrder &order) {
    unsigned seen = 0;
    for (const auto field : order) {
        const auto i = static_cast<unsigned>(field);
        if (i >= order.size() || (seen & (1u << i))) {
            throw std::invalid_argument("ACL field order must contain each tuple field once");
        }
        seen |= 1u << i;
    }

    detail::Layout layout;
    for (std::size_t i = 0; i < order.size(); ++i) {
        const auto first = static_cast<uint8_t>(order[i]);
        detail::InputGroup group{wire_offsets[first], 4, 1, {first}};
        if (first >= 2 && i + 1 < order.size()) {
            const auto second = static_cast<uint8_t>(order[i + 1]);
            if (second >= 2) {
                if (first == static_cast<uint8_t>(TupleField::DestinationPort)) {
                    group.offset = reversed_ports_offset;
                }
                group.fields[1] = second;
                group.field_count = 2;
                ++i;
            }
        }
        layout.groups.push_back(group);
    }
    return layout;
}

detail::Rule make_rule(const acl_rule &rule, uint32_t index, int32_t priority) {
    detail::Rule out;
    out.priority = priority;
    out.userdata = index + 1;
    for (unsigned byte = 0; byte < 256; ++byte) {
        if (proto_mask_test(&rule.match.protocol_mask, byte)) out.first.set(byte);
    }
    const auto ranges = tuple_ranges(rule);
    for (unsigned field = 0; field < ranges.size(); ++field) {
        const auto range = ranges[field];
        if (range.first > range.last) throw std::invalid_argument("reversed ACL address or port range");
        const auto span = range.last - range.first;
        if (field < 2 && (span & (span + 1)) == 0 && (range.first & span) == 0) {
            out.fields.push_back(detail::make_field(FieldType::Mask, 4, range.first,
                32 - __builtin_popcountll(span)));
        } else {
            out.fields.push_back(detail::make_field(FieldType::Range, field_widths[field],
                                                   range.first, range.last));
        }
    }
    return out;
}

uint32_t probe_value(Range range, unsigned variation) {
    if (variation == 0) return range.first;
    if (variation == 1) return range.last;
    return range.first + (range.last - range.first) / 2;
}

std::vector<query_params> make_probes(const acl_rule *rules,
                                     const std::vector<uint32_t> &sample) {
    std::vector<query_params> probes;
    probes.reserve(sample.size() * 4);
    for (std::size_t i = 0; i < sample.size(); ++i) {
        const auto &rule = rules[sample[i]];
        const auto ranges = tuple_ranges(rule);
        unsigned first_protocol = 0;
        unsigned last_protocol = 255;
        while (!proto_mask_test(&rule.match.protocol_mask, first_protocol)) ++first_protocol;
        while (!proto_mask_test(&rule.match.protocol_mask, last_protocol)) --last_protocol;
        for (unsigned variation = 0; variation < 3; ++variation) {
            query_params query{};
            query.src_ip = probe_value(ranges[0], variation);
            query.dst_ip = probe_value(ranges[1], variation);
            query.src_port = probe_value(ranges[2], variation);
            query.dst_port = probe_value(ranges[3], variation);
            query.protocol = variation == 1 ? last_protocol : first_protocol;
            probes.push_back(query);
        }

        // Cross one boundary to exercise queries that can fall through to a
        // lower priority rule or miss, using the same probes for all orders.
        auto outside = probes.back();
        for (unsigned step = 0; step < ranges.size(); ++step) {
            const auto field = (i + step) % ranges.size();
            const auto range = ranges[field];
            const auto maximum = field_widths[field] == 4 ? UINT32_MAX : UINT16_MAX;
            if (range.first == 0 && range.last == maximum) continue;
            const auto value = range.first ? range.first - 1 : range.last + 1;
            switch (static_cast<TupleField>(field)) {
                case TupleField::SourceIp: outside.src_ip = value; break;
                case TupleField::DestinationIp: outside.dst_ip = value; break;
                case TupleField::SourcePort: outside.src_port = value; break;
                case TupleField::DestinationPort: outside.dst_port = value; break;
            }
            probes.push_back(outside);
            break;
        }
    }
    return probes;
}


struct Input {
    std::vector<detail::Rule> rules;
    std::vector<uint32_t> active;

    Input(const acl_rule *source, std::size_t count) {
        std::vector<uint32_t> rank(count);
        std::iota(rank.begin(), rank.end(), uint32_t{0});
        std::stable_sort(rank.begin(), rank.end(), [&](uint32_t a, uint32_t b) {
            if (source[a].priority != source[b].priority) return source[a].priority > source[b].priority;
            return source[a].id < source[b].id;
        });
        std::vector<int32_t> priority(count);
        for (std::size_t i = 0; i < rank.size(); ++i) priority[rank[i]] = static_cast<int32_t>(rank.size() - i);

        rules.reserve(count);
        for (std::size_t i = 0; i < count; ++i) {
            auto compiled = make_rule(source[i], i, priority[i]);
            if (!compiled.first.empty()) active.push_back(i);
            rules.push_back(std::move(compiled));
        }
    }

    std::vector<const detail::Rule *> select(const std::vector<uint32_t> &indices) const {
        std::vector<const detail::Rule *> selected;
        selected.reserve(indices.size());
        for (auto i : indices) selected.push_back(&rules[i]);
        return selected;
    }

    double score(const FieldOrder &order, const std::vector<uint32_t> &indices,
                 const std::vector<const uint8_t *> &probes, std::size_t max_index_bytes,
                 std::size_t max_build_bytes, IndexDeduplication deduplication) const {
        return detail::score_index(make_layout(order), select(indices), probes, max_index_bytes,
                                   max_build_bytes, deduplication);
    }
};

void validate_rules(const acl_rule *rules, std::size_t count) {
    if (count > INT32_MAX) throw std::length_error("too many ACL rules");
    if (count && !rules) throw std::invalid_argument("missing ACL rules");
}

} // namespace

FieldOrder choose_field_order(const acl_rule *rules, std::size_t count, std::size_t max_index_bytes) {
    return choose_field_order(rules, count, max_index_bytes, 0);
}

FieldOrder choose_field_order(const acl_rule *rules, std::size_t count, std::size_t max_index_bytes,
                             std::size_t max_build_bytes) {
    return choose_field_order(rules, count, max_index_bytes, max_build_bytes, IndexDeduplication::Disabled);
}

FieldOrder choose_field_order(const acl_rule *rules, std::size_t count, std::size_t max_index_bytes,
                             std::size_t max_build_bytes, IndexDeduplication deduplication) {
    validate_rules(rules, count);
    const Input input(rules, count);
    constexpr unsigned sample_limit = 256;
    constexpr unsigned finalist_count = 3;
    std::array<bool, 4> constrained{};
    for (auto i : input.active) {
        for (unsigned j = 0; j < constrained.size(); ++j) {
            constrained[j] |= input.rules[i].fields[j].wildness < 100;
        }
    }
    // The source and destination ports are one four-byte group on the wire.
    std::array groups{TupleField::SourceIp, TupleField::DestinationIp, TupleField::SourcePort};
    const auto end = std::stable_partition(groups.begin(), groups.end(), [&](TupleField field) {
        const auto i = static_cast<unsigned>(field);
        return constrained[i] || (field == TupleField::SourcePort && constrained[static_cast<unsigned>(TupleField::DestinationPort)]);
    });
    const auto expand = [&] {
        FieldOrder fields;
        auto out = fields.begin();
        for (const auto group : groups) {
            *out++ = group;
            if (group == TupleField::SourcePort) *out++ = TupleField::DestinationPort;
        }
        return fields;
    };
    if (end - groups.begin() <= 1) {
        const auto order = expand();
        if (max_index_bytes || max_build_bytes) {
            input.score(order, input.active, {}, max_index_bytes, max_build_bytes, deduplication);
        }
        return order;
    }
    auto sample = input.active;
    if (sample.size() > sample_limit) {
        for (unsigned i = 0; i < sample_limit; ++i) {
            sample[i] = input.active[uint64_t{i} * (input.active.size() - 1) / (sample_limit - 1)];
        }
        sample.resize(sample_limit);
    }
    const auto probes = make_probes(rules, sample);
    std::vector<WireKey> keys;
    keys.reserve(probes.size());
    for (const auto &probe : probes) keys.push_back(pack(probe, false));
    std::vector<const uint8_t *> pointers;
    pointers.reserve(keys.size());
    for (const auto &key : keys) pointers.push_back(key.data());

    struct Candidate {
        FieldOrder order;
        double cost;
    };
    std::vector<Candidate> candidates;
    FieldOrder order = default_order;
    double best_cost = std::numeric_limits<double>::infinity();
    const auto consider = [&](const FieldOrder &current, double cost) {
        if (cost < best_cost) {
            best_cost = cost;
            order = current;
        }
    };

    const bool full_sample = sample.size() == input.active.size();
    do {
        const auto trial = expand();
        try {
            const auto cost = input.score(trial, sample, pointers, full_sample ? max_index_bytes : 0,
                                          max_build_bytes, deduplication);
            if (full_sample) consider(trial, cost);
            else candidates.push_back({trial, cost});
        } catch (const std::length_error &) {
            // A sample can exceed the build budget even when its full rule set fits.
            if (!full_sample && max_build_bytes) candidates.push_back({trial, std::numeric_limits<double>::infinity()});
        }
    } while (std::next_permutation(groups.begin(), end));

    std::stable_sort(candidates.begin(), candidates.end(),
        [](const Candidate &a, const Candidate &b) { return a.cost < b.cost; });
    std::array<bool, 4> leading{};
    unsigned evaluated = 0;
    for (const auto &candidate : candidates) {
        const auto lead = static_cast<unsigned>(candidate.order.front());
        if (evaluated >= finalist_count) {
            if (std::count(leading.begin(), leading.end(), true) > 1) break;
            if (leading[lead]) continue;
        }
        try {
            const auto cost = input.score(candidate.order, input.active, pointers, max_index_bytes,
                                          max_build_bytes, deduplication);
            consider(candidate.order, cost);
            leading[lead] = true;
            ++evaluated;
        } catch (const std::length_error &) {
            // Try a different field order under the same limits.
        }
    }
    if (!std::isfinite(best_cost)) throw std::length_error("no feasible ACL field order within memory limits");
    return order;
}

struct TrieMatcher::Snapshot {
    FieldOrder order = default_order;
    bool reverse_ports = false;
    std::vector<acl_rule> rules;
    detail::RuntimeIndex index;
    const detail::VectorClassifier default_classifier = detail::select_vector_classifier(AclAlgorithm::Automatic);
};

TrieMatcher::TrieMatcher() = default;
TrieMatcher::~TrieMatcher() = default;

void TrieMatcher::build(const acl_rule *rules, std::size_t count, const FieldOrder &order,
                        std::size_t max_index_bytes) {
    build(rules, count, order, max_index_bytes, IndexPagePolicy::Default);
}

void TrieMatcher::build(const acl_rule *rules, std::size_t count, const FieldOrder &order,
                        std::size_t max_index_bytes, IndexPagePolicy pages) {
    build(rules, count, order, max_index_bytes, pages, 0);
}

void TrieMatcher::build(const acl_rule *rules, std::size_t count, const FieldOrder &order,
                        std::size_t max_index_bytes, IndexPagePolicy pages, std::size_t max_build_bytes) {
    build(rules, count, order, max_index_bytes, pages, max_build_bytes, IndexDeduplication::Disabled);
}

void TrieMatcher::build(const acl_rule *rules, std::size_t count, const FieldOrder &order,
                        std::size_t max_index_bytes, IndexPagePolicy pages, std::size_t max_build_bytes,
                        IndexDeduplication deduplication) {
    validate_rules(rules, count);
    auto next = std::make_unique<Snapshot>();
    if (count) next->rules.assign(rules, rules + count);

    const Input input(next->rules.data(), next->rules.size());
    next->order = order;
    next->index = detail::build_index(make_layout(order), input.select(input.active), 1,
                                     max_index_bytes, pages, max_build_bytes, deduplication);
    next->reverse_ports = reversed_ports(next->order);
    snapshot_ = std::move(next);
}

const acl_rule *TrieMatcher::match(const query_params &query) const {
    if (!trie_count()) return nullptr;
    const auto key = pack(query, snapshot_->reverse_ports);
    const auto *data = key.data();
    uint32_t result;
    snapshot_->index.classify(&data, &result, 1, 1, nullptr);
    return result ? &snapshot_->rules[result - 1] : nullptr;
}

template <std::size_t Batch>
void TrieMatcher::classify_batches(const query_params *queries, const acl_rule **results, std::size_t count) const {
    if (!count) return;
    if (!trie_count()) {
        std::fill_n(results, count, nullptr);
        return;
    }
    WireKey keys[Batch];
    const uint8_t *data[Batch];
    uint32_t matches[Batch];
    for (std::size_t first = 0; first < count;) {
        const auto batch = std::min(Batch, count - first);
        for (std::size_t i = 0; i < batch; ++i) {
            keys[i] = pack(queries[first + i], snapshot_->reverse_ports);
            data[i] = keys[i].data();
        }
        snapshot_->index.classify(data, matches, batch, 1, snapshot_->default_classifier);
        for (std::size_t i = 0; i < batch; ++i) {
            const auto result = matches[i];
            results[first + i] = result ? &snapshot_->rules[result - 1] : nullptr;
        }
        first += batch;
    }
}

void TrieMatcher::classify(const query_params *queries, const acl_rule **results, std::size_t count) const {
    classify_batches<64>(queries, results, count);
}

void TrieMatcher::classify(const query_params *queries, const acl_rule **results,
                           std::size_t count, std::size_t batch_size) const {
    switch (batch_size) {
        case 64: classify(queries, results, count); return;
        case 128: classify_batches<128>(queries, results, count); return;
        case 256: classify_batches<256>(queries, results, count); return;
        default: throw std::invalid_argument("IPv4 batch size must be 64, 128 or 256");
    }
}

FieldOrder TrieMatcher::field_order() const {
    return snapshot_ ? snapshot_->order : default_order;
}

std::size_t TrieMatcher::trie_count() const { return snapshot_ ? snapshot_->index.trie_count : 0; }
std::size_t TrieMatcher::index_bytes() const { return snapshot_ ? snapshot_->index.bytes : 0; }

} // namespace cppacl
