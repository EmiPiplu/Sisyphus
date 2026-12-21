#pragma once

#include <stdint.h>

namespace kernel::time {

    struct ClocksourceInfo {
        const char* name;

        uint64_t frequency_hz;
        uint8_t counter_bits;

        uint64_t max_update_interval_ns;
    };

    bool initialise();

    bool available();
    bool healthy();

    const ClocksourceInfo& information();

    uint64_t monotonic_ns();

}