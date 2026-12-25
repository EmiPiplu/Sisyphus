#include "internal.hpp"
#include <arch/x86_64/cpu/registers.hpp>
#include <kernel/sync/spinlock.hpp>

namespace x86_64::paging {

    using namespace detail;
    using kernel::sync::IrqSpinGuard;

    volatile PageTable* detail::physical_table(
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

    volatile PageTable* detail::current_root() {
        return physical_table(
            read_cr3() & ADDRESS_MASK
        );
    }

    static bool is_canonical(uint64_t address) {
        const uint64_t upper = address >> 47;

        return upper == 0 || upper == 0x1FFFF;
    }

    bool detail::translate_from(
        volatile PageTable* table,
        uint64_t virtual_address,
        Translation& result
    ) {
        if (!is_canonical(virtual_address)) {
            return false;
        }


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

                    static_cast<uint8_t>(
                        ((entry >> 3) & 1)
                        | (((entry >> 4) & 1) << 1)
                        | (((entry >> (level == 1 ? 7 : 12)) & 1) << 2)
                    ),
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

    bool detail::translate_unlocked(
        uint64_t virtual_address,
        Translation& result
    ) {
        return translate_from(
            current_root(),
            virtual_address,
            result
        );
    }

    bool translate(
        uint64_t virtual_address,
        Translation& result
    ) {
        IrqSpinGuard guard(table_lock());

        return translate_unlocked(
            virtual_address,
            result
        );
    }

}
