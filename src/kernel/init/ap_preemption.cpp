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

    static_assert(
        config::AP_TIMER_BATCH_SIZE > 0 &&
        config::AP_TIMER_BATCH_SIZE <=
            sched::MAX_KERNEL_THREADS / 2
    );

    enum class Stage : uint32_t {
        Waiting,
        Calibrating,
        OneShot,
        Arming,
        Enabling,
        Ready,
        Testing
    };

    struct alignas(64) Job {
        const char* error = nullptr;

        uint64_t frequency = 0;
        uint64_t spread_ppm = 0;
        uint64_t switches_before = 0;

        uint32_t stage =
            uint32_t(Stage::Waiting);

        uint32_t phase = 0;

        sched::ThreadId setup =
            sched::INVALID_THREAD;

        sched::ThreadId a =
            sched::INVALID_THREAD;

        sched::ThreadId b =
            sched::INVALID_THREAD;
    };

    static_assert(sizeof(Job) == 64);

    static constinit Job jobs[
        smp::MAX_PROCESSORS
    ] {};

    static bool workers_released = false;

    static void set_stage(
        Job& job,
        Stage stage
    ) {
        __atomic_store_n(
            &job.stage,
            uint32_t(stage),
            __ATOMIC_RELEASE
        );
    }

    static Stage get_stage(const Job& job) {
        return static_cast<Stage>(
            __atomic_load_n(
                &job.stage,
                __ATOMIC_ACQUIRE
            )
        );
    }

    static const char* stage_name(Stage stage) {
        switch (stage) {
            case Stage::Waiting:
                return "waiting";

            case Stage::Calibrating:
                return "calibrating";

            case Stage::OneShot:
                return "one-shot test";

            case Stage::Arming:
                return "arming periodic timer";

            case Stage::Enabling:
                return "enabling preemption";

            case Stage::Ready:
                return "ready";

            case Stage::Testing:
                return "preemption test";
        }

        return "unknown";
    }

    static Job& local_job() {
        const uint32_t index =
            percpu::current()->index;

        if (!index ||
            index >= smp::count() ||
            index >= smp::MAX_PROCESSORS) {

            panic("Invalid AP timer worker CPU");
        }

        return jobs[index];
    }

    static void wait_release() {
        while (!__atomic_load_n(
                   &workers_released,
                   __ATOMIC_ACQUIRE
               )) {

            asm volatile(
                "pause" ::: "memory"
            );
        }
    }

    static void setup_worker() {
        wait_release();

        auto& job = local_job();

        if (sched::current_id() != job.setup) {
            panic(
                "AP timer setup worker affinity mismatch"
            );
        }

        x86_64::InterruptGuard irq;

        set_stage(job, Stage::Calibrating);

        apic::TimerCalibration calibration {};

        job.error =
            apic::calibrate_timer(calibration);

        if (job.error) {
            return;
        }

        job.frequency =
            calibration.frequency_hz;

        job.spread_ppm =
            calibration.spread_ppm;

        set_stage(job, Stage::OneShot);

        job.error =
            apic::test_timer_interrupt();

        if (job.error) {
            return;
        }

        set_stage(job, Stage::Arming);

        job.error =
            apic::start_periodic_timer(
                config::LAPIC_TIMER_HZ
            );

        if (job.error) {
            return;
        }

        set_stage(job, Stage::Enabling);

        if (!sched::enable_ap_preemption()) {
            job.error =
                "AP scheduler preemption enable failed";

            return;
        }

        set_stage(job, Stage::Ready);
    }

    static void wait_phase(
        const Job& job,
        uint32_t phase
    ) {
        while (__atomic_load_n(
                   &job.phase,
                   __ATOMIC_ACQUIRE
               ) < phase) {

            asm volatile(
                "pause" ::: "memory"
            );
        }
    }

    static void worker_a() {
        wait_release();

        auto& job = local_job();

        if (sched::current_id() != job.a) {
            panic(
                "AP preemption worker A affinity mismatch"
            );
        }

        __atomic_store_n(
            &job.phase,
            1,
            __ATOMIC_RELEASE
        );

        wait_phase(job, 2);

        __atomic_store_n(
            &job.phase,
            3,
            __ATOMIC_RELEASE
        );

        wait_phase(job, 4);
    }

    static void worker_b() {
        wait_release();

        auto& job = local_job();

        if (sched::current_id() != job.b) {
            panic(
                "AP preemption worker B affinity mismatch"
            );
        }

        wait_phase(job, 1);

        __atomic_store_n(
            &job.phase,
            2,
            __ATOMIC_RELEASE
        );

        wait_phase(job, 3);

        __atomic_store_n(
            &job.phase,
            4,
            __ATOMIC_RELEASE
        );
    }

    static bool job_finished(
        const Job& job,
        bool testing
    ) {
        if (testing) {
            return sched::finished(job.a) &&
                sched::finished(job.b);
        }

        return sched::finished(job.setup);
    }

    static void wait_batch(
        uint32_t first,
        uint32_t end,
        bool testing
    ) {
        const auto& hp =
            hpet::information();

        if (!hpet::available() ||
            !hp.period_fs) {

            panic(
                "AP timer batch watchdog unavailable"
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
             polls < 320'000'000ull;
             ++polls) {

            bool done = true;

            for (uint32_t i = first;
                 i < end;
                 ++i) {

                if (!job_finished(
                        jobs[i],
                        testing
                    )) {

                    done = false;
                }
            }

            if (done) {
                return;
            }

            if ((polls & 63u) == 0 &&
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

        // Identify every unfinished AP rather
        // than reporting only a generic timeout.

        for (uint32_t i = first;
             i < end;
             ++i) {

            const auto& job = jobs[i];

            if (!job_finished(job, testing)) {
                KLog(
                    LogLevel::Warn,
                    "CPU %u timer batch timeout: "
                    "%s, phase=%u",

                    i,

                    stage_name(
                        get_stage(job)
                    ),

                    __atomic_load_n(
                        &job.phase,
                        __ATOMIC_ACQUIRE
                    )
                );
            }
        }

        panic("AP timer batch timed out");
    }

    static void setup_batch(
        uint32_t first,
        uint32_t end
    ) {
        __atomic_store_n(
            &workers_released,
            false,
            __ATOMIC_RELAXED
        );

        // Allocate all worker stacks and publish
        // every thread ID before calibration begins.

        for (uint32_t i = first;
             i < end;
             ++i) {

            auto& job = jobs[i];

            job = {};

            job.setup =
                sched::create_on(
                    i,
                    setup_worker
                );

            if (job.setup ==
                sched::INVALID_THREAD) {

                panic(
                    "Failed to create AP timer setup worker"
                );
            }
        }

        // Start every calibration worker.

        __atomic_store_n(
            &workers_released,
            true,
            __ATOMIC_RELEASE
        );

        wait_batch(
            first,
            end,
            false
        );

        // All setup workers have retired.
        // Return their stacks to the heap.

        for (uint32_t i = first;
             i < end;
             ++i) {

            auto& job = jobs[i];

            if (!sched::reap(job.setup)) {
                panic(
                    "Failed to reap AP timer setup worker"
                );
            }

            job.setup =
                sched::INVALID_THREAD;
        }
    }

    static void verify_setup(
        uint32_t first,
        uint32_t end
    ) {
        for (uint32_t i = first;
             i < end;
             ++i) {

            auto& job = jobs[i];

            // Calibration can fail if reference
            // clock access becomes too noisy.
            //
            // Retry that CPU individually.

            if (job.error &&
                get_stage(job) == Stage::Calibrating &&
                end - first > 1) {

                KLog(
                    LogLevel::Warn,
                    "CPU %u calibration: %s; "
                    "retrying alone",

                    i,
                    job.error
                );

                setup_batch(i, i + 1);
            }

            if (job.error ||
                get_stage(job) != Stage::Ready) {

                KLog(
                    LogLevel::Warn,
                    "CPU %u timer setup failed "
                    "(%s): %s",

                    i,

                    stage_name(
                        get_stage(job)
                    ),

                    job.error
                        ? job.error
                        : "invalid completion state"
                );

                panic(
                    "AP timer initialisation failed"
                );
            }

            if constexpr (
                config::VERBOSE_SMP_STARTUP
            ) {
                KLog(
                    LogLevel::Ok,
                    "CPU %u timer: %llu Hz, "
                    "spread=%llu ppm",

                    i,

                    static_cast<unsigned long long>(
                        job.frequency
                    ),

                    static_cast<unsigned long long>(
                        job.spread_ppm
                    )
                );
            }
        }
    }

    static void test_batch(
        uint32_t first,
        uint32_t end
    ) {
        __atomic_store_n(
            &workers_released,
            false,
            __ATOMIC_RELAXED
        );

        // Create two workers on each AP.

        for (uint32_t i = first;
             i < end;
             ++i) {

            auto& job = jobs[i];

            __atomic_store_n(
                &job.phase,
                0u,
                __ATOMIC_RELAXED
            );

            set_stage(
                job,
                Stage::Testing
            );

            job.switches_before =
                sched::timer_switch_count_on(i);

            job.a =
                sched::create_on(i, worker_a);

            job.b =
                sched::create_on(i, worker_b);

            if (job.a == sched::INVALID_THREAD ||
                job.b == sched::INVALID_THREAD) {

                panic(
                    "Failed to create AP preemption test pair"
                );
            }
        }

        __atomic_store_n(
            &workers_released,
            true,
            __ATOMIC_RELEASE
        );

        wait_batch(
            first,
            end,
            true
        );

        for (uint32_t i = first;
             i < end;
             ++i) {

            auto& job = jobs[i];

            const uint64_t switches =
                sched::timer_switch_count_on(i)
                - job.switches_before;

            if (switches < 3 ||
                __atomic_load_n(
                    &job.phase,
                    __ATOMIC_ACQUIRE
                ) != 4) {

                KLog(
                    LogLevel::Warn,
                    "CPU %u preemption verification failed",
                    i
                );

                panic(
                    "AP preemption handshake failed"
                );
            }

            if (!sched::reap(job.a) ||
                !sched::reap(job.b)) {

                panic(
                    "Failed to reap AP preemption test pair"
                );
            }

            job.a = sched::INVALID_THREAD;
            job.b = sched::INVALID_THREAD;

            set_stage(job, Stage::Ready);

            if constexpr (
                config::VERBOSE_SMP_STARTUP
            ) {
                KLog(
                    LogLevel::Ok,
                    "CPU %u preemption PASSED "
                    "(%llu timer switches)",

                    i,

                    static_cast<unsigned long long>(
                        switches
                    )
                );
            }
        }
    }

    void ap_preemption() {
        x86_64::InterruptGuard irq;

        const uint32_t total =
            smp::count();

        if (total <= 1) {
            return;
        }

        if (!x86_64::ipi::ready()) {
            KLog(
                LogLevel::Warn,
                "AP preemption skipped: "
                "IPIs not verified"
            );

            return;
        }

        KLog(
            LogLevel::Info,
            "Starting AP timers: "
            "%u APs, batch size %u",

            total - 1,

            config::AP_TIMER_BATCH_SIZE
        );

        for (uint32_t first = 1;
             first < total;) {

            uint32_t end =
                first + config::AP_TIMER_BATCH_SIZE;

            if (end > total) {
                end = total;
            }

            for (uint32_t i = first;
                 i < end;
                 ++i) {

                if (smp::ap_stage(i) !=
                    smp::ApStage::Parked) {

                    panic(
                        "AP not ready for timer initialisation"
                    );
                }
            }

            const uint64_t start =
                hpet::counter();

            setup_batch(
                first,
                end
            );

            verify_setup(
                first,
                end
            );

            if constexpr (
                config::RUN_SELF_TESTS
            ) {
                test_batch(
                    first,
                    end
                );
            }

            const uint64_t elapsed_ms =
                hpet::elapsed(
                    start,
                    hpet::counter()
                )
                * hpet::information().period_fs
                / 1'000'000'000'000ull;

            KLog(
                LogLevel::Ok,

                "AP timers: %u/%u ready%s "
                "(CPU %u-%u, %llu ms)",

                end - 1,
                total - 1,

                config::RUN_SELF_TESTS
                    ? ", preemption verified"
                    : "",

                first,
                end - 1,

                static_cast<unsigned long long>(
                    elapsed_ms
                )
            );

            first = end;
        }

        KLog(
            LogLevel::Ok,
            "AP preemption enabled on %u/%u APs",

            total - 1,
            total - 1
        );
    }

}