#include "vectors.hpp"
#include "ipi.hpp"
#include <config.hpp>
#include "apic.hpp"
#include "interrupts.hpp"
#include <arch/x86_64/cpu/percpu.hpp>
#include <arch/x86_64/smp/smp.hpp>
#include <arch/x86_64/cpu/registers.hpp>
#include <drivers/timers/hpet.hpp>
#include <kernel/time/clocksource.hpp>
#include <kernel/log/log.hpp>

namespace x86_64::ipi {

    namespace clock = kernel::time;

        enum class ProbePhase : uint32_t {
        Waiting,
        Entered,
        Rejected,
        Accepted,
        ReadingClock,
        ClockChecked,
        EoiFailed,
        IsrStillSet,
        PublishingAck
    };

    struct alignas(64) ProbeSlot {
        uint64_t completed = 0;
        uint64_t first_ns = 0;
        uint64_t last_ns = 0;
        bool clock_ok = false;

        uint32_t phase = 0;
        uint32_t samples = 0;
    };

    static ProbeSlot slots[smp::MAX_PROCESSORS] {};

    static bool installed = false;
    static bool verified = false;

    static void set_phase(
        ProbeSlot& slot,
        ProbePhase phase
    ) {
        __atomic_store_n(
            &slot.phase,
            static_cast<uint32_t>(phase),
            __ATOMIC_RELEASE
        );
    }

    static const char* phase_name(uint32_t phase) {
        switch (static_cast<ProbePhase>(phase)) {
            case ProbePhase::Waiting:
                return "waiting for dispatch";

            case ProbePhase::Entered:
                return "checking ISR";

            case ProbePhase::Rejected:
                return "dispatch rejected";

            case ProbePhase::Accepted:
                return "dispatch accepted";

            case ProbePhase::ReadingClock:
                return "reading clock";

            case ProbePhase::ClockChecked:
                return "clock checked";

            case ProbePhase::EoiFailed:
                return "EOI failed";

            case ProbePhase::IsrStillSet:
                return "ISR bit still set";

            case ProbePhase::PublishingAck:
                return "publishing acknowledgement";
        }

        return "unknown";
    }

    static bool probe_begin(uint8_t vector) {
        const auto index = percpu::current()->index;

        if (index >= smp::MAX_PROCESSORS) {
            return false;
        }

        auto& slot = slots[index];

        set_phase(slot, ProbePhase::Entered);

        const bool accepted =
            vector == vectors::IPI_PROBE &&
            apic::in_service(vector);

        set_phase(
            slot,
            accepted
                ? ProbePhase::Accepted
                : ProbePhase::Rejected
        );

        return accepted;
    }

    static void probe_handler(
        const ExceptionFrame&
    ) {
        auto& slot = slots[percpu::current()->index];

        set_phase(slot, ProbePhase::ReadingClock);

        slot.first_ns = clock::monotonic_ns();
        slot.last_ns = slot.first_ns;
        slot.clock_ok = true;

        for (unsigned i = 0; i < 64; ++i) {
            const uint64_t now = clock::monotonic_ns();

            if (now < slot.last_ns) {
                slot.clock_ok = false;
            }

            slot.last_ns = now;

            __atomic_store_n(
                &slot.samples,
                i + 1,
                __ATOMIC_RELEASE
            );
        }

        slot.clock_ok &= clock::healthy();

        set_phase(slot, ProbePhase::ClockChecked);
    }

    static void probe_end(uint8_t vector) {
        const auto index = percpu::current()->index;

        if (index >= smp::MAX_PROCESSORS) {
            apic::end_of_interrupt();
            return;
        }

        auto& slot = slots[index];

        if (!apic::end_of_interrupt()) {
            set_phase(slot, ProbePhase::EoiFailed);
            return;
        }

        if (apic::in_service(vector)) {
            set_phase(slot, ProbePhase::IsrStillSet);
            return;
        }

        set_phase(slot, ProbePhase::PublishingAck);

        __atomic_add_fetch(
            &slot.completed,
            1,
            __ATOMIC_RELEASE
        );
    }
    bool initialise() {
        if (installed) {
            return false;
        }

        installed = interrupts::install(
            vectors::IPI_PROBE,
            probe_handler,
            {
                probe_begin,
                probe_end
            }
        );

        return installed;
    }

    bool ready() {
        return __atomic_load_n(
            &verified,
            __ATOMIC_ACQUIRE
        );
    }
    static uint64_t completed(uint32_t index) {
        return __atomic_load_n(
            &slots[index].completed,
            __ATOMIC_ACQUIRE
        );
    }

