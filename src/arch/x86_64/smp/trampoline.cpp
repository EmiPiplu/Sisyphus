#include "internal.hpp"
#include <arch/x86_64/interrupts/ipi.hpp>
#include <arch/x86_64/paging/tlb.hpp>
#include <arch/x86_64/paging/paging.hpp>
#include <boot/sentinel/boot_snapshot.hpp>
#include <boot/sentinel/boot_protocol.hpp>
#include <memory/physical.hpp>
#include <memory/heap.hpp>
#include <lib/memory.hpp>

extern "C" {
    extern const uint8_t ap_trampoline_start[];
    extern const uint8_t ap_trampoline_marker[];
    extern const uint8_t ap_trampoline_parameters[];
    extern const uint8_t ap_trampoline_end[];
}

namespace x86_64::smp {

    using namespace detail;

    namespace detail {

        constinit TrampolinePage trampoline {};

    }

    const char* prepare_trampoline(
        const boot::BootSnapshot& snapshot
    ) {
        namespace phys = memory::physical;

        if (count() < 2 ||
            trampoline.physical) {

            return "Invalid trampoline preparation state";
        }

        const auto start = reinterpret_cast<uintptr_t>(
            ap_trampoline_start
        );

        const auto end = reinterpret_cast<uintptr_t>(
            ap_trampoline_end
        );

        const auto marker = reinterpret_cast<uintptr_t>(
            ap_trampoline_marker
        );

        const auto parameters =
            reinterpret_cast<uintptr_t>(
                ap_trampoline_parameters
            );

        constexpr uint32_t STACK_RESERVE = 1024;

        if (end <= start ||
            end - start > phys::PAGE_SIZE - STACK_RESERVE ||
            marker < start ||
            marker >= end ||
            end - marker < sizeof(uint32_t) ||
            ((marker - start) & 3u) ||

            parameters < marker + sizeof(uint32_t) ||
            parameters >= end ||
            end - parameters < sizeof(TrampolineParameters) ||
            ((parameters - start) & 7u)) {

            return "Invalid trampoline image layout";
        }

        const auto image_size =
            static_cast<uint32_t>(end - start);

        const auto marker_offset =
            static_cast<uint32_t>(marker - start);

        uint64_t physical = 0;

        if (!phys::allocate_low_page(physical)) {
            return "No suitable low-memory page";
        }

        const uint64_t direct_offset =
            boot::read_u64(snapshot.paging.payload + 8);

        const uint64_t virtual_address =
            direct_offset + physical;

        paging::Translation mapping {};

        if (!paging::translate(virtual_address, mapping) ||
            mapping.physical != physical ||
            !mapping.writable ||
            mapping.executable ||
            mapping.user_accessible) {

            phys::free_page(physical);

            return "Invalid trampoline direct mapping";
        }

        auto* words =
            reinterpret_cast<volatile uint64_t*>(
                virtual_address
            );

        // Verify access at both ends of the page.
        constexpr uint32_t last =
            phys::PAGE_SIZE / 8 - 1;

        words[0] = 0x123456789ABCDEF0ull;
        words[last] = 0xFEDCBA9876543210ull;

        const bool verified =
            words[0] == 0x123456789ABCDEF0ull &&
            words[last] == 0xFEDCBA9876543210ull;

        // Clear the entire page.
        for (uint32_t i = 0; i <= last; ++i) {
            words[i] = 0;
        }

        if (!verified) {
            // Do not return a suspect page to the allocator.
            return "Trampoline memory verification failed";
        }

        auto* destination =
            reinterpret_cast<void*>(virtual_address);

        memcpy(
            destination,
            ap_trampoline_start,
            image_size
        );

        if (memcmp(
                destination,
                ap_trampoline_start,
                image_size
            ) != 0) {

            return "Trampoline image copy verification failed";
        }

        const auto* startup_marker =
            reinterpret_cast<const volatile uint32_t*>(
                virtual_address + marker_offset
            );

        if (*startup_marker != 0) {
            return "Unexpected initial trampoline marker";
        }

        trampoline = {
            physical,
            virtual_address,
            image_size,
            marker_offset,
            static_cast<uint32_t>(parameters - start)
        };

        return nullptr;
    }

    const char* prepare_paging() {
        if (!trampoline.physical ||
            trampoline.bootstrap_cr3) {
            return "Trampoline paging is not ready to prepare";
        }

        if (!ipi::initialise()) {
            return "Failed to initialise IPI subsystem";
        }

        if (!tlb::initialise()) {
            return "Failed to initialise TLB subsystem";
        }

        if (const char* error = prepare_contexts()) {
            return error;
        }

        if (!memory::heap::reserve_available(
                2 * 1024 * 1024
            )) {
            return "No heap reserve for SMP";
        }

        if (const char* error = paging::create_ap_bootstrap(
                trampoline.physical,
                trampoline.bootstrap_cr3,
                trampoline.kernel_cr3
            )) {
            return error;
        }

        if (!trampoline.bootstrap_cr3 ||
            trampoline.bootstrap_cr3 > UINT32_MAX ||
            (trampoline.bootstrap_cr3 & 0xFFF)) {

            return "Invalid AP bootstrap CR3";
        }

        return prepare_ap(1);
    }

    const TrampolinePage* trampoline_page() {
        return trampoline.physical
            ? &trampoline
            : nullptr;
    }

}
