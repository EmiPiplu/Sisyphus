#include "rtc.hpp"
#include "rtc_decode.hpp"

#include <arch/x86_64/io.hpp>
#include <kernel/sync/spinlock.hpp>


#include <drivers/firmware/acpi/tables.hpp>
#include <kernel/time/clocksource.hpp>

namespace x86_64::rtc {

    namespace clock = kernel::time;

    using detail::Raw;
    using detail::BINARY;
    using detail::HOUR_24;
    using detail::decode;

    static constinit kernel::sync::SpinLock rtc_lock {};


    static constexpr uint16_t INDEX_PORT = 0x70;
    static constexpr uint16_t DATA_PORT = 0x71;

    static constexpr uint8_t REG_A = 0x0A;
    static constexpr uint8_t REG_B = 0x0B;
    static constexpr uint8_t REG_D = 0x0D;

    static constexpr uint8_t UIP = 0x80;
    static constexpr uint8_t SET = 0x80;

    static constexpr uint8_t VALID_RAM = 0x80;

    enum class Sample {
        Valid,
        Retry,
        InvalidRam,
        Frozen
    };

    static uint8_t read_register(uint8_t index) {
        // Kernel policy: leave the legacy NMI
        // gate unmasked.
        out8(INDEX_PORT, index & 0x7F);

        return in8(DATA_PORT);
    }
    static Sample sample(
        uint8_t century_register,
        Raw& out,
        uint64_t& stamp
    ) {
        kernel::sync::IrqSpinGuard guard(rtc_lock);

        const uint8_t second =
            read_register(0x00);

        if (read_register(REG_A) & UIP) {
            return Sample::Retry;
        }

        const uint8_t status_b =
            read_register(REG_B);

        if (status_b & SET) {
            return Sample::Frozen;
        }

        if (!(read_register(REG_D) & VALID_RAM)) {
            return Sample::InvalidRam;
        }

        Raw raw {
            second,
            read_register(0x02),
            read_register(0x04),
            read_register(0x07),
            read_register(0x08),
            read_register(0x09),

            century_register
                ? read_register(century_register)
                : uint8_t(0),

            status_b
        };

        if ((read_register(REG_A) & UIP) ||
            read_register(0x00) != second ||
            read_register(REG_B) != status_b ||
            (read_register(REG_A) & UIP)) {

            return Sample::Retry;
        }

        stamp = clock::monotonic_ns();

        out = raw;

        return Sample::Valid;
    }

    static bool same(
        const Raw& a,
        const Raw& b
    ) {
        return a.second == b.second &&
            a.minute == b.minute &&
            a.hour == b.hour &&

            a.day == b.day &&
            a.month == b.month &&
            a.year == b.year &&
            a.century == b.century &&

            a.status_b == b.status_b;
    }
    const char* read(Reading& out) {
        out = {};

        acpi::Table fadt {};

        if (!acpi::find_table("FACP", fadt) ||
            fadt.length < 109) {

            return "FADT unavailable or too short";
        }

        if (fadt.bytes[8] >= 3) {
            if (fadt.length < 111) {
                return
                    "FADT too short for IA-PC boot flags";
            }

            const uint16_t boot_arch =
                uint16_t(fadt.bytes[109]) |
                (uint16_t(fadt.bytes[110]) << 8);

            if (boot_arch & (1u << 5)) {
                return
                    "ACPI reports no legacy CMOS RTC";
            }
        }

        const uint8_t century =
            fadt.bytes[108];

        if (century != 0 &&
            (century < 0x0E || century > 0x7F)) {

            return "Invalid FADT RTC century index";
        }

        if (!clock::healthy()) {
            return "RTC requires healthy monotonic clock";
        }

        constexpr uint64_t TIMEOUT_NS =
            250'000'000ull;

        const uint64_t start =
            clock::monotonic_ns();

        Raw previous {};

        bool have_previous = false;

        for (uint32_t attempt = 0;
             attempt < 100'000;
             ++attempt) {

            const uint64_t now =
                clock::monotonic_ns();

            if (!clock::healthy()) {
                return "Clocksource failed during RTC read";
            }

            if (now - start >= TIMEOUT_NS) {
                break;
            }

            Raw current {};

            uint64_t stamp = 0;

            switch (sample(century, current, stamp)) {

                case Sample::InvalidRam:
                    return "RTC reports invalid RAM/time";

                case Sample::Frozen:
                    return "RTC updates disabled";

                case Sample::Retry:
                    have_previous = false;
                    break;

                case Sample::Valid:

                    if (have_previous &&
                        same(previous, current)) {

                        if (!clock::healthy()) {
                            return
                                "Clocksource failed during RTC read";
                        }

                        clock::DateTime dt {};

                        if (!decode(
                                current,
                                century != 0,
                                dt
                            )) {

                            return
                                "Invalid RTC calendar data";
                        }

                        out = {
                            dt,
                            stamp,
                            century,

                            (current.status_b & BINARY) != 0,

                            (current.status_b & HOUR_24) != 0
                        };

                        return nullptr;
                    }

                    previous = current;
                    have_previous = true;

                    break;
            }

            asm volatile("pause");
        }

        return "Timed out waiting for stable RTC data";
    }

}