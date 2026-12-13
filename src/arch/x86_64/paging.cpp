#include "paging.hpp"

#include <stdint.h>
#include <stddef.h>

#include "registers.hpp"
#include "serial.hpp"

#include "../../memory/physical.hpp"
#include "../../panic.hpp"

namespace x86_64::paging {

    static constexpr uint64_t DIRECT_MAP_OFFSET =
        0xFFFF800000000000ull;

    static constexpr uint64_t DIRECT_MAP_SIZE =
        0x0000400000000000ull;

    static constexpr uint64_t ADDRESS_MASK =
        0x000FFFFFFFFFF000ull;

    

    static constexpr uint64_t PRESENT = 1ull << 0;
    static constexpr uint64_t WRITABLE = 1ull << 1;
    static constexpr uint64_t USER = 1ull << 2;
    static constexpr uint64_t NO_EXECUTE = 1ull << 63;
    static constexpr uint64_t LARGE_PAGE = 1ull << 7;
    static constexpr uint64_t OWNED_TABLE = 1ull << 9;

    static constexpr size_t ENTRY_COUNT = 512;

    struct alignas(4096) PageTable {
        uint64_t entries[ENTRY_COUNT];
    };

    static_assert(sizeof(PageTable) == 4096);

    static volatile PageTable* physical_table(
        uint64_t physical
    ) {
        if (physical == 0 ||
            (physical & 0xFFF) != 0 ||
            physical >= DIRECT_MAP_SIZE) {
            return nullptr;
        }

        return reinterpret_cast<volatile PageTable*>(
            DIRECT_MAP_OFFSET + physical
        );
    }

    static volatile PageTable* current_root() {
        return physical_table(
            read_cr3() & ADDRESS_MASK
        );
    }
   
    static bool is_canonical(uint64_t address) {
        const uint64_t upper = address >> 47;

        return upper == 0 || upper == 0x1FFFF;
    }

    bool translate(
        uint64_t virtual_address,
        Translation& result
    ) {
        if (!is_canonical(virtual_address)) {
            return false;
        }

        auto* table = current_root();

        if (table == nullptr) {
            return false;
        }

        bool writable = true;
        bool executable = true;
        bool user_accessible = true;

        for (int level = 4; level >= 1; --level) {
            const unsigned shift =
                12 + (level - 1) * 9;

            const size_t index =
                (virtual_address >> shift) & 0x1FF;

            const uint64_t entry =
                table->entries[index];

            if (!(entry & PRESENT)) {
                return false;
            }

            writable &= (entry & WRITABLE) != 0;
            executable &= (entry & NO_EXECUTE) == 0;
            user_accessible &= (entry & USER) != 0;

            const bool large =
                level > 1 && (entry & LARGE_PAGE);

            if (level == 4 && large) {
                return false;
            }

            if (level == 1 || large) {
                const uint64_t page_size =
                    1ull << shift;

                const uint64_t page_mask =
                    page_size - 1;

                result = {
                    (entry & ADDRESS_MASK & ~page_mask)
                        | (virtual_address & page_mask),

                    page_size,

                    writable,
                    executable,
                    user_accessible,
                };

                return true;
            }

            table = physical_table(
                entry & ADDRESS_MASK
            );

            if (table == nullptr) {
                return false;
            }
        }

        return false;
    }

    static bool map_at_level(
        volatile PageTable* table,
        unsigned level,
        uint64_t virtual_address,
        uint64_t physical
    ) {
        const unsigned shift =
            12 + (level - 1) * 9;

        const size_t index =
            (virtual_address >> shift) & 0x1FF;

        const uint64_t entry =
            table->entries[index];
        if (level == 1) {
            if (entry != 0) {
                return false;
            }

            table->entries[index] =
                physical
                | PRESENT
                | WRITABLE
                | NO_EXECUTE;

            return true;
        }
        if (entry & PRESENT) {
            if ((entry & (LARGE_PAGE | USER))
                || !(entry & WRITABLE)) {
                return false;
            }

            auto* child = physical_table(
                entry & ADDRESS_MASK
            );

            return child != nullptr
                && map_at_level(
                    child,
                    level - 1,
                    virtual_address,
                    physical
                );
        }
        if (entry != 0) {
            return false;
        }

        uint64_t child_physical = 0;

        if (!memory::physical::allocate_page(
            child_physical
        )) {
            return false;
        }

        auto* child = physical_table(child_physical);

        if (child == nullptr) {
            memory::physical::free_page(child_physical);
            return false;
        }
        for (size_t i = 0; i < ENTRY_COUNT; ++i) {
            child->entries[i] = 0;
        }
        if (!map_at_level(
            child,
            level - 1,
            virtual_address,
            physical
        )) {
            memory::physical::free_page(child_physical);
            return false;
        }

        asm volatile("" ::: "memory");

        table->entries[index] =
            child_physical
            | PRESENT
            | WRITABLE
            | OWNED_TABLE;

        return true;
    }

