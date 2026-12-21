#include "clocksource.hpp"

#include "../arch/x86_64/hpet.hpp"
#include "../arch/x86_64/tsc.hpp"

namespace kernel::time {

    struct Source {
        ClocksourceInfo info;

        uint64_t (*read)();

        uint64_t mask;

        uint64_t numerator;
        uint64_t denominator;
    };

    struct State {
        Source source;

        uint64_t previous;
        uint64_t nanoseconds;
        uint64_t remainder;

        bool ready;
        bool fault;
    };

    static State state {};

    static uint64_t irq_save() {
        uint64_t flags;

        asm volatile(
            "pushfq\n\t"
            "popq %0\n\t"
            "cli"
            : "=r"(flags)
            :
            : "memory", "cc"
        );

        return flags;
    }

    static void irq_restore(uint64_t flags) {
        if (flags & (1ull << 9)) {
            asm volatile("sti" ::: "memory");
        } else {
            asm volatile("" ::: "memory");
        }
    }
    static bool install(const Source& candidate) {
        if (!candidate.read
            || !candidate.info.frequency_hz
            || !candidate.denominator
            || !candidate.numerator
            || candidate.numerator == UINT64_MAX
            || candidate.denominator >
                UINT64_MAX / (candidate.numerator + 1)) {
            return false;
        }

        state = {};

        state.source = candidate;

        state.previous =
            candidate.read() & candidate.mask;

        state.ready = true;

        return true;
    }
    bool initialise() {
        if (state.ready) {
            return !state.fault;
        }

        const auto& tsc =
            x86_64::tsc::information();

        // Prefer a calibrated invariant TSC.
        if (tsc.bsp_candidate && install({
            {
                "TSC",
                tsc.measured_hz,
                64,
                0
            },

            x86_64::tsc::counter,

            UINT64_MAX,

            1'000'000'000ull,
            tsc.measured_hz
        })) {
            return true;
        }

        // Fall back to the HPET.
        if (x86_64::hpet::available()) {
            const auto& hpet =
                x86_64::hpet::information();

            const uint64_t mask =
                hpet.counter_64bit
                    ? UINT64_MAX
                    : UINT32_MAX;

            const uint64_t max_interval =
                hpet.counter_64bit
                    ? 0
                    : ((mask >> 1) * hpet.period_fs)
                        / 1'000'000ull;

            if (install({
                {
                    "HPET",
                    hpet.frequency_hz,
                    uint8_t(hpet.counter_64bit ? 64 : 32),
                    max_interval
                },

                x86_64::hpet::counter,

                mask,

                hpet.period_fs,
                1'000'000ull
            })) {
                return true;
            }
        }

        return false;
    }
    static void advance(uint64_t current) {
        const auto& source = state.source;

        current &= source.mask;

        const uint64_t delta =
            (current - state.previous)
            & source.mask;

        // Reject ambiguous or backward movements.
        if (delta > (source.mask >> 1)) {
            state.fault = true;

            return;
        }

        // Divide before multiplying to keep
        // intermediate values within 64 bits.
        const uint64_t whole =
            delta / source.denominator;

        const uint64_t fractional =
            (delta % source.denominator)
            * source.numerator
            + state.remainder;

        const uint64_t extra =
            fractional / source.denominator;

        if (whole >
            (UINT64_MAX - extra) / source.numerator) {
            state.fault = true;

            return;
        }

        const uint64_t increment =
            whole * source.numerator + extra;

        if (increment >
            UINT64_MAX - state.nanoseconds) {
            state.fault = true;

            return;
        }

        state.nanoseconds += increment;

        state.remainder =
            fractional % source.denominator;

        state.previous = current;
    }
    bool available() {
        return state.ready;
    }

    bool healthy() {
        const uint64_t flags = irq_save();

        const bool good =
            state.ready && !state.fault;

        irq_restore(flags);

        return good;
    }

    const ClocksourceInfo& information() {
        return state.source.info;
    }

    uint64_t monotonic_ns() {
        const uint64_t flags = irq_save();

        if (state.ready && !state.fault) {
            advance(state.source.read());
        }

        const uint64_t result =
            state.nanoseconds;

        irq_restore(flags);

        return result;
    }

}