#pragma once

#include <kernel/time/calendar.hpp>

namespace x86_64::rtc::detail {

    inline constexpr uint8_t BINARY = 0x04;
    inline constexpr uint8_t HOUR_24 = 0x02;

    struct Raw {
        uint8_t second;
        uint8_t minute;
        uint8_t hour;

        uint8_t day;
        uint8_t month;
        uint8_t year;
        uint8_t century;

        uint8_t status_b;
    };

    bool decode(
        const Raw& raw,
        bool has_century,
        kernel::time::DateTime& out
    );

}
