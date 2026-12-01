#ifndef CPPACL_ACL_VECTOR_AVX512_H
#define CPPACL_ACL_VECTOR_AVX512_H

/* Portions based on DPDK ACL v25.11, copyright (c) 2020 Intel Corporation. */
#include "acl_vector_match.h"
#include <immintrin.h>

namespace cppacl::detail {

// Keep both masks outside the page-offset window that delays loads on Skylake Xeon
// when gather is in flight. Named memory operands retain the alignment at link time.
alignas(128) inline constexpr uint32_t dfa_input_shuffle[]{
    0x00000000, 0x04040404, 0x08080808, 0x0c0c0c0c,
    0x00000000, 0x04040404, 0x08080808, 0x0c0c0c0c,
    0x00000000, 0x04040404, 0x08080808, 0x0c0c0c0c,
    0x00000000, 0x04040404, 0x08080808, 0x0c0c0c0c,
};
alignas(128) inline constexpr uint32_t dfa_group_shuffle[]{
    0xffffff00, 0xffffff04, 0xffffff08, 0xffffff0c,
    0xffffff00, 0xffffff04, 0xffffff08, 0xffffff0c,
    0xffffff00, 0xffffff04, 0xffffff08, 0xffffff0c,
    0xffffff00, 0xffffff04, 0xffffff08, 0xffffff0c,
};

__attribute__((target("avx512f,avx512bw,avx512cd")))
inline __m512i transition_address_avx512(__m512i input, __m512i low, __m512i high) {
    const auto mask = _mm512_set1_epi32(address_mask);
    __m512i repeated;
    asm("vpshufb {%2, %1, %0|%0, %1, %2}" : "=v"(repeated) : "v"(input), "m"(dfa_input_shuffle));
    __m512i offset_byte;
    asm("vpaddb {%2, %1, %0|%0, %1, %2}" : "=v"(offset_byte)
        : "v"(_mm512_srli_epi32(repeated, 30)), "m"(dfa_group_shuffle));
    const auto dfa = _mm512_sub_epi32(_mm512_srli_epi32(repeated, 24),
                                     _mm512_shuffle_epi8(high, offset_byte));
    const auto greater = _mm512_cmpgt_epi8_mask(repeated, high);
    const auto leading = _mm512_lzcnt_epi32(_mm512_maskz_set1_epi8(greater, -1));
    const auto ranges = _mm512_sub_epi32(_mm512_set1_epi32(4), _mm512_srli_epi32(leading, 3));
    const auto is_dfa = _mm512_testn_epi32_mask(_mm512_set1_epi32(~address_mask), low);
    const auto offset = _mm512_mask_blend_epi32(is_dfa, ranges, dfa);
    return _mm512_add_epi32(_mm512_and_si512(low, mask), offset);
}

__attribute__((target("avx512f,avx512bw,avx512cd,avx512vl")))
inline __m256i transition_address_avx512(__m256i input, __m256i low, __m256i high) {
    const auto mask = _mm256_set1_epi32(address_mask);
    __m256i repeated;
    asm("vpshufb {%2, %1, %0|%0, %1, %2}" : "=v"(repeated) : "v"(input), "m"(dfa_input_shuffle));
    __m256i offset_byte;
    asm("vpaddb {%2, %1, %0|%0, %1, %2}" : "=v"(offset_byte)
        : "v"(_mm256_srli_epi32(repeated, 30)), "m"(dfa_group_shuffle));
    const auto dfa = _mm256_sub_epi32(_mm256_srli_epi32(repeated, 24),
                                     _mm256_shuffle_epi8(high, offset_byte));
    const auto greater = _mm256_cmpgt_epi8_mask(repeated, high);
    const auto leading = _mm256_lzcnt_epi32(_mm256_maskz_set1_epi8(greater, -1));
    const auto ranges = _mm256_sub_epi32(_mm256_set1_epi32(4), _mm256_srli_epi32(leading, 3));
    const auto is_dfa = _mm256_testn_epi32_mask(_mm256_set1_epi32(~address_mask), low);
    const auto offset = _mm256_mask_blend_epi32(is_dfa, ranges, dfa);
    return _mm256_add_epi32(_mm256_and_si256(low, mask), offset);
}

constexpr unsigned match_index_shift = 4;
constexpr unsigned match_gather_scale = 8;
constexpr std::size_t match_offset_32bit_limit = (uint64_t{1} << 31) * match_gather_scale;
static_assert(sizeof(MatchResult) == (1u << match_index_shift) * match_gather_scale);

template <bool Wide>
__attribute__((target("avx512f,avx512bw,avx512cd,avx512vl")))
inline void resolve_categories_avx512(const RuntimeIndex &index, const MatchResult *matches,
                                      const VectorMatchIndices &indices, uint32_t *results,
                                      unsigned count, unsigned categories) {
    // X16 resolves all category counts in four-category groups.
    if (!Wide || categories <= 8) {
        for (unsigned packet = 0; packet < count; ++packet, results += categories) {
            const auto &first = matches[indices[0][packet]];
            for (unsigned category = 0; category < categories; category += 4) {
                const auto load = [category](const auto &fields) {
                    return _mm_loadu_si128(reinterpret_cast<const __m128i_u *>(fields.data() + category));
                };
                auto values = load(first.values);
                auto weights = load(first.priorities);
                for (unsigned trie = 1; trie < index.trie_count; ++trie) {
                    const auto &match = matches[indices[trie][packet]];
                    const auto weight = load(match.priorities);
                    const auto keep = _mm_cmpgt_epi32_mask(weights, weight);
                    values = _mm_mask_mov_epi32(load(match.values), keep, values);
                    weights = _mm_mask_mov_epi32(weight, keep, weights);
                }
                _mm_storeu_si128(reinterpret_cast<__m128i_u *>(results + category), values);
            }
        }
        return;
    }

    const auto mask = static_cast<__mmask16>((1u << categories) - 1);
    for (unsigned packet = 0; packet < count; ++packet, results += categories) {
        const auto &first = matches[indices[0][packet]];
        auto values = _mm512_maskz_loadu_epi32(mask, first.values.data());
        auto weights = _mm512_maskz_loadu_epi32(mask, first.priorities.data());
        for (unsigned trie = 1; trie < index.trie_count; ++trie) {
            const auto &match = matches[indices[trie][packet]];
            const auto weight = _mm512_maskz_loadu_epi32(mask, match.priorities.data());
            const auto keep = _mm512_cmpgt_epi32_mask(weights, weight);
            const auto next = _mm512_maskz_loadu_epi32(mask, match.values.data());
            values = _mm512_mask_mov_epi32(next, keep, values);
            weights = _mm512_mask_mov_epi32(weight, keep, weights);
        }
        _mm512_mask_storeu_epi32(results, mask, values);
    }
}

} // namespace cppacl::detail

#endif
