#include "vectors.hpp"
#include "ipi.hpp"

#include "apic.hpp"
#include "interrupts.hpp"
#include <arch/x86_64/cpu/percpu.hpp>
#include <arch/x86_64/smp/smp.hpp>
#include <arch/x86_64/cpu/registers.hpp>

#include <kernel/time/clocksource.hpp>
#include <kernel/log/log.hpp>

namespace x86_64::ipi {

    namespace clock = kernel::time;

    struct alignas(64) ProbeSlot {
        uint64_t completed = 0;
        uint64_t first_ns = 0;
        uint64_t last_ns = 0;
        bool clock_ok = false;
    };

    static ProbeSlot slots[smp::MAX_PROCESSORS] {};

    static bool installed = false;
    static bool verified = false;
    static bool probe_begin(uint8_t vector) {
        return vector == vectors::IPI_PROBE &&
            apic::in_service(vector);
    }

    static void probe_handler(
        const ExceptionFrame&
    ) {
        auto& slot = slots[percpu::current()->index];

        slot.first_ns = clock::monotonic_ns();
        slot.last_ns = slot.first_ns;
        slot.clock_ok = true;

        for (unsigned i = 0; i < 64; ++i) {
            const uint64_t now = clock::monotonic_ns();

            if (now < slot.last_ns) {
                slot.clock_ok = false;
            }

            slot.last_ns = now;
        }

        slot.clock_ok &= clock::healthy();
    }

    static void probe_end(uint8_t vector) {
        if (!apic::end_of_interrupt() ||
            apic::in_service(vector)) {

            return;
        }

        const uint32_t index =
            percpu::current()->index;

        if (index < smp::MAX_PROCESSORS) {
            __atomic_add_fetch(
                &slots[index].completed,
                1,
                __ATOMIC_RELEASE
            );
        }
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
        const auto* cpu =
            smp::processor_at(index);

        if (!cpu ||
            smp::ap_stage(index) !=
                smp::ApStage::Parked) {

            return "AP not parked";
        }

        if (!clock::healthy()) {
            return "BSP clock unavailable";
        }

        const uint64_t before =
            completed(index);

        const uint64_t start = clock::monotonic_ns();

        if (const char* error =
                apic::send_fixed(
                    cpu->apic_id,
                    vectors::IPI_PROBE
                )) {

            return error;
        }

        for (uint32_t i = 0;
             i < 5'000'000;
             ++i) {

            const uint64_t after =
                completed(index);

            if (after != before) {
                const uint64_t end = clock::monotonic_ns();
                const auto& slot = slots[index];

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

            const uint64_t now =
                clock::monotonic_ns();

            if (!clock::healthy()) {
                return "BSP clock failed";
            }

            if (now - start >= 1'000'000'000ull) {
                break;
            }

            asm volatile("pause" ::: "memory");
        }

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
            for (unsigned round = 0;
                 round < 2;
                 ++round) {

                if (const char* error = probe(i)) {
                    kernel::KLog(
                        kernel::LogLevel::Warn,
                        "CPU %u IPI: %s",
                        i,
                        error
                    );

                    return false;
                }
            }

            kernel::KLog(
                kernel::LogLevel::Ok,
                "CPU %u IPI probe PASSED "
                "(2 acknowledgements, clock verified)",
                i
            );
        }

        __atomic_store_n(
            &verified,
            true,
            __ATOMIC_RELEASE
        );

        return true;
    }

}