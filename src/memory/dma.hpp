#pragma once

#include <stdint.h>

namespace memory::dma {

    inline constexpr uint64_t LIMIT_32BIT =
        1ull << 32;

    inline constexpr uint64_t LIMIT_64BIT =
        UINT64_MAX;

    struct Page {
        uint64_t physical = 0;

        Page() = default;

        Page(const Page&) = delete;
        Page& operator=(const Page&) = delete;

        void* data() const;
    };

    bool allocate_page(
        Page& page,
        uint64_t exclusive_limit
    );

    bool release_page(Page& page);

    bool self_test();

}