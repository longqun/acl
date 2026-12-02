/*
 * Portions based on DPDK ACL v25.11.
 * Copyright (c) 2010-2014 Intel Corporation. BSD-3-Clause, see LICENSE.
 */
#include "acl_internal.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <new>
#include <stdexcept>
#include <type_traits>

#if defined(__linux__)
#include <sys/mman.h>
#endif

namespace cppacl::detail {

ByteMask ByteMask::interval(unsigned first, unsigned last) {
    ByteMask result{};
    if (first >= alphabet_size || first > last) return result;

    const auto end = std::min(last, alphabet_size - 1);
    const auto first_word = first / word_bits;
    const auto last_word = end / word_bits;
    std::fill(result.words.begin() + first_word, result.words.begin() + last_word + 1, UINT32_MAX);
    result.words[first_word] &= UINT32_MAX << (first % word_bits);
    result.words[last_word] &= UINT32_MAX >> (word_bits - 1 - end % word_bits);
    return result;
}

ByteMask ByteMask::matching(unsigned value, unsigned mask) {
    ByteMask result{};
    value &= mask;
    auto pattern = uint32_t{1} << (value % word_bits);
    // Replicate the low-bit pattern at every wildcard bit within the word.
    for (unsigned bit = 1; bit < word_bits; bit *= 2) {
        if (!(mask & bit)) pattern |= pattern << bit;
    }
    const auto high_mask = mask / word_bits;
    const auto high_value = value / word_bits;
    for (unsigned word = 0; word < result.words.size(); ++word) {
        if ((word & high_mask) == high_value) result.words[word] = pattern;
    }
    return result;
}

bool ByteMask::empty() const {
    uint32_t combined = 0;
    for (auto word : words) combined |= word;
    return combined == 0;
}

unsigned ByteMask::intersection(const ByteMask &other, ByteMask &common) const {
    uint32_t left = 0;
    uint32_t right = 0;
    uint32_t overlap = 0;
    for (unsigned i = 0; i < words.size(); ++i) {
        common.words[i] = words[i] & other.words[i];
        left |= words[i] ^ common.words[i];
        right |= other.words[i] ^ common.words[i];
        overlap |= common.words[i];
    }
    return (left ? LeftOutside : 0u) | (right ? RightOutside : 0u) | (overlap ? Overlap : 0u);
}

bool ByteMask::remove(const ByteMask &other) {
    uint32_t remaining = 0;
    for (unsigned i = 0; i < words.size(); ++i) {
        words[i] &= ~other.words[i];
        remaining |= words[i];
    }
    return remaining != 0;
}

void ByteMask::include(const ByteMask &other) {
    for (unsigned i = 0; i < words.size(); ++i) words[i] |= other.words[i];
}

namespace {

uint64_t field_maximum(unsigned width) {
    return UINT64_MAX >> (64 - width);
}

unsigned field_wildness(FieldType type, unsigned width, FieldValue field) {
    const auto maximum = field_maximum(width);
    double wildness;
    switch (type) {
        case FieldType::Mask:
            if (field.mask_range > width) throw std::invalid_argument("ACL prefix length exceeds field width");
            wildness = double(width - field.mask_range) / width;
            break;
        case FieldType::Bitmask:
            wildness = double(width - __builtin_popcountll(field.mask_range & maximum)) / width;
            break;
        case FieldType::Range: {
            const auto first = field.value & maximum;
            const auto limit = field.mask_range & maximum;
            if (first > limit) throw std::invalid_argument("reversed ACL field range");
            // DPDK computes the percentage in double, including rounding
            // nearly unrestricted 64-bit ranges to 100.
            wildness = double(limit - first) / double(maximum);
            break;
        }
        default:
            throw std::invalid_argument("unknown ACL field type");
    }
    return static_cast<unsigned>(wildness * 100);
}

FieldValue normalize_field(FieldType type, unsigned width, FieldValue field) {
    const auto maximum = field_maximum(width);
    if (type == FieldType::Mask && field.mask_range) {
        field.mask_range = UINT64_MAX << (width - field.mask_range);
    }
    return {field.value & maximum, field.mask_range & maximum};
}

} // namespace

Field make_field(FieldType type, unsigned size, uint64_t value, uint64_t limit) {
    const auto wildness = field_wildness(type, size * 8, {value, limit});
    const auto field = normalize_field(type, size * 8, {value, limit});
    return {type, size, field.value, field.mask_range, wildness};
}

namespace {

bool find_interval(const ByteMask &bytes, ByteInterval &range) {
    unsigned first_word = 0;
    while (first_word < bytes.words.size() && bytes.words[first_word] == 0) ++first_word;
    if (first_word == bytes.words.size()) return false;

    unsigned last_word = bytes.words.size() - 1;
    while (bytes.words[last_word] == 0) --last_word;

    const auto first_bit = static_cast<unsigned>(__builtin_ctz(bytes.words[first_word]));
    const auto last_zeros = static_cast<unsigned>(__builtin_clz(bytes.words[last_word]));
    range.first = first_word * ByteMask::word_bits + first_bit;
    range.last = (last_word + 1) * ByteMask::word_bits - 1 - last_zeros;

    const auto first_bits = UINT32_MAX << first_bit;
    const auto last_bits = UINT32_MAX >> last_zeros;
    if (first_word == last_word) return bytes.words[first_word] == (first_bits & last_bits);
    if (bytes.words[first_word] != first_bits || bytes.words[last_word] != last_bits) return false;
    return std::all_of(bytes.words.begin() + first_word + 1, bytes.words.begin() + last_word,
                       [](uint32_t word) { return word == UINT32_MAX; });
}

constexpr unsigned min_growth = 0x800;
constexpr unsigned max_growth = 0x4000;
constexpr unsigned edge_block = 32;
constexpr unsigned max_edge_capacity = 2 * alphabet_size;
constexpr unsigned edge_size_classes = edge_block + max_edge_capacity / edge_block - 1;
constexpr std::size_t pool_block_bytes = 0x800000;
static_assert(max_edge_capacity <= std::numeric_limits<decltype(Node::capacity)>::max());

struct BuildPoolLimit {};

class BuildScratch final : public std::pmr::memory_resource {
public:
    BuildScratch(std::byte *tail, std::size_t tail_bytes, std::size_t available)
        : tail_(tail), tail_bytes_(tail_bytes), cursor_(tail), remaining_(tail_bytes), available_(available) {}

private:
    void *do_allocate(std::size_t bytes, std::size_t alignment) override {
        void *candidate = cursor_;
        if (remaining_ && std::align(alignment, bytes, candidate, remaining_)) {
            cursor_ = static_cast<std::byte *>(candidate) + bytes;
            remaining_ -= bytes;
            return candidate;
        }
        if (bytes > available_) throw BuildPoolLimit{};
        auto *memory = upstream_->allocate(bytes, alignment);
        available_ -= bytes;
        return memory;
    }

