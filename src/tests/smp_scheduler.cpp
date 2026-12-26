#include <kernel/sched/scheduler.hpp>
#include <kernel/log/log.hpp>
#include <kernel/panic/panic.hpp>

#include <arch/x86_64/cpu/percpu.hpp>
#include <arch/x86_64/smp/smp.hpp>
#include <arch/x86_64/interrupts/ipi.hpp>

#include <drivers/timers/hpet.hpp>

namespace selftest {

    namespace sched = kernel::scheduler;
    namespace smp = x86_64::smp;
    namespace hpet = x86_64::hpet;

    static uint32_t expected_cpu = 0;

    static uint32_t phase = 0;
    static uint32_t release_worker = 0;

    template<typename Predicate>
    static bool wait_for(Predicate predicate) {
        if (!hpet::available()) {
            return false;
        }

        const auto& info = hpet::information();

        if (!info.period_fs) {
            return false;
        }

        constexpr uint64_t FS_PER_SECOND =
            1'000'000'000'000'000ull;

        const uint64_t timeout =
            FS_PER_SECOND / info.period_fs +
            (FS_PER_SECOND % info.period_fs != 0);

        const uint64_t max_delta =
            info.counter_64bit
                ? UINT64_MAX >> 1
                : UINT32_MAX >> 1;

        if (timeout > max_delta) {
            return false;
        }

        const uint64_t start = hpet::counter();

        for (uint32_t i = 0;
             i < 320'000'000;
             ++i) {

            if (predicate()) {
                return true;
            }

            if ((i % 64) == 0 &&
                hpet::elapsed(
                    start,
                    hpet::counter()
                ) >= timeout) {

                return false;
            }

            asm volatile("pause" ::: "memory");
        }

        return false;
    }

    static void worker() {
        const uint32_t expected = __atomic_load_n(
            &expected_cpu,
            __ATOMIC_ACQUIRE
        );

        const auto id = sched::current_id();

        if (x86_64::percpu::current()->index != expected ||
            id == 0 ||
            id == sched::INVALID_THREAD) {

            kernel::panic("AP worker started on wrong CPU");
        }

        volatile uint64_t cookie =
            0x1122334455667788ull;

        __atomic_store_n(
            &phase,
            1u,
            __ATOMIC_RELEASE
        );

        if (!wait_for([] {
            return __atomic_load_n(
                &release_worker,
                __ATOMIC_ACQUIRE
            ) != 0;
        })) {

            kernel::panic("AP worker release timed out");
        }

        // Exercise a real cooperative context switch.
        sched::yield();

        if (cookie != 0x1122334455667788ull ||
            sched::current_id() != id ||
            x86_64::percpu::current()->index != expected) {

            kernel::panic("AP worker resumed incorrectly");
        }

        __atomic_store_n(
            &phase,
            2u,
            __ATOMIC_RELEASE
        );
    }

    void smp_scheduler() {
        if (smp::count() < 2 ||
            !x86_64::ipi::ready()) {

            return;
        }

        uint32_t passed = 0;

        for (uint32_t index = 1;
             index < smp::count();
             ++index) {

            __atomic_store_n(
                &expected_cpu,
                index,
                __ATOMIC_RELEASE
            );

            __atomic_store_n(
                &phase,
                0u,
                __ATOMIC_RELAXED
            );

            __atomic_store_n(
                &release_worker,
                0u,
                __ATOMIC_RELAXED
            );

            const auto id =
                sched::create_on(index, worker);

            if (id == sched::INVALID_THREAD ||
                !wait_for([] {
                    return __atomic_load_n(
                        &phase,
                        __ATOMIC_ACQUIRE
                    ) == 1;
                })) {

                kernel::KLog(
                    kernel::LogLevel::Error,
                    "CPU %u: AP scheduler start failed",
                    index
                );

                kernel::panic(
                    "AP scheduled worker did not start"
                );
            }

            __atomic_store_n(
                &release_worker,
                1u,
                __ATOMIC_RELEASE
            );

            if (!wait_for([&] {
                    return sched::finished(id);
                }) ||
                __atomic_load_n(
                    &phase,
                    __ATOMIC_ACQUIRE
                ) != 2 ||
                !sched::reap(id)) {

                kernel::KLog(
                    kernel::LogLevel::Error,
                    "CPU %u: AP scheduler completion failed",
                    index
                );

                kernel::panic(
                    "AP scheduled worker did not finish"
                );
            }

            ++passed;
        }

        kernel::KLog(
            kernel::LogLevel::Ok,
            "Multicore cooperative scheduler: %u/%u APs PASSED",
            passed,
            smp::count() - 1
        );
    }

}