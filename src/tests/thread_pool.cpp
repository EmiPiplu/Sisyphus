#include <arch/x86_64/cpu/percpu.hpp>
#include <arch/x86_64/interrupts/interrupt_guard.hpp>
#include <arch/x86_64/interrupts/ipi.hpp>
#include <arch/x86_64/paging/paging.hpp>
#include <arch/x86_64/smp/smp.hpp>

#include <drivers/timers/hpet.hpp>

#include <kernel/log/log.hpp>
#include <kernel/panic/panic.hpp>
#include <kernel/sched/scheduler.hpp>

#include <memory/heap.hpp>

namespace selftest {

    namespace sched = kernel::scheduler;
    namespace smp = x86_64::smp;
    namespace hpet = x86_64::hpet;

    static constexpr unsigned WORKERS = 8;

    static_assert(
        WORKERS <= sched::MAX_KERNEL_THREADS
    );

    static uint32_t start_workers = 0;

    static uintptr_t stack_addresses[
        sched::MAX_KERNEL_THREADS + 1
    ] {};

    static void worker() {
        const auto id =
            sched::current_id();

        const auto cpu =
            x86_64::percpu::current()->index;

        if (!id ||
            id > sched::MAX_KERNEL_THREADS) {

            kernel::panic(
                "Invalid thread pool worker ID"
            );
        }

        volatile uint64_t cookie =
            0xAABBCCDD11223344ull ^ id;

        // No worker may finish before all eight
        // have been successfully created.

        while (!__atomic_load_n(
                   &start_workers,
                   __ATOMIC_ACQUIRE
               )) {

            asm volatile(
                "pause" ::: "memory"
            );
        }

        sched::yield();

        if (cookie !=
                (0xAABBCCDD11223344ull ^ id) ||
            sched::current_id() != id ||
            x86_64::percpu::current()->index != cpu) {

            kernel::panic(
                "Thread pool worker context corrupted"
            );
        }

        stack_addresses[id] =
            reinterpret_cast<uintptr_t>(&cookie);
    }

    static void run_round(
        uintptr_t (&addresses)[WORKERS],
        sched::ThreadId (&ids)[WORKERS]
    ) {
        __atomic_store_n(
            &start_workers,
            0,
            __ATOMIC_RELAXED
        );

        const uint32_t total =
            smp::count();

        const bool distributed =
            total > 1 &&
            x86_64::ipi::ready();

        for (unsigned i = 0;
             i < WORKERS;
             ++i) {

            const uint32_t cpu =
                distributed
                    ? i % total
                    : 0;

            ids[i] =
                sched::create_on(
                    cpu,
                    worker
                );

            if (ids[i] ==
                sched::INVALID_THREAD) {

                kernel::panic(
                    "Thread pool allocation failed"
                );
            }

            for (unsigned j = 0;
                 j < i;
                 ++j) {

                if (ids[i] == ids[j]) {
                    kernel::panic(
                        "Duplicate live thread ID"
                    );
                }
            }
        }

        // Every worker exists.
        // Open the starting gate.

        __atomic_store_n(
            &start_workers,
            1,
            __ATOMIC_RELEASE
        );

        const auto& hp =
            hpet::information();

        if (!hpet::available() ||
            !hp.period_fs) {

            kernel::panic(
                "Thread pool watchdog unavailable"
            );
        }

        uint64_t timeout =
            (5'000'000'000'000'000ull +
             hp.period_fs - 1)
            / hp.period_fs;

        if (!hp.counter_64bit &&
            timeout > UINT32_MAX / 2u) {

            timeout = UINT32_MAX / 2u;
        }

        const uint64_t start =
            hpet::counter();

        for (uint64_t polls = 0;
             ;
             ++polls) {

            bool done = true;

            for (unsigned i = 0;
                 i < WORKERS;
                 ++i) {

                if (!sched::finished(ids[i])) {
                    done = false;
                }
            }

            if (done) {
                break;
            }

            if (polls >= 320'000'000ull ||
                ((polls & 63u) == 0 &&
                 hpet::elapsed(
                     start,
                     hpet::counter()
                 ) >= timeout)) {

                kernel::panic(
                    "Thread pool test timed out"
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

        // Check that the workers had distinct,
        // non-overlapping stack allocations.

        for (unsigned i = 0;
             i < WORKERS;
             ++i) {

            addresses[i] =
                stack_addresses[ids[i]];

            if (!addresses[i]) {
                kernel::panic(
                    "Missing thread stack address"
                );
            }

            for (unsigned j = 0;
                 j < i;
                 ++j) {

                const uintptr_t a =
                    addresses[i];

                const uintptr_t b =
                    addresses[j];

                const uintptr_t distance =
                    a > b
                        ? a - b
                        : b - a;

                if (distance <
                    sched::KERNEL_STACK_BYTES) {

                    kernel::panic(
                        "Thread stacks overlap"
                    );
                }
            }
        }

        // Return every stack to the heap.

        for (unsigned i = 0;
             i < WORKERS;
             ++i) {

            stack_addresses[ids[i]] = 0;

            if (!sched::reap(ids[i])) {
                kernel::panic(
                    "Thread pool reaping failed"
                );
            }
        }
    }

    void thread_pool() {
        x86_64::InterruptGuard irq;

        if (!x86_64::paging::mutations_allowed()) {
            kernel::KLog(
                kernel::LogLevel::Warn,
                "Thread pool test skipped: paging sealed"
            );

            return;
        }

        uintptr_t first[WORKERS] {};
        uintptr_t second[WORKERS] {};

        sched::ThreadId first_ids[WORKERS] {};
        sched::ThreadId second_ids[WORKERS] {};

        run_round(first, first_ids);

        const size_t first_heap =
            memory::heap::mapped_bytes();

        run_round(second, second_ids);

        // Both thread descriptors and stack
        // allocations should have been reused.

        for (unsigned i = 0;
             i < WORKERS;
             ++i) {

            if (first_ids[i] != second_ids[i] ||
                first[i] != second[i]) {

                kernel::panic(
                    "Thread pool stack reuse failed"
                );
            }
        }

        if (memory::heap::mapped_bytes() !=
            first_heap) {

            kernel::panic(
                "Heap expanded during stack reuse"
            );
        }

        kernel::KLog(
            kernel::LogLevel::Ok,
            "Thread pool self-test PASSED "
            "(%u workers, 2 rounds)",
            WORKERS
        );

        kernel::KLog(
            kernel::LogLevel::Ok,
            "Thread stack reclamation and reuse PASSED"
        );
    }

}