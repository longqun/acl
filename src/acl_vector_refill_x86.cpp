/*
 * Portions based on DPDK ACL v25.11.
 * Copyright (c) 2020 Intel Corporation. BSD-3-Clause, see LICENSE.
 */
#include "acl_internal.h"

#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
#include "acl_vector_avx512.h"

#include <algorithm>
#include <new>

namespace cppacl::detail {
namespace {

#define REFILL_TARGET __attribute__((target("avx512f,avx512bw,avx512cd,avx512vl,popcnt")))
#define REFILL_OP(name, ...)                          \
    if constexpr (Wide) return _mm512_##name(__VA_ARGS__); \
    else return _mm256_##name(__VA_ARGS__)

constexpr uint32_t lane_indices[]{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};

template <bool Wide> struct VectorType { using Type = __m256i; };
template <> struct VectorType<true> { using Type = __m512i; };

template <bool Wide, bool Unmasked = false, bool GatherFirst = false, bool QwordGather = false>
struct Simd {
    using Vector = typename VectorType<Wide>::Type;
    static constexpr bool wide = Wide;
    static constexpr bool unmasked = Unmasked;
    static constexpr bool gather_first = GatherFirst;
    static constexpr bool qword_gather = QwordGather;
    static constexpr unsigned lanes = sizeof(Vector) / sizeof(uint32_t);
    static constexpr unsigned half = lanes / 2;
    static constexpr unsigned full = (1u << lanes) - 1;
    static constexpr unsigned pointer_mask = (1u << half) - 1;

