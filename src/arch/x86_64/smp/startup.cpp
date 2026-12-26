#include "internal.hpp"

#include <arch/x86_64/cpu/registers.hpp>
#include <arch/x86_64/interrupts/apic.hpp>
#include <arch/x86_64/paging/paging.hpp>

#include <drivers/timers/hpet.hpp>

#include <kernel/sync/spinlock.hpp>
#include <kernel/panic/panic.hpp>

#include <memory/physical.hpp>
#include <memory/heap.hpp>

#include <tests/smp_memory.hpp>

#include <lib/memory.hpp>
#include <config.hpp>

namespace x86_64::smp {

    using namespace detail;

    static_assert(
        config::AP_STARTUP_BATCH_SIZE > 0 &&
        config::AP_STARTUP_BATCH_SIZE <= MAX_PROCESSORS
    );

    static uint32_t selected_ap = 0;

    static bool startup_blocked = false;

    static bool startup_invoked = false;

    static constinit kernel::sync::SpinLock
        startup_probe_lock {};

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
                return "trampoline released";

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

    static bool terminal(ApStage stage) {
        return stage == ApStage::Parked ||
            stage == ApStage::Failed;
    }

    static bool released(ApStage stage) {
        return stage == ApStage::Entered ||
            terminal(stage);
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
        if (!hpet::available() ||
            !hpet::information().period_fs) {

            return WaitResult::ClockError;
        }

        const auto& hp =
            hpet::information();

        const uint64_t ticks =
            (timeout_ns * 1'000'000ull
             + hp.period_fs - 1)
            / hp.period_fs;

        if (!hp.counter_64bit &&
            ticks > UINT32_MAX / 2u) {

            return WaitResult::ClockError;
        }

        const uint64_t start =
            hpet::counter();

        for (uint64_t i = 0;
             i < 320'000'000ull;
             ++i) {

            if (predicate()) {
                return WaitResult::Reached;
            }

            if ((i & 63u) == 0 &&
                hpet::elapsed(
                    start,
                    hpet::counter()
                ) >= ticks) {

                return WaitResult::Elapsed;
            }

            asm volatile(
                "pause" ::: "memory"
            );
        }

        return WaitResult::ClockError;
    }

    const char* prepare_ap(uint32_t index) {
        if (startup_blocked) {
            return "Trampoline may still be owned by an AP";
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
            !released(ap_stage(selected_ap))) {

            return "Previous AP has not released trampoline";
        }

        trampoline.parameters_ready = false;

        const auto& context =
            *context_at(index);

        const TrampolineParameters params {
            static_cast<uint32_t>(
                trampoline.bootstrap_cr3
            ),

            0,

            read_msr(0x277),

            stack_top(context),

            reinterpret_cast<uint64_t>(
                &context
            ),

            trampoline.kernel_cr3,

            reinterpret_cast<uint64_t>(
                &ap_kernel_entry
            )
        };

        auto* destination =
            reinterpret_cast<void*>(
                trampoline.virtual_address +
                trampoline.parameter_offset
            );

        memcpy(
            destination,
            &params,
            sizeof(params)
        );

        if (memcmp(
                destination,
                &params,
                sizeof(params)
            ) != 0) {

            return "Trampoline parameter verification failed";
        }

        selected_ap = index;

        trampoline.parameters_ready = true;

        return nullptr;
    }

