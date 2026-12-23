#pragma once

#include <stdint.h>

namespace boot {
    struct BootSnapshot;
}

namespace memory::physical {

    inline constexpr uint64_t PAGE_SIZE = 4096;

    bool init(const boot::BootSnapshot& snapshot);

    bool allocate_page(uint64_t& physical);

    bool free_page(uint64_t physical);

    uint64_t free_pages();

    bool is_allocated(uint64_t physical);

	bool allocate_low_page(uint64_t& physical);

	uint64_t free_low_pages();

	bool allocate_page_below(
		uint64_t exclusive_limit,
		uint64_t& physical
	);

}