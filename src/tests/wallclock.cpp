#include "selftest.hpp"
#include <kernel/time/wallclock_math.hpp>

namespace selftest {

    using kernel::time::DateTime;
    using kernel::time::MAX_EPOCH_SECONDS;
    using kernel::time::to_epoch_seconds;
    using kernel::time::from_epoch_seconds;
    using kernel::time::wallclock::Timestamp;
    using kernel::time::wallclock::detail::advance;
    using kernel::time::wallclock::detail::NS_PER_SECOND;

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

    bool wallclock_conversion() {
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
