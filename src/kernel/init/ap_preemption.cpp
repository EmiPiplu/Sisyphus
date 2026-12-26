#include "init.hpp"
#include <config.hpp>

#include <arch/x86_64/cpu/percpu.hpp>
#include <arch/x86_64/interrupts/apic.hpp>
#include <arch/x86_64/interrupts/interrupt_guard.hpp>
#include <arch/x86_64/interrupts/ipi.hpp>
#include <arch/x86_64/smp/smp.hpp>

#include <drivers/timers/hpet.hpp>

#include <kernel/log/log.hpp>
#include <kernel/panic/panic.hpp>
#include <kernel/sched/scheduler.hpp>

namespace kernel::init {

    namespace apic = x86_64::apic;
    namespace smp = x86_64::smp;
    namespace percpu = x86_64::percpu;
    namespace hpet = x86_64::hpet;
    namespace sched = kernel::scheduler;

    // Only one AP setup/test is in flight
    // at a time during boot.

    static uint32_t target_cpu = 0;

    static const char* setup_error = nullptr;

    static uint64_t calibrated_frequency = 0;

    static uint32_t test_phase = 0;

    static void setup_worker() {
        x86_64::InterruptGuard irq;

        if (percpu::current()->index != target_cpu) {
            panic("AP setup worker ran on wrong CPU");
        }

        apic::TimerCalibration calibration {};

        setup_error =
            apic::calibrate_timer(calibration);

        if (setup_error) {
            return;
        }

        calibrated_frequency =
            calibration.frequency_hz;

        setup_error =
            apic::test_timer_interrupt();

        if (setup_error) {
            return;
        }

        setup_error =
            apic::start_periodic_timer(
                config::LAPIC_TIMER_HZ
            );

        if (setup_error) {
            return;
        }

        if (!sched::enable_ap_preemption()) {
            setup_error =
                "AP scheduler preemption enable failed";
        }
    }

    static void wait_finished(
        sched::ThreadId a,
        sched::ThreadId b = sched::INVALID_THREAD
    ) {
        if (a == sched::INVALID_THREAD) {
            panic("Failed to create AP preemption worker");
        }

        const auto& hp = hpet::information();

        if (!hpet::available() || !hp.period_fs) {
            panic("AP preemption watchdog unavailable");
        }

        // Five-second hardware-backed watchdog.
        uint64_t timeout =
            (5'000'000'000'000'000ull +
             hp.period_fs - 1)
            / hp.period_fs;

        if (!hp.counter_64bit &&
            timeout > UINT32_MAX / 2u) {

            timeout = UINT32_MAX / 2u;
        }

        const uint64_t start = hpet::counter();

        for (uint64_t i = 0;
             i < 320'000'000ull;
             ++i) {

            if (sched::finished(a) &&
                (b == sched::INVALID_THREAD ||
                 sched::finished(b))) {

                return;
            }

            if ((i & 63u) == 0 &&
                hpet::elapsed(
                    start,
                    hpet::counter()
                ) >= timeout) {

                break;
            }

            asm volatile(
                "sti; nop; pause; cli"
                ::: "memory", "cc"
            );
        }

        KLog(
            LogLevel::Warn,
            "CPU %u AP preemption phase=%u",
            target_cpu,
            __atomic_load_n(
                &test_phase,
                __ATOMIC_ACQUIRE
            )
        );

        panic("AP preemption worker timed out");
    }

    static void wait_phase(uint32_t phase) {
        while (__atomic_load_n(
                   &test_phase,
                   __ATOMIC_ACQUIRE
               ) < phase) {

            asm volatile("pause" ::: "memory");
        }
    }

    static void worker_a() {
        if (percpu::current()->index != target_cpu) {
            panic("AP preemption worker A migrated");
        }

        __atomic_store_n(
            &test_phase, 1, __ATOMIC_RELEASE
        );

        wait_phase(2);

        __atomic_store_n(
            &test_phase, 3, __ATOMIC_RELEASE
        );

        wait_phase(4);
    }

    static void worker_b() {
        if (percpu::current()->index != target_cpu) {
            panic("AP preemption worker B migrated");
        }

        wait_phase(1);

        __atomic_store_n(
            &test_phase, 2, __ATOMIC_RELEASE
        );

        wait_phase(3);

        __atomic_store_n(
            &test_phase, 4, __ATOMIC_RELEASE
        );
    }

    static void verify_preemption(uint32_t index) {
        __atomic_store_n(
            &test_phase,
            0,
            __ATOMIC_RELAXED
        );

        const uint64_t before =
            sched::timer_switch_count_on(index);

        const auto a =
            sched::create_on(index, worker_a);

        const auto b =
            sched::create_on(index, worker_b);

        if (a == sched::INVALID_THREAD ||
            b == sched::INVALID_THREAD) {

            panic(
                "Failed to create AP preemption test pair"
            );
        }

        wait_finished(a, b);

        const uint64_t switches =
            sched::timer_switch_count_on(index)
            - before;

        if (switches < 3 ||
            __atomic_load_n(
                &test_phase,
                __ATOMIC_ACQUIRE
            ) != 4) {

            panic("AP preemption handshake failed");
        }

        if (!sched::reap(a) ||
            !sched::reap(b)) {

            panic(
                "Failed to reap AP preemption test pair"
            );
        }

        KLog(
            LogLevel::Ok,
            "CPU %u preemption PASSED "
            "(%llu timer switches)",
            index,
            static_cast<unsigned long long>(
                switches
            )
        );
    }

    void ap_preemption() {
        const uint32_t total = smp::count();

        if (total <= 1) {
            return;
        }

        if (!x86_64::ipi::ready()) {
            KLog(
                LogLevel::Warn,
                "AP preemption skipped: IPIs not verified"
            );

            return;
        }

        KLog(
            LogLevel::Info,
            "Starting AP preemption"
        );

        for (uint32_t i = 1; i < total; ++i) {
            if (smp::ap_stage(i) !=
                smp::ApStage::Parked) {

                panic("AP not ready for preemption");
            }

            target_cpu = i;

            __atomic_store_n(
                &test_phase,
                0,
                __ATOMIC_RELAXED
            );

            setup_error = nullptr;
            calibrated_frequency = 0;

            const auto id =
                sched::create_on(i, setup_worker);

            wait_finished(id);

            if (setup_error) {
                KLog(
                    LogLevel::Warn,
                    "CPU %u timer setup: %s",
                    i,
                    setup_error
                );

                panic("AP timer initialisation failed");
            }

            if (!sched::reap(id)) {
                panic("Failed to reap AP setup worker");
            }

            KLog(
                LogLevel::Ok,
                "CPU %u timer verified: "
                "%llu Hz (tick %u Hz)",
                i,
                static_cast<unsigned long long>(
                    calibrated_frequency
                ),
                config::LAPIC_TIMER_HZ
            );

            if constexpr (config::RUN_SELF_TESTS) {
                verify_preemption(i);
            }
        }

        KLog(
            LogLevel::Ok,
            "AP preemption enabled on %u/%u APs",
            total - 1,
            total - 1
        );
    }

}