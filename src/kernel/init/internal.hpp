#pragma once

#include "init.hpp"
#include <stdint.h>

namespace kernel::init::detail {

    // Maps one controller page and verifies strict UC.
    uint64_t map_controller(
        const boot::BootSnapshot& snapshot,
        const char* name,
        uint64_t physical
    );

}