    static REFILL_TARGET Vector set32(uint32_t value) { REFILL_OP(set1_epi32, value); }
    static REFILL_TARGET Vector set64(uint64_t value) {
        if constexpr (Wide) return _mm512_set1_epi64(value);
        else return _mm256_set1_epi64x(value);
    }
    static REFILL_TARGET Vector load(const uint32_t *p) {
        if constexpr (Wide) return _mm512_loadu_si512(p);
        else return _mm256_loadu_si256(reinterpret_cast<const __m256i_u *>(p));
    }
    static REFILL_TARGET Vector load_indices(const uint32_t *p, unsigned mask) {
        REFILL_OP(maskz_loadu_epi32, mask, p);
    }
    static REFILL_TARGET void store_results(uint32_t *p, unsigned mask, Vector value) {
        if constexpr (Wide) _mm512_mask_storeu_epi32(p, mask, value);
        else _mm256_mask_storeu_epi32(p, mask, value);
    }
    static REFILL_TARGET Vector add(Vector a, Vector b) { REFILL_OP(add_epi32, a, b); }
    static REFILL_TARGET Vector mask_and(Vector a, Vector b) {
        if constexpr (Wide) return _mm512_and_si512(a, b);
        else return _mm256_and_si256(a, b);
    }
    static REFILL_TARGET Vector advance_word(Vector word) { REFILL_OP(srli_epi32, word, 8); }
    static REFILL_TARGET Vector expand_pointers(Vector old, unsigned mask, const uint8_t *const *keys) {
        REFILL_OP(mask_expandloadu_epi64, old, mask, keys);
    }
    static REFILL_TARGET Vector expand_indices(Vector old, unsigned mask, Vector incoming) {
        REFILL_OP(mask_expand_epi32, old, mask, incoming);
    }
    static REFILL_TARGET Vector load_roots(unsigned mask, const uint32_t *roots) {
        REFILL_OP(maskz_expandloadu_epi32, mask, roots);
    }
    static REFILL_TARGET Vector replace(Vector old, unsigned mask, Vector incoming) {
        REFILL_OP(mask_mov_epi32, old, mask, incoming);
    }
    static REFILL_TARGET unsigned completed(Vector low) {
        REFILL_OP(test_epi32_mask, low, set32(static_cast<uint32_t>(match_bit)));
    }
    static REFILL_TARGET unsigned at_least(Vector a, Vector b) { REFILL_OP(cmpge_epi32_mask, a, b); }
    static REFILL_TARGET void scatter(uint32_t *p, unsigned mask, Vector positions, Vector indices) {
        if constexpr (Wide) _mm512_mask_i32scatter_epi32(p, mask, positions, indices, sizeof(uint32_t));
        else _mm256_mask_i32scatter_epi32(p, mask, positions, indices, sizeof(uint32_t));
    }
    static REFILL_TARGET Vector offsets(const uint32_t *p, unsigned mask, Vector positions) {
        if constexpr (Wide) return _mm512_mask_i32gather_epi32(set32(0), mask, positions, p, 4);
        else return _mm256_mmask_i32gather_epi32(set32(0), mask, positions, p, 4);
    }
    static REFILL_TARGET Vector gather_words(Vector pointers_a, Vector pointers_b, unsigned mask, Vector offset) {
        // Put each 32-bit offset in the low half of a 64-bit lane and zero its high half.
        if constexpr (Wide) {
            const auto first = _mm512_setr_epi32(0, 0, 1, 0, 2, 0, 3, 0, 4, 0, 5, 0, 6, 0, 7, 0);
            const auto second = _mm512_setr_epi32(8, 0, 9, 0, 10, 0, 11, 0, 12, 0, 13, 0, 14, 0, 15, 0);
            const auto a = _mm512_maskz_permutexvar_epi32(0x5555, first, offset);
            const auto b = _mm512_maskz_permutexvar_epi32(0x5555, second, offset);
            return gather_words_at(pointers_a, pointers_b, mask, a, b);
        } else {
            const auto first = _mm256_setr_epi32(0, 0, 1, 0, 2, 0, 3, 0);
            const auto second = _mm256_setr_epi32(4, 0, 5, 0, 6, 0, 7, 0);
            const auto a = _mm256_maskz_permutexvar_epi32(0x55, first, offset);
            const auto b = _mm256_maskz_permutexvar_epi32(0x55, second, offset);
            return gather_words_at(pointers_a, pointers_b, mask, a, b);
        }
    }
    static REFILL_TARGET Vector gather_words_at(Vector pointers_a, Vector pointers_b, unsigned mask,
                                                Vector offset_a, Vector offset_b) {
        if constexpr (Wide) {
            const auto a = _mm512_mask_i64gather_epi32(_mm256_setzero_si256(), mask,
                _mm512_add_epi64(pointers_a, offset_a), nullptr, 1);
            const auto b = _mm512_mask_i64gather_epi32(_mm256_setzero_si256(), mask >> half,
                _mm512_add_epi64(pointers_b, offset_b), nullptr, 1);
            return _mm512_inserti64x4(_mm512_castsi256_si512(a), b, 1);
        } else {
            const auto a = _mm256_mmask_i64gather_epi32(_mm_setzero_si128(), mask & pointer_mask,
                _mm256_add_epi64(pointers_a, offset_a), nullptr, 1);
            const auto b = _mm256_mmask_i64gather_epi32(_mm_setzero_si128(), mask >> half,
                _mm256_add_epi64(pointers_b, offset_b), nullptr, 1);
            return _mm256_inserti128_si256(_mm256_castsi128_si256(a), b, 1);
        }
    }
    static REFILL_TARGET Vector gather_transition(const int *table, Vector addr, unsigned mask, Vector old) {
        if constexpr (Wide) return _mm512_mask_i32gather_epi32(old, mask, addr, table, sizeof(Transition));
        else return _mm256_mmask_i32gather_epi32(old, mask, addr, table, sizeof(Transition));
    }
    static REFILL_TARGET Vector gather_transition_full(const int *table, Vector addr) {
        if constexpr (Wide) return _mm512_i32gather_epi32(addr, table, sizeof(Transition));
        else return _mm256_mmask_i32gather_epi32(set32(0), full, addr, table, sizeof(Transition));
    }
    template <unsigned Shift>
    static REFILL_TARGET Vector match_field(Vector indices, const void *field, unsigned mask, bool narrow) {
        if constexpr (Wide) {
            if (narrow) return _mm512_mask_i32gather_epi32(set32(0), mask,
                _mm512_slli_epi32(indices, Shift), field, match_gather_scale);
            const auto a = _mm512_cvtepu32_epi64(_mm512_castsi512_si256(indices));
            const auto b = _mm512_cvtepu32_epi64(_mm512_extracti64x4_epi64(indices, 1));
            const auto first = _mm512_mask_i64gather_epi32(_mm256_setzero_si256(), mask,
                _mm512_slli_epi64(a, Shift), field, match_gather_scale);
            const auto second = _mm512_mask_i64gather_epi32(_mm256_setzero_si256(), mask >> half,
                _mm512_slli_epi64(b, Shift), field, match_gather_scale);
            return _mm512_inserti64x4(_mm512_castsi256_si512(first), second, 1);
        } else {
            return _mm256_mmask_i32gather_epi32(set32(0), mask,
                _mm256_slli_epi32(indices, Shift), field, match_gather_scale);
        }
    }
};

#undef REFILL_OP

// Two independent groups let the processor overlap their transition reads.
template <typename S>
struct Flow {
    using V = typename S::Vector;
    V low, high;
    V packets, cursor;
    V pointers_a, pointers_b;
    unsigned active;
    unsigned uniform_cursor; // Zero means the individual cursor vector is in use.
};

struct TrieFlow {
    const RuntimeIndex::Trie &trie;
    const int *low;
    const int *high;
    const uint8_t *const *keys;
    uint32_t *matches;
    unsigned count;
    unsigned next = 0;
};

template <typename S>
REFILL_TARGET void start_flows(TrieFlow &search, Flow<S> &flow, unsigned slots) {
    if (!slots || search.next == search.count) return;
    const auto available = search.count - search.next;
    auto starting = unsigned(__builtin_popcount(slots));
    while (starting > available) {
        slots ^= 1u << (31 - __builtin_clz(slots));
        --starting;
    }
    const auto first = search.next;
    const auto lower = slots & S::pointer_mask;
    flow.pointers_a = S::expand_pointers(flow.pointers_a, lower, search.keys + first);
    flow.pointers_b = S::expand_pointers(flow.pointers_b, slots >> S::half,
        search.keys + first + __builtin_popcount(lower));
    const auto ids = S::add(S::set32(first), S::load(lane_indices));
    flow.packets = S::expand_indices(flow.packets, slots, ids);
    typename S::Vector addresses;
    if constexpr (S::gather_first) {
        const auto offset = S::set64(search.trie.offsets[0]);
        const auto input = S::gather_words_at(flow.pointers_a, flow.pointers_b, slots, offset, offset);
        addresses = S::add(S::set32(search.trie.root), S::mask_and(input, S::set32(255)));
    } else {
        uint32_t roots[S::lanes];
        for (unsigned lane = 0; lane < starting; ++lane) {
            // The first input field is a byte. It may be the only readable byte of a miss.
            roots[lane] = search.trie.root + search.keys[first + lane][search.trie.offsets[0]];
        }
        addresses = S::load_roots(slots, roots);
    }
    flow.low = S::gather_transition(search.low, addresses, slots, flow.low);
    flow.high = S::gather_transition(search.high, addresses, slots, flow.high);
    if (!flow.active) {
        flow.uniform_cursor = 1;
    } else {
        if (flow.uniform_cursor) flow.cursor = S::set32(flow.uniform_cursor);
        flow.cursor = S::replace(flow.cursor, slots, S::set32(1));
        flow.uniform_cursor = 0;
    }
    flow.active |= slots;
    search.next += starting;
}

template <typename S>
REFILL_TARGET void complete_flows(TrieFlow &search, Flow<S> &flow) {
    auto finished = S::completed(flow.low) & flow.active;
    while (finished) {
        const auto indices = S::mask_and(flow.low, S::set32(address_mask));
        S::scatter(search.matches, finished, flow.packets, indices);
        if constexpr (S::unmasked) {
            flow.low = S::replace(flow.low, finished, S::set32(static_cast<uint32_t>(idle)));
            flow.high = S::replace(flow.high, finished, S::set32(static_cast<uint32_t>(idle >> 32)));
        }
        flow.active ^= finished;
        start_flows(search, flow, finished);
        finished = S::completed(flow.low) & flow.active;
    }
}

template <typename S>
REFILL_TARGET typename S::Vector next_word(const TrieFlow &search, Flow<S> &flow) {
    if (!flow.active) return S::set32(0);
    if (flow.uniform_cursor) {
        const auto offset = S::set64(search.trie.offsets[flow.uniform_cursor++]);
        return S::gather_words_at(flow.pointers_a, flow.pointers_b, flow.active, offset, offset);
    }
    const auto offsets = S::offsets(search.trie.offsets, flow.active, flow.cursor);
    flow.cursor = S::add(flow.cursor, S::set32(1));
    return S::gather_words(flow.pointers_a, flow.pointers_b, flow.active, offsets);
}

template <typename S>
REFILL_TARGET typename S::Vector advance_flow(const TrieFlow &search, Flow<S> &flow, typename S::Vector word) {
    const auto addr = transition_address_avx512(word, flow.low, flow.high);
    if constexpr (S::unmasked) {
        // Inactive lanes receive zero bytes and advance back to the idle entry.
        flow.low = S::gather_transition_full(search.low, addr);
        flow.high = S::gather_transition_full(search.high, addr);
    } else if constexpr (S::qword_gather) {
        static_assert(S::wide && sizeof(Transition) == 8);
        // Each gather reads eight complete transitions. Split their halves back into sixteen 32-bit lanes.
        const auto zero = _mm512_setzero_si512();
        const auto lower = _mm512_mask_i32gather_epi64(zero, static_cast<__mmask8>(flow.active),
            _mm512_castsi512_si256(addr), search.low, sizeof(Transition));
        const auto upper = _mm512_mask_i32gather_epi64(zero, static_cast<__mmask8>(flow.active >> S::half),
            _mm512_extracti64x4_epi64(addr, 1), search.low, sizeof(Transition));
        const auto even = _mm512_setr_epi32(0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30);
        const auto odd = _mm512_setr_epi32(1, 3, 5, 7, 9, 11, 13, 15, 17, 19, 21, 23, 25, 27, 29, 31);
        // Completion ignores inactive lanes, and the next refill replaces both halves of their state.
        flow.low = _mm512_permutex2var_epi32(lower, even, upper);
        flow.high = _mm512_permutex2var_epi32(lower, odd, upper);
    } else {
        flow.low = S::gather_transition(search.low, addr, flow.active, flow.low);
        flow.high = S::gather_transition(search.high, addr, flow.active, flow.high);
    }
    return S::advance_word(word);
}

template <typename S>
REFILL_TARGET void reset_flow(Flow<S> &flow) {
    const auto zero = S::set32(0);
    flow.low = S::set32(S::unmasked ? static_cast<uint32_t>(idle) : 0);
    flow.high = S::set32(S::unmasked ? static_cast<uint32_t>(idle >> 32) : 0);
    flow.packets = zero;
    flow.cursor = zero;
    flow.pointers_a = zero;
    flow.pointers_b = zero;
    flow.active = 0;
    flow.uniform_cursor = 0;
}

template <typename S>
REFILL_TARGET void traverse(TrieFlow &search, Flow<S> &a, Flow<S> &b) {
    reset_flow(a);
    reset_flow(b);
    start_flows(search, a, S::full);
    start_flows(search, b, S::full);
    while (a.active | b.active) {
        complete_flows(search, a);
        complete_flows(search, b);
        if (!(a.active | b.active)) break;
        auto word_a = next_word(search, a);
        auto word_b = next_word(search, b);
        // Successful hits end at the word boundary. Earlier misses remain misses.
        for (unsigned byte = 0; byte < 4; ++byte) {
            word_a = advance_flow(search, a, word_a);
            word_b = advance_flow(search, b, word_b);
        }
    }
}

template <typename S, bool PairResults, unsigned Shift>
REFILL_TARGET void resolve_single(unsigned trie_count, const uint32_t *value_table, const int32_t *priority_table,
                                  const VectorMatchIndices &indices, uint32_t *results, unsigned count, bool narrow) {
    const auto lanes = [&](unsigned first, unsigned mask) REFILL_TARGET {
        auto hit = S::load_indices(indices[0] + first, mask);
        auto values = S::template match_field<Shift>(hit, value_table, mask, narrow);
        if (trie_count > 1) {
            auto weights = S::template match_field<Shift>(hit, priority_table, mask, narrow);
            for (unsigned i = 1; i < trie_count; ++i) {
                hit = S::load_indices(indices[i] + first, mask);
                const auto next = S::template match_field<Shift>(hit, value_table, mask, narrow);
                const auto weight = S::template match_field<Shift>(hit, priority_table, mask, narrow);
                const auto wins = S::at_least(weight, weights);
                values = S::replace(values, wins, next);
                weights = S::replace(weights, wins, weight);
            }
        }
        return values;
    };
    unsigned first = 0;
    if constexpr (PairResults) {
        for (; first + 2 * S::lanes <= count; first += 2 * S::lanes) {
            const auto a = lanes(first, S::full);
            const auto b = lanes(first + S::lanes, S::full);
            S::store_results(results + first, S::full, a);
            S::store_results(results + first + S::lanes, S::full, b);
        }
    }
    for (; first < count; first += S::lanes) {
        const auto mask = (1u << std::min(S::lanes, count - first)) - 1;
        S::store_results(results + first, mask, lanes(first, mask));
    }
}

template <typename S, bool PairResults>
REFILL_TARGET void resolve(const RuntimeIndex &index, const MatchTable &matches,
                           const VectorMatchIndices &indices, uint32_t *results, unsigned count) {
    if (matches.compact) {
        const auto *table = matches.single();
        static_assert(sizeof(SingleMatch) == match_gather_scale && address_mask <= INT32_MAX);
        resolve_single<S, PairResults, 0>(index.trie_count, &table->value, &table->priority, indices, results,
                                          count, true);
        return;
    }
    const bool narrow = index.bytes <= match_offset_32bit_limit;
    if (!S::wide && !narrow) {
        for (unsigned i = 0; i < count; ++i) results[i] = resolve_match(index, matches, indices, i);
        return;
    }
    const auto *table = matches.full();
    resolve_single<S, PairResults, match_index_shift>(index.trie_count, table->values.data(), table->priorities.data(),
                                                      indices, results, count, narrow);
}

template <typename S, bool PairResults = false>
REFILL_TARGET __attribute__((force_align_arg_pointer))
void search_refill(const RuntimeIndex &index, const MatchTable &matches,
                   const uint8_t *const *keys, uint32_t *results, std::size_t count, unsigned categories) {
    VectorMatchIndices indices;
    using Group = Flow<S>;
    // Use explicit alignment because GCC's ASan fake stack can be under-aligned.
    std::byte storage[2 * sizeof(Group) + alignof(Group) - 1];
    void *slot = storage;
    std::size_t space = sizeof(storage);
    auto *aligned = static_cast<std::byte *>(std::align(alignof(Group), 2 * sizeof(Group), slot, space));
    auto &a = *::new (aligned) Group;
    auto &b = *::new (aligned + sizeof(Group)) Group;
    const auto *transitions = reinterpret_cast<const std::byte *>(index.transitions);
    const auto *low = reinterpret_cast<const int *>(transitions);
    const auto *high = reinterpret_cast<const int *>(transitions + sizeof(uint32_t));
    while (count) {
        const auto batch = static_cast<unsigned>(std::min<std::size_t>(count, vector_lookup_chunk));
        for (unsigned i = 0; i < index.trie_count; ++i) {
            TrieFlow trie{index.tries[i], low, high, keys, indices[i], batch};
            traverse<S>(trie, a, b);
        }
        if (categories > 1) resolve_categories_avx512<S::wide>(index, matches.full(), indices, results, batch, categories);
        else resolve<S, PairResults>(index, matches, indices, results, batch);
        keys += batch;
        results += batch * categories;
        count -= batch;
    }
}

#undef REFILL_TARGET

} // namespace

void classify_avx512_refill(const RuntimeIndex &index, const MatchTable &matches,
                            const uint8_t *const *keys, uint32_t *results, std::size_t count,
                            unsigned categories, bool wide) {
    if (wide) search_refill<Simd<true>>(index, matches, keys, results, count, categories);
    else search_refill<Simd<false>>(index, matches, keys, results, count, categories);
}

void classify_avx512_idle(const RuntimeIndex &index, const MatchTable &matches,
                          const uint8_t *const *keys, uint32_t *results, std::size_t count,
                          unsigned categories, bool wide) {
    if (wide) search_refill<Simd<true, true>>(index, matches, keys, results, count, categories);
    else search_refill<Simd<false, true>>(index, matches, keys, results, count, categories);
}

void classify_avx512_pair(const RuntimeIndex &index, const MatchTable &matches,
                          const uint8_t *const *keys, uint32_t *results, std::size_t count,
                          unsigned categories, bool wide) {
    if (wide && categories == 1) search_refill<Simd<true>, true>(index, matches, keys, results, count, categories);
    else classify_avx512_refill(index, matches, keys, results, count, categories, wide);
}

void classify_avx512_first_gather(const RuntimeIndex &index, const MatchTable &matches,
                                  const uint8_t *const *keys, uint32_t *results, std::size_t count,
                                  unsigned categories, bool wide) {
    if (wide) search_refill<Simd<true, false, true>>(index, matches, keys, results, count, categories);
    else classify_avx512_refill(index, matches, keys, results, count, categories, wide);
}

void classify_avx512_qword_gather(const RuntimeIndex &index, const MatchTable &matches,
                                  const uint8_t *const *keys, uint32_t *results, std::size_t count,
                                  unsigned categories, bool wide) {
    if (wide) search_refill<Simd<true, false, false, true>>(index, matches, keys, results, count, categories);
    else classify_avx512_refill(index, matches, keys, results, count, categories, wide);
}

} // namespace cppacl::detail
#endif
