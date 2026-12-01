/*
 * Portions based on DPDK ACL v25.11.
 * Copyright (c) 2010-2014 Intel Corporation. BSD-3-Clause, see LICENSE.
 */
#include "acl_internal.h"

#include <algorithm>
#include <limits>
#include <new>
#include <stdexcept>

namespace cppacl::detail {
namespace {

constexpr unsigned dfa_group = 64;
constexpr unsigned qrange_limit = 5;
constexpr std::size_t match_alignment = 16;

using DenseTransitions = std::array<Transition, alphabet_size>;

DenseTransitions expand_edges(const Node &node, bool resolved) {
    DenseTransitions dense;
    dense.fill(no_match);
    for (unsigned i = 0; i < node.edge_count; ++i) {
        const auto &edge = node.edges[i];
        const auto value = resolved ? edge.child->encoded : i;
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

uint32_t write_ranges(const DenseTransitions &dense, Transition *out, [[maybe_unused]] unsigned entries) {
    uint32_t bounds = signed_bounds_end;
    unsigned range = 0;
    auto previous = dense[128];
    out[0] = previous;
    for (unsigned i = 1; i < alphabet_size; ++i) {
        const auto next = dense[i ^ 128];
        if (next == previous) continue;
        const auto shift = range * 8;
        bounds = (bounds & ~(255u << shift)) | (((i - 1) ^ 128) << shift);
        assert(range + 1 < entries);
        out[++range] = next;
        previous = next;
    }
    assert(range + 1 == entries);
    return bounds;
}

unsigned count_runs(const ByteMask &mask, bool selected) {
    unsigned runs = 0;
    uint32_t previous = 0;
    constexpr auto half = all_bytes.words.size() / 2;
    // In signed byte order, the high half comes first.
    for (std::size_t i = 0; i < mask.words.size(); ++i) {
        const auto word = mask.words[(i + half) % mask.words.size()];
        const uint32_t bits = selected ? word : ~word;
        const uint32_t preceding = (bits << 1) | previous;
        runs += __builtin_popcount(bits & ~preceding);
        previous = bits >> (ByteMask::word_bits - 1);
    }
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
            const auto range = mask.interval();
            // A partial interval spanning the sign boundary appears at both ends of the scan.
            const bool crosses_sign = range.first < alphabet_size / 2 && range.last >= alphabet_size / 2;
            const bool covers_all = range.first == 0 && range.last == alphabet_size - 1;
            runs += 1 + (crosses_sign && !covers_all);
        }
    }
    return runs;
}

void count_nodes(Node &node, IndexPlan &plan, bool root = false) {
    if (node.entries) return;
    plan.compact_bytes += align_to(sizeof(Node), build_pool_alignment);
    if (node.match) {
        node.type = Match;
        node.entries = 1;
        ++plan.match;
        plan.compact_bytes += align_to(sizeof(MatchResult), build_pool_alignment);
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
            const auto dense = expand_edges(node, false);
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

class Writer {
public:
    Writer(const IndexPlan &plan, Transition *table, MatchResult *matches)
        : qrange_(plan.dfa), single_(plan.dfa + plan.qrange), table_(table), matches_(matches) {}

    Transition emit(Node &node) {
        if (node.encoded != unresolved) return node.encoded;
        if (node.type == Match) {
            matches_[match_] = *node.match;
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
            const auto dense = expand_edges(node, true);
            for (unsigned group = 0; group < node.dfa_slots.size(); ++group) {
                std::memcpy(out + node.dfa_slots[group] * dfa_group,
                            dense.data() + group * dfa_group, dfa_group * sizeof(Transition));
            }
        } else {
            auxiliary = write_ranges(expand_edges(node, true), out, node.entries);
        }
        return node.encoded = transition(node.type, address, auxiliary);
    }

private:
    uint32_t dfa_ = alphabet_size + 1;
    uint32_t qrange_;
    uint32_t single_;
    uint32_t match_ = 1;
    Transition *table_;
    MatchResult *matches_;
};

} // namespace

IndexPlan plan_index(const BuildTrie *tries, unsigned count, std::size_t max_bytes) {
    IndexPlan plan;
    for (unsigned i = 0; i < count; ++i) count_nodes(*tries[i].root, plan, true);

    plan.entries = plan.dfa + plan.qrange + plan.single + 1;
    if (plan.entries > address_mask + 1 || plan.match > address_mask + 1) {
        throw std::length_error("ACL transition or match table too large");
    }
    plan.match_index = align_to(plan.entries, match_alignment / sizeof(Transition));
    const uint64_t match_offset = transition_table_offset + uint64_t{plan.match_index} * sizeof(Transition);
    const uint64_t bytes = match_offset + uint64_t{plan.match} * sizeof(MatchResult) + match_alignment;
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
    index.memory = allocate_index_memory(index.bytes, allocation);
    std::memset(index.memory.get(), 0, index.bytes);
    auto *offsets = reinterpret_cast<uint32_t *>(index.memory.get());
    auto *table = reinterpret_cast<Transition *>(index.memory.get() + transition_table_offset);
    const auto match_offset = transition_table_offset + plan.match_index * sizeof(Transition);
    auto *matches = reinterpret_cast<MatchResult *>(index.memory.get() + match_offset);
    std::uninitialized_default_construct_n(offsets, max_tries * offset_count);
    std::uninitialized_default_construct_n(table, plan.entries);
    std::fill_n(table, alphabet_size, no_match);
    std::uninitialized_default_construct_n(matches, plan.match);
    table[alphabet_size] = idle;

    Writer writer(plan, table, matches);
    for (std::size_t i = 0; i < count; ++i) {
        index.tries[i].root = static_cast<uint32_t>(writer.emit(*tries[i].root)) & address_mask;
    }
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
