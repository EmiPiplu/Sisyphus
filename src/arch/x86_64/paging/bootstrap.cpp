#include "internal.hpp"
#include <arch/x86_64/cpu/registers.hpp>
#include <arch/x86_64/paging/tlb.hpp>
#include <drivers/serial/serial.hpp>
#include <memory/physical.hpp>
#include <kernel/panic/panic.hpp>

namespace x86_64::paging {

    using namespace detail;

    static bool is_writable_mapping(
        uint64_t virtual_address,
        uint64_t expected_physical
    ) {
        Translation translation {};

        return translate(virtual_address, translation)
            && translation.writable
            && translation.physical == expected_physical;
    }

    static void flush_local_tlb() {
        tlb::invalidate_local(0, true);
    }

    bool retire_lower_half() {
        if (!boot_mutations_allowed()) {

            return false;
        }
        const uint64_t cr4 = read_cr4();

        constexpr uint64_t LA57 = 1ull << 12;
        constexpr uint64_t PCIDE = 1ull << 17;

        if (cr4 & (LA57 | PCIDE)) {
            return false;
        }

        const uint64_t physical =
            read_cr3() & ADDRESS_MASK;

        auto* root = current_root();

        if (root == nullptr) {
            return false;
        }

        if (!is_writable_mapping(
            DIRECT_MAP_OFFSET + physical,
            physical
        )) {
            serial::write(
                "  PML4 direct-map alias is not writable!\n"
            );

            return false;
        }

        serial::write("  PML4 physical: ");
        serial::hex(physical);
        serial::write("\n");

        size_t removed = 0;

        for (size_t i = 0; i < 256; ++i) {
            if (root->entries[i] & PRESENT) {
                ++removed;
            }

            root->entries[i] = 0;
        }

        flush_local_tlb();

        serial::write("  Removed PML4 entries: ");
        serial::hex(removed);
        serial::write("\n");

        return true;
    }

    const char* create_ap_bootstrap(
        uint64_t trampoline_physical,
        uint64_t& bootstrap_cr3,
        uint64_t& kernel_cr3
    ) {
        if (!boot_mutations_allowed()) {

            return "AP bootstrap paging unavailable";
        }
        namespace phys = memory::physical;

        if (bootstrap_cr3 ||
            kernel_cr3 ||
            trampoline_physical < 0x1000 ||
            trampoline_physical >= 0xA0000 ||
            (trampoline_physical & 0xFFF) ||
            !phys::is_allocated(trampoline_physical)) {

            return "Invalid bootstrap paging state";
        }

        const uint64_t bsp_cr3 = read_cr3();

        auto* source = current_root();

        if (!source ||
            (read_cr4() & ((1ull << 12) | (1ull << 17)))) {

            return "Unsupported BSP paging environment";
        }

        for (size_t i = 0; i < 256; ++i) {
            if (source->entries[i] != 0) {
                return "BSP lower half is not empty";
            }
        }

        Translation direct {};

        const uint64_t direct_address =
            DIRECT_MAP_OFFSET + trampoline_physical;

        if (!translate(direct_address, direct) ||
            direct.physical != trampoline_physical ||
            !direct.writable ||
            direct.executable ||
            direct.user_accessible) {

            return "Invalid trampoline direct map";
        }

        const uint64_t pat = read_msr(0x277);

        if (((pat >> (direct.pat_index * 8)) & 0xFF) != 6) {
            return "Trampoline PAT entry is not write-back";
        }

        uint64_t pages[4] {};
        volatile PageTable* tables[4] {};

        auto fail = [&](const char* error) {
            for (uint64_t page : pages) {
                if (page && !phys::free_page(page)) {
                    kernel::panic(
                        "Failed to release AP bootstrap table"
                    );
                }
            }

            return error;
        };

        constexpr uint64_t LIMIT = 1ull << 32;

        for (size_t i = 0; i < 4; ++i) {
            if (!phys::allocate_page_below(
                    LIMIT,
                    pages[i]
                )) {

                return fail(
                    "No memory for AP bootstrap tables"
                );
            }

            tables[i] = physical_table(pages[i]);

            Translation mapped {};

            if (!tables[i] ||
                !translate(
                    DIRECT_MAP_OFFSET + pages[i],
                    mapped
                ) ||
                mapped.physical != pages[i] ||
                !mapped.writable ||
                mapped.executable ||
                mapped.user_accessible) {

                return fail(
                    "Invalid bootstrap table direct map"
                );
            }

            for (size_t j = 0; j < ENTRY_COUNT; ++j) {
                tables[i]->entries[j] = 0;
            }
        }

        // Share the existing kernel's higher-half mappings.
        for (size_t i = 256; i < ENTRY_COUNT; ++i) {
            tables[0]->entries[i] = source->entries[i];
        }

        // Construct a private branch for the trampoline.
        tables[0]->entries[0] =
            pages[1] | PRESENT | WRITABLE;

        tables[1]->entries[0] =
            pages[2] | PRESENT | WRITABLE;

        tables[2]->entries[0] =
            pages[3] | PRESENT | WRITABLE;

        const size_t index =
            (trampoline_physical >> 12) & 0x1FF;

        // Match the cache attributes of the direct-map alias.
        const uint64_t cache_flags =
            ((direct.pat_index & 1) ? 1ull << 3 : 0) |
            ((direct.pat_index & 2) ? 1ull << 4 : 0) |
            ((direct.pat_index & 4) ? 1ull << 7 : 0);

        tables[3]->entries[index] =
            trampoline_physical |
            PRESENT |
            WRITABLE |
            cache_flags;

        Translation identity {};
        Translation alias {};
        Translation absent {};

        if (!translate_from(
                tables[0],
                trampoline_physical,
                identity
            ) ||
            identity.physical != trampoline_physical ||
            identity.page_size != 4096 ||
            !identity.writable ||
            !identity.executable ||
            identity.user_accessible ||
            identity.pat_index != direct.pat_index ||

            !translate_from(
                tables[0],
                direct_address,
                alias
            ) ||
            alias.physical != trampoline_physical ||
            !alias.writable ||
            alias.executable ||
            alias.user_accessible ||
            alias.pat_index != direct.pat_index ||

            translate_from(tables[0], 0, absent) ||
            translate(trampoline_physical, absent) ||
            read_cr3() != bsp_cr3) {

            return fail(
                "AP bootstrap mapping verification failed"
            );
        }

        bootstrap_cr3 = pages[0];
        kernel_cr3 = bsp_cr3;

        return nullptr;
    }

}
