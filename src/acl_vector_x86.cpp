/*
 * Portions based on DPDK ACL v25.11.
 * Copyright (c) 2010-2014, 2020 Intel Corporation. BSD-3-Clause, see LICENSE.
 */
#include "acl_internal.h"

#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
#include "acl_vector_match.h"
#endif

namespace cppacl::detail {

#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
namespace {

constexpr unsigned avx512_wide = 32;
constexpr unsigned avx512_narrow = 16;
constexpr unsigned avx2_width = 16;
constexpr unsigned sse_min_width = 4;

std::size_t run_sse(const RuntimeIndex &index, const MatchTable &matches, const uint8_t *const *keys,
                    uint32_t *results, std::size_t count, unsigned categories) {
    if (count < sse_min_width) return 0;
    classify_sse_refill(index, matches, keys, results, count, categories);
    return count;
}

std::size_t run_avx2(const RuntimeIndex &index, const MatchTable &matches, const uint8_t *const *keys,
                     uint32_t *results, std::size_t count, unsigned categories) {
    if (count < avx2_width) return run_sse(index, matches, keys, results, count, categories);
    classify_avx2_refill(index, matches, keys, results, count, categories);
    return count;
}

template <bool Wide, bool HasSse, auto Classify = classify_avx512_refill>
std::size_t run_avx512(const RuntimeIndex &index, const MatchTable &matches, const uint8_t *const *keys,
                       uint32_t *results, std::size_t count, unsigned categories) {
    std::size_t processed = 0;
    // Run complete chunks first and select one kernel for the final chunk.
    if (count > vector_lookup_chunk) {
        processed = (count - 1) / vector_lookup_chunk * vector_lookup_chunk;
        Classify(index, matches, keys, results, processed, categories, Wide);
        keys += processed;
        results += processed * categories;
    }

    const auto remaining = count - processed;
    if (remaining >= avx512_narrow) {
        Classify(index, matches, keys, results, remaining, categories, Wide && remaining >= avx512_wide);
        return count;
    }
    if constexpr (HasSse) return processed + run_sse(index, matches, keys, results, remaining, categories);
    return processed;
}

} // namespace
#endif

VectorClassifier select_vector_classifier([[maybe_unused]] AclAlgorithm algorithm) noexcept {
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
    if (algorithm == AclAlgorithm::Scalar) return nullptr;

    constexpr auto size = static_cast<std::size_t>(AclAlgorithm::Avx512X32QwordGather) + 1;
    static const auto classifiers = [] {
        __builtin_cpu_init();
        const bool sse = __builtin_cpu_supports("sse4.1");
        const bool avx2 = sse && __builtin_cpu_supports("avx2");
        const bool avx512 = __builtin_cpu_supports("avx512f") && __builtin_cpu_supports("avx512bw") &&
                            __builtin_cpu_supports("avx512cd") && __builtin_cpu_supports("avx512vl") &&
                            __builtin_cpu_supports("popcnt");
        const VectorClassifier sse_classifier = sse ? run_sse : nullptr;
        const VectorClassifier avx2_classifier = avx2 ? run_avx2 : nullptr;
        const VectorClassifier wide_classifier = avx512 ? (sse ? run_avx512<true, true> :
                                                               run_avx512<true, false>) : nullptr;
        const VectorClassifier narrow_classifier = avx512 ? (sse ? run_avx512<false, true> :
                                                                 run_avx512<false, false>) : nullptr;
        std::array<VectorClassifier, size> table{};
        table[static_cast<std::size_t>(AclAlgorithm::Automatic)] =
            avx512 ? wide_classifier : avx2 ? avx2_classifier : sse_classifier;
        table[static_cast<std::size_t>(AclAlgorithm::Avx2)] = avx2_classifier;
        table[static_cast<std::size_t>(AclAlgorithm::Avx512)] = wide_classifier;
        table[static_cast<std::size_t>(AclAlgorithm::Sse)] = sse_classifier;
        table[static_cast<std::size_t>(AclAlgorithm::Avx512X16)] = narrow_classifier;
        table[static_cast<std::size_t>(AclAlgorithm::Avx512Refill)] = wide_classifier;
        table[static_cast<std::size_t>(AclAlgorithm::Avx2Refill)] = avx2_classifier;
        table[static_cast<std::size_t>(AclAlgorithm::SseRefill)] = sse_classifier;
        if (avx512) {
            table[static_cast<std::size_t>(AclAlgorithm::Avx512Idle)] = sse ?
                run_avx512<true, true, classify_avx512_idle> : run_avx512<true, false, classify_avx512_idle>;
            table[static_cast<std::size_t>(AclAlgorithm::Avx512X16Idle)] = sse ?
                run_avx512<false, true, classify_avx512_idle> : run_avx512<false, false, classify_avx512_idle>;
            table[static_cast<std::size_t>(AclAlgorithm::Avx512X32Pair)] = sse ?
                run_avx512<true, true, classify_avx512_pair> : run_avx512<true, false, classify_avx512_pair>;
            table[static_cast<std::size_t>(AclAlgorithm::Avx512X32FirstGather)] = sse ?
                run_avx512<true, true, classify_avx512_first_gather> :
                run_avx512<true, false, classify_avx512_first_gather>;
            table[static_cast<std::size_t>(AclAlgorithm::Avx512X32QwordGather)] = sse ?
                run_avx512<true, true, classify_avx512_qword_gather> :
                run_avx512<true, false, classify_avx512_qword_gather>;
        }
        return table;
    }();

    const auto slot = static_cast<std::size_t>(algorithm);
    if (slot < classifiers.size()) return classifiers[slot];
#endif
    return nullptr;
}

} // namespace cppacl::detail