    static const char* probe(uint32_t index) {
        const auto* cpu = smp::processor_at(index);

        if (!cpu ||
            smp::ap_stage(index) != smp::ApStage::Parked) {

            return "AP not parked";
        }

        if (!clock::healthy()) {
            return "BSP clock unavailable";
        }

        // The watchdog must not depend on the
        // clocksource lock that we are testing.
        if (!hpet::available()) {
            return "HPET watchdog unavailable";
        }

        const auto& timer = hpet::information();
        const uint64_t period_fs = timer.period_fs;

        if (!period_fs) {
            return "Invalid HPET watchdog period";
        }

        constexpr uint64_t FS_PER_SECOND =
            1'000'000'000'000'000ull;

        // Round up so the timeout cannot expire early
        // because of integer division.
        const uint64_t timeout_ticks =
            FS_PER_SECOND / period_fs +
            (FS_PER_SECOND % period_fs != 0);

        const uint64_t max_delta =
            timer.counter_64bit
                ? UINT64_MAX >> 1
                : UINT32_MAX >> 1;

        if (timeout_ticks > max_delta) {
            return "HPET watchdog interval too long";
        }

        constexpr uint32_t CHECK_INTERVAL = 64;
        constexpr uint32_t MAX_POLLS = 320'000'000;

        auto& slot = slots[index];

        const uint64_t before = completed(index);

        __atomic_store_n(
            &slot.samples,
            0u,
            __ATOMIC_RELAXED
        );

        set_phase(slot, ProbePhase::Waiting);

        // Retain a shared monotonic timestamp for
        // cross-CPU clock verification.
        const uint64_t start = clock::monotonic_ns();

        // Independently measure the timeout.
        const uint64_t watchdog_start = hpet::counter();

        if (const char* error = apic::send_fixed(
                cpu->apic_id,
                vectors::IPI_PROBE
            )) {

            return error;
        }

        uint32_t polls = 0;
        uint64_t elapsed_ticks = 0;

        while (polls < MAX_POLLS) {
            ++polls;

            const uint64_t after = completed(index);

            if (after != before) {
                const uint64_t end =
                    clock::monotonic_ns();

                if (after != before + 1) {
                    return "Unexpected acknowledgement count";
                }

                if (!clock::healthy() ||
                    !slot.clock_ok ||
                    slot.first_ns < start ||
                    slot.last_ns < slot.first_ns ||
                    slot.last_ns > end) {

                    return "Remote clocksource verification failed";
                }

                return nullptr;
            }

            // Check the atomic acknowledgement
            // frequently, but avoid hammering HPET
            // with unnecessary MMIO reads.
            if (polls % CHECK_INTERVAL == 0) {
                elapsed_ticks = hpet::elapsed(
                    watchdog_start,
                    hpet::counter()
                );

                if (elapsed_ticks > max_delta ||
                    elapsed_ticks > UINT64_MAX / period_fs) {

                    return "HPET watchdog counter invalid";
                }

                if (elapsed_ticks >= timeout_ticks) {
                    break;
                }
            }

            asm volatile("pause" ::: "memory");
        }

        // The AP might still be running. Only inspect
        // fields that support concurrent access.

        const uint32_t phase = __atomic_load_n(
            &slot.phase,
            __ATOMIC_ACQUIRE
        );

        const uint32_t samples = __atomic_load_n(
            &slot.samples,
            __ATOMIC_ACQUIRE
        );

        const uint64_t after = completed(index);

        const uint64_t elapsed_us =
            elapsed_ticks * period_fs /
            1'000'000'000ull;

        kernel::KLog(
            kernel::LogLevel::Warn,
            "IPI target: CPU %u APIC ID=%u",
            index,
            cpu->apic_id
        );

        kernel::KLog(
            kernel::LogLevel::Warn,
            "IPI progress: %s, samples=%u/64",
            phase_name(phase),
            samples
        );

        kernel::KLog(
            kernel::LogLevel::Warn,
            "IPI acks: before=%llu after=%llu",
            static_cast<unsigned long long>(before),
            static_cast<unsigned long long>(after)
        );

        kernel::KLog(
            kernel::LogLevel::Warn,
            "IPI HPET wait: %llu us, polls=%u (%s)",
            static_cast<unsigned long long>(elapsed_us),
            polls,
            elapsed_ticks >= timeout_ticks
                ? "deadline"
                : "poll limit"
        );

        return "IPI acknowledgement timeout";
    }
    bool test_all() {
        uint64_t flags;

        asm volatile(
            "pushfq; popq %0"
            : "=r"(flags)
            :
            : "memory"
        );

        if ((flags & (1ull << 9)) ||
            !(read_msr(0x1B) & (1ull << 8))) {

            return false;
        }

        __atomic_store_n(
            &verified,
            false,
            __ATOMIC_RELEASE
        );

        const uint32_t total = smp::count();

        if (total == 1) {
            __atomic_store_n(
                &verified,
                true,
                __ATOMIC_RELEASE
            );

            return true;
        }

        if (!total || !installed) {
            return false;
        }

        for (uint32_t i = 1; i < total; ++i) {
			const auto* cpu = smp::processor_at(i);

			if (!cpu ||
				cpu->state != smp::State::Online) {

				kernel::KLog(
					kernel::LogLevel::Warn,
					"CPU %u not admitted to SMP runtime",
					i
				);

				return false;
			}
            for (unsigned round = 0;
                 round < 2;
                 ++round) {

                if (const char* error = probe(i)) {
                    kernel::KLog(
                        kernel::LogLevel::Warn,
                        "CPU %u IPI round %u: %s",
                        i,
                        round + 1,
                        error
                    );

                    return false;
                }
            }

            if constexpr (config::VERBOSE_SMP_STARTUP) {
				kernel::KLog(
					kernel::LogLevel::Ok,
					"CPU %u IPI probe PASSED "
					"(2 acknowledgements, clock verified)",
					i
				);
			}
        }

        __atomic_store_n(
            &verified,
            true,
            __ATOMIC_RELEASE
        );

        return true;
    }

}