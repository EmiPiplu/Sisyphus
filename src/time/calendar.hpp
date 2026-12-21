#pragma once

#include <stdint.h>

namespace kernel::time {



	struct DateTime {
        uint16_t year;

        uint8_t month;
        uint8_t day;

        uint8_t hour;
        uint8_t minute;
        uint8_t second;
    };

	inline constexpr uint64_t SECONDS_PER_DAY =
		86'400;

	inline constexpr uint64_t MAX_EPOCH_SECONDS =
		253'402'300'799ull;

	bool to_epoch_seconds(
		const DateTime& dt,
		uint64_t& out
	);

	bool from_epoch_seconds(
		uint64_t seconds,
		DateTime& out
	);

    constexpr bool leap_year(uint16_t year) {
        return year % 4 == 0 &&
            (year % 100 != 0 ||
             year % 400 == 0);
    }

    constexpr uint8_t days_in_month(
        uint16_t year,
        uint8_t month
    ) {
        switch (month) {
            case 2:
                return leap_year(year) ? 29 : 28;

            case 4:
            case 6:
            case 9:
            case 11:
                return 30;

            case 1:
            case 3:
            case 5:
            case 7:
            case 8:
            case 10:
            case 12:
                return 31;

            default:
                return 0;
        }
    }

    constexpr bool valid_datetime(
        const DateTime& dt
    ) {
        return dt.year >= 1970 &&
            dt.year <= 9999 &&

            dt.month >= 1 &&
            dt.month <= 12 &&

            dt.day >= 1 &&
            dt.day <= days_in_month(
                dt.year,
                dt.month
            ) &&

            dt.hour < 24 &&
            dt.minute < 60 &&
            dt.second < 60;
    }

}