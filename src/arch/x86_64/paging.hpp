#pragma once

#include <stdint.h>

namespace x86_64::paging {

    struct Translation {
        uint64_t physical;
        uint64_t page_size;

        bool writable;
        bool executable;
        bool user_accessible;
    };

    inline constexpr uint64_t KERNEL_DYNAMIC_BASE =
    0xFFFFC00000000000ull;

    inline constexpr uint64_t KERNEL_DYNAMIC_END =
        KERNEL_DYNAMIC_BASE + 0x40000000ull;

    bool map_page(
        uint64_t virtual_address,
        uint64_t physical
    );

    bool unmap_page(
        uint64_t virtual_address,
        uint64_t& physical
    );

    bool translate(
        uint64_t virtual_address,
        Translation& result
    );

    bool retire_lower_half();

}