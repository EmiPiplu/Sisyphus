#include <kernel/sched/scheduler.hpp>
#include <kernel/time/clocksource.hpp>

#include <kernel/log/log.hpp>
#include <kernel/panic/panic.hpp>

namespace selftest {

    namespace sched = kernel::scheduler;
    namespace clock = kernel::time;

    static constexpr uint64_t MS = 1'000'000;

    static constexpr uint64_t A_NS = 250 * MS;
    static constexpr uint64_t B_NS = 500 * MS;

    static uint64_t elapsed_a = 0;
    static uint64_t elapsed_b = 0;

    static uint64_t test_sleep(
        uint64_t duration
    ) {
        const uint64_t start =
            clock::monotonic_ns();

        if (!sched::sleep_for_ns(duration)) {
            kernel::panic("Thread sleep failed");
        }

        const uint64_t elapsed =
            clock::monotonic_ns() - start;

        if (!clock::healthy() ||
            elapsed < duration) {

            kernel::panic(
                "Thread woke before deadline"
            );
        }

        // An already elapsed deadline should
        // return immediately.
        if (!sched::sleep_until(
                clock::monotonic_ns()
            )) {

            kernel::panic(
                "Elapsed sleep deadline rejected"
            );
        }

        return elapsed;
    }

    static void sleeper_a() {
        __atomic_store_n(
            &elapsed_a,
            test_sleep(A_NS),
            __ATOMIC_RELEASE
        );
    }

    static void sleeper_b() {
        __atomic_store_n(
            &elapsed_b,
            test_sleep(B_NS),
            __ATOMIC_RELEASE
        );
    }
    void sleeping() {
        __atomic_store_n(
            &elapsed_a, 0, __ATOMIC_RELAXED
        );

        __atomic_store_n(
            &elapsed_b, 0, __ATOMIC_RELAXED
        );

        const uint64_t wakes_before =
            sched::wake_count();

        const uint64_t start =
            clock::monotonic_ns();

        const auto a =
            sched::create(sleeper_a);

        const auto b =
            sched::create(sleeper_b);

        if (a == sched::INVALID_THREAD ||
            b == sched::INVALID_THREAD) {

            kernel::panic(
                "Failed to create sleeper threads"
            );
        }

        while (!sched::finished(a) ||
               !sched::finished(b)) {

            if (!clock::healthy() ||
                clock::monotonic_ns() - start
                    >= 5'000'000'000ull) {

                kernel::panic(
                    "Sleeping self-test timed out"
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

        const uint64_t a_ns =
            __atomic_load_n(
                &elapsed_a,
                __ATOMIC_ACQUIRE
            );

        const uint64_t b_ns =
            __atomic_load_n(
                &elapsed_b,
                __ATOMIC_ACQUIRE
            );

        const uint64_t wakes =
            sched::wake_count() - wakes_before;

        if (a_ns < A_NS ||
            b_ns < B_NS ||
            wakes != 2) {

            kernel::panic(
                "Unexpected sleeping self-test result"
            );
        }

        if (!sched::reap(a) ||
            !sched::reap(b)) {

            kernel::panic(
                "Failed to reap sleeper threads"
            );
        }

        kernel::KLog(
            kernel::LogLevel::Ok,
            "Sleep self-test PASSED "
            "(A=%llu ms, B=%llu ms, wakes=%llu)",

            static_cast<unsigned long long>(
                a_ns / MS
            ),

            static_cast<unsigned long long>(
                b_ns / MS
            ),

            static_cast<unsigned long long>(
                wakes
            )
        );
    }

}