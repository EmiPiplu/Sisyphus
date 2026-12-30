#pragma once

#include <stdint.h>

#include <memory/dma.hpp>
#include <memory/physical.hpp>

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
        Prepared
    };

    struct DeviceMemory {
        MemoryState state =
            MemoryState::NotAttempted;

        uint16_t slots = 0;

        uint16_t scratchpad_count = 0;

        memory::dma::Page dcbaa;

        memory::dma::Page scratchpad_array;

        memory::dma::Page
            scratchpads[MAX_SCRATCHPADS];
    };

    void prepare_device_memory();

    const DeviceMemory* device_memory_at(
        unsigned index
    );

}