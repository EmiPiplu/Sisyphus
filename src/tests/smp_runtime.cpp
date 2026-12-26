#include <arch/x86_64/cpu/percpu.hpp>
#include <arch/x86_64/interrupts/interrupt_guard.hpp>
#include <arch/x86_64/interrupts/ipi.hpp>
#include <arch/x86_64/smp/smp.hpp>

#include <drivers/timers/hpet.hpp>

#include <kernel/log/log.hpp>
#include <kernel/panic/panic.hpp>
#include <kernel/sched/scheduler.hpp>
#include <kernel/time/clocksource.hpp>

namespace selftest {

    namespace sched = kernel::scheduler;
    namespace clock = kernel::time;
    namespace percpu = x86_64::percpu;
    namespace smp = x86_64::smp;
    namespace hpet = x86_64::hpet;

    static constexpr uint64_t MS =
        1'000'000ull;

    struct Watchdog {
        uint64_t start;
        uint64_t limit;
        uint64_t polls = 0;

        explicit Watchdog(uint64_t milliseconds) {
            const auto& hp = hpet::information();

            if (!hpet::available() ||
                !hp.period_fs) {

                kernel::panic(
                    "SMP runtime watchdog unavailable"
                );
            }

            limit = (
                milliseconds * 1'000'000'000'000ull
                + hp.period_fs - 1
            ) / hp.period_fs;

            if (!hp.counter_64bit &&
                limit > UINT32_MAX / 2u) {

                limit = UINT32_MAX / 2u;
            }

            start = hpet::counter();
        }

        bool expired() {
            if (++polls >= 320'000'000ull) {
                return true;
            }

            return (polls & 63u) == 0 &&
                hpet::elapsed(
                    start,
                    hpet::counter()
                ) >= limit;
        }
    };

    struct alignas(64) Result {
        uint32_t cpu;
        uint64_t elapsed_ns;
        uint64_t wakes;
    };

    static Result results[2] {};

    static uint32_t arrived = 0;

    static void worker(
        unsigned slot,
        uint64_t duration_ns
    ) {
        auto& result = results[slot];

        if (percpu::current()->index != result.cpu ||
            !sched::local_preemption_enabled() ||
            sched::current_id() == 0) {

            kernel::panic(
                "Invalid SMP runtime worker context"
            );
        }

        {
            // Deliberately disable preemption
            // for the parallel rendezvous.
            //
            // Do not hold a lock or sleep here.

            x86_64::InterruptGuard irq;

            if (!irq.was_enabled()) {
                kernel::panic(
                    "SMP runtime worker entered with IF clear"
                );
            }

            Watchdog timeout(1000);

            __atomic_fetch_or(
                &arrived,
                1u << slot,
                __ATOMIC_ACQ_REL
            );

            while (__atomic_load_n(
                       &arrived,
                       __ATOMIC_ACQUIRE
                   ) != 3u) {

                if (timeout.expired()) {
                    kernel::panic(
                        "Parallel CPU rendezvous timed out"
                    );
                }

                asm volatile(
                    "pause" ::: "memory"
                );
            }
        }

        // InterruptGuard has restored IF.
        // The thread may now sleep normally.

        const uint64_t before =
            sched::wake_count();

        const uint64_t start =
            clock::monotonic_ns();

        if (!sched::sleep_for_ns(duration_ns)) {
            kernel::panic(
                "SMP runtime sleep failed"
            );
        }

        const uint64_t end =
            clock::monotonic_ns();

        if (!clock::healthy() ||
            end < start ||
            end - start < duration_ns ||
            percpu::current()->index != result.cpu) {

            kernel::panic(
                "Invalid SMP runtime wakeup"
            );
        }

        result.elapsed_ns = end - start;

        result.wakes =
            sched::wake_count() - before;

        if (result.wakes != 1) {
            kernel::panic(
                "SMP runtime wake count mismatch"
            );
        }
    }

    static void worker_a() {
        worker(0, 250 * MS);
    }

    static void worker_b() {
        worker(1, 500 * MS);
    }

    void smp_runtime() {
        x86_64::InterruptGuard irq;

        const uint32_t total =
            smp::count();

        if (total <= 1 ||
            !x86_64::ipi::ready()) {

            return;
        }

        // Prefer two APs.
        // With two CPUs, use the BSP and AP.

        results[0] = {
            total > 2 ? 1u : 0u,
            0,
            0
        };

        results[1] = {
            total - 1,
            0,
            0
        };

        __atomic_store_n(
            &arrived,
            0u,
            __ATOMIC_RELAXED
        );

        const auto a =
            sched::create_on(
                results[0].cpu,
                worker_a
            );

        const auto b =
            sched::create_on(
                results[1].cpu,
                worker_b
            );

        if (a == sched::INVALID_THREAD ||
            b == sched::INVALID_THREAD) {

            kernel::panic(
                "Failed to create SMP runtime workers"
            );
        }

        Watchdog timeout(5000);

        while (!sched::finished(a) ||
               !sched::finished(b)) {

            if (timeout.expired()) {
                kernel::panic(
                    "SMP runtime self-test timed out"
                );
            }

            asm volatile(
                "sti\n\t"
                "nop\n\t"
                "pause\n\t"
                "cli"
                ::: "memory", "cc"
            );
        }

        if (__atomic_load_n(
                &arrived,
                __ATOMIC_ACQUIRE
            ) != 3u ||
            results[0].wakes != 1 ||
            results[1].wakes != 1) {

            kernel::panic(
                "SMP runtime self-test failed"
            );
        }

        if (!sched::reap(a) ||
            !sched::reap(b)) {

            kernel::panic(
                "Failed to reap SMP runtime workers"
            );
        }

        kernel::KLog(
            kernel::LogLevel::Ok,
            "Parallel execution PASSED "
            "(CPU %u + CPU %u)",
            results[0].cpu,
            results[1].cpu
        );

        kernel::KLog(
            kernel::LogLevel::Ok,
            "SMP sleep PASSED "
            "(CPU %u=%llu ms, CPU %u=%llu ms)",

            results[0].cpu,

            static_cast<unsigned long long>(
                results[0].elapsed_ns / MS
            ),

            results[1].cpu,

            static_cast<unsigned long long>(
                results[1].elapsed_ns / MS
            )
        );
    }

}