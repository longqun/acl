/*
 * Portions based on DPDK ACL v25.11.
 * Copyright (c) 2010-2014 Intel Corporation. BSD-3-Clause, see LICENSE.
 */
#include "acl_internal.h"

#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
#include "acl_vector_small_x86.h"

#include <algorithm>

namespace cppacl::detail {
namespace {

const std::array<uint32_t, offset_count> idle_offsets{};

struct Completion {
    uint32_t *output;
    std::array<int32_t, acl_max_categories> priorities;
    unsigned remaining = 0;
};

struct Cursor {
    const uint8_t *key;
    const uint32_t *offsets;
    Completion *completion;
};

__attribute__((target("sse4.1")))
void resolve_categories(Completion &done, const MatchResult &match, unsigned categories, bool first) {
    for (unsigned i = 0; i < categories; i += 4) {
        auto *output = reinterpret_cast<__m128i_u *>(done.output + i);
        auto *saved = reinterpret_cast<__m128i_u *>(done.priorities.data() + i);
        auto values = _mm_loadu_si128(reinterpret_cast<const __m128i_u *>(match.values.data() + i));
        auto weights = _mm_loadu_si128(reinterpret_cast<const __m128i_u *>(match.priorities.data() + i));
        if (!first) {
            const auto previous = _mm_loadu_si128(saved);
            const auto keep = _mm_cmpgt_epi32(previous, weights);
            values = _mm_blendv_epi8(values, _mm_loadu_si128(output), keep);
            weights = _mm_blendv_epi8(weights, previous, keep);
        }
        _mm_storeu_si128(output, values);
        _mm_storeu_si128(saved, weights);
    }
}

// Each slot tracks a single packet/Trie pair. The completion record survives
// until every Trie for the packet has contributed to its result.
template <unsigned Width>
struct Search {
    const RuntimeIndex &index;
    const MatchTable &matches;
    const uint8_t *const *keys;
    uint32_t *results;
    std::size_t remaining;
    unsigned categories;
    unsigned active = 0;
    unsigned next_trie = 0;
    Completion *queued = nullptr;
    std::array<Completion, Width> completions;
    Cursor slots[Width];

    Search(const RuntimeIndex &idx, const MatchTable &match_table, const uint8_t *const *data,
           uint32_t *output, std::size_t count, unsigned result_categories)
        : index(idx), matches(match_table), keys(data), results(output), remaining(count),
          categories(result_categories) {}

    Transition start(unsigned slot) {
        if (!remaining) {
            slots[slot] = {reinterpret_cast<const uint8_t *>(idle_offsets.data()), idle_offsets.data(), nullptr};
            return idle;
        }
        if (next_trie == 0) {
            queued = std::find_if(completions.begin(), completions.end(),
                                  [](const Completion &done) { return done.remaining == 0; });
            assert(queued != completions.end());
            queued->remaining = index.trie_count;
            queued->output = results;
        }
        const auto &trie = index.tries[next_trie];
        const auto *key = *keys;
        slots[slot] = {key, trie.offsets + 1, queued};
        if (++next_trie == index.trie_count) {
            next_trie = 0;
            ++keys;
            results += categories;
            --remaining;
        }
        ++active;
        return index.transitions[trie.root + key[trie.offsets[0]]];
    }

    Transition complete(Transition state, unsigned slot) {
        while (is_match(state)) {
            auto &done = *slots[slot].completion;
            const auto match_id = state & address_mask;
            const bool first = done.remaining == index.trie_count;
            if (categories == 1) {
                const auto match = matches.first(match_id);
                if (first || done.priorities[0] <= match.priority) {
                    done.priorities[0] = match.priority;
                    done.output[0] = match.value;
                }
            } else {
                resolve_categories(done, matches.full()[match_id], categories, first);
            }
            --done.remaining;
            --active;
            state = start(slot);
        }
        return state;
    }

