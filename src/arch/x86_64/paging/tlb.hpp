#pragma once

#include <stdint.h>

namespace x86_64::tlb {

    bool initialise();

    bool available();

    void invalidate_local(
        uint64_t address,
        bool full
    );

    // BSP only, interrupts disabled.
    // Returns only after every AP acknowledges.
    const char* shootdown(
        uint64_t address,
        bool full
    );

    // Boot-time test: read KERNEL_DYNAMIC_BASE
    // using the specified AP.
    const char* read_probe(
        uint32_t index,
        uint64_t& value
    );

	bool enable_polling();

	void poll_pending();

}