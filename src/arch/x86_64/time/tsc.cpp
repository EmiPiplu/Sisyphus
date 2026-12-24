#include "tsc.hpp"
#include <drivers/timers/hpet.hpp>

namespace x86_64::tsc {

    static Info info {};
    static bool started = false;

    struct CpuidResult {
        uint32_t eax;
        uint32_t ebx;
        uint32_t ecx;
        uint32_t edx;
    };

    static CpuidResult cpuid(
        uint32_t leaf,
        uint32_t subleaf = 0
    ) {
        CpuidResult result {};

        asm volatile(
            "cpuid"
            : "=a"(result.eax),
              "=b"(result.ebx),
              "=c"(result.ecx),
              "=d"(result.edx)
            : "a"(leaf),
              "c"(subleaf)
            : "memory"
        );

        return result;
    }

    static void probe() {
        const uint32_t basic =
            cpuid(0).eax;

        const uint32_t extended =
            cpuid(0x80000000).eax;

        if (basic >= 1) {
            const auto result = cpuid(1);

            info.present =
                (result.edx & (1u << 4)) != 0;

            info.deadline =
                (result.ecx & (1u << 24)) != 0;
        }

        if (basic >= 6) {
            info.lapic_always_running =
                (cpuid(6).eax & (1u << 2)) != 0;
        }

        if (extended >= 0x80000001) {
            info.rdtscp =
                (cpuid(0x80000001).edx
                    & (1u << 27)) != 0;
        }

        if (extended >= 0x80000007) {
            info.invariant =
                (cpuid(0x80000007).edx
                    & (1u << 8)) != 0;
        }

        if (basic >= 0x15) {
            const auto result = cpuid(0x15);

            if (result.eax
                && result.ebx
                && result.ecx) {

                info.advertised_hz =
                    uint64_t(result.ecx)
                    * result.ebx
                    / result.eax;
            }
        }
    }

    const Info& information() {
        return info;
    }
    uint64_t counter() {
        if (!info.present) {
            return 0;
        }

        cpuid(0);

        uint32_t low;
        uint32_t high;

        asm volatile(
            "rdtsc"
            : "=a"(low),
              "=d"(high)
            :
            : "memory"
        );

        cpuid(0);

        return (uint64_t(high) << 32) | low;
    }
    static constexpr uint64_t SAMPLE_FS =
        50'000'000'000'000ull;

    static constexpr uint64_t MAX_SAMPLE_FS =
        100'000'000'000'000ull;

    static constexpr uint64_t MAX_BRACKET_FS =
        100'000'000'000ull;

    static bool measure(uint64_t& hz) {
        const auto& reference =
            hpet::information();

        const uint64_t period =
            reference.period_fs;

        if (!period || period > 100'000'000) {
            return false;
        }

        const uint64_t target =
            (SAMPLE_FS + period - 1) / period;

        const uint64_t maximum =
            MAX_SAMPLE_FS / period;

        const uint64_t max_bracket =
            MAX_BRACKET_FS / period;

        if (!reference.counter_64bit
            && maximum > UINT32_MAX) {
            return false;
        }

        const uint64_t begin_before =
            hpet::counter();

        const uint64_t begin_tsc =
            counter();

        const uint64_t begin_after =
            hpet::counter();

        const uint64_t begin_span =
            hpet::elapsed(
                begin_before,
                begin_after
            );

        if (begin_span > max_bracket) {
            return false;
        }

        bool reached = false;

        for (uint32_t i = 0;
             i < 2'000'000;
             ++i) {

            const uint64_t ticks =
                hpet::elapsed(
                    begin_before,
                    hpet::counter()
                );

            if (ticks >= target + begin_span / 2) {
                reached = true;

                break;
            }

            asm volatile("pause" ::: "memory");
        }

        if (!reached) {
            return false;
        }

        const uint64_t end_before =
            hpet::counter();

        const uint64_t end_tsc =
            counter();

        const uint64_t end_after =
            hpet::counter();

        const uint64_t span =
            hpet::elapsed(
                begin_before,
                end_before
            );

        const uint64_t end_span =
            hpet::elapsed(
                end_before,
                end_after
            );

        if (end_tsc <= begin_tsc
            || span > maximum
            || end_span > max_bracket
            || span < begin_span / 2) {
            return false;
        }

        const uint64_t ticks =
            span
            + end_span / 2
            - begin_span / 2;

        if (ticks < target || ticks > maximum) {
            return false;
        }

        const uint64_t ns =
            ticks * period / 1'000'000;

        const uint64_t delta =
            end_tsc - begin_tsc;

        // Prevent overflow in frequency calculation.
        if (delta >
            (UINT64_MAX - ns / 2) / 1'000'000'000ull) {
            return false;
        }

        hz = (
            delta * 1'000'000'000ull
            + ns / 2
        ) / ns;

        return hz != 0;
    }
    const char* initialise() {
        if (started) {
            return "TSC already probed";
        }

        started = true;

        probe();

        if (!info.present) {
            return "TSC unsupported";
        }

        if (!hpet::available()) {
            return "HPET reference unavailable";
        }

        uint32_t valid = 0;

        for (uint32_t attempt = 0;
             attempt < 10 && valid < SAMPLE_COUNT;
             ++attempt) {

            uint64_t hz = 0;

            if (measure(hz)) {
                info.samples_hz[valid++] = hz;
            }
        }

        if (valid != SAMPLE_COUNT) {
            return "Insufficient TSC calibration samples";
        }

        uint64_t sorted[SAMPLE_COUNT];

        for (uint32_t i = 0;
             i < SAMPLE_COUNT;
             ++i) {

            sorted[i] = info.samples_hz[i];

            for (uint32_t j = i;
                 j > 0 && sorted[j] < sorted[j - 1];
                 --j) {

                const uint64_t temp = sorted[j];

                sorted[j] = sorted[j - 1];
                sorted[j - 1] = temp;
            }
        }

        info.measured_hz = sorted[2];

        info.spread_ppm =
            (sorted[4] - sorted[0])
            * 1'000'000ull
            / info.measured_hz;

        // Reject inconsistent central measurements.
        if ((sorted[3] - sorted[1])
                * 1'000'000ull
                / info.measured_hz > 10'000) {
            return "Unstable TSC frequency";
        }

        // Compare against the advertised frequency,
        // if the processor provided one.
        if (info.advertised_hz) {
            const uint64_t a =
                info.advertised_hz;

            const uint64_t b =
                info.measured_hz;

            const uint64_t difference =
                a > b ? a - b : b - a;

            if (difference > b / 100) {
                return "TSC declared/measured frequency mismatch";
            }
        }

        info.bsp_candidate = info.invariant;

        return nullptr;
    }

}