#include "wallclock.hpp"
#include "wallclock_math.hpp"
#include "clocksource.hpp"

namespace kernel::time::wallclock {

    using detail::NS_PER_SECOND;
    using detail::advance;

    struct Anchor {
        uint64_t epoch_seconds;

        uint64_t monotonic_ns;

        bool ready;
    };

    static Anchor anchor {};

    static bool ready() {
        return __atomic_load_n(
            &anchor.ready,
            __ATOMIC_ACQUIRE
        );
    }

    bool initialise(
        const DateTime& date,
        uint64_t sampled_ns
    ) {
        if (ready()) {
            return false;
        }

        uint64_t seconds = 0;

        if (!to_epoch_seconds(date, seconds)) {
            return false;
        }

        const uint64_t current =
            kernel::time::monotonic_ns();

        Timestamp test {};

        if (!kernel::time::healthy() ||
            !advance(
                seconds,
                sampled_ns,
                current,
                test
            )) {

            return false;
        }

        // BSP-only, one-time publication; fields remain immutable.
        anchor.epoch_seconds = seconds;
        anchor.monotonic_ns = sampled_ns;

        __atomic_store_n(
            &anchor.ready,
            true,
            __ATOMIC_RELEASE
        );

        return true;
    }

    bool available() {
        return anchor.ready &&
            kernel::time::healthy();
    }

    bool timestamp(Timestamp& out) {
        if (!anchor.ready) {
            return false;
        }

        const uint64_t current =
            kernel::time::monotonic_ns();

        if (!kernel::time::healthy()) {
            return false;
        }

        return advance(
            anchor.epoch_seconds,
            anchor.monotonic_ns,
            current,
            out
        );
    }

    bool now(DateTime& out) {
        Timestamp stamp {};

        return timestamp(stamp) &&
            from_epoch_seconds(
                stamp.seconds,
                out
            );
    }
    bool next_second_deadline(uint64_t& out) {
        if (!anchor.ready) {
            return false;
        }

        const uint64_t current =
            kernel::time::monotonic_ns();

        Timestamp stamp {};

        if (!kernel::time::healthy() ||
            !advance(
                anchor.epoch_seconds,
                anchor.monotonic_ns,
                current,
                stamp
            ) ||
            stamp.seconds == MAX_EPOCH_SECONDS) {

            return false;
        }

        const uint64_t remaining =
            NS_PER_SECOND - stamp.nanoseconds;

        if (remaining > UINT64_MAX - current) {
            return false;
        }

        out = current + remaining;

        return true;
    }

}