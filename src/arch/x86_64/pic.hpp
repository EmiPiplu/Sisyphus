#pragma once

#include <stdint.h>

namespace x86_64::pic {

    struct MaskState {
        uint8_t master_before;
        uint8_t slave_before;

        uint8_t master_after;
        uint8_t slave_after;
    };

    bool mask_all(MaskState& out);

}