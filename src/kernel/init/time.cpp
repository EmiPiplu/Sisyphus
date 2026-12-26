#include "internal.hpp"
#include <arch/x86_64/interrupts/vectors.hpp>
#include <config.hpp>
#include <tests/selftest.hpp>
#include <boot/sentinel/boot_snapshot.hpp>
#include <kernel/panic/panic.hpp>
#include <kernel/log/log.hpp>
#include <arch/x86_64/interrupts/apic.hpp>
#include <drivers/timers/hpet.hpp>
#include <arch/x86_64/time/tsc.hpp>
#include <kernel/time/clocksource.hpp>
#include <drivers/rtc/rtc.hpp>
#include <kernel/time/wallclock.hpp>

namespace kernel::init {

using detail::map_controller;

void timers(const boot::BootSnapshot& snapshot) {
    x86_64::hpet::Descriptor descriptor {};

    const char* error = x86_64::hpet::discover(
        snapshot.paging.payload[28],
        descriptor
    );

    if (error) {
        KLog(
            LogLevel::Warn,
            "HPET discovery: %s",
            error
        );

        return;
    }

    const uint64_t mapped = map_controller(
        snapshot,
        "HPET",
        descriptor.physical_base
    );

    x86_64::hpet::Info info {};

    error = x86_64::hpet::start(mapped, info);

    if (error) {
        KLog(
            LogLevel::Warn,
            "HPET initialisation: %s",
            error
        );

        return;
    }

    if ((descriptor.block_id & ~(1u << 14))
        != (info.hardware_id & ~(1u << 14))) {
        KLog(
            LogLevel::Warn,
            "HPET firmware/hardware ID mismatch"
        );
    }

    KLog(
        LogLevel::Info,
        "HPET %u: ID=%08x, %u comparators",
        static_cast<unsigned>(descriptor.number),
        info.hardware_id,
        info.timer_count
    );

    KLog(
        LogLevel::Info,
        "HPET counter: %u-bit; period=%u fs",
        info.counter_64bit ? 64u : 32u,
        info.period_fs
    );

    KLog(
        LogLevel::Info,
        "HPET frequency: %llu Hz",
        static_cast<unsigned long long>(
            info.frequency_hz
        )
    );

    KLog(
        LogLevel::Ok,
        "HPET main counter running"
    );

    KLog(
        LogLevel::Ok,
        "HPET comparator interrupts disabled"
    );

    x86_64::apic::TimerCalibration calibration {};

    const char* lapic_error =
        x86_64::apic::calibrate_timer(calibration);

    if (calibration.frequency_hz) {
        for (uint32_t i = 0;
            i < x86_64::apic::CALIBRATION_SAMPLES;
            ++i) {

            KLog(
                LogLevel::Debug,
                "LAPIC timer sample %u: %llu Hz",
                i + 1,
                static_cast<unsigned long long>(
                    calibration.samples_hz[i]
                )
            );
        }

        KLog(
            LogLevel::Info,
            "LAPIC calibration spread: %llu ppm",
            static_cast<unsigned long long>(
                calibration.spread_ppm
            )
        );
    }

    if (lapic_error) {
        KLog(
            LogLevel::Warn,
            "LAPIC timer calibration: %s",
            lapic_error
        );

        return;
    }

    KLog(
        LogLevel::Ok,
        "LAPIC timer calibrated: %llu Hz (divide 16)",
        static_cast<unsigned long long>(
            calibration.frequency_hz
        )
    );

}

void tsc() {
    const char* error =
        x86_64::tsc::initialise();

    const auto& info =
        x86_64::tsc::information();

    KLog(
        LogLevel::Info,
        "TSC: %s; invariant: %s; RDTSCP: %s",
        info.present ? "present" : "absent",
        info.invariant ? "yes" : "no",
        info.rdtscp ? "yes" : "no"
    );

    KLog(
        LogLevel::Info,
        "TSC deadline: %s; ARAT: %s",
        info.deadline ? "yes" : "no",
        info.lapic_always_running ? "yes" : "no"
    );

    if (info.advertised_hz) {
        KLog(
            LogLevel::Info,
            "TSC advertised frequency: %llu Hz",
            static_cast<unsigned long long>(
                info.advertised_hz
            )
        );
    } else {
        KLog(
            LogLevel::Info,
            "TSC frequency not enumerated"
        );
    }

    if (info.measured_hz) {
        for (uint32_t i = 0;
             i < x86_64::tsc::SAMPLE_COUNT;
             ++i) {

            KLog(
                LogLevel::Debug,
                "TSC sample %u: %llu Hz",
                i + 1,
                static_cast<unsigned long long>(
                    info.samples_hz[i]
                )
            );
        }

        KLog(
            LogLevel::Info,
            "TSC calibration spread: %llu ppm",
            static_cast<unsigned long long>(
                info.spread_ppm
            )
        );
    }

    if (error) {
        KLog(
            LogLevel::Warn,
            "TSC initialisation: %s",
            error
        );

        return;
    }

    KLog(
        LogLevel::Ok,
        "TSC calibrated: %llu Hz",
        static_cast<unsigned long long>(
            info.measured_hz
        )
    );

    if (info.bsp_candidate) {
        KLog(
            LogLevel::Ok,
            "TSC accepted as BSP clocksource candidate"
        );
    } else {
        KLog(
            LogLevel::Warn,
            "TSC not invariant; retaining HPET as reference"
        );
    }
}

void clocksource() {
    if (!time::initialise()) {
        KLog(
            LogLevel::Warn,
            "No suitable clocksource available"
        );

        return;
    }

    const auto& source =
        time::information();

    KLog(
        LogLevel::Ok,
        "Clocksource selected: %s",
        source.name
    );

    KLog(
        LogLevel::Info,
        "Clocksource: %u-bit, %llu Hz",
        static_cast<unsigned>(source.counter_bits),
        static_cast<unsigned long long>(
            source.frequency_hz
        )
    );

    if (source.max_update_interval_ns) {
        KLog(
            LogLevel::Info,
            "Clocksource update interval limit: %llu ms",
            static_cast<unsigned long long>(
                source.max_update_interval_ns
                / 1'000'000
            )
        );
    }

    if (!x86_64::hpet::available()) {
        return;
    }

    const uint64_t period =
        x86_64::hpet::information().period_fs;

    if (!period) {
        return;
    }

    // Approximately 10 milliseconds.
    const uint64_t target =
        (10'000'000'000'000ull + period - 1)
        / period;

    const uint64_t begin_ns =
        time::monotonic_ns();

    const uint64_t begin_reference =
        x86_64::hpet::counter();

    uint64_t reference_ticks = 0;

    for (uint32_t i = 0; i < 2'000'000; ++i) {
        reference_ticks = x86_64::hpet::elapsed(
            begin_reference,
            x86_64::hpet::counter()
        );

        if (reference_ticks >= target) {
            break;
        }

        asm volatile("pause" ::: "memory");
    }

    const uint64_t end_ns =
        time::monotonic_ns();

    if (!time::healthy()
        || end_ns <= begin_ns
        || reference_ticks < target
        || reference_ticks >
            100'000'000'000'000ull / period) {

        KLog(
            LogLevel::Warn,
            "Monotonic clock sanity check failed"
        );

        return;
    }

    const uint64_t expected_ns =
        reference_ticks * period / 1'000'000;

    const uint64_t elapsed_ns =
        end_ns - begin_ns;

    const uint64_t difference =
        elapsed_ns > expected_ns
            ? elapsed_ns - expected_ns
            : expected_ns - elapsed_ns;

    KLog(
        LogLevel::Info,
        "Clock elapsed: %llu ns; reference: %llu ns",
        static_cast<unsigned long long>(elapsed_ns),
        static_cast<unsigned long long>(expected_ns)
    );

    if (difference > 1'000'000ull) {
        KLog(
            LogLevel::Warn,
            "Monotonic clock sanity check mismatch"
        );

        return;
    }

    KLog(
        LogLevel::Ok,
        "Monotonic clock online"
    );
}

void rtc() {
    if constexpr (config::RUN_SELF_TESTS) {
        if (!selftest::rtc_decoder()) {
            panic("RTC decoder self-test failed");
        }

        KLog(
            LogLevel::Ok,
            "RTC decoder self-test PASSED"
        );
        if (!selftest::wallclock_conversion()) {
            panic("Wall-clock self-test failed");
        }

        KLog(
            LogLevel::Ok,
            "Wall-clock conversion self-test PASSED"
        );
    }

    

    x86_64::rtc::Reading reading {};

    if (const char* error =
            x86_64::rtc::read(reading)) {

        KLog(
            LogLevel::Warn,
            "RTC unavailable: %s",
            error
        );

        return;
    }

    const auto& dt = reading.date;

    KLog(
        LogLevel::Ok,
        "CMOS RTC initialised"
    );

    KLog(
        LogLevel::Info,
        "RTC date/time: %04u-%02u-%02u "
        "%02u:%02u:%02u",

        unsigned(dt.year),
        unsigned(dt.month),
        unsigned(dt.day),

        unsigned(dt.hour),
        unsigned(dt.minute),
        unsigned(dt.second)
    );

    KLog(
        LogLevel::Info,
        "RTC format: %s, %s",

        reading.binary_mode
            ? "Binary"
            : "BCD",

        reading.hour_24
            ? "24-hour"
            : "12-hour"
    );

    if (reading.century_register) {
        KLog(
            LogLevel::Info,
            "RTC century register: 0x%02x",
            unsigned(reading.century_register)
        );
    } else {
        KLog(
            LogLevel::Warn,
            "RTC century not advertised; "
            "assuming 2000-2099"
        );
    }

    if (!time::wallclock::initialise(
            reading.date,
            reading.sampled_ns
        )) {

        KLog(
            LogLevel::Warn,
            "Wall clock unavailable"
        );

        return;
    }

    KLog(
        LogLevel::Ok,
        "Wall clock initialised from RTC"
    );

    

}

void timer_interrupts() {
    namespace apic = x86_64::apic;

    KLog(
        LogLevel::Debug,
        "Testing LAPIC hardware interrupt delivery"
    );

    if (const char* error =
            apic::test_timer_interrupt()) {
        kernel::panic(error);
    }

    KLog(
        LogLevel::Ok,
        "LAPIC hardware interrupt delivery PASSED"
    );

    KLog(
        LogLevel::Ok,
        "LAPIC interrupt acknowledgement verified"
    );

    if constexpr (config::RUN_SELF_TESTS) {
        selftest::spinlocks();
    }

    constexpr uint32_t frequency =
    	config::LAPIC_TIMER_HZ;

    if (const char* error =
            apic::start_periodic_timer(frequency)) {
        kernel::panic(error);
    }

    KLog(
        LogLevel::Ok,
        "Periodic LAPIC timer armed (%u Hz)",
        frequency
    );
}

}
