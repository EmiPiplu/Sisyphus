#pragma once

#include <stdint.h>
#include <stddef.h>

namespace boot {

    bool inspect_paging(
        const uint8_t* payload,
        size_t length
    );

}