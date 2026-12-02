#include "acl_internal.h"

#include <cerrno>
#include <climits>
#include <cstring>
#include <stdexcept>
#include <string>
#include <system_error>

#if defined(__linux__)
#include <fstream>
#include <linux/mempolicy.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace cppacl::detail {
namespace {

#if defined(__linux__) && defined(SYS_mbind)
std::vector<unsigned long> numa_mask(unsigned socket) {
    constexpr unsigned word_bits = sizeof(unsigned long) * CHAR_BIT;
    std::vector<unsigned long> mask(socket / word_bits + 1);
    mask.back() = 1UL << (socket % word_bits);
    return mask;
}

bool bind_numa(void *memory, std::size_t bytes, unsigned socket, const std::vector<unsigned long> &mask) {
    // Linux's syscall ABI takes the number of bits plus one.
    const auto maxnode = static_cast<unsigned long>(socket) + 2;
    const auto mode = static_cast<unsigned long>(MPOL_BIND | MPOL_F_STATIC_NODES);
    return ::syscall(SYS_mbind, memory, bytes, mode, mask.data(), maxnode, 0UL) == 0;
}

class SocketMemory final : public std::pmr::memory_resource {
public:
    explicit SocketMemory(unsigned socket) : socket_(socket) {
        const auto node_path = "/sys/devices/system/node/node" + std::to_string(socket) + "/meminfo";
        if (!std::ifstream(node_path)) throw std::invalid_argument("unknown NUMA node " + std::to_string(socket));
        const auto page = ::sysconf(_SC_PAGESIZE);
        if (page <= 0) throw std::runtime_error("unable to determine the system page size");
        page_size_ = static_cast<std::size_t>(page);

        mask_ = numa_mask(socket);
    }

private:
    void *do_allocate(std::size_t bytes, std::size_t alignment) override {
        if (alignment > page_size_) throw std::bad_alloc();
        if (!bytes) bytes = 1;
        auto *memory = ::mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (memory == MAP_FAILED) throw std::system_error(errno, std::generic_category(), "mmap ACL");

        // Apply the NUMA policy before any rule or transition touches the pages.
        if (!bind_numa(memory, bytes, socket_, mask_)) {
            const auto error = errno;
            ::munmap(memory, bytes);
            throw std::system_error(error, std::generic_category(), "mbind ACL");
        }
        return memory;
    }

    void do_deallocate(void *memory, std::size_t bytes, std::size_t) override {
        ::munmap(memory, bytes ? bytes : 1);
    }

    bool do_is_equal(const std::pmr::memory_resource &other) const noexcept override {
        return this == &other;
    }

    std::vector<unsigned long> mask_;
    std::size_t page_size_ = 0;
    unsigned socket_;
};
#endif

#if defined(__linux__) && defined(MADV_HUGEPAGE)
struct PageSizes {
    std::size_t base;
    std::size_t huge;
};

PageSizes page_sizes() {
    static const auto sizes = [] {
        const auto base = ::sysconf(_SC_PAGESIZE);
        std::size_t huge = 0;
        std::ifstream size_file("/sys/kernel/mm/transparent_hugepage/hpage_pmd_size");
        if (!(size_file >> huge) || base <= 0 || huge <= static_cast<std::size_t>(base) ||
            (huge & (huge - 1)) || huge % base) return PageSizes{};
        return PageSizes{static_cast<std::size_t>(base), huge};
    }();
    return sizes;
}

std::byte *map_large_index(std::size_t bytes, int socket_id) {
    const auto pages = page_sizes();
    if (!pages.huge || bytes < pages.huge) return nullptr;
    constexpr auto limit = std::numeric_limits<std::size_t>::max();
    if (bytes > limit - (pages.huge - 1)) return nullptr;

    const auto length = align_to(bytes, pages.base);
    const auto padding = pages.huge - pages.base;
    const auto reserve = length + padding;
#if defined(SYS_mbind)
    const auto mask = socket_id == acl_socket_any ? std::vector<unsigned long>{} : numa_mask(socket_id);
#else
    if (socket_id != acl_socket_any) return nullptr;
#endif

    void *mapping = ::mmap(nullptr, reserve, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mapping == MAP_FAILED) return nullptr;
    const auto remainder = reinterpret_cast<uintptr_t>(mapping) % pages.huge;
    const auto prefix = remainder ? pages.huge - remainder : 0;
    const auto suffix = padding - prefix;
    auto *index = static_cast<std::byte *>(mapping) + prefix;

#if defined(SYS_mbind)
    if (socket_id != acl_socket_any && !bind_numa(index, length, socket_id, mask)) {
        ::munmap(mapping, reserve);
        return nullptr;
    }
#endif
    if (::madvise(index, length, MADV_HUGEPAGE) != 0) {
        ::munmap(mapping, reserve);
        return nullptr;
    }
    if (prefix && ::munmap(mapping, prefix) != 0) {
        ::munmap(mapping, reserve);
        return nullptr;
    }
    if (suffix && ::munmap(index + length, suffix) != 0) {
        ::munmap(index, length + suffix);
        return nullptr;
    }
    return index;
}
#endif

} // namespace

void IndexMemory::operator()(std::byte *memory) const {
    if (resource) {
        resource->deallocate(memory, bytes, cache_line);
        return;
    }
#if defined(__linux__)
    ::munmap(memory, bytes);
#endif
}

IndexBlock allocate_zeroed_index_memory(std::size_t bytes, const IndexAllocation &allocation) {
#if defined(__linux__) && defined(MADV_HUGEPAGE)
    if (allocation.pages == IndexPagePolicy::PreferHugePages) {
        if (auto *index = map_large_index(bytes, allocation.socket_id)) {
            // The fresh anonymous mapping already supplies zero-filled pages.
            return IndexBlock(index, IndexMemory{nullptr, bytes});
        }
    }
#endif
    auto *resource = allocation.resource;
    auto *index = static_cast<std::byte *>(resource->allocate(bytes, cache_line));
    std::memset(index, 0, bytes);
    return IndexBlock(index, IndexMemory{resource, bytes});
}

std::unique_ptr<std::pmr::memory_resource> socket_memory(int socket_id) {
    if (socket_id < acl_socket_any) throw std::invalid_argument("invalid ACL NUMA socket");
    if (socket_id == acl_socket_any) return {};
#if defined(__linux__) && defined(SYS_mbind)
    return std::make_unique<SocketMemory>(static_cast<unsigned>(socket_id));
#else
    throw std::system_error(std::make_error_code(std::errc::not_supported), "ACL NUMA socket");
#endif
}

} // namespace cppacl::detail
