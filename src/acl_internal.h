#ifndef CPPACL_ACL_INTERNAL_H
#define CPPACL_ACL_INTERNAL_H

#include "acl_context.h"

#include <algorithm>
#include <cassert>
#include <cstring>
#include <limits>
#include <utility>

namespace cppacl::detail {

constexpr unsigned alphabet_size = 256;
constexpr unsigned max_tries = 8;
constexpr unsigned offset_count = 2 * acl_max_fields;
constexpr std::size_t cache_line = 64;
constexpr std::size_t build_pool_alignment = 8;
constexpr std::size_t align_to(std::size_t size, std::size_t alignment) {
    return (size + alignment - 1) & ~(alignment - 1);
}
constexpr std::size_t transition_table_offset = align_to(max_tries * offset_count * sizeof(uint32_t), cache_line);

enum BitmapIntersection : unsigned {
    LeftOutside = 1,
    RightOutside = 2,
    Overlap = 4,
};

struct ByteMask {
    static constexpr unsigned word_bits = std::numeric_limits<uint32_t>::digits;
    std::array<uint32_t, alphabet_size / word_bits> words;

    static ByteMask interval(unsigned first, unsigned last);
    static ByteMask matching(unsigned value, unsigned mask);
    void set(unsigned byte) { words[byte / word_bits] |= uint32_t{1} << (byte % word_bits); }
    bool test(unsigned byte) const {
        return (words[byte / word_bits] & (uint32_t{1} << (byte % word_bits))) != 0;
    }
    bool empty() const;
    unsigned intersection(const ByteMask &other, ByteMask &common) const;
    bool remove(const ByteMask &other);
    void include(const ByteMask &other);
};

constexpr ByteMask all_bytes{{UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX,
                              UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX}};

struct Field {
    FieldType type = FieldType::Range;
    unsigned size = 0;
    uint64_t value = 0;
    uint64_t limit = 0;
    unsigned wildness = 0;
};

Field make_field(FieldType type, unsigned size, uint64_t value, uint64_t limit);

struct Rule {
    ByteMask first{};
    std::vector<Field> fields;
    uint32_t userdata = 0;
    uint32_t category_mask = 1;
    int32_t priority = 0;
};

struct RuleHeader {
    uint32_t category_mask;
    int32_t priority;
    uint32_t userdata;
};

static_assert(offsetof(AclRuleFor<1>, userdata) == offsetof(RuleHeader, userdata));
static_assert(offsetof(AclRuleFor<1>, category_mask) == offsetof(RuleHeader, category_mask));
static_assert(offsetof(AclRuleFor<1>, priority) == offsetof(RuleHeader, priority));

constexpr std::size_t rule_fields_offset = offsetof(AclRuleFor<1>, fields);

inline RuleHeader read_rule_header(const std::byte *rule) {
    RuleHeader header;
    std::memcpy(&header, rule, sizeof(header));
    return header;
}

inline FieldValue read_rule_field(const std::byte *rule, unsigned index) {
    FieldValue field;
    std::memcpy(&field, rule + rule_fields_offset + index * sizeof(field), sizeof(field));
    return field;
}

struct NativeRules {
    const std::byte *data;
    std::size_t stride;
    std::size_t count;
};

struct InputGroup {
    uint32_t offset = 0;
    unsigned size = 4;
    unsigned field_count = 0;
    std::array<uint8_t, 4> fields{};
};

struct Layout {
    uint32_t first_offset = 0;
    std::vector<InputGroup> groups;
};

struct MatchResult {
    std::array<uint32_t, acl_max_categories> values;
    std::array<int32_t, acl_max_categories> priorities;
};

static_assert(sizeof(MatchResult) == 128);

using Transition = uint64_t;
constexpr unsigned type_shift = 29;
constexpr uint32_t address_mask = (uint32_t{1} << type_shift) - 1;
enum NodeType : uint32_t { Dfa = 0, Single = 1, QRange = 3, Match = 4 };
constexpr Transition unresolved = UINT64_MAX;
constexpr uint32_t signed_bounds_end = 0x7f7f7f7fu;

constexpr Transition transition(NodeType type, uint32_t address, uint32_t aux = 0) {
    return (Transition{aux} << 32) | (uint32_t{type} << type_shift) | address;
}
constexpr Transition no_match = transition(Match, 0);
constexpr Transition idle = transition(Single, alphabet_size);
constexpr Transition match_bit = transition(Match, 0);
constexpr unsigned node_type(Transition value) { return uint32_t(value) >> type_shift; }
constexpr bool is_match(Transition value) { return (value & match_bit) != 0; }

struct Node;
struct ByteInterval {
    unsigned first;
    unsigned last;
};

struct DenseEdgeMask {
    ByteMask bytes;
    unsigned references;
};

struct EdgeMask {
    // The tag bit comes before the two byte endpoints. Dense masks use an aligned pointer.
    static constexpr uintptr_t interval_tag = 1;
    static constexpr unsigned last_shift = 1 + 8;
    uintptr_t storage;

