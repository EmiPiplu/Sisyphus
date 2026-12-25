#include "paging.hpp"
#include "internal.hpp"
#include "paging_test_access.hpp"

#include <stdint.h>
#include <stddef.h>

#include <arch/x86_64/cpu/registers.hpp>
#include <drivers/serial/serial.hpp>

#include "tlb.hpp"
#include <arch/x86_64/smp/smp.hpp>
#include <arch/x86_64/interrupts/interrupt_guard.hpp>
#include <memory/physical.hpp>
#include <kernel/panic/panic.hpp>
#include <boot/sentinel/boot_snapshot.hpp>
#include <boot/sentinel/boot_protocol.hpp>
#include <boot/sentinel/memory_map.hpp>
#include <kernel/sync/spinlock.hpp>

namespace x86_64::paging {

    using namespace detail;

	using kernel::sync::SpinLock;
	using kernel::sync::IrqSpinGuard;

	static constinit SpinLock paging_lock {};

    SpinLock& detail::table_lock() {
        return paging_lock;
    }

	static bool sealed = false;
	static bool smp_runtime = false;

	static bool on_bsp() {
		return (read_msr(0x1B) & (1ull << 8)) != 0;
	}

	void seal_mutations() {
		__atomic_store_n(
			&sealed,
			true,
			__ATOMIC_RELEASE
		);
	}

	bool mutations_sealed() {
		return __atomic_load_n(
			&sealed,
			__ATOMIC_ACQUIRE
		);
	}

	static bool runtime_enabled() {
		return __atomic_load_n(
			&smp_runtime,
			__ATOMIC_ACQUIRE
		);
	}

    bool detail::boot_mutations_allowed() {
        return on_bsp() && !mutations_sealed() && !smp_runtime;
    }

	bool mutations_allowed() {
		if (mutations_sealed()) {
			return false;
		}

		return on_bsp() || runtime_enabled();
	}

	bool enable_smp_mutations() {
		InterruptGuard guard;

		if (!on_bsp() ||
			guard.was_enabled() ||
			!mutations_sealed() ||
			runtime_enabled() ||
			smp::count() < 2 ||
			!tlb::available() ||
			(read_cr4() &
				((1ull << 12) | (1ull << 17)))) {

			return false;
		}

		if (!tlb::enable_polling()) {
			return false;
		}

		__atomic_store_n(
			&smp_runtime,
			true,
			__ATOMIC_RELEASE
		);

		__atomic_store_n(
			&sealed,
			false,
			__ATOMIC_RELEASE
		);

		return true;
	}

    bool detail::map_at_level(
		volatile PageTable* table,
		unsigned level,
		uint64_t virtual_address,
		uint64_t physical,
		uint64_t leaf_flags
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
				| NO_EXECUTE
				| leaf_flags;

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
                    physical,
					leaf_flags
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
            physical,
			leaf_flags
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
		IrqSpinGuard guard(paging_lock);

		if (!mutations_allowed()) {
			return false;
		}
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

		IrqSpinGuard guard(paging_lock);

		if (!mutations_allowed()) {
			return false;
		}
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

        const bool full = retired_count != 0;

		tlb::invalidate_local(
			virtual_address,
			full
		);

		if (runtime_enabled()) {
			if (const char* error =
					tlb::shootdown(
						virtual_address,
						full
					)) {

				kernel::panic(
					error,
					kernel::PanicCode::PagingInitialisation
				);
			}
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

    namespace test_access {

        bool environment_ready() {
            return on_bsp() && runtime_enabled();
        }

        void while_locked(
            LockedProbe probe,
            uint32_t index,
            uint32_t apic_id
        ) {
            IrqSpinGuard guard(paging_lock);
            probe(index, apic_id);
        }

    }

}
