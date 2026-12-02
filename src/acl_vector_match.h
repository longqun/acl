#ifndef CPPACL_ACL_VECTOR_MATCH_H
#define CPPACL_ACL_VECTOR_MATCH_H

#include "acl_internal.h"

namespace cppacl::detail {

constexpr unsigned vector_lookup_chunk = 256;
using VectorMatchIndices = uint32_t[max_tries][vector_lookup_chunk];

inline uint32_t resolve_match(const RuntimeIndex &index, const MatchTable &matches,
                              const VectorMatchIndices &indices, unsigned packet) {
    auto best = indices[0][packet];
    for (unsigned trie = 1; trie < index.trie_count; ++trie) {
        const auto candidate = indices[trie][packet];
        if (matches.first(candidate).priority >= matches.first(best).priority) best = candidate;
    }
    return matches.first(best).value;
}

} // namespace cppacl::detail

#endif
