#ifndef CPPACL_ACL_VECTOR_MATCH_H
#define CPPACL_ACL_VECTOR_MATCH_H

#include "acl_internal.h"

namespace cppacl::detail {

constexpr unsigned vector_lookup_chunk = 256;
using VectorMatchIndices = uint32_t[max_tries][vector_lookup_chunk];

inline uint32_t resolve_match(const RuntimeIndex &index, const MatchResult *matches,
                              const VectorMatchIndices &indices, unsigned packet) {
    auto best = indices[0][packet];
    for (unsigned trie = 1; trie < index.trie_count; ++trie) {
        const auto candidate = indices[trie][packet];
        if (matches[candidate].priorities[0] >= matches[best].priorities[0]) best = candidate;
    }
    return matches[best].values[0];
}

} // namespace cppacl::detail

#endif
