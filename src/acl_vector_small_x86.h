#ifndef CPPACL_ACL_VECTOR_SMALL_X86_H
#define CPPACL_ACL_VECTOR_SMALL_X86_H

/* Portions based on DPDK ACL v25.11, copyright (c) 2010-2014 Intel Corporation. */
#include "acl_internal.h"
#include <immintrin.h>

namespace cppacl::detail {

struct SseFlow {
    __m128i first;
    __m128i second;
};

__attribute__((target("sse4.1")))
inline __m128i sse_low(SseFlow flow) {
    return _mm_castps_si128(_mm_shuffle_ps(_mm_castsi128_ps(flow.first), _mm_castsi128_ps(flow.second), 0x88));
}

__attribute__((target("sse4.1")))
inline __m128i sse_high(SseFlow flow) {
    return _mm_castps_si128(_mm_shuffle_ps(_mm_castsi128_ps(flow.first), _mm_castsi128_ps(flow.second), 0xdd));
}

__attribute__((target("sse4.1")))
inline SseFlow sse_transition(const Transition *table, __m128i input, SseFlow flow) {
    const auto low = sse_low(flow);
    const auto high = sse_high(flow);
    const auto repeated = _mm_shuffle_epi8(input, _mm_set_epi32(0x0c0c0c0c, 0x08080808, 0x04040404, 0));
    const auto shuffle = _mm_add_epi8(_mm_srli_epi32(repeated, 30), _mm_set_epi32(-244, -248, -252, -256));
    const auto dfa = _mm_sub_epi32(_mm_srli_epi32(repeated, 24), _mm_shuffle_epi8(high, shuffle));
    const auto greater = _mm_cmpgt_epi8(repeated, high);
    // Signing each comparison byte by itself converts -1 and 0 to 1 and 0.
    const auto bits = _mm_sign_epi8(greater, greater);
    const auto pairs = _mm_maddubs_epi16(bits, bits);
    const auto ranges = _mm_madd_epi16(pairs, _mm_set1_epi16(1));
    const auto index_bits = _mm_set1_epi32(address_mask);
    const auto is_dfa = _mm_cmpeq_epi32(_mm_andnot_si128(index_bits, low), _mm_setzero_si128());
    const auto address = _mm_add_epi32(_mm_and_si128(low, index_bits), _mm_blendv_epi8(ranges, dfa, is_dfa));
    const auto a = table[_mm_cvtsi128_si32(address)];
    const auto b = table[_mm_extract_epi32(address, 1)];
    const auto c = table[_mm_extract_epi32(address, 2)];
    const auto d = table[_mm_extract_epi32(address, 3)];
    return {_mm_set_epi64x(b, a), _mm_set_epi64x(d, c)};
}

__attribute__((target("avx2")))
inline __m256i transition_address_avx2(__m256i input, __m256i low, __m256i high) {
    const auto mask = _mm256_set1_epi32(address_mask);
    const auto lane = _mm256_set_epi32(12, 8, 4, 0, 12, 8, 4, 0);
    const auto pick = _mm256_mullo_epi32(lane, _mm256_set1_epi32(0x01010101));
    const auto repeated = _mm256_shuffle_epi8(input, pick);
    const auto offset_byte = _mm256_add_epi8(_mm256_srli_epi32(repeated, 30),
                                             _mm256_or_si256(lane, _mm256_set1_epi32(0xffffff00)));
    const auto dfa = _mm256_sub_epi32(_mm256_srli_epi32(repeated, 24),
                                     _mm256_shuffle_epi8(high, offset_byte));
    const auto greater = _mm256_cmpgt_epi8(repeated, high);
    const auto bits = _mm256_sign_epi8(greater, greater);
    const auto pairs = _mm256_maddubs_epi16(bits, bits);
    const auto ranges = _mm256_madd_epi16(pairs, _mm256_set1_epi16(1));
    const auto is_dfa = _mm256_cmpeq_epi32(_mm256_andnot_si256(mask, low), _mm256_setzero_si256());
    const auto offset = _mm256_blendv_epi8(ranges, dfa, is_dfa);
    return _mm256_add_epi32(_mm256_and_si256(low, mask), offset);
}

} // namespace cppacl::detail

#endif
