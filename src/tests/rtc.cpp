#include "selftest.hpp"
#include <drivers/rtc/rtc_decode.hpp>

namespace selftest {

    namespace clock = kernel::time;

    using x86_64::rtc::detail::Raw;
    using x86_64::rtc::detail::BINARY;
    using x86_64::rtc::detail::HOUR_24;
    using x86_64::rtc::detail::decode;

    bool rtc_decoder() {
        clock::DateTime dt {};

        // BCD, 24-hour, leap day.
        Raw raw {
            0x58, 0x59, 0x23,
            0x29, 0x02, 0x24,
            0x20, HOUR_24
        };

        if (!decode(raw, true, dt) ||
            dt.year != 2024 ||
            dt.day != 29 ||
            dt.hour != 23 ||
            dt.minute != 59 ||
            dt.second != 58) {

            return false;
        }

        // BCD 12 AM.
        raw.status_b = 0;

        raw.hour = 0x12;

        if (!decode(raw, true, dt) ||
            dt.hour != 0) {

            return false;
        }

        // BCD 12 PM.
        raw.hour = 0x92;

        if (!decode(raw, true, dt) ||
            dt.hour != 12) {

            return false;
        }

        // BCD 1 PM.
        raw.hour = 0x81;

        if (!decode(raw, true, dt) ||
            dt.hour != 13) {

            return false;
        }

        // Binary, 24-hour, no century register.
        raw = {
            58, 59, 23,
            29, 2, 24,
            0, uint8_t(BINARY | HOUR_24)
        };

        if (!decode(raw, false, dt) ||
            dt.year != 2024 ||
            dt.hour != 23) {

            return false;
        }

        // Reject February 29 in a non-leap year.
        raw.year = 25;

        if (decode(raw, false, dt)) {
            return false;
        }

        // Reject invalid BCD.
        raw = {
            0x6A, 0, 0,
            1, 1, 0x24,
            0x20, HOUR_24
        };

        return !decode(raw, true, dt);
    }

}