    static const char* handoff(
        uint32_t index,
        StartupReport& report
    ) {
        if (const char* error =
                prepare_ap(index)) {

            return error;
        }

        auto* marker =
            reinterpret_cast<uint32_t*>(
                trampoline.virtual_address +
                trampoline.marker_offset
            );

        auto read_marker = [&] {
            return __atomic_load_n(
                marker,
                __ATOMIC_ACQUIRE
            );
        };

        const uint32_t destination =
            processor_at(index)->apic_id;

        const auto vector =
            static_cast<uint8_t>(
                trampoline.physical >> 12
            );

        auto snapshot =
            [&](const char* error) -> const char* {

            report.stage = ap_stage(index);

            report.marker = read_marker();

            if (released(report.stage)) {
                report.observed_id =
                    context_at(index)->observed_id;
            }

            return error;
        };

        __atomic_store_n(
            marker,
            0u,
            __ATOMIC_RELEASE
        );

        startup_blocked = true;

        ++report.sipis;

        if (const char* error =
                apic::send_startup(
                    destination,
                    vector
                )) {

            return snapshot(error);
        }

        const auto first = wait_until(
            200'000ull,
            [&] {
                return read_marker() != 0 ||
                    released(ap_stage(index));
            }
        );

        if (first == WaitResult::ClockError) {
            return snapshot(
                "First SIPI wait failed"
            );
        }

        // Retry only when there is no evidence
        // of trampoline execution.

        if (first == WaitResult::Elapsed &&
            read_marker() == 0 &&
            !released(ap_stage(index))) {

            ++report.sipis;

            if (const char* error =
                    apic::send_startup(
                        destination,
                        vector
                    )) {

                return snapshot(error);
            }
        }

        const auto result = wait_until(
            1'000'000'000ull,
            [&] {
                const auto value =
                    read_marker();

                return released(ap_stage(index)) ||
                    value == 0x21544150 ||
                    value == 0x21335243;
            }
        );

        snapshot(nullptr);

        if (result == WaitResult::ClockError) {
            return "AP handoff watchdog failed";
        }

        if (report.marker == 0x21544150) {
            return "AP PAT mismatch";
        }

        if (report.marker == 0x21335243) {
            return "Invalid AP bootstrap CR3";
        }

        if (!released(report.stage)) {
            return "AP did not release trampoline";
        }

        if (report.observed_id != destination ||
            report.marker != 0x34364D4C) {

            return "Unexpected AP handoff identity or marker";
        }

        if (report.stage == ApStage::Failed) {
            return context_at(index)->lapic_error
                ? context_at(index)->lapic_error
                : "AP verification failed";
        }

        // The AP no longer depends on the
        // trampoline, and its marker has been saved.
        //
        // We can initialise the next AP.

        startup_blocked = false;

        return nullptr;
    }

    static const char* launch_wave(
        uint32_t first,
        uint32_t end,
        StartupReport* reports
    ) {
        paging::seal_mutations();

        // Send INIT to every AP in this batch.
        //
        // Never send INIT to processors outside
        // our validated inventory.

        for (uint32_t i = first;
             i < end;
             ++i) {

            if (const char* error =
                    apic::send_init(
                        processor_at(i)->apic_id
                    )) {

                reports[i].error = error;

                return error;
            }
        }

        // One INIT delay for the entire batch.

        if (wait_until(
                10'000'000ull,
                [] {
                    return false;
                }
            ) != WaitResult::Elapsed) {

            return "INIT batch delay failed";
        }

        // Serialize only the short part which
        // requires our shared trampoline.

        for (uint32_t i = first;
             i < end;
             ++i) {

            if (const char* error =
                    handoff(i, reports[i])) {

                reports[i].error = error;

                return error;
            }
        }

        return nullptr;
    }

    static bool all_settled(
        uint32_t first,
        uint32_t end,
        const StartupReport* reports
    ) {
        for (uint32_t i = first;
             i < end;
             ++i) {

            // An INIT without a SIPI has not
            // launched an AP into our kernel.

            if (!reports[i].sipis) {
                continue;
            }

            const auto stage =
                ap_stage(i);

            if (!terminal(stage) ||
                context_at(i)->observed_id !=
                    processor_at(i)->apic_id) {

                return false;
            }
        }

        return true;
    }

    static const char* collect_wave(
        uint32_t first,
        uint32_t end,
        StartupReport* reports,
        bool settled
    ) {
        const char* error = nullptr;

        for (uint32_t i = first;
             i < end;
             ++i) {

            auto& report = reports[i];

            if (!report.sipis) {
                if (report.error && !error) {
                    error = report.error;
                }

                continue;
            }

            report.stage = ap_stage(i);

            const auto* context =
                context_at(i);

            if (released(report.stage)) {
                report.observed_id =
                    context->observed_id;
            }

            // Read the remaining fields only
            // after the AP has finished writing them.

            if (terminal(report.stage)) {
                report.gs_verified =
                    context->gs_verified;

                report.lock_probe_ok =
                    context->lock_probe_ok;

                report.memory_probe_ok =
                    context->memory_probe_ok;

                report.verification =
                    context->verification;
            }

            if (!report.error) {
                if (report.stage == ApStage::Failed) {
                    report.error =
                        context->lapic_error
                            ? context->lapic_error
                            : "AP verification failed";

                } else if (
                    report.stage != ApStage::Parked
                ) {
                    report.error =
                        "AP verification timeout";

                } else if (
                    report.observed_id !=
                        processor_at(i)->apic_id ||
                    report.marker != 0x34364D4C
                ) {
                    report.error =
                        "Unexpected AP identity or marker";

                } else if constexpr (
                    config::RUN_SELF_TESTS
                ) {
                    if (!report.memory_probe_ok) {
                        report.error =
                            "AP allocator probe failed";
                    }
                }
            }

            if (!report.error && !settled) {
                report.error =
                    "AP batch not fully settled";
            }

            // The BSP alone updates the
            // permanent processor inventory.

            if (!report.error) {
                mark_online(i);

            } else if (!error) {
                error = report.error;
            }
        }

        return error;
    }

