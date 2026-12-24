#include "ipi.hpp"

#include "apic.hpp"
#include "interrupts.hpp"
#include "percpu.hpp"
#include "smp.hpp"
#include "registers.hpp"

#include "../../time/clocksource.hpp"
#include "../../log.hpp"

namespace x86_64::ipi {

    namespace clock = kernel::time;

    struct alignas(64) ProbeSlot {
        uint64_t completed = 0;
    };

    static ProbeSlot slots[smp::MAX_PROCESSORS] {};

    static bool installed = false;
    static bool verified = false;
    static bool probe_begin(uint8_t vector) {
        return vector == PROBE_VECTOR &&
            apic::in_service(vector);
    }

    static void probe_handler(
        const ExceptionFrame&
    ) {
        // No requested work for a connectivity probe.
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
            PROBE_VECTOR,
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

        if (const char* error =
                apic::send_fixed(
                    cpu->apic_id,
                    PROBE_VECTOR
                )) {

            return error;
        }

        const uint64_t start =
            clock::monotonic_ns();

        for (uint32_t i = 0;
             i < 5'000'000;
             ++i) {

            const uint64_t after =
                completed(index);

            if (after != before) {
                return after == before + 1
                    ? nullptr
                    : "Unexpected acknowledgement count";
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
                "(2 acknowledgements)",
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