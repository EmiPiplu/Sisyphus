#pragma once

#include <stdint.h>
#include <stddef.h>

namespace boot {

    struct InterruptTopology {

        uint64_t local_apic_address;
        uint32_t madt_flags;

        uint32_t processor_count;
        uint32_t enabled_processor_count;
        uint32_t io_apic_count;
        uint32_t override_count;
        uint32_t nmi_count;

        const uint8_t* processors;
        const uint8_t* io_apics;
        const uint8_t* overrides;
        const uint8_t* nmis;

        bool legacy_pic_present() const {
            return (madt_flags & 1) != 0;
        }

    };

    bool decode_interrupt_topology(
        const uint8_t* payload,
        size_t length,
        uint8_t physical_bits,
        InterruptTopology& out
    );

}