    static EdgeMask from_interval(ByteInterval range) {
        return {interval_tag | (uintptr_t{range.first} << 1) | (uintptr_t{range.last} << last_shift)};
    }
    static EdgeMask from_dense(DenseEdgeMask *mask) { return {reinterpret_cast<uintptr_t>(mask)}; }
    bool is_interval() const { return (storage & interval_tag) != 0; }
    ByteInterval interval() const {
        assert(is_interval());
        return {static_cast<unsigned>((storage >> 1) & (alphabet_size - 1)),
                static_cast<unsigned>(storage >> last_shift)};
    }
    DenseEdgeMask *dense() const {
        if (!storage || is_interval()) return nullptr;
        return reinterpret_cast<DenseEdgeMask *>(storage);
    }
    ByteMask bits() const {
        if (const auto *mask = dense()) return mask->bytes;
        const auto range = interval();
        return ByteMask::interval(range.first, range.last);
    }
    bool overlaps(const EdgeMask &other, ByteMask &common) const {
        if (is_interval() && other.is_interval()) {
            const auto a = interval();
            const auto b = other.interval();
            const auto first = std::max(a.first, b.first);
            const auto last = std::min(a.last, b.last);
            if (first > last) return false;
            common = ByteMask::interval(first, last);
            return true;
        }
        return (bits().intersection(other.bits(), common) & Overlap) != 0;
    }
};

static_assert(alignof(DenseEdgeMask) >= 2);

struct Edge {
    EdgeMask mask;
    Node *child;
};

struct SingleMatch {
    uint32_t value;
    int32_t priority;
};
static_assert(sizeof(SingleMatch) == 8);

struct MatchTable {
    const std::byte *data;
    bool compact;

    const SingleMatch *single() const {
        assert(compact);
        return reinterpret_cast<const SingleMatch *>(data);
    }
    const MatchResult *full() const {
        assert(!compact);
        return reinterpret_cast<const MatchResult *>(data);
    }
    SingleMatch first(std::size_t index) const {
        if (compact) return single()[index];
        const auto &record = full()[index];
        return {record.values[0], record.priorities[0]};
    }
};

struct Node {
    ByteMask bytes;
    Edge *edges;
    unsigned references;
    uint16_t edge_count;
    uint16_t capacity;
    uint16_t min_add;
    uint16_t entries;
    NodeType type;
    SingleMatch *match;
    // Recycled nodes store a free-list link. Compaction reuses it to forward nodes.
    union {
        Transition encoded;
        Node *next_free;
    };

    std::array<uint8_t, 4> dfa_slots;
};

struct BuildTrie {
    Node *root = nullptr;
    std::array<uint32_t, offset_count> offsets{};
    unsigned offset_size = 0;
};

struct IndexMemory {
    std::pmr::memory_resource *resource = nullptr;
    std::size_t bytes = 0;

