#pragma once

#include <stdint.h>
#include <stddef.h>

namespace boot {

    enum class MemoryType : uint32_t {
        Reserved            = 0,
        LoaderCode          = 1,
        LoaderData          = 2,
        BootServicesCode    = 3,
        BootServicesData    = 4,
        RuntimeServicesCode = 5,
        RuntimeServicesData = 6,
        Conventional        = 7,
        Unusable            = 8,
        AcpiReclaim         = 9,
        AcpiNvs             = 10,
        Mmio                = 11,
        IoPortSpace         = 12,
        PalCode             = 13,
        Persistent          = 14,
        Unaccepted          = 15,
    };

    struct MemoryDescriptor {
        MemoryType type;

        uint64_t physical_start;
        uint64_t virtual_start;
        uint64_t page_count;
        uint64_t attributes;
    };

    bool inspect_memory_map(
        const uint8_t* payload,
        size_t length,
        uint8_t physical_bits
    );

}