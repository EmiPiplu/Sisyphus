#include "paging.hpp"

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
#include <arch/x86_64/interrupts/apic.hpp>
#include <arch/x86_64/interrupts/interrupts.hpp>
#include <arch/x86_64/cpu/percpu.hpp>
#include <arch/x86_64/interrupts/ipi.hpp>

#include <kernel/log/log.hpp>

namespace x86_64::paging {

	using kernel::sync::SpinLock;
	using kernel::sync::IrqSpinGuard;

	static constinit SpinLock paging_lock {};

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

	static bool translate_from(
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

	static bool translate_unlocked(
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
		IrqSpinGuard guard(paging_lock);

		return translate_unlocked(
			virtual_address,
			result
		);
	}

	const char* create_ap_bootstrap(
		uint64_t trampoline_physical,
		uint64_t& bootstrap_cr3,
		uint64_t& kernel_cr3
	) {
		if (!on_bsp() ||
			mutations_sealed() ||
			smp_runtime) {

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

    static bool map_at_level(
		volatile PageTable* table,
		unsigned level,
		uint64_t virtual_address,
		uint64_t physical,
		uint64_t leaf_flags = 0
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

	static constexpr uint64_t MMIO_PAGE_SIZE = 4096;

	static uint64_t next_mmio = MMIO_BASE;

	static bool overlaps_page(
		uint64_t page,
		uint64_t start,
		uint64_t length
	) {
		return page < start + length
			&& start < page + MMIO_PAGE_SIZE;
	}

	static bool device_page_allowed(
		const boot::BootSnapshot& snapshot,
		uint64_t physical
	) {
		using namespace boot;

		// Reject existing boot-time physical aliases.
		const auto* m = snapshot.mappings.payload;

		for (uint32_t i = 0; i < read_u32(m); ++i) {
			const auto* e =
				m + 8 + size_t(i) * read_u32(m + 4);

			if (overlaps_page(
				physical,
				read_u64(e),
				read_u64(e + 16)
			)) {
				return false;
			}
		}

		// Reject reserved kernel and boot resources.
		const auto* r = snapshot.reservations.payload;

		for (uint32_t i = 0; i < read_u32(r); ++i) {
			const auto* e =
				r + 8 + size_t(i) * read_u32(r + 4);

			if (overlaps_page(
				physical,
				read_u64(e),
				read_u64(e + 8)
			)) {
				return false;
			}
		}

		// Check the UEFI memory map.
		const auto* mdesc =
			snapshot.memory_map.payload;

		for (uint32_t i = 0;
			i < read_u32(mdesc + 8);
			++i) {

			const auto* e =
				mdesc + 16
				+ size_t(i) * read_u32(mdesc + 4);

			const auto type =
				static_cast<MemoryType>(read_u32(e));

			if (type == MemoryType::IoPortSpace) {
				continue;
			}

			if (overlaps_page(
				physical,
				read_u64(e + 8),
				read_u64(e + 24) * MMIO_PAGE_SIZE
			)) {
				if (type != MemoryType::Mmio &&
					type != MemoryType::Reserved) {
					return false;
				}
			}
		}

		return true;
	}

	bool map_mmio_page(
		const boot::BootSnapshot& snapshot,
		uint64_t physical,
		uint64_t& virtual_address
	) {
		IrqSpinGuard guard(paging_lock);

		if (!mutations_allowed()) {
			return false;
		}
		const unsigned bits =
			snapshot.paging.payload[28];

		if (bits < 32 || bits > 52
			|| physical == 0
			|| (physical & 0xFFF)
			|| physical > (1ull << bits) - MMIO_PAGE_SIZE
			|| !device_page_allowed(snapshot, physical)) {

			return false;
		}

		// Find a strict UC entry in the current PAT.
		const uint64_t pat = read_msr(0x277);

		unsigned index = 0;

		for (; index < 8; ++index) {
			if (((pat >> (index * 8)) & 0xFF) == 0) {
				break;
			}
		}

		if (index == 8) {
			return false;
		}

		// Reuse an existing mapping if possible.
		for (uint64_t v = MMIO_BASE;
			v < next_mmio;
			v += MMIO_PAGE_SIZE) {

			Translation t {};

			if (!translate_unlocked(v, t)) {
				return false;
			}

			if (t.physical == physical) {
				if (t.page_size != MMIO_PAGE_SIZE
					|| !t.writable
					|| t.executable
					|| t.user_accessible
					|| ((pat >> (t.pat_index * 8))
						& 0xFF) != 0) {

					return false;
				}

				virtual_address = v;
				return true;
			}
		}

		if (next_mmio == MMIO_END) {
			return false;
		}

		// Convert the PAT index into 4 KiB PTE flags.
		const uint64_t flags =
			((index & 1) ? 1ull << 3 : 0)
			| ((index & 2) ? 1ull << 4 : 0)
			| ((index & 4) ? 1ull << 7 : 0);

		auto* root = current_root();

		if (!root || !map_at_level(
			root,
			4,
			next_mmio,
			physical,
			flags
		)) {
			return false;
		}

		asm volatile(
			"invlpg (%0)"
			:
			: "r"(next_mmio)
			: "memory"
		);

		virtual_address = next_mmio;

		next_mmio += MMIO_PAGE_SIZE;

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
		tlb::invalidate_local(0, true);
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

    bool retire_lower_half() {
		if (!on_bsp() ||
			mutations_sealed() ||
			smp_runtime) {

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

	static constexpr uint64_t TEST_VA =
		KERNEL_DYNAMIC_BASE;

	static constexpr uint64_t TEST_KEEP =
		TEST_VA + 4096;

	static constexpr uint64_t TEST_A =
		0x1122334455667788ull;

	static constexpr uint64_t TEST_B =
		0x8877665544332211ull;

	static uint32_t test_target = UINT32_MAX;

	static uint64_t test_page_a = 0;
	static uint64_t test_page_b = 0;

	static bool test_entered = false;
	static bool test_done = false;
	static bool test_ok = false;

	static bool test_begin(uint8_t vector) {
		return vector == ipi::PAGING_TEST_VECTOR
			&& apic::in_service(vector);
	}

	static void test_handler(
		const ExceptionFrame&
	) {
		if (!apic::end_of_interrupt() ||
			apic::in_service(
				ipi::PAGING_TEST_VECTOR
			)) {
			return;
		}

		const uint32_t self =
			percpu::current()->index;

		if (__atomic_load_n(
			&test_target,
			__ATOMIC_ACQUIRE
		) != self) {
			return;
		}

		__atomic_store_n(
			&test_target,
			UINT32_MAX,
			__ATOMIC_RELAXED
		);

		__atomic_store_n(
			&test_entered,
			true,
			__ATOMIC_RELEASE
		);

		uint64_t removed = 0;

		// This will deliberately contend with the BSP.
		test_ok =
			unmap_page(TEST_VA, removed) &&
			removed == test_page_a &&
			map_page(TEST_VA, test_page_b);

		if (test_ok) {
			Translation translation {};

			test_ok =
				translate(TEST_VA, translation) &&
				translation.physical == test_page_b &&
				*reinterpret_cast<
					const volatile uint64_t*
				>(TEST_VA) == TEST_B;
		}

		__atomic_store_n(
			&test_done,
			true,
			__ATOMIC_RELEASE
		);
	}

	bool initialise_smp_test() {
		return interrupts::install(
			ipi::PAGING_TEST_VECTOR,
			test_handler,
			{test_begin, nullptr}
		);
	}

	static void test_require(
		bool condition,
		const char* message
	) {
		if (!condition) {
			kernel::panic(
				message,
				kernel::PanicCode::PagingInitialisation
			);
		}
	}

	static bool wait_for_test(
		const bool& flag
	) {
		for (uint32_t i = 0;
			i < 50'000'000;
			++i) {

			if (__atomic_load_n(
				&flag,
				__ATOMIC_ACQUIRE
			)) {
				return true;
			}

			tlb::poll_pending();

			asm volatile("pause" ::: "memory");
		}

		return false;
	}

	static void test_cpu(
		uint32_t index,
		bool keep_mapping
	) {
		namespace phys = memory::physical;

		const auto before = phys::free_pages();

		Translation translation {};

		test_require(
			!translate(TEST_VA, translation) &&
			!translate(TEST_KEEP, translation),
			"SMP paging test area occupied"
		);

		test_require(
			phys::allocate_page(test_page_a) &&
			phys::allocate_page(test_page_b),
			"SMP paging test allocation failed"
		);

		*reinterpret_cast<volatile uint64_t*>(
			DIRECT_MAP_OFFSET + test_page_a
		) = TEST_A;

		*reinterpret_cast<volatile uint64_t*>(
			DIRECT_MAP_OFFSET + test_page_b
		) = TEST_B;

		test_require(
			map_page(TEST_VA, test_page_a),
			"SMP paging test mapping failed"
		);

		if (keep_mapping) {
			test_require(
				map_page(TEST_KEEP, test_page_b),
				"SMP paging keeper mapping failed"
			);
		}

		// Prime the BSP's TLB with the original mapping.
		test_require(
			*reinterpret_cast<
				const volatile uint64_t*
			>(TEST_VA) == TEST_A,
			"SMP paging test initial read failed"
		);

		__atomic_store_n(
			&test_entered,
			false,
			__ATOMIC_RELAXED
		);

		__atomic_store_n(
			&test_done,
			false,
			__ATOMIC_RELAXED
		);

		test_ok = false;

		const auto* cpu =
			smp::processor_at(index);

		test_require(
			cpu != nullptr,
			"Invalid paging test CPU"
		);

		{
			// Deliberately prevent the AP from
			// acquiring the paging lock.
			IrqSpinGuard guard(paging_lock);

			__atomic_store_n(
				&test_target,
				index,
				__ATOMIC_RELEASE
			);

			if (const char* error =
				apic::send_fixed(
					cpu->apic_id,
					ipi::PAGING_TEST_VECTOR
				)) {

				kernel::panic(
					error,
					kernel::PanicCode::PagingInitialisation
				);
			}

			test_require(
				wait_for_test(test_entered),
				"AP did not enter paging test"
			);

			// The AP is trying to acquire our lock
			// with interrupts disabled.
			//
			// Shoot down a different address so the
			// BSP's original TEST_VA translation
			// remains available for the reverse test.
			tlb::invalidate_local(
				TEST_KEEP,
				false
			);

			if (const char* error =
				tlb::shootdown(
					TEST_KEEP,
					false
				)) {

				kernel::panic(
					error,
					kernel::PanicCode::PagingInitialisation
				);
			}

			// Crucially, the AP must acknowledge
			// BEFORE we release the paging lock.
		}

		// The AP can now acquire the paging lock.
		// While waiting, the BSP services requests
		// through its own mailbox.
		test_require(
			wait_for_test(test_done),
			"AP paging transaction timed out"
		);

		test_require(
			test_ok,
			"AP paging transaction failed"
		);

		test_require(
			*reinterpret_cast<
				const volatile uint64_t*
			>(TEST_VA) == TEST_B,
			"BSP retained stale translation"
		);

		uint64_t removed = 0;

		test_require(
			unmap_page(TEST_VA, removed) &&
			removed == test_page_b,
			"SMP paging test unmap failed"
		);

		if (keep_mapping) {
			test_require(
				unmap_page(TEST_KEEP, removed) &&
				removed == test_page_b,
				"SMP paging keeper removal failed"
			);
		}

		test_require(
			phys::free_page(test_page_a) &&
			phys::free_page(test_page_b) &&
			phys::free_pages() == before,
			"SMP paging test memory leak"
		);

		kernel::KLog(
			kernel::LogLevel::Ok,
			"CPU %u: %s AP shootdown PASSED",
			index,
			keep_mapping
				? "Single-page"
				: "Page-table reclamation"
		);
	}

	void test_smp_mutations() {
		if (smp::count() < 2) {
			return;
		}

		InterruptGuard guard;

		test_require(
			on_bsp() &&
			!guard.was_enabled() &&
			runtime_enabled(),
			"Invalid SMP paging test environment"
		);

		for (uint32_t i = 1;
			i < smp::count();
			++i) {

			test_cpu(i, true);
			test_cpu(i, false);
		}

		kernel::KLog(
			kernel::LogLevel::Ok,
			"Multicore paging self-test PASSED"
		);
	}



}
