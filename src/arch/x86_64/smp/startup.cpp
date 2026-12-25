#include "internal.hpp"
#include <arch/x86_64/cpu/registers.hpp>
#include <arch/x86_64/interrupts/apic.hpp>
#include <arch/x86_64/paging/paging.hpp>
#include <kernel/sync/spinlock.hpp>
#include <kernel/time/clocksource.hpp>
#include <kernel/log/log.hpp>
#include <kernel/panic/panic.hpp>
#include <memory/physical.hpp>
#include <memory/heap.hpp>
#include <tests/smp_memory.hpp>
#include <lib/memory.hpp>
#include <config.hpp>

namespace x86_64::smp {

    using namespace detail;

    static uint32_t selected_ap = 0;
    static bool startup_blocked = false;
    static kernel::sync::SpinLock startup_probe_lock;

    namespace detail {

        bool probe_startup_lock() {
            if (startup_probe_lock.try_lock()) {
                startup_probe_lock.unlock();
                return false;
            }

            return true;
        }

    }

    const char* stage_name(ApStage stage) {
        switch (stage) {
            case ApStage::NotPrepared:
                return "not prepared";

            case ApStage::Prepared:
                return "prepared";

            case ApStage::Entered:
                return "entered C++";

            case ApStage::Parked:
                return "parked";

            case ApStage::Failed:
                return "failed verification";
        }

        return "unknown";
    }

    const char* marker_name(uint32_t marker) {
        switch (marker) {
            case 0:
                return "not entered";

            case 0x54535041:
                return "real mode";

            case 0x32334D50:
                return "protected mode";

            case 0x34364D4C:
                return "long mode";

            case 0x21544150:
                return "PAT mismatch";

            case 0x21335243:
                return "invalid bootstrap CR3";
        }

        return "unknown";
    }

    enum class WaitResult {
        Reached,
        Elapsed,
        ClockError
    };

    template<typename Predicate>
    static WaitResult wait_until(
        uint64_t timeout_ns,
        Predicate predicate
    ) {
        namespace time = kernel::time;

        if (!time::healthy()) {
            return WaitResult::ClockError;
        }

        const uint64_t start = time::monotonic_ns();

        for (uint32_t i = 0; i < 20'000'000; ++i) {
            if (predicate()) {
                return WaitResult::Reached;
            }

            const uint64_t now = time::monotonic_ns();

            if (!time::healthy()) {
                return WaitResult::ClockError;
            }

            if (now - start >= timeout_ns) {
                return WaitResult::Elapsed;
            }

            asm volatile("pause" ::: "memory");
        }

        return WaitResult::ClockError;
    }

    const char* prepare_ap(uint32_t index) {

        if (startup_blocked) {
            return "Trampoline may be owned by an unconfirmed AP";
        }

        if (!trampoline.bootstrap_cr3 ||
            !index ||
            index >= count() ||
            ap_stage(index) != ApStage::Prepared) {

            return "Invalid AP selection";
        }

        if (selected_ap == index &&
            trampoline.parameters_ready) {
            return nullptr;
        }

        if (selected_ap &&
            ap_stage(selected_ap) != ApStage::Parked) {
            return "Previous AP has not parked";
        }

        trampoline.parameters_ready = false;

        const auto& context = *context_at(index);

        const TrampolineParameters params {
            static_cast<uint32_t>(
                trampoline.bootstrap_cr3
            ),
            0,
            read_msr(0x277),
            stack_top(context),
            reinterpret_cast<uint64_t>(&context),
            trampoline.kernel_cr3,
            reinterpret_cast<uint64_t>(&ap_kernel_entry)
        };

        auto* destination = reinterpret_cast<void*>(
            trampoline.virtual_address
            + trampoline.parameter_offset
        );

        memcpy(destination, &params, sizeof(params));

        if (memcmp(destination, &params, sizeof(params)) != 0) {
            return "Trampoline parameter verification failed";
        }

        selected_ap = index;
        trampoline.parameters_ready = true;

        return nullptr;
    }