    static const char* start_wave(
        uint32_t first,
        uint32_t end,
        StartupReport* reports
    ) {
        const uint64_t free_before =
            memory::physical::free_pages();

        const size_t mapped_before =
            memory::heap::mapped_bytes();

        selftest::smp_memory::MemoryProbe anchor {};

        if constexpr (config::RUN_SELF_TESTS) {
            if (!anchor.acquire(
                    0xA11C000000000000ull | first
                )) {

                anchor.finish();

                kernel::panic(
                    "BSP allocator anchor failed"
                );
            }
        }

        const char* error = nullptr;

        bool settled = false;
        bool bsp_probe_ok = true;

        {
            kernel::sync::IrqSpinGuard guard(
                startup_probe_lock
            );

            error = launch_wave(
                first,
                end,
                reports
            );

            if constexpr (config::RUN_SELF_TESTS) {
                if (!error) {
                    bsp_probe_ok =
                        selftest::smp_memory::run(0);
                }
            }

            // Even if launching a later AP failed,
            // allow already-launched APs to finish.

            (void)wait_until(
                2'000'000'000ull,
                [&] {
                    return all_settled(
                        first,
                        end,
                        reports
                    );
                }
            );

            settled = all_settled(
                first,
                end,
                reports
            );

            if (const char* result =
                    collect_wave(
                        first,
                        end,
                        reports,
                        settled
                    )) {

                if (!error) {
                    error = result;
                }
            }
        }

        if (!settled) {
            startup_blocked = true;

            // An uncertain AP might still be
            // running the allocator probe.
            //
            // Do not release the probe anchor
            // or compare allocator accounting.

            return error
                ? error
                : "AP batch verification timed out";
        }

        if constexpr (config::RUN_SELF_TESTS) {
            const bool intact =
                anchor.finish();

            if (!intact ||
                !bsp_probe_ok ||
                memory::physical::free_pages() !=
                    free_before ||
                memory::heap::mapped_bytes() !=
                    mapped_before) {

                kernel::panic(
                    "Cross-CPU allocator probe failed"
                );
            }

            for (uint32_t i = first;
                 i < end;
                 ++i) {

                if (reports[i].stage ==
                        ApStage::Parked &&
                    !reports[i].memory_probe_ok) {

                    kernel::panic(
                        "AP allocator probe failed"
                    );
                }
            }
        }

        return error;
    }

    const char* start_all(
        StartupReport* reports,
        uint32_t capacity
    ) {
        uint64_t flags;

        asm volatile(
            "pushfq; popq %0"
            : "=r"(flags)
            :
            : "memory"
        );

        const uint32_t total =
            count();

        if ((flags & (1ull << 9)) ||
            !(read_msr(0x1B) & (1ull << 8)) ||
            startup_invoked ||
            !reports ||
            capacity < total ||
            total < 2 ||
            !trampoline.parameters_ready) {

            return "Invalid AP batch startup state";
        }

        for (uint32_t i = 0;
             i < total;
             ++i) {

            reports[i] = {};
        }

        // Validate every destination before
        // sending any INIT IPIs.

        for (uint32_t i = 1;
             i < total;
             ++i) {

            const auto* cpu =
                processor_at(i);

            if (!cpu ||
                cpu->state != State::Offline ||
                ap_stage(i) != ApStage::Prepared) {

                return "Invalid AP inventory for batch startup";
            }

            for (uint32_t j = 0;
                 j < i;
                 ++j) {

                if (processor_at(j)->apic_id ==
                    cpu->apic_id) {

                    return "Duplicate APIC ID in CPU inventory";
                }
            }
        }

        startup_invoked = true;

        for (uint32_t first = 1;
             first < total;) {

            uint32_t end =
                first + config::AP_STARTUP_BATCH_SIZE;

            if (end > total) {
                end = total;
            }

            if (const char* error =
                    start_wave(
                        first,
                        end,
                        reports
                    )) {

                return error;
            }

            first = end;
        }

        return nullptr;
    }

}