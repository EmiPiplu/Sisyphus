#include "idle.hpp"

#include <arch/x86_64/interrupts/apic.hpp>
#include <arch/x86_64/time/tsc.hpp>

#include <kernel/time/clocksource.hpp>
#include <kernel/log/log.hpp>
#include <kernel/panic/panic.hpp>

namespace x86_64 {

    [[noreturn]] void idle() {
        using kernel::KLog;
        using kernel::LogLevel;

        constexpr uint64_t HEARTBEAT_NS =
            1'000'000'000ull;

        const bool halt_supported =
            tsc::information().lapic_always_running;

        uint64_t last_heartbeat =
            kernel::time::monotonic_ns();

        uint64_t last_ticks =
            apic::timer_interrupt_count();

        KLog(
            LogLevel::Info,
            "Bootstrap interrupts enabled"
        );

        for (;;) {
            if (halt_supported) {
                asm volatile(
                    "sti\n\t"
                    "hlt\n\t"
                    "cli"
                    ::: "memory", "cc"
                );
            } else {
                // Conservative fallback for processors
                // without an always-running LAPIC timer.
                asm volatile(
                    "sti\n\t"
                    "nop\n\t"
                    "pause\n\t"
                    "cli"
                    ::: "memory", "cc"
                );
            }

            const uint64_t now =
                kernel::time::monotonic_ns();

            if (!kernel::time::healthy()) {
                kernel::panic(
                    "Monotonic clocksource failed"
                );
            }

            if (now - last_heartbeat
                >= HEARTBEAT_NS) {

                const uint64_t ticks =
                    apic::timer_interrupt_count();
					/*
                KLog(
                    LogLevel::Debug,
                    "Heartbeat: uptime=%llu ms, "
                    "ticks=%llu (+%llu)",
                    static_cast<unsigned long long>(
                        now / 1'000'000ull
                    ),
                    static_cast<unsigned long long>(
                        ticks
                    ),
                    static_cast<unsigned long long>(
                        ticks - last_ticks
                    )
                );

				*/

                last_heartbeat = now;
                last_ticks = ticks;
            }
        }
    }
}