    void operator()(std::byte *memory) const;
};

using IndexBlock = std::unique_ptr<std::byte, IndexMemory>;

struct IndexAllocation {
    std::pmr::memory_resource *resource;
    IndexPagePolicy pages;
    int socket_id = acl_socket_any;
};

struct RuntimeIndex;
using VectorClassifier = std::size_t (*)(const RuntimeIndex &, const MatchTable &, const uint8_t *const *,
                                         uint32_t *, std::size_t, unsigned);
VectorClassifier select_vector_classifier(AclAlgorithm algorithm) noexcept;

struct RuntimeIndex {
    struct Trie {
        const uint32_t *offsets = nullptr;
        uint32_t root = 0;
    };
    IndexBlock memory;
    std::array<Trie, max_tries> tries{};
    const Transition *transitions = nullptr;
    uint32_t match_index = 0;
    unsigned trie_count = 0;
    bool compact_matches = false;
    std::size_t bytes = 0;

    void classify(const uint8_t *const *keys, uint32_t *results,
                  std::size_t count, unsigned categories, VectorClassifier vector_classifier) const;
};

#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
void classify_avx512_refill(const RuntimeIndex &index, const MatchTable &matches,
                            const uint8_t *const *keys, uint32_t *results, std::size_t count,
                            unsigned categories, bool wide);
void classify_avx512_idle(const RuntimeIndex &index, const MatchTable &matches,
                          const uint8_t *const *keys, uint32_t *results, std::size_t count,
                          unsigned categories, bool wide);
void classify_avx512_pair(const RuntimeIndex &index, const MatchTable &matches,
                          const uint8_t *const *keys, uint32_t *results, std::size_t count,
                          unsigned categories, bool wide);
void classify_avx512_first_gather(const RuntimeIndex &index, const MatchTable &matches,
                                  const uint8_t *const *keys, uint32_t *results, std::size_t count,
                                  unsigned categories, bool wide);
void classify_avx512_qword_gather(const RuntimeIndex &index, const MatchTable &matches,
                                  const uint8_t *const *keys, uint32_t *results, std::size_t count,
                                  unsigned categories, bool wide);
void classify_avx2_refill(const RuntimeIndex &index, const MatchTable &matches,
                          const uint8_t *const *keys, uint32_t *results, std::size_t count, unsigned categories);
void classify_sse_refill(const RuntimeIndex &index, const MatchTable &matches,
                         const uint8_t *const *keys, uint32_t *results, std::size_t count, unsigned categories);
#endif

std::unique_ptr<std::pmr::memory_resource> socket_memory(int socket_id);
IndexBlock allocate_zeroed_index_memory(std::size_t bytes, const IndexAllocation &allocation);

struct IndexSizeLimit {};
struct IndexPlan {
    std::size_t dfa = alphabet_size + 1;
    std::size_t qrange = 0;
    std::size_t single = 0;
    std::size_t match = 1;
    std::size_t entries = 0;
    std::size_t match_index = 0;
    std::size_t bytes = 0;
    uint64_t compact_bytes = 0;
    unsigned categories = 0;
};

IndexPlan plan_index(const BuildTrie *tries, unsigned count, std::size_t max_bytes, unsigned categories);
RuntimeIndex generate_index(const BuildTrie *tries, unsigned count, const IndexPlan &plan,
                            const IndexAllocation &allocation);
void deduplicate_index_nodes(BuildTrie *tries, unsigned count, unsigned categories, std::size_t nodes,
                              std::pmr::memory_resource &scratch);
RuntimeIndex build_index(const Layout &layout, const std::vector<const Rule *> &rules,
                         unsigned categories, std::size_t max_index_bytes, IndexPagePolicy pages,
                         std::size_t max_build_bytes, IndexDeduplication deduplication);
double score_index(const Layout &layout, const std::vector<const Rule *> &rules,
                   const std::vector<const uint8_t *> &probes, std::size_t max_index_bytes,
                   std::size_t max_build_bytes, IndexDeduplication deduplication);

RuntimeIndex build_index(const AclConfig &config, NativeRules rules,
                         std::pmr::memory_resource *memory, int socket_id);

} // namespace cppacl::detail

#endif
