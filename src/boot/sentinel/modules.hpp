#pragma once

#include <stdint.h>
#include <stddef.h>

namespace boot {

    struct BootSnapshot;

    struct Module {
        uint64_t physical_start;
        uint64_t virtual_start;
        uint64_t size;

        uint32_t kind;
        uint32_t flags;
    };

    bool inspect_modules(
        const BootSnapshot& snapshot
    );

    bool find_module(
        const BootSnapshot& snapshot,
        uint32_t kind,
        Module& out
    );

}