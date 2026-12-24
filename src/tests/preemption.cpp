#include <kernel/sched/scheduler.hpp>
#include <kernel/time/clocksource.hpp>
#include <kernel/log/log.hpp>
#include <kernel/panic/panic.hpp>

namespace selftest {

    namespace sched = kernel::scheduler;
    namespace clock = kernel::time;

    static constexpr uint64_t TIMEOUT_NS =
        5'000'000'000ull;

    static uint32_t a_started = 0;
    static uint32_t b_started = 0;

    static uint32_t a_saw_b = 0;
    static uint32_t b_saw_a = 0;

    static uint64_t test_start = 0;

    static void check_timeout() {
        const uint64_t now =
            clock::monotonic_ns();

        if (!clock::healthy() ||
            now - test_start >= TIMEOUT_NS) {

            kernel::panic(
                "Preemption self-test timed out"
            );
        }
    }

    static void wait_for(
        const uint32_t& flag
    ) {
        while (!__atomic_load_n(
            &flag,
            __ATOMIC_ACQUIRE
        )) {
            check_timeout();

            asm volatile("pause" ::: "memory");
        }
    }

    static void preempt_worker_a() {
        __atomic_store_n(
            &a_started,
            1,
            __ATOMIC_RELEASE
        );

        wait_for(b_started);

        __atomic_store_n(
            &a_saw_b,
            1,
            __ATOMIC_RELEASE
        );

        wait_for(b_saw_a);
    }

    static void preempt_worker_b() {
        __atomic_store_n(
            &b_started,
            1,
            __ATOMIC_RELEASE
        );

        wait_for(a_started);
        wait_for(a_saw_b);

        __atomic_store_n(
            &b_saw_a,
            1,
            __ATOMIC_RELEASE
        );
    }
    void preemption() {
        __atomic_store_n(
            &a_started, 0, __ATOMIC_RELAXED
        );

        __atomic_store_n(
            &b_started, 0, __ATOMIC_RELAXED
        );

        __atomic_store_n(
            &a_saw_b, 0, __ATOMIC_RELAXED
        );

        __atomic_store_n(
            &b_saw_a, 0, __ATOMIC_RELAXED
        );

        test_start = clock::monotonic_ns();

        const auto before =
            sched::timer_switch_count();

        const auto a =
            sched::create(preempt_worker_a);

        const auto b =
            sched::create(preempt_worker_b);

        if (a == sched::INVALID_THREAD ||
            b == sched::INVALID_THREAD) {

            kernel::panic(
                "Failed to create preemption workers"
            );
        }

        // The bootstrap thread also relies on the
        // timer rather than voluntarily yielding.
        while (!sched::finished(a) ||
               !sched::finished(b)) {

            check_timeout();

            asm volatile(
                "sti\n\t"
                "nop\n\t"
                "pause\n\t"
                "cli"
                ::: "memory", "cc"
            );
        }

        const auto switches =
            sched::timer_switch_count() - before;

        if (switches < 3 ||
            !__atomic_load_n(
                &a_saw_b, __ATOMIC_ACQUIRE
            ) ||
            !__atomic_load_n(
                &b_saw_a, __ATOMIC_ACQUIRE
            ) ||
            sched::current_id() != 0) {

            kernel::panic(
                "Preemption self-test failed"
            );
        }

        if (!sched::reap(a) ||
            !sched::reap(b)) {

            kernel::panic(
                "Failed to reap preemption workers"
            );
        }

        kernel::KLog(
            kernel::LogLevel::Ok,
            "Preemption self-test PASSED "
            "(%llu timer switches)",
            static_cast<unsigned long long>(
                switches
            )
        );
    }

}