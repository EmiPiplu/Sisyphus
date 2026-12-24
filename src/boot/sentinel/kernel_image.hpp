#pragma once

#include <stdint.h>
#include <stddef.h>

namespace boot {

    bool inspect_kernel_image(
        const uint8_t* payload,
        size_t length
    );

}