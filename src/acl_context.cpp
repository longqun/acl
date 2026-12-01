#include "acl_internal.h"

#include <cstring>
#include <limits>
#include <new>
#include <stdexcept>

namespace cppacl {
namespace {

void validate_layout(const AclConfig &config, unsigned rule_fields) {
    if (config.categories == 0 || config.categories > acl_max_categories ||
        config.fields.empty() || config.fields.size() > acl_max_fields) {
        throw std::invalid_argument("invalid ACL category or field count");
    }
    for (const auto &field : config.fields) {
        if (field.field_index >= config.fields.size() || field.field_index >= rule_fields ||
            (field.type != FieldType::Mask && field.type != FieldType::Range &&
             field.type != FieldType::Bitmask)) {
            throw std::invalid_argument("invalid ACL field type or index");
        }
    }
    const auto &first = config.fields.front();
    if (first.size != 1) {
        throw std::invalid_argument("the first ACL field must be one byte");
    }

    std::array<bool, 256> seen{};
    seen[first.input_index] = true;
    for (std::size_t i = 1; i < config.fields.size();) {
        const auto &start = config.fields[i];
        if (seen[start.input_index]) throw std::invalid_argument("repeated ACL input group");
        seen[start.input_index] = true;
        const unsigned group_size = start.size == 8 ? 8 : 4;
        unsigned width = 0;
        do {
            const auto &field = config.fields[i];
            if ((field.size != 1 && field.size != 2 && field.size != 4 && field.size != 8) ||
                field.size > group_size - width) {
                throw std::invalid_argument("invalid field in ACL input group");
            }
            width += field.size;
            ++i;
        } while (i < config.fields.size() && config.fields[i].input_index == start.input_index);
        if (width != group_size || (group_size == 8 && start.offset > UINT32_MAX - 4)) {
            throw std::invalid_argument("ACL input groups must occupy four or eight contiguous bytes");
        }
    }
}

void validate_result_categories(unsigned categories) {
    if (!categories || categories > acl_max_categories || (categories != 1 && categories % 4 != 0)) {
        throw std::invalid_argument("ACL lookup needs 1, 4, 8, 12 or 16 result categories");
    }
}

} // namespace

struct alignas(detail::cache_line) AclContext::State {
    detail::RuntimeIndex index;
    std::byte *rules;
    std::size_t rule_count;
    std::size_t max_rules;
    std::size_t rule_stride;
    unsigned rule_fields;
    const detail::VectorClassifier default_classifier = detail::select_vector_classifier(AclAlgorithm::Automatic);
};

AclContext::AclContext(std::size_t max_rules)
    : AclContext(max_rules, acl_max_fields) {}

AclContext::AclContext(std::size_t max_rules, unsigned rule_fields, std::pmr::memory_resource *memory)
    : AclContext(max_rules, rule_fields, nullptr, memory, acl_socket_any) {}

AclContext::AclContext(std::size_t max_rules, unsigned rule_fields, int socket_id)
    : AclContext(max_rules, rule_fields, detail::socket_memory(socket_id),
                 std::pmr::get_default_resource(), socket_id) {}

AclContext::AclContext(std::size_t max_rules, unsigned rule_fields,
                        std::unique_ptr<std::pmr::memory_resource> owned_memory,
                        std::pmr::memory_resource *memory, int socket_id)
    : owned_memory_(std::move(owned_memory)),
      memory_(owned_memory_ ? owned_memory_.get() :
             memory ? memory : throw std::invalid_argument("missing ACL memory resource")),
      socket_id_(socket_id) {
    if (rule_fields == 0 || rule_fields > acl_max_fields) {
        throw std::invalid_argument("invalid number of fields in an ACL rule");
    }
    const auto stride = detail::rule_fields_offset + sizeof(FieldValue) * rule_fields;
    if (max_rules > (std::numeric_limits<std::size_t>::max() - sizeof(State)) / stride) {
        throw std::length_error("ACL rule storage exceeds maximum size");
    }
    const auto rule_bytes = max_rules * stride;
    auto *block = static_cast<std::byte *>(memory_->allocate(sizeof(State) + rule_bytes, alignof(State)));
    auto *rules = block + sizeof(State);
    std::uninitialized_default_construct_n(rules, rule_bytes);
    state_ = ::new (block) State{{}, rules, 0, max_rules, stride, rule_fields};
}

AclContext::~AclContext() {
    const auto bytes = sizeof(State) + state_->max_rules * state_->rule_stride;
    state_->~State();
    memory_->deallocate(state_, bytes, alignof(State));
}

void AclContext::add_rule_bytes(const std::byte *rules, std::size_t count, unsigned field_count) {
    if (!count) return;
    auto &state = *state_;
    if (!rules || field_count != state.rule_fields) throw std::invalid_argument("incorrect ACL rule width or input");
    if (count > state.max_rules - state.rule_count) throw std::length_error("too many ACL rules");
    for (std::size_t i = 0; i < count; ++i) {
        const auto rule = detail::read_rule_header(rules + i * state.rule_stride);
        constexpr auto categories = (uint32_t{1} << acl_max_categories) - 1;
        if (!(rule.category_mask & categories) || rule.priority <= 0 || rule.priority > acl_max_priority) {
            throw std::invalid_argument("invalid ACL rule category mask or priority");
        }
    }

    std::memcpy(state.rules + state.rule_count * state.rule_stride, rules, count * state.rule_stride);
    state.rule_count += count;
}

void AclContext::reset_rules() {
    state_->rule_count = 0;
}

void AclContext::reset() {
    reset_rules();
    state_->index = {};
}

void AclContext::build(const AclConfig &config) {
    auto &state = *state_;
    validate_layout(config, state.rule_fields);
    state.index = {};
    const detail::NativeRules rules{state.rules, state.rule_stride, state.rule_count};
    state.index = detail::build_index(config, rules, memory_, socket_id_);
}

void AclContext::classify(const uint8_t *const *data, uint32_t *results, std::size_t count,
                          unsigned categories) const {
    validate_result_categories(categories);
    state_->index.classify(data, results, count, categories, state_->default_classifier);
}

void AclContext::classify(const uint8_t *const *data, uint32_t *results, std::size_t count,
                          unsigned categories, AclAlgorithm algorithm) const {
    validate_result_categories(categories);
    const auto classifier = algorithm == AclAlgorithm::Automatic ? state_->default_classifier :
                            detail::select_vector_classifier(algorithm);
    state_->index.classify(data, results, count, categories, classifier);
}

std::size_t AclContext::trie_count() const { return state_->index.trie_count; }
std::size_t AclContext::index_bytes() const { return state_->index.bytes; }

} // namespace cppacl
