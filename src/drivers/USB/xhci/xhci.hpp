#pragma once

#include <stdint.h>
#include <drivers/pci/pci.hpp>

namespace boot {
    struct BootSnapshot;
}

namespace drivers::usb::xhci {

    inline constexpr uint32_t MAX_CONTROLLERS =
        32;

    struct Controller {
        pci::Function function;

        uint64_t mmio_physical;
        uint64_t mmio_virtual;

        uint16_t version;
        uint8_t capability_length;

        uint8_t max_slots;
        uint16_t max_interrupters;
        uint8_t max_ports;

        uint16_t scratchpads;
        uint8_t context_bytes;

        bool dma64;

        uint32_t doorbell_offset;
        uint32_t runtime_offset;
        uint32_t extended_capability_offset;

        uint32_t usb_status;
        uint32_t usb_command;

        uint16_t page_size_mask;

        bool operational_ready;
    };

    struct DiscoveryReport {
        uint32_t pci_functions;
        uint32_t found;
        uint32_t inspected;
    };

    // BSP boot-time only.
    // No controller register writes.
    DiscoveryReport discover(
        const boot::BootSnapshot& snapshot
    );

    uint32_t count();

    const Controller* controller_at(
        uint32_t index
    );

}