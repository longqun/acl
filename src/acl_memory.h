#ifndef CPPACL_ACL_MEMORY_H
#define CPPACL_ACL_MEMORY_H

#include <cstdint>

namespace cppacl {

enum class IndexPagePolicy : uint8_t {
    Default,
    PreferHugePages,
};

enum class IndexDeduplication : uint8_t {
    Disabled,
    Enabled,
};

} // namespace cppacl

#endif
