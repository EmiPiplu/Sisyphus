#pragma once

#include <stdint.h>
#include <drivers/pci/pci.hpp>

namespace boot {
    struct BootSnapshot;
}

namespace drivers::nvme {

    inline constexpr uint32_t MAX_CONTROLLERS = 32;

    struct Capabilities {
        uint64_t raw = 0;

        constexpr uint32_t max_queue_entries() const {
            return uint32_t(raw & 0xFFFF) + 1;
        }

        constexpr bool contiguous_required() const {
            return (raw & (1ull << 16)) != 0;
        }

        constexpr uint8_t timeout_units() const {
            return uint8_t(raw >> 24);
        }

        constexpr uint32_t doorbell_stride() const {
            return 4u << ((raw >> 32) & 0xF);
        }

        constexpr uint8_t command_sets() const {
            return uint8_t(raw >> 37);
        }

        constexpr bool nvm_supported() const {
            return (command_sets() & 1) != 0;
        }

        constexpr uint32_t min_page_bytes() const {
            return 4096u << ((raw >> 48) & 0xF);
        }

        constexpr uint32_t max_page_bytes() const {
            return 4096u << ((raw >> 52) & 0xF);
        }
    };

    struct Controller {
        pci::Function function{};

        uint64_t mmio_physical = 0;
        uint64_t mmio_virtual = 0;

        Capabilities capabilities{};

        uint32_t version = 0;
        uint32_t configuration = 0;
        uint32_t status = 0;
    };

    struct DiscoveryReport {
        uint32_t found = 0;
        uint32_t inspected = 0;
    };

    // BSP boot-time only.
    // PCI must already be initialised.
    //
    // No controller or PCI configuration data writes.

    DiscoveryReport discover(
        const boot::BootSnapshot& snapshot
    );

    uint32_t count();

    const Controller* controller_at(
        uint32_t index
    );

}