    bool map_page(
        uint64_t virtual_address,
        uint64_t physical
    ) {
        if (virtual_address < KERNEL_DYNAMIC_BASE ||
            virtual_address >= KERNEL_DYNAMIC_END ||
            (virtual_address & 0xFFF) ||
            !memory::physical::is_allocated(physical)) {
            return false;
        }

        auto* root = current_root();

        if (root == nullptr) {
            return false;
        }

        if (!map_at_level(
            root,
            4,
            virtual_address,
            physical
        )) {
            return false;
        }

        asm volatile(
            "invlpg (%0)"
            :
            : "r"(virtual_address)
            : "memory"
        );

        return true;
    }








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
        const uint64_t cr3 = read_cr3();
        const uint64_t cr4 = read_cr4();

        constexpr uint64_t PGE = 1ull << 7;

        if (cr4 & PGE) {
            write_cr4(cr4 & ~PGE);
        }

        write_cr3(cr3);

        if (cr4 & PGE) {
            write_cr4(cr4);
        }
    }

    static bool table_empty(
        const volatile PageTable* table
    ) {
        for (size_t i = 0; i < ENTRY_COUNT; ++i) {
            if (table->entries[i] != 0) {
                return false;
            }
        }

        return true;
    }

    bool unmap_page(
        uint64_t virtual_address,
        uint64_t& physical
    ) {
        if (virtual_address < KERNEL_DYNAMIC_BASE ||
            virtual_address >= KERNEL_DYNAMIC_END ||
            (virtual_address & 0xFFF)) {
            return false;
        }

        volatile PageTable* tables[4] {};
        size_t indices[4] {};

        tables[0] = current_root();

        if (!tables[0]) {
            return false;
        }
        for (size_t depth = 0; depth < 4; ++depth) {
            const unsigned shift =
                39 - 9 * depth;

            indices[depth] =
                (virtual_address >> shift) & 0x1FF;

            const uint64_t entry =
                tables[depth]->entries[indices[depth]];

            if (!(entry & PRESENT)) {
                return false;
            }

            if (depth == 3) {
                break;
            }

            if ((entry & (LARGE_PAGE | USER)) ||
                !(entry & WRITABLE)) {
                return false;
            }

            const uint64_t child_physical =
                entry & ADDRESS_MASK;

            if ((entry & OWNED_TABLE) &&
                !memory::physical::is_allocated(
                    child_physical
                )) {
                return false;
            }

            tables[depth + 1] =
                physical_table(child_physical);

            if (!tables[depth + 1]) {
                return false;
            }
        }
        const uint64_t data =
            tables[3]->entries[indices[3]]
            & ADDRESS_MASK;

        if (!memory::physical::is_allocated(data)) {
            return false;
        }

        tables[3]->entries[indices[3]] = 0;
        uint64_t retired[3] {};
        size_t retired_count = 0;

        for (size_t depth = 3; depth > 0; --depth) {
            if (!table_empty(tables[depth])) {
                break;
            }

            auto& parent_entry =
                tables[depth - 1]
                    ->entries[indices[depth - 1]];

            const uint64_t entry = parent_entry;

            if (!(entry & OWNED_TABLE)) {
                break;
            }

            retired[retired_count++] =
                entry & ADDRESS_MASK;

            parent_entry = 0;
        }
        if (retired_count != 0) {
            flush_local_tlb();
        } else {
            asm volatile(
                "invlpg (%0)"
                :
                : "r"(virtual_address)
                : "memory"
            );
        }

        for (size_t i = 0; i < retired_count; ++i) {
            if (!memory::physical::free_page(retired[i])) {
                kernel::panic(
                    "Failed to release detached page table",
                    kernel::PanicCode::PagingInitialisation
                );
            }
        }

        physical = data;

        return true;
    }

    bool retire_lower_half() {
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

}