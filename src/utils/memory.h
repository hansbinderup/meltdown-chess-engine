#pragma once

#include <cstddef>
#include <cstdlib>

#ifdef __linux__
#include <sys/mman.h>
#endif

/* std::aligned_alloc and std::free are not available for windows
 * create helpers to make cross compilation easier */

namespace utils {

constexpr void* alignedAlloc(size_t alignment, size_t size)
{
#ifdef _WIN32
    return _aligned_malloc(size, alignment);
#else
    return std::aligned_alloc(alignment, size);
#endif
}

/* allocation for large tables (e.g. the transposition table)
 * on linux the memory is aligned to 2MB and transparent huge pages are requested,
 * which reduces TLB misses for the random accesses into the table
 * NOTE: free with alignedFree */
inline void* alignedAllocLarge(size_t alignment, size_t size)
{
#ifdef __linux__
    constexpr size_t hugePageSize = 2 * 1024 * 1024;
    alignment = alignment > hugePageSize ? alignment : hugePageSize;

    /* aligned_alloc requires the size to be a multiple of the alignment */
    const size_t alignedSize = ((size + alignment - 1) / alignment) * alignment;
    void* ptr = std::aligned_alloc(alignment, alignedSize);

    if (ptr != nullptr) {
        madvise(ptr, alignedSize, MADV_HUGEPAGE);
    }

    return ptr;
#else
    return alignedAlloc(alignment, size);
#endif
}

constexpr void alignedFree(void* ptr)
{
#ifdef _WIN32
    _aligned_free(ptr);
#else
    std::free(ptr);
#endif
}

}
