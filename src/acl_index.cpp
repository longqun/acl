/*
 * Portions based on DPDK ACL v25.11.
 * Copyright (c) 2010-2014 Intel Corporation. BSD-3-Clause, see LICENSE.
 */
#include "acl_internal.h"

#include <algorithm>
#include <limits>
#include <new>
#include <stdexcept>
#include <unordered_map>

namespace cppacl::detail {
namespace {

constexpr unsigned dfa_group = 64;
constexpr unsigned qrange_limit = 5;
constexpr unsigned sign_bit = alphabet_size / 2;
constexpr std::size_t match_alignment = 16;

using DenseTransitions = std::array<Transition, alphabet_size>;

template <typename Target>
DenseTransitions expand_edges(const Node &node, Target target) {
    DenseTransitions dense;
    dense.fill(no_match);
    for (unsigned i = 0; i < node.edge_count; ++i) {
        const auto &edge = node.edges[i];
        const auto value = target(edge, i);
        if (edge.mask.is_interval()) {
            const auto range = edge.mask.interval();
            std::fill_n(dense.data() + range.first, range.last - range.first + 1, value);
            continue;
        }
        const auto &words = edge.mask.dense()->bytes.words;
        for (std::size_t word = 0; word < words.size(); ++word) {
            auto bits = words[word];
            auto *out = dense.data() + word * ByteMask::word_bits;
            if (bits == UINT32_MAX) {
                std::fill_n(out, ByteMask::word_bits, value);
                continue;
            }
            while (bits) {
                out[__builtin_ctz(bits)] = value;
                bits &= bits - 1;
            }
        }
    }
    return dense;
}

template <typename Visit>
void visit_bitmap_runs(const ByteMask &mask, bool selected, Visit visit) {
    uint32_t previous = 0;
    constexpr auto half = sign_bit / ByteMask::word_bits;
    const uint32_t invert = selected ? 0 : UINT32_MAX;
    // In signed byte order, the high half comes first.
    for (unsigned i = 0; i < mask.words.size(); ++i) {
        const auto bits = mask.words[(i + half) % mask.words.size()] ^ invert;
        const uint32_t preceding = (bits << 1) | previous;
        visit(i * ByteMask::word_bits, bits & ~preceding);
        previous = bits >> (ByteMask::word_bits - 1);
    }
}

template <typename Visit>
void visit_interval_runs(ByteInterval range, Visit visit) {
    // A partial interval spanning the sign boundary appears at both ends of the scan.
    if (range.first < sign_bit && range.last >= sign_bit) {
        visit(0);
        if (range.first == 0 && range.last == alphabet_size - 1) return;
    }
    visit(range.first ^ sign_bit);
}

unsigned count_runs(const ByteMask &mask, bool selected) {
    unsigned runs = 0;
    visit_bitmap_runs(mask, selected, [&](unsigned, uint32_t starts) {
        runs += __builtin_popcount(starts);
    });
    return runs;
}

unsigned count_fanout(const Node &node) {
    auto runs = count_runs(node.bytes, false);
    // A DFA node only needs to exceed the QRANGE limit.
    for (unsigned i = 0; i < node.edge_count && runs <= qrange_limit; ++i) {
        const auto &mask = node.edges[i].mask;
        if (const auto *dense = mask.dense()) {
            runs += count_runs(dense->bytes, true);
        } else {
            visit_interval_runs(mask.interval(), [&](unsigned) { ++runs; });
        }
    }
    return runs;
}

uint32_t write_ranges(const Node &node, Transition *out) {
    struct Run {
        unsigned first;
        Transition next;
    };
    std::array<Run, qrange_limit> runs;
    unsigned count = 0;
    const auto add_run = [&](unsigned first, Transition next) {
        assert(count < runs.size());
        runs[count++] = {first, next};
    };
    const auto add_bitmap = [&](const ByteMask &mask, bool selected, Transition next) {
        visit_bitmap_runs(mask, selected, [&](unsigned base, uint32_t starts) {
            while (starts) {
                add_run(base + __builtin_ctz(starts), next);
                starts &= starts - 1;
            }
        });
    };

    add_bitmap(node.bytes, false, no_match);
    for (unsigned i = 0; i < node.edge_count; ++i) {
        const auto &edge = node.edges[i];
        const auto next = edge.child->encoded;
        if (const auto *dense = edge.mask.dense()) {
            add_bitmap(dense->bytes, true, next);
        } else {
            visit_interval_runs(edge.mask.interval(), [&](unsigned first) { add_run(first, next); });
        }
    }
    assert(count == node.entries && count > 0);
    for (unsigned i = 1; i < count; ++i) {
        const auto run = runs[i];
        auto j = i;
        while (j && runs[j - 1].first > run.first) {
            runs[j] = runs[j - 1];
            --j;
        }
        runs[j] = run;
    }
    assert(runs[0].first == 0);

    uint32_t bounds = signed_bounds_end;
    out[0] = runs[0].next;
    for (unsigned i = 1; i < count; ++i) {
        out[i] = runs[i].next;
        const auto shift = (i - 1) * 8;
        const auto upper = (runs[i].first - 1) ^ sign_bit;
        bounds = (bounds & ~(255u << shift)) | (upper << shift);
    }
    return bounds;
}

void count_nodes(Node &node, IndexPlan &plan, bool root = false) {
    if (node.entries) return;
    plan.compact_bytes += align_to(sizeof(Node), build_pool_alignment);
    if (node.match) {
        node.type = Match;
        node.entries = 1;
        ++plan.match;
        plan.compact_bytes += align_to(sizeof(SingleMatch) * plan.categories, build_pool_alignment);
        return;
    }

    if (root) {
        node.type = Dfa;
        node.entries = alphabet_size;
        node.dfa_slots = {0, 1, 2, 3};
        plan.dfa += node.entries;
    } else {
        const auto ranges = count_fanout(node);
        if (ranges == 1) {
            node.type = Single;
            node.entries = 1;
            ++plan.single;
        } else if (ranges <= qrange_limit) {
            node.type = QRange;
            node.entries = ranges;
            plan.qrange += ranges;
        } else {
            node.type = Dfa;
            const auto dense = expand_edges(node, [](const Edge &, unsigned i) { return i; });
            unsigned unique = 0;
            for (unsigned group = 0; group < node.dfa_slots.size(); ++group) {
                const auto *start = dense.data() + group * dfa_group;
                unsigned previous = 0;
                while (previous < group &&
                       std::memcmp(start, dense.data() + previous * dfa_group,
                                   dfa_group * sizeof(Transition)) != 0) {
                    ++previous;
                }
                node.dfa_slots[group] = previous == group ? unique++ : node.dfa_slots[previous];
            }
            node.entries = unique * dfa_group;
            plan.dfa += node.entries;
        }
    }

    plan.compact_bytes += align_to(sizeof(Edge) * node.edge_count, build_pool_alignment);
    for (unsigned i = 0; i < node.edge_count; ++i) {
        const auto &edge = node.edges[i];
        plan.compact_bytes += !edge.mask.is_interval() * align_to(sizeof(DenseEdgeMask), build_pool_alignment);
        count_nodes(*edge.child, plan);
    }
}

constexpr uint64_t mix_signature(uint64_t value) {
    value = (value ^ (value >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    value = (value ^ (value >> 27)) * UINT64_C(0x94d049bb133111eb);
    return value ^ (value >> 31);
}

uint64_t mask_signature(const EdgeMask &mask) {
    static constexpr auto prefix = [] {
        std::array<uint64_t, alphabet_size + 1> sums{};
        for (unsigned i = 0; i < alphabet_size; ++i) sums[i + 1] = sums[i] + mix_signature(i + 1);
        return sums;
    }();
    if (mask.is_interval()) {
        const auto range = mask.interval();
        return prefix[range.last + 1] - prefix[range.first];
    }
    uint64_t sum = 0;
    const auto &words = mask.dense()->bytes.words;
    for (unsigned w = 0; w < words.size(); ++w) {
        auto bits = words[w];
        const auto base = w * ByteMask::word_bits;
        if (bits == UINT32_MAX) {
            sum += prefix[base + ByteMask::word_bits] - prefix[base];
        } else {
            while (bits) {
                const auto pos = base + __builtin_ctz(bits);
                sum += prefix[pos + 1] - prefix[pos];
                bits &= bits - 1;
            }
        }
    }
    return sum;
}

bool equal_transitions(const Node &left, const Node &right) {
    if (left.bytes.words != right.bytes.words) return false;
    if (left.edge_count == right.edge_count) {
        unsigned i = 0;
        for (; i < left.edge_count; ++i) {
            const auto &a = left.edges[i];
            const auto &b = right.edges[i];
            if (a.child != b.child) break;
            if (a.mask.storage != b.mask.storage && a.mask.bits().words != b.mask.bits().words) break;
        }
        if (i == left.edge_count) return true;
    }
    const auto target = [](const Edge &edge, unsigned) { return reinterpret_cast<uintptr_t>(edge.child); };
    return expand_edges(left, target) == expand_edges(right, target);
}

class NodeDeduplication {
public:
    NodeDeduplication(unsigned categories, std::size_t nodes, std::pmr::memory_resource &scratch)
        : categories_(categories), representatives_(&scratch), visited_(&scratch) {
        representatives_.reserve(nodes);
        visited_.reserve(nodes);
    }

    void run(BuildTrie *tries, unsigned count) {
        for (unsigned i = 0; i < count; ++i) canonical(*tries[i].root, true);
        for (auto *node : visited_) {
            node->entries = 0;
            node->encoded = unresolved;
        }
    }

private:
    uint64_t signature(const Node &node) const {
        if (node.match) {
            uint64_t hash = 1;
            for (unsigned i = 0; i < categories_; ++i) {
                hash = mix_signature(hash ^ (uint64_t{node.match[i].value} << 32) ^
                                     static_cast<uint32_t>(node.match[i].priority));
            }
            return hash;
        }
        // This sum is independent of edge order or how a target's bytes are
        // partitioned. The dictionary confirms each collision exactly.
        uint64_t hash = 0;
        for (unsigned i = 0; i < node.edge_count; ++i) {
            const auto &edge = node.edges[i];
            hash += mask_signature(edge.mask) * mix_signature(reinterpret_cast<uintptr_t>(edge.child));
        }
        return hash;
    }

    bool equal(const Node &a, const Node &b) const {
        if (bool(a.match) != bool(b.match)) return false;
        if (a.match) return std::memcmp(a.match, b.match, categories_ * sizeof(SingleMatch)) == 0;
        return equal_transitions(a, b);
    }

    Node *canonical(Node &node, bool root = false) {
        if (node.entries) return node.next_free;
        for (unsigned i = 0; i < node.edge_count; ++i) {
            auto &edge = node.edges[i];
            edge.child = canonical(*edge.child);
        }
        visited_.push_back(&node);
        node.entries = 1;
        node.next_free = &node;
        // Keep roots separate from nodes reached through a transition.
        if (root) return &node;
        const auto hash = signature(node);
        const auto range = representatives_.equal_range(hash);
        for (auto i = range.first; i != range.second; ++i) {
            if (equal(node, *i->second)) return node.next_free = i->second;
        }
        representatives_.emplace(hash, &node);
        return &node;
    }

    unsigned categories_;
    std::pmr::unordered_multimap<uint64_t, Node *> representatives_;
    std::pmr::vector<Node *> visited_;
};

class Writer {
public:
    Writer(const IndexPlan &plan, Transition *table, std::byte *matches)
        : qrange_(plan.dfa), single_(plan.dfa + plan.qrange), table_(table), matches_(matches),
          categories_(plan.categories) {}

    Transition emit(Node &node) {
        if (node.encoded != unresolved) return node.encoded;
        if (node.type == Match) {
            if (categories_ == 1) {
                reinterpret_cast<SingleMatch *>(matches_)[match_] = node.match[0];
            } else {
                auto &out = reinterpret_cast<MatchResult *>(matches_)[match_];
                for (unsigned i = 0; i < categories_; ++i) {
                    out.values[i] = node.match[i].value;
                    out.priorities[i] = node.match[i].priority;
                }
                std::fill(out.values.begin() + categories_, out.values.end(), 0);
                std::fill(out.priorities.begin() + categories_, out.priorities.end(), 0);
            }
            return node.encoded = transition(Match, match_++);
        }

        uint32_t address;
        uint32_t auxiliary = 0;
        switch (node.type) {
            case Dfa:
                address = dfa_;
                dfa_ += node.entries;
                for (unsigned i = 0; i < node.dfa_slots.size(); ++i) {
                    auxiliary |= (i - node.dfa_slots[i]) * dfa_group << (i * 8);
                }
                break;
            case Single:
                address = single_++;
                auxiliary = signed_bounds_end;
                break;
            case QRange:
                address = qrange_;
                qrange_ += node.entries;
                break;
            default:
                throw std::logic_error("invalid ACL node type");
        }
        // Reserve the parent slot first, then emit transitions after its children are encoded.
        for (unsigned i = 0; i < node.edge_count; ++i) emit(*node.edges[i].child);
        auto *out = table_ + address;
        if (node.type == Single) {
            out[0] = node.edges[0].child->encoded;
        } else if (node.type == Dfa) {
            const auto dense = expand_edges(node, [](const Edge &edge, unsigned) { return edge.child->encoded; });
            for (unsigned group = 0; group < node.dfa_slots.size(); ++group) {
                std::memcpy(out + node.dfa_slots[group] * dfa_group,
                            dense.data() + group * dfa_group, dfa_group * sizeof(Transition));
            }
        } else {
            auxiliary = write_ranges(node, out);
        }
        return node.encoded = transition(node.type, address, auxiliary);
    }

    bool complete(const IndexPlan &plan) const {
        return dfa_ == plan.dfa && qrange_ == plan.dfa + plan.qrange &&
               single_ == plan.entries - 1 && match_ == plan.match;
    }

private:
    uint32_t dfa_ = alphabet_size + 1;
    uint32_t qrange_;
    uint32_t single_;
    uint32_t match_ = 1;
    Transition *table_;
    std::byte *matches_;
    unsigned categories_;
};

} // namespace

void deduplicate_index_nodes(BuildTrie *tries, unsigned count, unsigned categories, std::size_t nodes,
                              std::pmr::memory_resource &scratch) {
    // The arena owns all nodes after the final split. Redirecting edges here
    // keeps their storage alive until planning and serialization finish.
    NodeDeduplication deduplication(categories, nodes, scratch);
    deduplication.run(tries, count);
}

IndexPlan plan_index(const BuildTrie *tries, unsigned count, std::size_t max_bytes, unsigned categories) {
    IndexPlan plan;
    plan.categories = categories;
    for (unsigned i = 0; i < count; ++i) count_nodes(*tries[i].root, plan, true);

    plan.entries = plan.dfa + plan.qrange + plan.single + 1;
    if (plan.entries > address_mask + 1 || plan.match > address_mask + 1) {
        throw std::length_error("ACL transition or match table too large");
    }
    plan.match_index = align_to(plan.entries, match_alignment / sizeof(Transition));
    const uint64_t match_offset = transition_table_offset + uint64_t{plan.match_index} * sizeof(Transition);
    const auto match_size = categories == 1 ? sizeof(SingleMatch) : sizeof(MatchResult);
    const uint64_t bytes = match_offset + uint64_t{plan.match} * match_size + match_alignment;
    if (bytes > std::numeric_limits<std::size_t>::max()) throw std::length_error("ACL index too large");
    if (max_bytes && bytes > max_bytes) throw IndexSizeLimit{};
    plan.bytes = bytes;
    return plan;
}

RuntimeIndex generate_index(const BuildTrie *tries, unsigned count, const IndexPlan &plan,
                            const IndexAllocation &allocation) {
    RuntimeIndex index;
    index.bytes = plan.bytes;
    index.trie_count = count;
    index.compact_matches = plan.categories == 1;
    index.memory = allocate_index_memory(index.bytes, allocation);
    auto *offsets = reinterpret_cast<uint32_t *>(index.memory.get());
    auto *table = reinterpret_cast<Transition *>(index.memory.get() + transition_table_offset);
    const auto match_offset = transition_table_offset + plan.match_index * sizeof(Transition);
    auto *matches = index.memory.get() + match_offset;
    std::uninitialized_default_construct_n(offsets, max_tries * offset_count);
    std::uninitialized_default_construct_n(table, plan.entries);
    // The writer assigns every planned transition and match record. Initialize
    // the reserved entries, unused offsets and alignment bytes here.
    std::memset(offsets, 0, transition_table_offset);
    std::fill_n(table, alphabet_size, no_match);
    table[alphabet_size] = idle;
    std::memset(table + plan.entries - 1, 0, (plan.match_index - plan.entries + 1) * sizeof(Transition));
    std::memset(index.memory.get() + index.bytes - match_alignment, 0, match_alignment);
    if (index.compact_matches) {
        auto *records = reinterpret_cast<SingleMatch *>(matches);
        std::uninitialized_default_construct_n(records, plan.match);
        records[0] = {};
    } else {
        auto *records = reinterpret_cast<MatchResult *>(matches);
        std::uninitialized_default_construct_n(records, plan.match);
        records[0] = {};
    }

    Writer writer(plan, table, matches);
    for (std::size_t i = 0; i < count; ++i) {
        index.tries[i].root = static_cast<uint32_t>(writer.emit(*tries[i].root)) & address_mask;
    }
    assert(writer.complete(plan));
    for (std::size_t i = 0; i < count; ++i) {
        const auto &trie = tries[i];
        auto *input = offsets + i * offset_count;
        std::memcpy(input, trie.offsets.data(), trie.offset_size * sizeof(*input));
        index.tries[i].offsets = input;
    }
    index.transitions = table;
    index.match_index = plan.match_index;
    return index;
}

} // namespace cppacl::detail
