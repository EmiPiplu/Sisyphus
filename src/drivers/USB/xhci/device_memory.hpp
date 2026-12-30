#pragma once

#include <stdint.h>

#include <memory/dma.hpp>
#include <memory/physical.hpp>
#include "rings.hpp"

namespace drivers::usb::xhci {

    // This implementation supports a scratchpad
    // pointer array occupying one 4 KiB page.
    inline constexpr unsigned MAX_SCRATCHPADS =
        memory::physical::PAGE_SIZE
        / sizeof(uint64_t);

	    enum class MemoryState : uint8_t {
			NotAttempted,
			Skipped,
			Failed,
			Prepared,
			PublicationFailed,
			Published,
			Testing,
			TestedHalted,
			TestFailed,
			HaltUnverified
		};

    struct DeviceMemory {
		MemoryState state =
			MemoryState::NotAttempted;

		uint16_t slots = 0;

		uint16_t scratchpad_count = 0;

		memory::dma::Device dma;

		memory::dma::Page dcbaa;

		memory::dma::Page scratchpad_array;

		memory::dma::Page
			scratchpads[MAX_SCRATCHPADS];

		RingMemory rings;

        uint64_t interrupter0_virtual = 0;
	};

    void prepare_device_memory();

	DeviceMemory* device_memory_at(
		unsigned index
	);

}