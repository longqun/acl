#ifndef CPPACL_TRIE_MATCHER_H
#define CPPACL_TRIE_MATCHER_H

#include <array>
#include <cstddef>
#include <memory>

#include "acl_memory.h"
#include "query_params.h"
#include "rule.h"

namespace cppacl {

enum class TupleField { SourceIp, DestinationIp, SourcePort, DestinationPort };
using FieldOrder = std::array<TupleField, 4>;

// Evaluate a policy before configuring a matcher. The ports share a wire-order group.
FieldOrder choose_field_order(const acl_rule *rules, std::size_t count, std::size_t max_index_bytes = 0);
FieldOrder choose_field_order(const acl_rule *rules, std::size_t count, std::size_t max_index_bytes,
                             std::size_t max_build_bytes);
FieldOrder choose_field_order(const acl_rule *rules, std::size_t count, std::size_t max_index_bytes,
                             std::size_t max_build_bytes, IndexDeduplication deduplication);

class TrieMatcher {
public:
    TrieMatcher();
    ~TrieMatcher();

    // A successful build replaces the snapshot. On error, build throws and
    // the previous snapshot stays usable. The input rules are copied.
    // The protocol byte stays first, followed by the fields in this order.
    // Limit bytes in the runtime input metadata, transitions, and match records.
    // Zero uses the default split threshold without a byte limit.
    void build(const acl_rule *rules, std::size_t count, const FieldOrder &order,
               std::size_t max_index_bytes = 0);
    void build(const acl_rule *rules, std::size_t count, const FieldOrder &order,
               std::size_t max_index_bytes, IndexPagePolicy pages);
    // Limit the build pool per attempt. Zero leaves the pool unlimited.
    void build(const acl_rule *rules, std::size_t count, const FieldOrder &order,
               std::size_t max_index_bytes, IndexPagePolicy pages, std::size_t max_build_bytes);
    void build(const acl_rule *rules, std::size_t count, const FieldOrder &order,
               std::size_t max_index_bytes, IndexPagePolicy pages, std::size_t max_build_bytes,
               IndexDeduplication deduplication);
    FieldOrder field_order() const;

    // Results are valid until the next successful build or destruction.
    // Concurrent queries are safe. Synchronize build and destruction with readers.
    const acl_rule *match(const query_params &query) const;
    void classify(const query_params *queries, const acl_rule **results,
                  std::size_t count) const;
    // Pack at most 64, 128 or 256 queries per internal batch.
    void classify(const query_params *queries, const acl_rule **results,
                  std::size_t count, std::size_t batch_size) const;

    std::size_t trie_count() const;
    std::size_t index_bytes() const;

private:
    template <std::size_t Batch>
    void classify_batches(const query_params *queries, const acl_rule **results, std::size_t count) const;

    struct Snapshot;
    std::unique_ptr<Snapshot> snapshot_;
};

} // namespace cppacl

#endif