    void do_deallocate(void *memory, std::size_t bytes, std::size_t alignment) override {
        if (reinterpret_cast<uintptr_t>(memory) - reinterpret_cast<uintptr_t>(tail_) < tail_bytes_) return;
        upstream_->deallocate(memory, bytes, alignment);
        available_ += bytes;
    }

    bool do_is_equal(const std::pmr::memory_resource &other) const noexcept override {
        return this == &other;
    }

    std::pmr::memory_resource *upstream_ = std::pmr::get_default_resource();
    std::byte *tail_;
    std::size_t tail_bytes_;
    std::byte *cursor_;
    std::size_t remaining_;
    std::size_t available_;
};

class Pool {
    struct alignas(build_pool_alignment) Block {
        Block *next;
        std::byte *cursor;
        std::size_t remaining;
        std::size_t allocation_bytes;
        bool pinned;
    };
    struct Free { Free *next; };

public:
    explicit Pool(std::size_t available_bytes) : available_bytes_(available_bytes) {}
    Pool(const Pool &) = delete;
    Pool &operator=(const Pool &) = delete;

    ~Pool() { clear(); }

    void clear() {
        while (block_) {
            auto *next = block_->next;
            release_block(block_);
            block_ = next;
        }
        reset_free_lists();
    }

    std::size_t used_bytes() const {
        std::size_t used = 0;
        for (auto *block = block_; block; block = block->next) {
            used += block_used(*block);
        }
        return used;
    }

    template <typename Visit>
    void release_empty_blocks(Visit visit) {
        if (!block_ || !block_->next) return;
        struct Slab {
            uintptr_t address;
            std::size_t bytes;
            bool live;
        };
        std::vector<Slab> slabs;
        for (auto *block = block_; block; block = block->next) {
            slabs.push_back({reinterpret_cast<uintptr_t>(block), block->allocation_bytes, block->pinned});
        }
        std::sort(slabs.begin(), slabs.end(), [](const Slab &a, const Slab &b) {
            return a.address < b.address;
        });
        auto *recent = &slabs.back();
        const auto slab_of = [&](const void *object) -> Slab & {
            const auto address = reinterpret_cast<uintptr_t>(object);
            if (address - recent->address >= recent->bytes) {
                const auto next = std::upper_bound(slabs.begin(), slabs.end(), address,
                    [](uintptr_t value, const Slab &slab) { return value < slab.address; });
                assert(next != slabs.begin());
                recent = &*std::prev(next);
                assert(address - recent->address < recent->bytes);
            }
            return *recent;
        };
        visit([&](const void *object) { slab_of(object).live = true; });

        std::size_t reclaimable = 0;
        std::size_t kept_used = 0;
        for (auto *block = block_; block; block = block->next) {
            if (slab_of(block).live) kept_used += block_used(*block);
            else reclaimable += block->allocation_bytes;
        }
        // Drop the global free lists in bulk if the released capacity covers
        // all the space we might lose from recycled slots in retained blocks.
        if (!reclaimable || reclaimable < kept_used) return;
        reset_free_lists();
        auto **link = &block_;
        while (auto *block = *link) {
            if (slab_of(block).live) {
                link = &block->next;
            } else {
                *link = block->next;
                release_block(block);
            }
        }
    }

    std::size_t available_bytes() const { return available_bytes_; }

    BuildScratch index_scratch() const {
        // After the final split, the build arena never allocates from this tail again.
        return BuildScratch(block_->cursor, block_->remaining, available_bytes_);
    }

