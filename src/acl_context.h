#ifndef CPPACL_ACL_CONTEXT_H
#define CPPACL_ACL_CONTEXT_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <memory_resource>
#include <vector>

#include "acl_memory.h"

namespace cppacl {

constexpr unsigned acl_max_fields = 64;
constexpr unsigned acl_max_categories = 16;
constexpr int acl_socket_any = -1;
constexpr int32_t acl_max_priority = (1 << 29) - 1;

enum class FieldType : uint8_t { Mask, Range, Bitmask };
enum class AclAlgorithm : uint8_t {
    Automatic, Scalar, Avx2, Avx512, Sse, Avx512X16, Avx512Refill, Avx2Refill, SseRefill,
    Avx512Idle, Avx512X16Idle, Avx512X32Pair,
    // All keys must have four readable bytes starting at the first field.
    Avx512X32FirstGather,
    Avx512X32QwordGather
};

struct FieldDef {
    FieldType type;
    uint8_t size;
    uint8_t field_index;
    uint8_t input_index;
    uint32_t offset;
};

struct FieldValue {
    uint64_t value;
    uint64_t mask_range;
};

template <std::size_t Fields>
struct AclRuleFor {
    static_assert(Fields > 0 && Fields <= acl_max_fields);
    uint32_t category_mask = 0;
    int32_t priority = 0;
    uint32_t userdata = 0;
    std::array<FieldValue, Fields> fields{};

    constexpr AclRuleFor() = default;

    // Keep the existing C++ initialization order with DPDK's record layout.
    constexpr AclRuleFor(uint32_t result, uint32_t categories = 0, int32_t weight = 0,
                         std::array<FieldValue, Fields> values = {})
        : category_mask(categories), priority(weight), userdata(result), fields(values) {}
};

using AclRule = AclRuleFor<acl_max_fields>;

struct AclConfig {
    std::vector<FieldDef> fields;
    unsigned categories = 1;
    std::size_t max_index_bytes = 0;
    IndexPagePolicy index_pages = IndexPagePolicy::Default;
    // Per-attempt build pool budget. Zero leaves the pool unlimited.
    std::size_t max_build_bytes = 0;
    IndexDeduplication deduplication = IndexDeduplication::Disabled;
};

class AclContext {
public:
    explicit AclContext(std::size_t max_rules);
    // Reserve max_rules records of rule_fields fields at construction.
    // The resource supplies the context, rules, and ordinary index allocations.
    // PreferHugePages can use a separate mapping for the runtime index.
    // Keep it alive until the context is destroyed.
    AclContext(std::size_t max_rules, unsigned rule_fields,
               std::pmr::memory_resource *memory = std::pmr::get_default_resource());
    // On Linux, assign the rules and runtime index to the given NUMA node.
    AclContext(std::size_t max_rules, unsigned rule_fields, int socket_id);
    ~AclContext();

    // Rule changes take effect at the next build. Build clears the old index
    // before compiling and rejects a configuration with no active rules.
    // Each batch uses the record width configured on the context.
    void add_rules(const AclRule *rules, std::size_t count) {
        add_rules<acl_max_fields>(rules, count);
    }
    template <std::size_t Fields>
    void add_rules(const AclRuleFor<Fields> *rules, std::size_t count) {
        using Rule = AclRuleFor<Fields>;
        static_assert(sizeof(Rule) == offsetof(Rule, fields) + Fields * sizeof(FieldValue));
        add_rule_bytes(reinterpret_cast<const std::byte *>(rules), count, Fields);
    }
    void reset_rules();
    void reset();
    void build(const AclConfig &config);

    // Each data pointer addresses a network-order key laid out by FieldDef.
    // Categories must be 1, 4, 8, 12 or 16. Results are packet-major.
    // The caller supplies valid key buffers and space for count * categories results.
    // Misses produce zero. Equal priority has no specified winner.
    void classify(const uint8_t *const *data, uint32_t *results,
                  std::size_t count, unsigned categories = 1) const;
    // Supported vector paths handle all category counts. Short batches use narrower kernels or scalar.
    void classify(const uint8_t *const *data, uint32_t *results,
                  std::size_t count, unsigned categories, AclAlgorithm algorithm) const;
    std::size_t trie_count() const;
    std::size_t index_bytes() const;

private:
    AclContext(std::size_t max_rules, unsigned rule_fields,
               std::unique_ptr<std::pmr::memory_resource> owned_memory,
               std::pmr::memory_resource *memory, int socket_id);
    void add_rule_bytes(const std::byte *rules, std::size_t count, unsigned field_count);
    struct State;
    std::unique_ptr<std::pmr::memory_resource> owned_memory_;
    std::pmr::memory_resource *memory_;
    State *state_;
    int socket_id_;
};

} // namespace cppacl

#endif
