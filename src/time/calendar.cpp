#include "calendar.hpp"

namespace kernel::time {

    constexpr uint64_t days_before_year(
        uint32_t year
    ) {
        const uint64_t y = year - 1;

        return 365 * y
            + y / 4
            - y / 100
            + y / 400;
    }

    static constexpr uint64_t EPOCH_DAY =
        days_before_year(1970);

    static_assert(
        (days_before_year(10000) - EPOCH_DAY)
            * SECONDS_PER_DAY - 1
            == MAX_EPOCH_SECONDS
    );

    bool to_epoch_seconds(
        const DateTime& dt,
        uint64_t& out
    ) {
        if (!valid_datetime(dt)) {
            return false;
        }

        uint64_t days =
            days_before_year(dt.year) - EPOCH_DAY;

        for (uint8_t month = 1;
             month < dt.month;
             ++month) {

            days += days_in_month(
                dt.year,
                month
            );
        }

        days += dt.day - 1;

        out = days * SECONDS_PER_DAY
            + uint64_t(dt.hour) * 3600
            + uint64_t(dt.minute) * 60
            + dt.second;

        return true;
    }
    bool from_epoch_seconds(
        uint64_t seconds,
        DateTime& out
    ) {
        if (seconds > MAX_EPOCH_SECONDS) {
            return false;
        }

        const uint64_t absolute_day =
            EPOCH_DAY
            + seconds / SECONDS_PER_DAY;

        const uint64_t time_of_day =
            seconds % SECONDS_PER_DAY;

        uint32_t low = 1970;
        uint32_t high = 10000;

        while (low + 1 < high) {
            const uint32_t middle =
                low + (high - low) / 2;

            if (days_before_year(middle)
                    <= absolute_day) {

                low = middle;

            } else {
                high = middle;
            }
        }

        const uint16_t year = uint16_t(low);

        uint64_t day =
            absolute_day
            - days_before_year(year);

        uint8_t month = 1;

        while (month < 12 &&
               day >= days_in_month(year, month)) {

            day -= days_in_month(year, month);

            ++month;
        }

        DateTime result {
            year,
            month,

            uint8_t(day + 1),

            uint8_t(time_of_day / 3600),

            uint8_t((time_of_day / 60) % 60),

            uint8_t(time_of_day % 60)
        };

        if (!valid_datetime(result)) {
            return false;
        }

        out = result;

        return true;
    }

}