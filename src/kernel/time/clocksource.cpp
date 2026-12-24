#include "clocksource.hpp"

#include <drivers/timers/hpet.hpp>
#include <arch/x86_64/time/tsc.hpp>
#include <arch/x86_64/smp/smp.hpp>
#include <kernel/sync/spinlock.hpp>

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

    static constinit kernel::sync::SpinLock clock_lock {};


  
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
		kernel::sync::IrqSpinGuard guard(clock_lock);
        if (state.ready) {
            return !state.fault;
        }

        const auto& tsc =
            x86_64::tsc::information();

		// A calibrated local TSC is only safe for UP until
        // cross-CPU synchronisation has been established.
        if (x86_64::smp::count() <= 1 &&
            tsc.bsp_candidate && install({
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
		kernel::sync::IrqSpinGuard guard(clock_lock);
        return state.ready;
    }

    bool healthy() {
		kernel::sync::IrqSpinGuard guard(clock_lock);
        return state.ready && !state.fault;
    }

	ClocksourceInfo information() {
        kernel::sync::IrqSpinGuard guard(clock_lock);
        return state.source.info;
    }

    uint64_t monotonic_ns() {
        kernel::sync::IrqSpinGuard guard(clock_lock);

        if (state.ready && !state.fault) {
            advance(state.source.read());
        }

        return state.nanoseconds;
    }

}