    static const char* start_ap_impl(
        uint32_t index,
        StartupReport& report
    ) {

        if (const char* error = prepare_ap(index)) {
            return error;
        }

        const auto* context = context_at(index);

        auto* marker = reinterpret_cast<uint32_t*>(
            trampoline.virtual_address
            + trampoline.marker_offset
        );

        auto read_marker = [&]() {
            return __atomic_load_n(
                marker,
                __ATOMIC_ACQUIRE
            );
        };

        auto finish = [&](const char* error) -> const char* {
            report.stage = ap_stage(index);
            report.marker = read_marker();

            if (report.stage == ApStage::Parked ||
                report.stage == ApStage::Failed) {

                report.observed_id =
                    context->observed_id;

                report.gs_verified =
                    context->gs_verified;

                report.lock_probe_ok =
                    context->lock_probe_ok;
                report.memory_probe_ok =
                    context->memory_probe_ok;
				report.verification =
					context->verification;
                if (context->lapic_error) {
                    return context->lapic_error;
                }
            }

            return error;
        };

        const uint32_t destination =
            processor_at(index)->apic_id;

        const auto vector = static_cast<uint8_t>(
            trampoline.physical >> 12
        );

        __atomic_store_n(
            marker,
            0u,
            __ATOMIC_RELEASE
        );

        // No shared page-table modifications once AP startup begins.
        paging::seal_mutations();
        
        // Do not allow trampoline reuse until the
        // selected AP has confirmed its startup.
        startup_blocked = true;

        // Phase 1: initialise the AP.
        if (const char* error = apic::send_init(
                destination
            )) {
            return finish(error);
        }

        // Allow the AP to enter its startup-wait state.
        if (wait_until(
                10'000'000ull,
                [] { return false; }
            ) != WaitResult::Elapsed) {

            return finish("INIT delay failed");
        }

        // Phase 2: send the first SIPI.
        ++report.sipis;

        if (const char* error = apic::send_startup(
                destination,
                vector
            )) {
            return finish(error);
        }

        // Wait for evidence of trampoline execution.
        const auto first = wait_until(
            200'000ull,
            [&] {
                return read_marker() != 0;
            }
        );

        if (first == WaitResult::ClockError) {
            return finish("First SIPI wait failed");
        }

        if constexpr (config::RUN_SELF_TESTS) {
            if (!selftest::smp_memory::run(0)) {
                kernel::panic("BSP allocator probe failed");
            }
        }

        // Only send a second SIPI if there is still
        // no evidence of the AP executing our code.
        if (first == WaitResult::Elapsed &&
            read_marker() == 0) {

            ++report.sipis;

            if (const char* error = apic::send_startup(
                    destination,
                    vector
                )) {
                return finish(error);
            }
        }

        if constexpr (
            config::RUN_SELF_TESTS &&
            config::RUN_SMP_OUTPUT_TEST
        ) {
            kernel::KLog(
                kernel::LogLevel::Debug,
                "BSP awaiting CPU %u",
                index
            );
        }

        // Phase 3: wait for permanent kernel entry.
        const auto final = wait_until(
            1'000'000'000ull,
            [&] {
                const auto stage = ap_stage(index);
                const auto value = read_marker();

                return stage == ApStage::Parked
                    || stage == ApStage::Failed
                    || value == 0x21544150
                    || value == 0x21335243;
            }
        );

		const char* final_error = finish(nullptr);

        if (final == WaitResult::ClockError) {
            return "AP startup clock or polling limit failed";
        }

        if (report.stage != ApStage::Parked) {
            if (report.marker == 0x21544150) {
                return "AP PAT mismatch";
            }

            if (report.marker == 0x21335243) {
                return "Invalid AP bootstrap CR3";
            }

            if (report.stage == ApStage::Failed) {
				return final_error
					? final_error
					: "AP verification failed";
			}

            return "AP did not reach parked state before timeout";
        }

        if (report.observed_id != destination ||
            report.marker != 0x34364D4C) {

            return "Unexpected AP startup identity or marker";
        }

        // Startup verified. The BSP owns the inventory.
        mark_online(index);

        // The AP no longer needs the trampoline.
        startup_blocked = false;

        return nullptr;
    }
    
    const char* start_ap(
        uint32_t index,
        StartupReport& report
    ) {
        report = {};

        uint64_t flags;

        asm volatile(
            "pushfq; popq %0"
            : "=r"(flags)
            :
            : "memory"
        );

        if ((flags & (1ull << 9)) ||
            !(read_msr(0x1B) & (1ull << 8))) {

            return "AP startup requires BSP with interrupts disabled";
        }

        if constexpr (config::RUN_SELF_TESTS) {
            const auto free_before =
                memory::physical::free_pages();

            const auto mapped_before =
                memory::heap::mapped_bytes();

            selftest::smp_memory::MemoryProbe anchor {};

            if (!anchor.acquire(0xA11C000000000000ull)) {
                anchor.finish();

                kernel::panic("BSP allocator anchor failed");
            }

            const char* error;

            {
                // Only the dedicated startup probe lock is held.
                // Never hold allocator locks while waiting for an AP.
                kernel::sync::IrqSpinGuard guard(
                    startup_probe_lock
                );

                error = start_ap_impl(index, report);
            }

            // If an AP might still be executing, leave its test
            // environment alone.
            if (report.sipis &&
                report.stage != ApStage::Parked &&
                report.stage != ApStage::Failed) {

                return error;
            }

            const bool intact = anchor.finish();

            if (!intact ||
                memory::physical::free_pages() != free_before ||
                memory::heap::mapped_bytes() != mapped_before ||
                (report.stage == ApStage::Parked &&
                    !report.memory_probe_ok)) {

                kernel::panic("Cross-CPU allocator probe failed");
            }

            return error;
        }

        return start_ap_impl(index, report);
    }

}
