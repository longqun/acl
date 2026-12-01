#ifndef CPPACL_ACL_MEMORY_H
#define CPPACL_ACL_MEMORY_H

#include <cstdint>

namespace cppacl {

enum class IndexPagePolicy : uint8_t {
    Default,
    PreferHugePages,
};

} // namespace cppacl

#endif
