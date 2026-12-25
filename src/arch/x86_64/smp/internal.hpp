#pragma once

#include "smp.hpp"
#include <arch/x86_64/cpu/descriptors.hpp>
#include <stddef.h>

namespace x86_64::smp::detail {

    struct TrampolineParameters {
        uint32_t bootstrap_cr3;
        uint32_t reserved;

        uint64_t pat;
        uint64_t stack_top;
        uint64_t context;
        uint64_t kernel_cr3;
        uint64_t entry;
    };

    static_assert(sizeof(TrampolineParameters) == 48);

    static_assert(offsetof(TrampolineParameters, pat) == 8);
    static_assert(offsetof(TrampolineParameters, stack_top) == 16);
    static_assert(offsetof(TrampolineParameters, context) == 24);
    static_assert(offsetof(TrampolineParameters, kernel_cr3) == 32);
    static_assert(offsetof(TrampolineParameters, entry) == 40);

    struct alignas(16) ApContext {
        uint32_t stage;

        uint32_t expected_id;
        uint32_t observed_id;

        uint32_t index;
        bool gs_verified;

        bool lock_probe_ok;
        bool memory_probe_ok;
		const char* lapic_error;

		VerificationReport verification;

        descriptors::CpuTables tables;

        alignas(16) uint8_t stack[16 * 1024];
        alignas(16) uint8_t ist[3][4096];
    };

    inline uint64_t stack_top(const ApContext& context) {
        return reinterpret_cast<uint64_t>(
            context.stack + sizeof(context.stack)
        );
    }

    // BSP-owned CPU inventory.
    void mark_online(uint32_t index);

    // Allocated once, before starting any AP.
    const char* prepare_contexts();
    ApContext* context_at(uint32_t index);

    // One low-memory trampoline, reused by the BSP.
    extern TrampolinePage trampoline;

    // AP must observe the BSP holding the startup test lock.
    bool probe_startup_lock();

    extern "C" [[noreturn]] void ap_kernel_entry(
        ApContext* context, uint64_t kernel_cr3
    );

}
