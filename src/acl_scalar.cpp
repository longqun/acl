/*
 * Portions based on DPDK ACL v25.11.
 * Copyright (c) 2010-2014 Intel Corporation. BSD-3-Clause, see LICENSE.
 */
#include "acl_vector_match.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <type_traits>

namespace cppacl::detail {
namespace {

uint32_t read_group(const uint8_t *data) {
    // Read one native word from the packet's byte storage.
    uint32_t word;
    std::memcpy(&word, data, sizeof(word));
    return word;
}

Transition step(const Transition *table, Transition current, uint8_t input) {
    const auto type = node_type(current);
    auto address = static_cast<uint32_t>(current) & address_mask;
    const uint32_t auxiliary = current >> 32;
    if (type == Dfa) {
        const auto displacement = (auxiliary >> ((input >> 6) * 8)) & 255;
        address += input - displacement;
    } else {
        constexpr uint32_t high = 0x80808080u;
        const uint32_t bytes = uint32_t{input} * 0x01010101u;
        const uint32_t input_signs = bytes & high;
        const uint32_t difference = ((auxiliary | high) - (bytes & ~high)) & high;
        const uint32_t selected = difference ^ ((auxiliary ^ input_signs) & (difference ^ input_signs));
        address += selected ? static_cast<unsigned>(__builtin_ctz(selected)) >> 3 : 4;
    }
    return table[address];
}

Transition walk_trie(const Transition *table, const RuntimeIndex::Trie &trie,
                     const uint8_t *key, std::size_t *reads = nullptr) {
    auto current = table[trie.root + key[trie.offsets[0]]];
    auto *offset = trie.offsets + 1;
    while (!is_match(current)) {
        auto word = read_group(key + *offset++);
        for (unsigned byte = 0; byte < 4; ++byte) {
            current = step(table, current, static_cast<uint8_t>(word));
            word >>= 8;
        }
    }
    if (reads) *reads += 1 + 4 * (offset - trie.offsets - 1);
    return current;
}

const std::array<uint32_t, alphabet_size> idle_data{};

struct alignas(16) Completion {
    uint32_t *output = nullptr;
    std::array<int32_t, acl_max_categories> priorities;
    unsigned remaining = 0;
};

struct Search {
    const uint8_t *data;
    const uint32_t *offsets;
    Completion *completion;
};

template <typename Record>
void classify_scalar(const RuntimeIndex &index, const Record *matches, const uint8_t *const *keys,
                     uint32_t *results, std::size_t count, unsigned result_categories) {
    constexpr bool single = std::is_same_v<Record, SingleMatch>;
    const unsigned categories = single ? 1 : result_categories;
    const auto trie_count = index.trie_count;
    const auto *table = index.transitions;
    if constexpr (single) {
        if (count == 1 && trie_count == 1) {
            results[0] = matches[walk_trie(table, index.tries[0], keys[0]) & address_mask].value;
            return;
        }
    }
    Completion pending[2];
    Search searches[2];
    std::size_t packet = 0;
    unsigned next_trie = 0;
    unsigned active = 0;
    Completion *queued = nullptr;
    const auto start = [&](Search &search) {
        if (packet == count) {
            search = {reinterpret_cast<const uint8_t *>(idle_data.data()), idle_data.data(), nullptr};
            return idle;
        }
        if (next_trie == 0) {
            queued = pending[0].remaining == 0 ? &pending[0] : &pending[1];
            assert(queued->remaining == 0);
            queued->remaining = trie_count;
            queued->output = results + packet * categories;
        }
        const auto &trie = index.tries[next_trie];
        const auto *data = keys[packet];
        search = {data, trie.offsets + 1, queued};
        if (++next_trie == trie_count) {
            next_trie = 0;
            ++packet;
        }
        ++active;
        return table[trie.root + data[trie.offsets[0]]];
    };

    const auto complete = [&](Transition current, Search &search) {
        if (!is_match(current)) return current;
        --active;
        auto &done = *search.completion;
        const auto &match = matches[current & address_mask];
        const auto select = [&](uint32_t value, int32_t priority) {
            if (done.remaining == trie_count || done.priorities[0] <= priority) {
                done.priorities[0] = priority;
                done.output[0] = value;
            }
        };
        if constexpr (single) {
            select(match.value, match.priority);
        } else if (categories == 1) {
            select(match.values[0], match.priorities[0]);
        } else if (done.remaining == trie_count) {
            for (unsigned i = 0; i < categories; i += 4) {
                done.priorities[i] = match.priorities[i];
                done.priorities[i + 1] = match.priorities[i + 1];
                done.priorities[i + 2] = match.priorities[i + 2];
                done.priorities[i + 3] = match.priorities[i + 3];
                done.output[i] = match.values[i];
                done.output[i + 1] = match.values[i + 1];
                done.output[i + 2] = match.values[i + 2];
                done.output[i + 3] = match.values[i + 3];
            }
        } else {
            const auto resolve = [&](unsigned category) {
                if (done.priorities[category] <= match.priorities[category]) {
                    done.priorities[category] = match.priorities[category];
                    done.output[category] = match.values[category];
                }
            };
            for (unsigned i = 0; i < categories; i += 4) {
                resolve(i);
                resolve(i + 1);
                resolve(i + 2);
                resolve(i + 3);
            }
        }
        --done.remaining;
        return start(search);
    };

    auto &left = searches[0];
    auto &right = searches[1];
    auto state0 = start(left);
    auto state1 = start(right);
    const auto complete_matches = [&] {
        while (is_match(state0 | state1)) {
            state0 = complete(state0, left);
            state1 = complete(state1, right);
        }
    };

    complete_matches();
    while (active) {
        auto word0 = read_group(left.data + *left.offsets++);
        auto word1 = read_group(right.data + *right.offsets++);
        for (unsigned byte = 0; byte < 4; ++byte) {
            state0 = step(table, state0, static_cast<uint8_t>(word0));
            word0 >>= 8;
            state1 = step(table, state1, static_cast<uint8_t>(word1));
            word1 >>= 8;
        }
        complete_matches();
    }
}

void classify_padded(const RuntimeIndex &index, const uint8_t *const *keys, uint32_t *results,
                     std::size_t count, unsigned categories, VectorClassifier vector_classifier) {
    uint32_t selected[vector_lookup_chunk];
    while (count) {
        const auto batch = std::min<std::size_t>(count, vector_lookup_chunk);
        index.classify(keys, selected, batch, 1, vector_classifier);
        std::fill_n(results, batch * categories, 0);
        for (std::size_t i = 0; i < batch; ++i) results[i * categories] = selected[i];
        keys += batch;
        results += batch * categories;
        count -= batch;
    }
}

} // namespace

void RuntimeIndex::classify(const uint8_t *const *keys, uint32_t *results,
                            std::size_t count, unsigned categories, VectorClassifier vector_classifier) const {
    if (!count) return;
    if (!trie_count) {
        std::fill_n(results, count * categories, 0);
        return;
    }
    if (compact_matches && categories > 1) {
        classify_padded(*this, keys, results, count, categories, vector_classifier);
        return;
    }
    const MatchTable matches{memory.get() + transition_table_offset + std::size_t{match_index} * sizeof(Transition),
                             compact_matches};
    if (count >= 4 && vector_classifier) {
        const auto processed = vector_classifier(*this, matches, keys, results, count, categories);
        keys += processed;
        results += processed * categories;
        count -= processed;
        if (!count) return;
    }
    if (matches.compact) classify_scalar(*this, matches.single(), keys, results, count, categories);
    else classify_scalar(*this, matches.full(), keys, results, count, categories);
}

double RuntimeIndex::cost(const std::vector<const uint8_t *> &keys) const {
    if (!trie_count || keys.empty()) return 0;
    std::size_t reads = 0;
    for (const auto *key : keys) {
        for (std::size_t i = 0; i < trie_count; ++i) {
            walk_trie(transitions, tries[i], key, &reads);
        }
    }
    return double(reads) / double(keys.size()) + std::log2(double(bytes) / sizeof(Transition) + 1.0);
}

} // namespace cppacl::detail
