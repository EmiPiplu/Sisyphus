#pragma once

#include <stdint.h>

namespace boot {
    struct BootSnapshot;
}

namespace x86_64::paging {

	inline constexpr uint64_t DIRECT_MAP_OFFSET =
	    0xFFFF800000000000ull;

    struct Translation {
		uint64_t physical;
		uint64_t page_size;

		bool writable;
		bool executable;
		bool user_accessible;

		uint8_t pat_index;
	};

    inline constexpr uint64_t KERNEL_DYNAMIC_BASE =
    0xFFFFC00000000000ull;

    inline constexpr uint64_t KERNEL_DYNAMIC_END =
        KERNEL_DYNAMIC_BASE + 0x40000000ull;

	inline constexpr uint64_t MMIO_BASE =
    KERNEL_DYNAMIC_END;

	inline constexpr uint64_t MMIO_END =
		MMIO_BASE + 0x01000000ull;

	bool map_mmio_page(
		const boot::BootSnapshot& snapshot,
		uint64_t physical,
		uint64_t& virtual_address
	);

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

	const char* create_ap_bootstrap(
		uint64_t trampoline_physical,
		uint64_t& bootstrap_cr3,
		uint64_t& kernel_cr3
	);

	// BSP-only transition before any AP is started.
	// Temporary restriction until TLB shootdowns exist.
	void seal_mutations();

	bool mutations_sealed();

	bool enable_smp_mutations();

	bool mutations_allowed();
	
	bool initialise_smp_test();

	void test_smp_mutations();
}