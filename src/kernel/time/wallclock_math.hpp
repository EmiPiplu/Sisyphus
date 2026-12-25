#pragma once

#include "wallclock.hpp"

namespace kernel::time::wallclock::detail {

    inline constexpr uint64_t NS_PER_SECOND =
        1'000'000'000ull;

    bool advance(
        uint64_t base_seconds,
        uint64_t sampled_ns,
        uint64_t current_ns,
        Timestamp& out
    );

}
