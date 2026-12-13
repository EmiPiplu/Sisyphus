#pragma once

#include <stdint.h>
#include <stddef.h>

namespace boot {

    struct Reservation {
        uint64_t physical_start;
        uint64_t length;

        uint32_t kind;
        uint32_t release_condition;
    };

    bool inspect_reservations(
        const uint8_t* payload,
        size_t length,
        uint8_t physical_bits
    );

}