    uint32_t word(unsigned slot) {
        auto &cursor = slots[slot];
        uint32_t input;
        std::memcpy(&input, cursor.key + *cursor.offsets++, sizeof(input));
        return input;
    }
};

template <unsigned Width>
__attribute__((target("sse4.1")))
__m128i complete_pair(Search<Width> &search, __m128i pair, unsigned slot) {
    const auto first = search.complete(static_cast<uint64_t>(_mm_cvtsi128_si64(pair)), slot);
    const auto second = search.complete(static_cast<uint64_t>(_mm_extract_epi64(pair, 1)), slot + 1);
    return _mm_set_epi64x(second, first);
}

template <unsigned Width>
__attribute__((target("sse4.1")))
void complete_sse(Search<Width> &search, SseFlow &flow, unsigned slot) {
    const auto match = _mm_set1_epi32(static_cast<uint32_t>(match_bit));
    if (!_mm_testz_si128(sse_low(flow), match)) {
        flow.first = complete_pair(search, flow.first, slot);
        flow.second = complete_pair(search, flow.second, slot + 2);
    }
}

template <unsigned Groups>
__attribute__((target("sse4.1")))
void search_sse(const RuntimeIndex &index, const MatchTable &matches, const uint8_t *const *keys,
                uint32_t *results, std::size_t count, unsigned categories) {
    constexpr unsigned lanes = 4;
    Search<Groups * lanes> search(index, matches, keys, results, count, categories);
    SseFlow flows[Groups];
    for (unsigned group = 0; group < Groups; ++group) {
        const auto slot = group * lanes;
        const auto a = search.start(slot);
        const auto b = search.start(slot + 1);
        const auto c = search.start(slot + 2);
        const auto d = search.start(slot + 3);
        flows[group] = {_mm_set_epi64x(b, a), _mm_set_epi64x(d, c)};
    }
    for (unsigned group = 0; group < Groups; ++group) complete_sse(search, flows[group], group * lanes);

    while (search.active) {
        __m128i input[Groups];
        for (unsigned group = 0; group < Groups; ++group) {
            const auto slot = group * lanes;
            input[group] = _mm_set_epi32(search.word(slot + 3), search.word(slot + 2),
                                         search.word(slot + 1), search.word(slot));
        }
        for (unsigned byte = 0; byte < 4; ++byte) {
            for (unsigned group = 0; group < Groups; ++group) {
                flows[group] = sse_transition(index.transitions, input[group], flows[group]);
                input[group] = _mm_srli_epi32(input[group], 8);
            }
        }
        for (unsigned group = 0; group < Groups; ++group) complete_sse(search, flows[group], group * lanes);
    }
}

constexpr unsigned avx_lanes = 8;
using AvxSearch = Search<2 * avx_lanes>;

struct AvxFlow {
    __m256i low;
    __m256i high;
};

__attribute__((target("avx2")))
AvxFlow start_avx2(AvxSearch &search, unsigned slot) {
    uint32_t low[avx_lanes], high[avx_lanes];
    for (unsigned lane = 0; lane < avx_lanes; ++lane) {
        const auto state = search.start(slot + lane);
        low[lane] = static_cast<uint32_t>(state);
        high[lane] = static_cast<uint32_t>(state >> 32);
    }
    return {_mm256_loadu_si256(reinterpret_cast<const __m256i_u *>(low)),
            _mm256_loadu_si256(reinterpret_cast<const __m256i_u *>(high))};
}

__attribute__((target("avx2")))
void complete_avx2(AvxSearch &search, AvxFlow &flow, unsigned slot) {
    // The MATCH flag is the sign bit of the low half of the transition.
    static_assert(match_bit == (uint64_t{1} << 31));
    auto finished = unsigned(_mm256_movemask_ps(_mm256_castsi256_ps(flow.low)));
    if (!finished) return;
    uint32_t low[avx_lanes], high[avx_lanes];
    _mm256_storeu_si256(reinterpret_cast<__m256i_u *>(low), flow.low);
    _mm256_storeu_si256(reinterpret_cast<__m256i_u *>(high), flow.high);
    do {
        const auto lane = unsigned(__builtin_ctz(finished));
        const auto state = search.complete(low[lane], slot + lane);
        low[lane] = static_cast<uint32_t>(state);
        high[lane] = static_cast<uint32_t>(state >> 32);
        finished &= finished - 1;
    } while (finished);
    flow = {_mm256_loadu_si256(reinterpret_cast<const __m256i_u *>(low)),
            _mm256_loadu_si256(reinterpret_cast<const __m256i_u *>(high))};
}

__attribute__((target("avx2")))
__m256i avx2_words(AvxSearch &search, unsigned slot) {
    return _mm256_set_epi32(search.word(slot + 7), search.word(slot + 6),
                            search.word(slot + 5), search.word(slot + 4),
                            search.word(slot + 3), search.word(slot + 2),
                            search.word(slot + 1), search.word(slot));
}

} // namespace

__attribute__((target("avx2"), force_align_arg_pointer))
void classify_avx2_refill(const RuntimeIndex &index, const MatchTable &matches, const uint8_t *const *keys,
                          uint32_t *results, std::size_t count, unsigned categories) {
    AvxSearch search(index, matches, keys, results, count, categories);
    auto a = start_avx2(search, 0);
    auto b = start_avx2(search, avx_lanes);
    complete_avx2(search, a, 0);
    complete_avx2(search, b, avx_lanes);

    const auto *table = reinterpret_cast<const std::byte *>(index.transitions);
    const auto *low = reinterpret_cast<const int *>(table);
    const auto *high = reinterpret_cast<const int *>(table + sizeof(uint32_t));
    while (search.active) {
        auto input_a = avx2_words(search, 0);
        auto input_b = avx2_words(search, avx_lanes);
        for (unsigned byte = 0; byte < 4; ++byte) {
            const auto addr_a = transition_address_avx2(input_a, a.low, a.high);
            const auto addr_b = transition_address_avx2(input_b, b.low, b.high);
            a.low = _mm256_i32gather_epi32(low, addr_a, sizeof(Transition));
            b.low = _mm256_i32gather_epi32(low, addr_b, sizeof(Transition));
            input_a = _mm256_srli_epi32(input_a, 8);
            input_b = _mm256_srli_epi32(input_b, 8);
            a.high = _mm256_i32gather_epi32(high, addr_a, sizeof(Transition));
            b.high = _mm256_i32gather_epi32(high, addr_b, sizeof(Transition));
        }
        complete_avx2(search, a, 0);
        complete_avx2(search, b, avx_lanes);
    }
}

void classify_sse_refill(const RuntimeIndex &index, const MatchTable &matches, const uint8_t *const *keys,
                         uint32_t *results, std::size_t count, unsigned categories) {
    if (count >= 8) search_sse<2>(index, matches, keys, results, count, categories);
    else search_sse<1>(index, matches, keys, results, count, categories);
}

} // namespace cppacl::detail
#endif
