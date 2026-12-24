#pragma once

#include <stdint.h>
#include <stddef.h>

namespace boot {

    enum class CacheType : uint32_t {
        Uncacheable      = 0,
        WriteCombining   = 1,
        WriteThrough     = 2,
        WriteBack        = 3,
        WriteProtected   = 4,
    };

    enum class MappingKind : uint32_t {
        DirectRam        = 1,
        Kernel           = 2,
        Stack            = 3,
        BootBlock        = 4,
        Module           = 5,
        Framebuffer      = 6,
        Transition       = 7,
        Firmware         = 8,
        Other            = 9,
    };

    bool inspect_mappings(
        const uint8_t* payload,
        size_t length
    );

}