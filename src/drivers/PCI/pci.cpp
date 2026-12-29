#include "pci.hpp"

#include <arch/x86_64/io.hpp>
#include <kernel/sync/spinlock.hpp>

namespace drivers::pci {

    namespace {

        constexpr uint16_t CONFIG_ADDRESS =
            0xCF8;

        constexpr uint16_t CONFIG_DATA =
            0xCFC;

        constinit kernel::sync::SpinLock
            config_lock {};

        bool ready = false;

        constexpr uint32_t selector(
            Address a,
            uint16_t offset
        ) {
            return
                0x80000000u |
                (uint32_t(a.bus) << 16) |
                (uint32_t(a.device) << 11) |
                (uint32_t(a.function) << 8) |
                offset;
        }

        static_assert(
            selector(
                {0, 2, 3, 4},
                0x10
            ) == 0x80021C10u
        );

    }

    bool initialise() {
        kernel::sync::IrqSpinGuard
            guard(config_lock);

        if (ready) {
            return true;
        }

        const uint32_t previous =
            x86_64::in32(CONFIG_ADDRESS);

        x86_64::out32(
            CONFIG_ADDRESS,
            0x80000000u
        );

        const uint32_t observed =
            x86_64::in32(CONFIG_ADDRESS);

        x86_64::out32(
            CONFIG_ADDRESS,
            previous
        );

        ready = observed == 0x80000000u;

        return ready;
    }

    bool read32(
        Address address,
        uint16_t offset,
        uint32_t& out
    ) {
        if (!ready ||
            address.segment != 0 ||
            address.device >= 32 ||
            address.function >= 8 ||
            offset > 0xFC ||
            (offset & 3)) {

            return false;
        }

        kernel::sync::IrqSpinGuard
            guard(config_lock);

        const uint32_t previous =
            x86_64::in32(CONFIG_ADDRESS);

        x86_64::out32(
            CONFIG_ADDRESS,
            selector(address, offset)
        );

        out = x86_64::in32(CONFIG_DATA);

        x86_64::out32(
            CONFIG_ADDRESS,
            previous
        );

        return true;
    }

    bool read_function(
        Address address,
        Function& out
    ) {
        uint32_t id;
        uint32_t command_status;
        uint32_t class_revision;
        uint32_t header;

        if (!read32(address, 0, id) ||
            uint16_t(id) == 0xFFFF ||
            uint16_t(id) == 0 ||
            !read32(address, 0x04, command_status) ||
            !read32(address, 0x08, class_revision) ||
            !read32(address, 0x0C, header) ||
            header == UINT32_MAX) {

            return false;
        }

        out = {
            address,

            uint16_t(id),
            uint16_t(id >> 16),

            uint16_t(command_status),
            uint16_t(command_status >> 16),

            uint8_t(class_revision),
            uint8_t(class_revision >> 8),
            uint8_t(class_revision >> 16),
            uint8_t(class_revision >> 24),

            uint8_t(header >> 16)
        };

        return true;
    }

    uint32_t enumerate(
        Visitor visitor,
        void* context
    ) {
        if (!ready) {
            return 0;
        }

        uint32_t count = 0;

        for (unsigned bus = 0;
             bus < 256;
             ++bus) {

            for (unsigned device = 0;
                 device < 32;
                 ++device) {

                Address address {
                    0,
                    uint8_t(bus),
                    uint8_t(device),
                    0
                };

                Function first {};

                if (!read_function(address, first)) {
                    continue;
                }

                ++count;

                if (visitor) {
                    visitor(first, context);
                }

                // Only inspect additional functions
                // on multifunction devices.
                if (!(first.header_type & 0x80)) {
                    continue;
                }

                for (unsigned fn = 1;
                     fn < 8;
                     ++fn) {

                    address.function = uint8_t(fn);

                    Function function {};

                    if (read_function(address, function)) {
                        ++count;

                        if (visitor) {
                            visitor(function, context);
                        }
                    }
                }
            }
        }

        return count;
    }

    bool memory_bar0(
        const Function& device,
        MemoryBar& out
    ) {
        // Normal PCI endpoint header.
        if ((device.header_type & 0x7F) != 0) {
            return false;
        }

        uint32_t low;

        if (!read32(
                device.address,
                0x10,
                low
            ) ||
            (low & 1)) {

            return false;
        }

        const uint32_t type =
            (low >> 1) & 3;

        // Support 32-bit and 64-bit memory BARs.
        if (type != 0 && type != 2) {
            return false;
        }

        uint64_t address = low & ~0xFu;

        if (type == 2) {
            uint32_t high;

            if (!read32(
                    device.address,
                    0x14,
                    high
                )) {

                return false;
            }

            address |= uint64_t(high) << 32;
        }

        if (!address) {
            return false;
        }

        out = {
            address,
            type == 2,
            (low & 8) != 0
        };

        return true;
    }

    CapabilityResult find_capability(
        const Function& device,
        uint8_t id,
        uint8_t& offset
    ) {
        offset = 0;

        if (!(device.status & (1u << 4))) {
            return CapabilityResult::Absent;
        }

        if ((device.header_type & 0x7F) > 1) {
            return CapabilityResult::Malformed;
        }

        uint32_t value;

        if (!read32(device.address, 0x34, value)) {
            return CapabilityResult::Malformed;
        }

        uint8_t next = uint8_t(value);

        uint64_t visited = 0;

        while (next) {
            if (next < 0x40 ||
                next > 0xFC ||
                (next & 3)) {

                return CapabilityResult::Malformed;
            }

            const uint64_t bit =
                1ull << (next / 4);

            if (visited & bit) {
                return CapabilityResult::Malformed;
            }

            visited |= bit;

            if (!read32(
                    device.address,
                    next,
                    value
                ) ||
                value == UINT32_MAX) {

                return CapabilityResult::Malformed;
            }

            if (uint8_t(value) == id) {
                offset = next;

                return CapabilityResult::Found;
            }

            next = uint8_t(value >> 8);
        }

        return CapabilityResult::Absent;
    }

}