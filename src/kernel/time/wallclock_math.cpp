#include "wallclock_math.hpp"

namespace kernel::time::wallclock::detail {

    bool advance(
        uint64_t base_seconds,
        uint64_t sampled_ns,
        uint64_t current_ns,
        Timestamp& out
    ) {
        if (current_ns < sampled_ns ||
            base_seconds > MAX_EPOCH_SECONDS) {

            return false;
        }

        const uint64_t elapsed =
            current_ns - sampled_ns;

        const uint64_t seconds =
            elapsed / NS_PER_SECOND;

        if (seconds >
            MAX_EPOCH_SECONDS - base_seconds) {

            return false;
        }

        out = {
            base_seconds + seconds,

            uint32_t(elapsed % NS_PER_SECOND)
        };

        return true;
    }

}
