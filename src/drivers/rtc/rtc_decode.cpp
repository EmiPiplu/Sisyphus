#include "rtc_decode.hpp"

namespace x86_64::rtc::detail {

    namespace clock = kernel::time;

    static bool number(
        uint8_t raw,
        bool binary,
        uint8_t& out
    ) {
        if (binary) {
            out = raw;

            return true;
        }

        const uint8_t high = raw >> 4;
        const uint8_t low = raw & 0xF;

        if (high > 9 || low > 9) {
            return false;
        }

        out = high * 10 + low;

        return true;
    }
    bool decode(
        const Raw& raw,
        bool has_century,
        clock::DateTime& out
    ) {
        const bool binary =
            (raw.status_b & BINARY) != 0;

        const bool hour_24 =
            (raw.status_b & HOUR_24) != 0;

        const bool pm =
            !hour_24 && (raw.hour & 0x80);

        clock::DateTime dt {};

        uint8_t year = 0;

        // Fallback when no century register exists.
        uint8_t century = 20;

        if (!number(
                raw.second, binary, dt.second
            ) ||
            !number(
                raw.minute, binary, dt.minute
            ) ||
            !number(
                hour_24
                    ? raw.hour
                    : uint8_t(raw.hour & 0x7F),
                binary,
                dt.hour
            ) ||
            !number(raw.day, binary, dt.day) ||
            !number(raw.month, binary, dt.month) ||
            !number(raw.year, binary, year) ||

            (has_century &&
                !number(
                    raw.century,
                    binary,
                    century
                )
            ) ||

            year > 99 ||
            century > 99) {

            return false;
        }

        if (!hour_24) {
            if (dt.hour < 1 || dt.hour > 12) {
                return false;
            }

            dt.hour =
                (dt.hour % 12) + (pm ? 12 : 0);
        }

        dt.year =
            uint16_t(century) * 100 + year;

        if (!clock::valid_datetime(dt)) {
            return false;
        }

        out = dt;

        return true;
    }

}
