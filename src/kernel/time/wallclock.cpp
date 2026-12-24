#include "wallclock.hpp"
#include "clocksource.hpp"

namespace kernel::time::wallclock {

    static constexpr uint64_t NS_PER_SECOND =
        1'000'000'000ull;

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

    static bool advance(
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
    static bool equal(
        const DateTime& a,
        const DateTime& b
    ) {
        return a.year == b.year &&
            a.month == b.month &&
            a.day == b.day &&
            a.hour == b.hour &&
            a.minute == b.minute &&
            a.second == b.second;
    }

    bool self_test() {
        struct Test {
            DateTime date;
            uint64_t seconds;
        };

        constexpr Test tests[] = {
            {
                {1970, 1, 1, 0, 0, 0},
                0
            },
            {
                {2000, 2, 29, 12, 34, 56},
                951'827'696ull
            },
            {
                {2038, 1, 19, 3, 14, 8},
                2'147'483'648ull
            },
            {
                {2100, 3, 1, 0, 0, 0},
                4'107'542'400ull
            },
            {
                {9999, 12, 31, 23, 59, 59},
                MAX_EPOCH_SECONDS
            }
        };

        for (const auto& test : tests) {
            uint64_t seconds = 0;

            DateTime decoded {};

            if (!to_epoch_seconds(
                    test.date,
                    seconds
                ) ||
                seconds != test.seconds ||
                !from_epoch_seconds(
                    seconds,
                    decoded
                ) ||
                !equal(test.date, decoded)) {

                return false;
            }
        }

        uint64_t seconds = 0;

        DateTime date {};

        if (to_epoch_seconds(
                {2100, 2, 29, 0, 0, 0},
                seconds
            ) ||
            from_epoch_seconds(
                MAX_EPOCH_SECONDS + 1,
                date
            )) {

            return false;
        }

        // Test rolling over into a leap day.
        if (!to_epoch_seconds(
                {2024, 2, 28, 23, 59, 59},
                seconds
            )) {

            return false;
        }

        Timestamp stamp {};

        if (!advance(
                seconds,
                100,
                1'250'000'100ull,
                stamp
            ) ||

            stamp.seconds != seconds + 1 ||

            stamp.nanoseconds != 250'000'000 ||

            !from_epoch_seconds(
                stamp.seconds,
                date
            ) ||

            !equal(
                date,
                {2024, 2, 29, 0, 0, 0}
            )) {

            return false;
        }

        // Reject backwards time and overflow.
        return !advance(0, 100, 99, stamp) &&

            !advance(
                MAX_EPOCH_SECONDS,
                0,
                NS_PER_SECOND,
                stamp
            );
    }

}