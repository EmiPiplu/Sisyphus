#pragma once

#include "calendar.hpp"

namespace kernel::time::wallclock {

    struct Timestamp {
        uint64_t seconds;
        uint32_t nanoseconds;
    };

    // Initialise once during boot.
    bool initialise(
        const DateTime& date,
        uint64_t sampled_ns
    );

    bool available();

    bool timestamp(Timestamp& out);

    bool now(DateTime& out);

    bool next_second_deadline(uint64_t& out);

    bool self_test();

}