    bool add_block(std::size_t payload_bytes) {
        if (available_bytes_ < sizeof(Block) || payload_bytes > available_bytes_ - sizeof(Block)) return false;
        const auto bytes = sizeof(Block) + payload_bytes;
#if defined(__linux__)
        // Returning a whole mapping releases its resident pages before index allocation.
        auto *memory = static_cast<std::byte *>(::mmap(nullptr, bytes, PROT_READ | PROT_WRITE,
                                                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
        if (memory == MAP_FAILED) return false;
#if defined(MADV_HUGEPAGE)
        // Small builds can use only a fraction of the first slab.
        if (block_ || payload_bytes > pool_block_bytes) ::madvise(memory, bytes, MADV_HUGEPAGE);
#endif
#else
        auto *memory = static_cast<std::byte *>(std::calloc(1, bytes));
        if (!memory) return false;
#endif
        block_ = ::new (memory) Block{block_, memory + sizeof(Block), payload_bytes, bytes, false};
        available_bytes_ -= bytes;
        return true;
    }

    std::byte *scratch(std::size_t bytes) {
        auto *result = allocate_bytes(bytes);
        block_->pinned = true;
        return result;
    }

private:
    void reset_free_lists() {
        free_nodes_ = nullptr;
        free_matches_ = nullptr;
        free_masks_ = nullptr;
        free_edges_.fill(nullptr);
    }

    std::byte *allocate_bytes(std::size_t bytes) {
        if (bytes > std::numeric_limits<std::size_t>::max() - build_pool_alignment) {
            throw std::bad_alloc();
        }
        bytes = align_to(bytes, build_pool_alignment);
        if (!block_ || bytes > block_->remaining) {
            if (available_bytes_ < sizeof(Block) || bytes > available_bytes_ - sizeof(Block)) {
                throw BuildPoolLimit{};
            }
            const auto payload = std::min(std::max(bytes, pool_block_bytes), available_bytes_ - sizeof(Block));
            if (!add_block(payload)) throw std::bad_alloc();
        }
        auto *result = block_->cursor;
        block_->cursor += bytes;
        block_->remaining -= bytes;
        return result;
    }

public:
    Node *node() {
        auto *node = free_nodes_;
        if (node) {
            free_nodes_ = node->next_free;
            std::memset(node, 0, sizeof(*node));
        } else {
            node = construct<Node>(allocate_bytes(sizeof(Node)), 1);
        }
        node->encoded = unresolved;
        return node;
    }

    SingleMatch *match(unsigned categories) { return allocate<SingleMatch>(categories, free_matches_); }
    DenseEdgeMask *mask() { return allocate<DenseEdgeMask>(1, free_masks_); }
    Edge *edges(unsigned count) { return allocate<Edge>(count, free_edges_[edge_size_class(count)]); }

    void recycle(Node *node) {
        node->next_free = free_nodes_;
        free_nodes_ = node;
    }
    void recycle(SingleMatch *match) { put(match, free_matches_); }
    void recycle(DenseEdgeMask *mask) { put(mask, free_masks_); }
    void recycle(Edge *edges, unsigned count) { put(edges, free_edges_[edge_size_class(count)]); }

private:
    static std::size_t block_used(const Block &block) {
        return block.allocation_bytes - sizeof(Block) - block.remaining;
    }

    void release_block(Block *block) {
        available_bytes_ += block->allocation_bytes;
#if defined(__linux__)
        ::munmap(block, block->allocation_bytes);
#else
        std::free(block);
#endif
    }

    static unsigned edge_size_class(unsigned capacity) {
        if (capacity <= edge_block) return capacity - 1;
        return edge_block + capacity / edge_block - 2;
    }

    static void *take(Free *&head) {
        auto *block = head;
        head = block->next;
        return block;
    }

    static void put(void *block, Free *&head) { head = ::new (block) Free{head}; }

    template <typename T>
    static T *construct(void *memory, unsigned count) {
        static_assert(alignof(T) <= build_pool_alignment && std::is_trivial_v<T>);
        auto *out = static_cast<T *>(memory);
        // Start the object lifetimes in zeroed storage.
        std::uninitialized_default_construct_n(out, count);
        return out;
    }

    template <typename T>
    T *allocate(unsigned count, Free *&head) {
        const auto bytes = sizeof(T) * count;
        if (head) {
            auto *block = take(head);
            std::memset(block, 0, bytes);
            return construct<T>(block, count);
        }
        return construct<T>(allocate_bytes(bytes), count);
    }

    std::size_t available_bytes_;
    Block *block_ = nullptr;
    Node *free_nodes_ = nullptr;
    Free *free_matches_ = nullptr;
    Free *free_masks_ = nullptr;
    std::array<Free *, edge_size_classes> free_edges_{};
};

#if defined(__linux__)
Node *copy_for_index(Node &node, Pool &compact, unsigned categories) {
    // Index planning marks every reachable node. Reuse the mark and the
    // free-list link to forward shared nodes without a separate pointer map.
    if (!node.entries) return node.next_free;
    auto *copy = compact.node();
    *copy = node;
    node.entries = 0;
    node.next_free = copy;

    copy->edges = nullptr;
    copy->capacity = node.edge_count;
    if (node.match) {
        copy->match = compact.match(categories);
        std::copy_n(node.match, categories, copy->match);
        copy->capacity = 0;
        copy->edge_count = 0;
    } else if (node.edge_count) {
        copy->edges = reinterpret_cast<Edge *>(compact.scratch(sizeof(Edge) * node.edge_count));
        std::uninitialized_copy_n(node.edges, node.edge_count, copy->edges);
        for (unsigned i = 0; i < node.edge_count; ++i) {
            auto &edge = copy->edges[i];
            if (const auto *mask = edge.mask.dense()) {
                auto *next = compact.mask();
                *next = *mask;
                edge.mask = EdgeMask::from_dense(next);
            }
            edge.child = copy_for_index(*edge.child, compact, categories);
        }
    }
    return copy;
}
#endif

struct BuildConfig {
    std::array<FieldDef, acl_max_fields> fields{};
    unsigned count = 0;
    uint64_t pruned_prefix_suffixes = 0;

    bool has_pruned_prefix_suffix(const FieldDef &field) const {
        return field.size == 8 && field.type == FieldType::Mask &&
               (pruned_prefix_suffixes & (uint64_t{1} << field.field_index));
    }
};

struct BuildRule {
    BuildRule *next = nullptr;
    BuildConfig *config = nullptr;
    const Rule *extension = nullptr;
    const std::byte *record = nullptr;
    uint32_t *wildness = nullptr;
};

BuildConfig wrapper_config(const Layout &layout, const Rule &rule) {
    BuildConfig config;
    config.fields[config.count++] = {FieldType::Bitmask, 1, 0, 0, layout.first_offset};
    uint8_t input_index = 1;
    const auto padding_field = static_cast<uint8_t>(rule.fields.size() + 1);
    for (const auto &group : layout.groups) {
        auto offset = group.offset;
        for (unsigned i = 0; i < group.field_count; ++i) {
            const auto index = group.fields[i];
            const auto size = static_cast<uint8_t>(rule.fields[index].size);
            config.fields[config.count++] = {FieldType::Range, size,
                                            static_cast<uint8_t>(index + 1), input_index, offset};
            offset += size;
        }
        const auto padding = group.size - (offset - group.offset);
        if (padding) {
            config.fields[config.count++] = {FieldType::Bitmask, static_cast<uint8_t>(padding),
                                            padding_field, input_index, offset};
        }
        ++input_index;
    }
    return config;
}

constexpr std::array<uint32_t, 5> wild_limits{0, 25, 50, 75, 100};

struct FieldTally {
    std::array<uint32_t, wild_limits.size()> counts{};
    uint32_t wildcard_tail = 0;
    bool deactivated = false;
};

void prune_fields(const BuildRule *rules, BuildConfig &config) {
    std::array<FieldTally, acl_max_fields> tally{};
    for (auto *rule = rules; rule; rule = rule->next) {
        for (unsigned i = 0; i < config.count; ++i) {
            auto &counts = tally[i].counts;
            const auto wildness = rule->wildness[config.fields[i].field_index];
            ++counts.front();
            for (unsigned n = 1; n < wild_limits.size(); ++n) {
                if (wildness >= wild_limits[n]) ++counts[n];
            }
        }
        for (unsigned i = config.count - 1; i > 0; --i) {
            if (rule->wildness[config.fields[i].field_index] != 100) break;
            ++tally[i].wildcard_tail;
        }
    }

    unsigned start = 0;
    bool deactivate = false;
    for (unsigned i = 1; i < config.count; ++i) {
        if (config.fields[i].input_index != config.fields[i - 1].input_index) {
            for (unsigned n = start; n < i; ++n) tally[n].deactivated = deactivate;
            start = i;
            deactivate = true;
        }
        const auto &counts = tally[i].counts;
        if (counts.back() != counts.front()) deactivate = false;
    }
    for (unsigned i = start; i < config.count; ++i) tally[i].deactivated = deactivate;

    unsigned active = 0;
    for (unsigned i = 0; i < config.count; ++i) {
        if (tally[i].deactivated) continue;
        const auto &field = config.fields[i];
        if (field.size == 8 && field.type == FieldType::Mask && !config.has_pruned_prefix_suffix(field)) {
            // An eight-byte prefix occupies two input groups. The lower
            // word is all wild if every prefix in this Trie ends in the first.
            auto *rule = rules;
            while (rule && read_rule_field(rule->record, field.field_index).mask_range <= 32) rule = rule->next;
            if (!rule) config.pruned_prefix_suffixes |= uint64_t{1} << field.field_index;
        }
        config.fields[active++] = field;
    }
    config.count = active;
}

bool precedes(const BuildRule &left, const BuildRule &right) {
    const auto &config = *left.config;
    for (unsigned i = 1; i < config.count; ++i) {
        const auto field = config.fields[i].field_index;
        if (left.wildness[field] != right.wildness[field]) {
            return left.wildness[field] > right.wildness[field];
        }
    }
    return true;
}

BuildRule *sort_rules(BuildRule *head) {
    if (!head || !head->next) return head;
    auto *slow = head;
    for (auto *fast = head->next; fast && fast->next; fast = fast->next->next) slow = slow->next;
    auto *second = std::exchange(slow->next, nullptr);
    auto *left = sort_rules(head);
    auto *right = sort_rules(second);

    BuildRule *sorted = nullptr;
    auto **last = &sorted;
    while (left && right) {
        auto *&chosen = precedes(*left, *right) ? left : right;
        *last = chosen;
        last = &chosen->next;
        chosen = chosen->next;
    }
    *last = left ? left : right;
    return sorted;
}

struct ProbeEvaluation {
    const std::vector<const uint8_t *> &keys;
    double score = 0;
};

const Node *probe_step(const Node &node, uint8_t byte) {
    if (!node.bytes.test(byte)) return nullptr;
    for (unsigned i = 0; i < node.edge_count; ++i) {
        const auto &edge = node.edges[i];
        if (const auto *mask = edge.mask.dense()) {
            if (mask->bytes.test(byte)) return edge.child;
        } else {
            const auto range = edge.mask.interval();
            if (byte >= range.first && byte <= range.last) return edge.child;
        }
    }
    throw std::logic_error("ACL probe byte has no covering edge");
}

double score_tries(const BuildTrie *tries, unsigned count, std::size_t index_bytes,
                    const std::vector<const uint8_t *> &keys) {
    if (keys.empty()) return 0;
    std::size_t reads = 0;
    for (const auto *key : keys) {
        for (unsigned i = 0; i < count; ++i) {
            const auto &trie = tries[i];
            const auto *offset = trie.offsets.data();
            const auto *node = probe_step(*trie.root, key[*offset++]);
            ++reads;
            while (node && !node->match) {
                const auto *input = key + *offset++;
                for (unsigned byte = 0; byte < 4 && node; ++byte) node = probe_step(*node, input[byte]);
                // The runtime walk reads a whole group even when an early byte misses.
                reads += 4;
            }
        }
    }
    return double(reads) / double(keys.size()) + std::log2(double(index_bytes) / sizeof(Transition) + 1.0);
}

class Builder {
public:
    Builder(unsigned categories, std::size_t max_build_bytes)
        : pool_(max_build_bytes ? max_build_bytes : std::numeric_limits<std::size_t>::max()),
          categories_(categories) {}

    std::byte *scratch(std::size_t bytes) { return pool_.scratch(bytes); }
    std::size_t max_accepted_growth() const { return max_accepted_growth_; }

    RuntimeIndex build(BuildRule *rules, unsigned growth, std::size_t max_bytes,
                       const IndexAllocation &allocation, IndexDeduplication deduplication,
                       ProbeEvaluation *probe) {
        std::array<BuildTrie, max_tries> tries;
        unsigned count = 0;
        while (rules) {
            auto candidate = build_one(rules, growth);
            max_accepted_growth_ = std::max(max_accepted_growth_, candidate.max_accepted_growth);
            BuildRule *remaining = nullptr;
            if (candidate.last) {
                if (count + 1 == tries.size()) throw std::length_error("ACL exceeds eight Tries");
                remaining = std::exchange(candidate.last->next, nullptr);

                // Both branches start with the configuration already
                // pruned for their common rule set.
                auto *config = ::new (scratch(sizeof(BuildConfig))) BuildConfig(*rules->config);
                for (auto *rule = remaining; rule; rule = rule->next) rule->config = config;
                if (!candidate.kept_prefix || !prune_prefix(candidate.trie, rules)) {
                    free_node(candidate.trie.root);
                    candidate = build_one(rules, unsplit_growth);
                    assert(!candidate.last);
                }
                pool_.release_empty_blocks([&](auto keep) {
                    for (unsigned i = 0; i < count; ++i) mark_allocations(*tries[i].root, keep);
                    mark_allocations(*candidate.trie.root, keep);
                    for (unsigned i = 0; i < count; ++i) clear_prune_marks(*tries[i].root);
                    clear_prune_marks(*candidate.trie.root);
                });
            }
            tries[count++] = candidate.trie;
            rules = remaining;
        }
        if (deduplication == IndexDeduplication::Enabled) {
            auto scratch = pool_.index_scratch();
            deduplicate_index_nodes(tries.data(), count, categories_, live_nodes_, scratch);
        }
        const auto plan = plan_index(tries.data(), count, max_bytes, categories_);
        if (probe) {
            probe->score = score_tries(tries.data(), count, plan.bytes, probe->keys);
            return {};
        }
#if defined(__linux__)
        // The compact copy overlaps first with the build pool, then with
        // the index. Require an estimated saving of one slab in either phase.
        const auto ceiling = std::min(pool_.used_bytes(), plan.bytes);
        if (ceiling >= pool_block_bytes && plan.compact_bytes <= ceiling - pool_block_bytes) {
            Pool compact(pool_.available_bytes());
            if (compact.add_block(static_cast<std::size_t>(plan.compact_bytes))) {
                for (unsigned i = 0; i < count; ++i) {
                    tries[i].root = copy_for_index(*tries[i].root, compact, categories_);
                }
                assert(compact.used_bytes() == plan.compact_bytes);
                pool_.clear();
                return generate_index(tries.data(), count, plan, allocation);
            }
        }
#endif
        return generate_index(tries.data(), count, plan, allocation);
    }

private:
    static constexpr unsigned unsplit_growth = std::numeric_limits<int32_t>::max();

    struct Candidate {
        BuildTrie trie;
        BuildRule *last = nullptr;
        std::size_t max_accepted_growth = 0;
        bool kept_prefix = false;
    };

    static void set_offsets(BuildTrie &trie, const BuildConfig &config) {
        trie.offset_size = 0;
        unsigned previous_group = alphabet_size;
        for (unsigned i = 0; i < config.count; ++i) {
            const auto &field = config.fields[i];
            if (field.input_index == previous_group) continue;
            previous_group = field.input_index;
            trie.offsets[trie.offset_size++] = field.offset;
            if (field.size == 8 && !config.has_pruned_prefix_suffix(field)) {
                trie.offsets[trie.offset_size++] = field.offset + 4;
            }
        }
    }

    Candidate build_one(BuildRule *&rules, unsigned growth) {
        auto &config = *rules->config;
        prune_fields(rules, config);
        rules = sort_rules(rules);

        Candidate candidate;
        auto &trie = candidate.trie;
        set_offsets(trie, config);
        trie.root = make_node();
        BuildRule *previous = nullptr;
        uint64_t wild_fields = 0;
        if (growth != unsplit_growth) {
            for (unsigned i = 1; i < config.count; ++i) {
                wild_fields |= uint64_t{1} << config.fields[i].field_index;
            }
        }
        for (auto *rule = rules; rule; rule = rule->next) {
            const auto before = wild_fields;
            for (auto fields = before; fields; fields &= fields - 1) {
                const auto field = __builtin_ctzll(fields);
                if (rule->wildness[field] != 100) wild_fields &= ~(uint64_t{1} << field);
            }
            // A split often starts on the first rule that constrains a field.
            // Save the old root only at those boundaries.
            const bool checkpoint = previous && before != wild_fields;
            const auto increase = insert(trie.root, *rule, growth, checkpoint);
            if (increase > growth) {
                assert(previous);
                candidate.last = previous;
                candidate.kept_prefix = checkpoint;
                break;
            }
            candidate.max_accepted_growth = std::max(candidate.max_accepted_growth, increase);
            previous = rule;
        }
        return candidate;
    }

    using ByteLevels = std::array<uint16_t, 1 + 4 * offset_count>;

    bool prune_prefix(BuildTrie &trie, BuildRule *rules) {
        auto &original = *rules->config;
        auto reduced = original;
        prune_fields(rules, reduced);
        if (reduced.count != original.count || reduced.pruned_prefix_suffixes != original.pruned_prefix_suffixes) {
            std::array<bool, alphabet_size> kept{};
            for (unsigned i = 0; i < reduced.count; ++i) kept[reduced.fields[i].input_index] = true;
            ByteLevels next_level{};
            unsigned depth = 0;
            unsigned group = alphabet_size;
            for (unsigned i = 0; i < original.count; ++i) {
                const auto &field = original.fields[i];
                if (field.input_index == group) continue;
                group = field.input_index;
                const unsigned width = i == 0 ? 1 : field.size == 8 && !original.has_pruned_prefix_suffix(field) ? 8 : 4;
                for (unsigned byte = 0; byte < width; ++byte, ++depth) {
                    const bool skip = !kept[group] || (byte >= 4 && reduced.has_pruned_prefix_suffix(field));
                    next_level[depth] = depth + skip;
                }
            }
            next_level[depth] = depth;
            for (auto level = depth; level-- > 0;) {
                if (next_level[level] != level) next_level[level] = next_level[level + 1];
            }
            if (!prune_levels(*trie.root, 0, next_level)) return false;
            clear_prune_marks(*trie.root);
            set_offsets(trie, reduced);
        }
        original = reduced;
        return true;
    }

    bool prune_levels(Node &node, unsigned level, const ByteLevels &next_level) {
        if (node.match || node.entries) return true;
        node.entries = 1;
        const auto kept = next_level[level + 1];
        for (unsigned i = 0; i < node.edge_count; ++i) {
            auto &edge = node.edges[i];
            auto *child = edge.child;
            for (auto skip = level + 1; skip < kept; ++skip) {
                // Wildness can round a nearly full 64-bit range to 100.
                // Rebuild if the old tree actually constrains a removed byte.
                if (child->edge_count != 1 || child->bytes.words != all_bytes.words) return false;
                child = child->edges[0].child;
            }
            if (!prune_levels(*child, kept, next_level)) return false;
            if (child != edge.child) {
                auto *old = edge.child;
                unsigned existing = 0;
                while (existing < i && node.edges[existing].child != child) ++existing;
                if (existing == i) {
                    ++child->references;
                    edge.child = child;
                } else {
                    auto &mask = node.edges[existing].mask;
                    auto bytes = mask.bits();
                    bytes.include(edge.mask.bits());
                    set_mask(mask, bytes);
                    release_mask(edge.mask.dense());
                    edge = {};
                }
                release(old);
            }
        }
        if (kept != level + 1) compact(&node);
        return true;
    }

    template <typename Keep>
    static void mark_allocations(Node &node, Keep keep) {
        if (node.entries) return;
        node.entries = 1;
        keep(&node);
        if (node.match) keep(node.match);
        if (node.edges) keep(node.edges);
        for (unsigned i = 0; i < node.edge_count; ++i) {
            const auto &edge = node.edges[i];
            if (const auto *mask = edge.mask.dense()) keep(mask);
            mark_allocations(*edge.child, keep);
        }
    }

    static void clear_prune_marks(Node &node) {
        if (!node.entries) return;
        node.entries = 0;
        for (unsigned i = 0; i < node.edge_count; ++i) clear_prune_marks(*node.edges[i].child);
    }

    void release(Node *node) {
        assert(node->references);
        if (--node->references == 0) free_node(node);
    }

    void release_mask(DenseEdgeMask *mask) {
        assert(!mask || mask->references);
        if (mask && --mask->references == 0) pool_.recycle(mask);
    }

    void set_mask(EdgeMask &target, const ByteMask &bytes) {
        auto *old = target.dense();
        ByteInterval range;
        if (find_interval(bytes, range)) {
            target = EdgeMask::from_interval(range);
            release_mask(old);
            return;
        }
        if (old && old->references == 1) {
            old->bytes = bytes;
            return;
        }
        // A copied node can still share the old mask with another branch.
        auto *next = pool_.mask();
        next->bytes = bytes;
        next->references = 1;
        target = EdgeMask::from_dense(next);
        release_mask(old);
    }

    template <bool ReleaseChildren = true>
    void free_node(Node *node) {
        assert(node->references == 0);
        for (unsigned i = 0; i < node->edge_count; ++i) {
            const auto &edge = node->edges[i];
            if (auto *child = edge.child) {
                release_mask(edge.mask.dense());
                if constexpr (ReleaseChildren) release(child);
            }
        }
        if (node->match) pool_.recycle(node->match);
        if (node->capacity) pool_.recycle(node->edges, node->capacity);
        pool_.recycle(node);
        --live_nodes_;
    }

    Node *make_node() {
        ++live_nodes_;
        return pool_.node();
    }

    void reserve(Node *node, unsigned count) {
        if (count <= node->capacity) return;
        const auto capacity = count <= edge_block ? count : align_to(count, edge_block);
        assert(capacity <= max_edge_capacity);
        auto *edges = pool_.edges(capacity);
        if (node->capacity) {
            std::memcpy(edges, node->edges, node->edge_count * sizeof(*edges));
            pool_.recycle(node->edges, node->capacity);
        }
        node->edges = edges;
        node->capacity = capacity;
    }

    Node *copy_node(Node *node) {
        auto *out = make_node();
        out->bytes = node->bytes;
        if (node->edge_count) {
            reserve(out, node->edge_count);
            out->edge_count = node->edge_count;
            for (unsigned i = 0; i < out->edge_count; ++i) {
                if (!node->edges[i].child) continue;
                out->edges[i] = node->edges[i];
                ++out->edges[i].child->references;
                if (auto *mask = out->edges[i].mask.dense()) ++mask->references;
            }
        }
        if (node->match) {
            out->match = pool_.match(categories_);
            std::copy_n(node->match, categories_, out->match);
        }
        return out;
    }

    void add_edge(Node *node, const ByteMask &bytes, Node *child) {
        // Coalesce by child across all live edges. The starting slot applies
        // only to insertion, so merge can still visit its original edges.
        for (unsigned i = 0; i < node->edge_count; ++i) {
            auto &edge = node->edges[i];
            if (edge.child == child) {
                auto merged = edge.mask.bits();
                merged.include(bytes);
                set_mask(edge.mask, merged);
                node->bytes.include(bytes);
                return;
            }
        }

        reserve(node, node->edge_count + 1);
        auto slot = node->min_add;
        while (node->edges[slot].child) ++slot;
        auto &edge = node->edges[slot];
        set_mask(edge.mask, bytes);
        edge.child = child;
        node->edge_count = std::max<unsigned>(node->edge_count, slot + 1);
        node->bytes.include(bytes);
        ++child->references;
    }

    static void trim_edges(Node *node) {
        while (node->edge_count && !node->edges[node->edge_count - 1].child) --node->edge_count;
    }

    static void compact(Node *node) {
        trim_edges(node);
        for (unsigned i = node->min_add; i + 1 < node->edge_count; ++i) {
            if (node->edges[i].child) continue;
            auto &last = node->edges[node->edge_count - 1];
            node->edges[i] = last;
            last = {};
            trim_edges(node);
        }
    }

    Node *merge_leaf(Node *a, Node *b) {
        bool uses_a = false;
        bool uses_b = false;
        for (unsigned category = 0; category < categories_; ++category) {
            uses_a |= a->match[category].priority > b->match[category].priority;
            uses_b |= a->match[category].priority < b->match[category].priority;
        }
        if (!uses_b) return a;
        if (!uses_a) return b;
        auto *result = copy_node(a);
        for (unsigned category = 0; category < categories_; ++category) {
            auto &match = result->match[category];
            if (match.priority < b->match[category].priority) match = b->match[category];
        }
        return result;
    }

    // Root merges consume the mini-Trie; recursive merges return a node to link.
    Node *merge(Node *a, Node *b, bool root = false) {
        assert(a != b);
        if (a->match) return merge_leaf(a, b);
        auto *node = a;
        bool writable = root;
        ByteMask overlap;
        const auto intersection = a->bytes.intersection(b->bytes, overlap);
        const auto original = a->edge_count;
        unsigned retained_a = original;

        if (intersection & Overlap) {
            const auto original_b = b->edge_count;
            const auto min_add_b = std::exchange(b->min_add, original_b);
            const auto min_add_c = root ? std::exchange(a->min_add, original) : 0;
            for (unsigned i = 0; i < original; ++i) {
                auto *source = node->edges[i].child;
                if (!source) {
                    --retained_a;
                    continue;
                }
                for (unsigned j = 0; j < original_b; ++j) {
                    const auto &other = b->edges[j];
                    if (!other.child || source == other.child) continue;
                    ByteMask common;
                    if (!node->edges[i].mask.overlaps(other.mask, common)) continue;

                    auto *child = merge(source, other.child);
                    if (child == source) continue;
                    // A dominated rule can leave every child unchanged. Copy the
                    // shared parent only when a child actually needs replacing.
                    if (!writable) {
                        node = copy_node(a);
                        node->min_add = original;
                        writable = true;
                    }
                    retained_a += child != other.child;
                    add_edge(node, common, child);

                    auto &updated = node->edges[i];
                    auto remainder = updated.mask.bits();
                    if (!remainder.remove(common)) {
                        release_mask(updated.mask.dense());
                        updated.mask = {};
                        release(std::exchange(updated.child, nullptr));
                        --retained_a;
                        break;
                    }
                    set_mask(updated.mask, remainder);
                }
            }
            if (writable) {
                node->min_add = min_add_c;
                compact(node);
            }
            b->min_add = min_add_b;
            compact(b);
        }

        if (intersection & RightOutside) {
            if (!writable) {
                node = copy_node(a);
                writable = true;
            }
            for (unsigned j = 0; j < b->edge_count; ++j) {
                const auto &other = b->edges[j];
                auto remainder = other.mask.bits();
                if (remainder.remove(overlap)) add_edge(node, remainder, other.child);
            }
        }
        if (!root && writable && retained_a == 0) {
            free_node(node);
            return b;
        }
        if (root) free_node(b);
        return node;
    }

    Node *add_branch(Node *root, const ByteMask &bytes) {
        auto *child = make_node();
        add_edge(root, bytes, child);
        return child;
    }

    void add_middle(Node *root, Node *end, unsigned size, unsigned low, unsigned high) {
        root = add_branch(root, ByteMask::interval(low, high));
        while (--size > 1) root = add_branch(root, ByteMask::interval(0, alphabet_size - 1));
        add_edge(root, ByteMask::interval(0, alphabet_size - 1), end);
    }

    void add_bound(Node *root, Node *end, unsigned size, uint64_t value, bool lower) {
        if (size == 1) {
            const unsigned byte = value & 255;
            add_edge(root, lower ? ByteMask::interval(byte, 255) : ByteMask::interval(0, byte), end);
            return;
        }
        const unsigned shift = (size - 1) * 8;
        const unsigned byte = (value >> shift) & 255;
        auto *boundary = add_branch(root, ByteMask::interval(byte, byte));
        add_bound(boundary, end, size - 1, value, lower);
        if (lower ? byte != 255 : byte != 0) {
            const unsigned low = lower ? byte + 1 : 0;
            const unsigned high = lower ? 255 : byte - 1;
            add_middle(root, end, size, low, high);
        }
    }

    void add_range(Node *root, Node *end, unsigned size, uint64_t low, uint64_t high) {
        while (size > 1) {
            const unsigned shift = (size - 1) * 8;
            const unsigned first = (low >> shift) & 255;
            const unsigned last = (high >> shift) & 255;
            if (first == last) {
                root = add_branch(root, ByteMask::interval(first, last));
                --size;
                continue;
            }

            const auto suffix = (uint64_t{1} << shift) - 1;
            const bool has_lower = (low & suffix) != 0;
            const bool has_upper = (high & suffix) != suffix;
            if (has_lower) {
                auto *lower = add_branch(root, ByteMask::interval(first, first));
                add_bound(lower, end, size - 1, low, true);
            }
            if (has_upper) {
                auto *upper = add_branch(root, ByteMask::interval(last, last));
                add_bound(upper, end, size - 1, high, false);
            }

            const auto middle_first = first + has_lower;
            const auto middle_last = last - has_upper;
            if (middle_first <= middle_last) add_middle(root, end, size, middle_first, middle_last);
            return;
        }
        add_edge(root, ByteMask::interval(low & 255, high & 255), end);
    }

    Node *compile_field(FieldType type, unsigned size, FieldValue field, Node *&end) {
        if (type == FieldType::Range) {
            end = make_node();
            auto *root = make_node();
            add_range(root, end, size, field.value, field.mask_range);
            return root;
        }

        auto *root = make_node();
        end = root;
        for (unsigned i = size; i > 0; --i) {
            const unsigned shift = 8 * (i - 1);
            end = add_branch(end, ByteMask::matching((field.value >> shift) & 255,
                                                     (field.mask_range >> shift) & 255));
        }
        return root;
    }

    Node *compile(const BuildRule &rule) {
        const auto *extension = rule.extension;
        const auto &config = *rule.config;
        auto *root = make_node();
        auto *cursor = root;
        RuleHeader data;
        if (extension) {
            data = {extension->category_mask, extension->priority, extension->userdata};
            auto *branch = make_node();
            cursor = add_branch(branch, extension->first);
            merge(root, branch, true);
        } else {
            data = read_rule_header(rule.record);
        }

        for (unsigned i = extension ? 1 : 0; i < config.count; ++i) {
            const auto &def = config.fields[i];
            auto *start = cursor;
            Node *branch;
            if (!extension) {
                auto field = read_rule_field(rule.record, def.field_index);
                const bool upper_only = config.has_pruned_prefix_suffix(def);
                const auto size = upper_only ? 4u : def.size;
                if (upper_only) field.value >>= 32;
                branch = compile_field(def.type, size, normalize_field(def.type, size * 8, field), cursor);
            } else if (def.field_index <= extension->fields.size()) {
                const auto &field = extension->fields[def.field_index - 1];
                branch = compile_field(field.type, field.size, {field.value, field.limit}, cursor);
            } else {
                branch = compile_field(def.type, def.size, {0, 0}, cursor);
            }
            merge(start, branch, true);
        }

        auto *match = cursor->match = pool_.match(categories_);
        for (unsigned i = 0; i < categories_; ++i) {
            if (data.category_mask & (uint32_t{1} << i)) {
                match[i] = {data.userdata, data.priority};
            }
        }
        return root;
    }

    static void unlink_checkpoint(Node *node, Node *&released, std::size_t &count) {
        node->next_free = released;
        released = node;
        ++count;
        for (unsigned i = 0; i < node->edge_count; ++i) {
            auto *child = node->edges[i].child;
            assert(child && child->references);
            if (--child->references == 0) unlink_checkpoint(child, released, count);
        }
    }

    std::size_t insert(Node *&root, const BuildRule &rule, unsigned growth, bool checkpoint) {
        auto *branch = compile(rule);
        const auto before = live_nodes_;
        auto *old = checkpoint ? copy_node(root) : nullptr;
        merge(root, branch, true);
        if (old) {
            if (live_nodes_ - 1 <= before || live_nodes_ - 1 - before <= growth) {
                free_node(old);
            } else {
                // Count nodes that would die on commit without recycling them
                // until the split decision is made.
                Node *released = nullptr;
                std::size_t count = 0;
                unlink_checkpoint(old, released, count);
                const auto after = live_nodes_ - count;
                if (after > before && after - before > growth) {
                    while (released) {
                        auto *node = released;
                        released = node->next_free;
                        node->encoded = unresolved;
                        for (unsigned i = 0; i < node->edge_count; ++i) ++node->edges[i].child->references;
                    }
                    free_node(root);
                    root = old;
                    return after - before;
                }
                while (released) {
                    auto *node = released;
                    released = node->next_free;
                    free_node<false>(node);
                }
            }
        }
        return live_nodes_ > before ? live_nodes_ - before : 0;
    }

    Pool pool_;
    std::size_t live_nodes_ = 0;
    std::size_t max_accepted_growth_ = 0;
    unsigned categories_;
};

template <typename LoadRule>
BuildRule *load_build_rules(std::byte *storage, BuildConfig &config, std::size_t count,
                            unsigned fields, LoadRule load) {
    auto *records = reinterpret_cast<BuildRule *>(storage);
    auto *wildness = reinterpret_cast<uint32_t *>(storage + count * sizeof(BuildRule));
    std::uninitialized_default_construct_n(wildness, count * fields);
    BuildRule *head = nullptr;
    std::size_t active = 0;
    for (std::size_t i = 0; i < count; ++i) {
        BuildRule record;
        record.next = head;
        record.config = &config;
        record.wildness = wildness + active * fields;
        if (!load(record, i)) continue;
        head = ::new (records + active++) BuildRule(record);
    }
    if (!head) throw std::invalid_argument("no ACL rules for the configured categories");

    for (auto *rule = head; rule; rule = rule->next) {
        if (const auto *extension = rule->extension) {
            rule->wildness[0] = extension->first.words == all_bytes.words ? 100 : 0;
            for (std::size_t i = 0; i < extension->fields.size(); ++i) {
                rule->wildness[i + 1] = extension->fields[i].wildness;
            }
            rule->wildness[extension->fields.size() + 1] = 100;
        } else {
            for (unsigned i = 0; i < config.count; ++i) {
                const auto &def = config.fields[i];
                const auto field = read_rule_field(rule->record, def.field_index);
                rule->wildness[def.field_index] = field_wildness(def.type, def.size * 8, field);
            }
        }
    }
    return head;
}

template <typename LoadRule>
RuntimeIndex build_tries(const BuildConfig &initial, std::size_t count, unsigned fields, LoadRule load,
                         unsigned categories, std::size_t max_index_bytes, std::size_t max_build_bytes,
                         const IndexAllocation &allocation, IndexDeduplication deduplication,
                         ProbeEvaluation *probe = nullptr) {
    static_assert(std::is_trivially_destructible_v<BuildRule>);
    const auto record_bytes = sizeof(BuildRule) + fields * sizeof(uint32_t);
    if (count > std::numeric_limits<std::size_t>::max() / record_bytes) throw std::bad_alloc();

    for (auto growth = max_index_bytes ? max_growth : min_growth;; growth /= 2) {
        auto config = initial;
        Builder builder(categories, max_build_bytes);
        try {
            auto *storage = builder.scratch(count * record_bytes);
            auto *head = load_build_rules(storage, config, count, fields, load);
            return builder.build(head, growth, max_index_bytes, allocation, deduplication, probe);
        } catch (const BuildPoolLimit &) {
            if (growth == min_growth) throw std::length_error("ACL build pool exceeds the requested memory limit");
        } catch (const IndexSizeLimit &) {
            // A lower threshold that still accepts every previous insertion
            // produces the same splits and index size.
            while (growth > min_growth && growth / 2 >= builder.max_accepted_growth()) growth /= 2;
            if (growth == min_growth) throw std::length_error("ACL index exceeds the requested memory limit");
        }
    }
}

RuntimeIndex build_wrapper_index(const Layout &layout, const std::vector<const Rule *> &rules,
                                  unsigned categories, std::size_t max_index_bytes, IndexPagePolicy pages,
                                  std::size_t max_build_bytes, IndexDeduplication deduplication,
                                  ProbeEvaluation *probe = nullptr) {
    if (rules.empty()) return {};
    const auto fields = rules.front()->fields.size();
    const auto load = [&](BuildRule &record, std::size_t i) {
        record.extension = rules[i];
        return true;
    };
    return build_tries(wrapper_config(layout, *rules.front()), rules.size(), fields + 2, load,
                       categories, max_index_bytes, max_build_bytes,
                       {std::pmr::get_default_resource(), pages}, deduplication, probe);
}

} // namespace

RuntimeIndex build_index(const Layout &layout, const std::vector<const Rule *> &rules,
                         unsigned categories, std::size_t max_index_bytes, IndexPagePolicy pages,
                         std::size_t max_build_bytes, IndexDeduplication deduplication) {
    return build_wrapper_index(layout, rules, categories, max_index_bytes, pages, max_build_bytes, deduplication);
}

double score_index(const Layout &layout, const std::vector<const Rule *> &rules,
                   const std::vector<const uint8_t *> &probes, std::size_t max_index_bytes,
                   std::size_t max_build_bytes, IndexDeduplication deduplication) {
    ProbeEvaluation evaluation{probes};
    build_wrapper_index(layout, rules, 1, max_index_bytes, IndexPagePolicy::Default, max_build_bytes,
                        deduplication, &evaluation);
    return evaluation.score;
}

RuntimeIndex build_index(const AclConfig &configuration, NativeRules rules,
                         std::pmr::memory_resource *memory, int socket_id) {
    if (!rules.count) throw std::invalid_argument("no ACL rules for the configured categories");
    const auto categories_mask = (uint32_t{1} << configuration.categories) - 1;
    const auto &definitions = configuration.fields;
    BuildConfig config;
    config.count = definitions.size();
    std::copy(definitions.begin(), definitions.end(), config.fields.begin());
    const auto load = [&](BuildRule &rule, std::size_t i) {
        rule.record = rules.data + i * rules.stride;
        return (read_rule_header(rule.record).category_mask & categories_mask) != 0;
    };
    return build_tries(config, rules.count, definitions.size(), load,
                       configuration.categories, configuration.max_index_bytes, configuration.max_build_bytes,
                       {memory, configuration.index_pages, socket_id}, configuration.deduplication);
}

} // namespace cppacl::detail
