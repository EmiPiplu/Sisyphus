#include "physical.hpp"
#include <kernel/sync/spinlock.hpp>
#include <boot/sentinel/boot_snapshot.hpp>
#include <boot/sentinel/boot_protocol.hpp>

#include <stddef.h>

namespace memory::physical {

	static constinit kernel::sync::SpinLock allocator_lock;

    static constexpr uint64_t PHYSICAL_LIMIT =
        16ull * 1024 * 1024 * 1024;

    static constexpr uint64_t PAGE_COUNT =
        PHYSICAL_LIMIT / PAGE_SIZE;

    static constexpr size_t WORD_COUNT =
        PAGE_COUNT / 64;

	static constexpr uint64_t LOW_START = PAGE_SIZE;
	static constexpr uint64_t LOW_END = 0xA0000;

	static constexpr uint64_t NORMAL_START = 0x100000;

    alignas(4096)
    static uint64_t eligible[WORD_COUNT] {};

    alignas(4096)
    static uint64_t allocated[WORD_COUNT] {};

    static uint64_t available_pages = 0;
	static uint64_t available_low_pages = 0;

    static bool started = false;
    static bool ready = false;

    static uint64_t min(uint64_t a, uint64_t b) {
        return a < b ? a : b;
    }

    static uint64_t max(uint64_t a, uint64_t b) {
        return a > b ? a : b;
    }

    static bool test_bit(
        const uint64_t* bitmap,
        uint64_t page
    ) {
        return bitmap[page / 64]
            & (1ull << (page % 64));
    }

    static void set_bit(
        uint64_t* bitmap,
        uint64_t page
    ) {
        bitmap[page / 64] |=
            1ull << (page % 64);
    }

    static void clear_bit(
        uint64_t* bitmap,
        uint64_t page
    ) {
        bitmap[page / 64] &=
            ~(1ull << (page % 64));
    }

    static void enable_range(
		uint64_t start,
		uint64_t end
	) {
		start = max(start, LOW_START);
		end = min(end, PHYSICAL_LIMIT);

		for (uint64_t address = start;
			address < end;
			address += PAGE_SIZE) {

			if (address >= LOW_END &&
				address < NORMAL_START) {
				continue;
			}

			const uint64_t page =
				address / PAGE_SIZE;

			if (!test_bit(eligible, page)) {
				set_bit(eligible, page);

				if (address < NORMAL_START) {
					++available_low_pages;
				} else {
					++available_pages;
				}
			}
		}
	}

    static void disable_range(
		uint64_t start,
		uint64_t end
	) {
		end = min(end, PHYSICAL_LIMIT);

		for (uint64_t address = start;
			address < end;
			address += PAGE_SIZE) {

			const uint64_t page =
				address / PAGE_SIZE;

			if (test_bit(eligible, page)) {
				clear_bit(eligible, page);

				if (address < NORMAL_START) {
					--available_low_pages;
				} else {
					--available_pages;
				}
			}
		}
	}

    bool init(const boot::BootSnapshot& snapshot) {
        using namespace boot;
		kernel::sync::IrqSpinGuard guard(allocator_lock);

        if (started) {
            return false;
        }

        started = true;

        const auto* map = snapshot.memory_map.payload;
        const auto* mappings = snapshot.mappings.payload;
        const auto* reservations =
            snapshot.reservations.payload;

        const uint64_t direct_offset =
            read_u64(snapshot.paging.payload + 8);

        const uint32_t map_stride = read_u32(map + 4);
        const uint32_t map_count = read_u32(map + 8);

        const uint32_t mapping_count = read_u32(mappings);
        const uint32_t mapping_stride =
            read_u32(mappings + 4);

        for (uint32_t i = 0; i < map_count; ++i) {
            const auto* descriptor =
                map + 16 + size_t(i) * map_stride;

            // EfiConventionalMemory only.
            if (read_u32(descriptor) != 7) {
                continue;
            }

            const uint64_t attributes =
                read_u64(descriptor + 32);

            constexpr uint64_t excluded =
                0x1000ull |       // WP
                0x2000ull |       // RP
                0x20000ull |      // RO
                (1ull << 63);     // RUNTIME

            if (!(attributes & 8) ||
                (attributes & excluded)) {
                continue;
            }

            const uint64_t start =
                read_u64(descriptor + 8);

            const uint64_t end = start
                + read_u64(descriptor + 24) * PAGE_SIZE;

            for (uint32_t j = 0; j < mapping_count; ++j) {
                const auto* entry =
                    mappings + 8
                    + size_t(j) * mapping_stride;

                // Direct RAM, RW/NX, WB.
                if (read_u32(entry + 32) != 1 ||
                    read_u32(entry + 24) != 3 ||
                    read_u32(entry + 28) != 3) {
                    continue;
                }

                const uint64_t mapped_start =
                    read_u64(entry);

                const uint64_t virtual_start =
                    read_u64(entry + 8);

                if (virtual_start < direct_offset ||
                    virtual_start - direct_offset
                        != mapped_start) {
                    continue;
                }

                const uint64_t mapped_end =
                    mapped_start + read_u64(entry + 16);

                const uint64_t usable_start =
                    max(start, mapped_start);

                const uint64_t usable_end =
                    min(end, mapped_end);

                if (usable_start < usable_end) {
                    enable_range(
                        usable_start,
                        usable_end
                    );
                }
            }
        }

        const uint32_t reservation_count =
            read_u32(reservations);

        const uint32_t reservation_stride =
            read_u32(reservations + 4);

        for (uint32_t i = 0; i < reservation_count; ++i) {
            const auto* entry =
                reservations + 8
                + size_t(i) * reservation_stride;

            const uint64_t start = read_u64(entry);
            const uint64_t length = read_u64(entry + 8);

            disable_range(start, start + length);
        }

        ready = available_pages != 0;

        return ready;
    }

    bool allocate_page_below(
		uint64_t exclusive_limit,
		uint64_t& physical
	) {
		kernel::sync::IrqSpinGuard guard(allocator_lock);
		if (!ready || !available_pages) {
			return false;
		}

		const uint64_t end_page =
			min(exclusive_limit, PHYSICAL_LIMIT) / PAGE_SIZE;

		for (size_t word = NORMAL_START / PAGE_SIZE / 64;
			uint64_t(word) * 64 < end_page;
			++word) {

			const uint64_t available =
				eligible[word] & ~allocated[word];

			if (!available) {
				continue;
			}

			const unsigned bit =
				__builtin_ctzll(available);

			const uint64_t page =
				uint64_t(word) * 64 + bit;

			if (page >= end_page) {
				return false;
			}

			allocated[word] |= 1ull << bit;
			--available_pages;

			physical = page * PAGE_SIZE;

			return true;
		}

		return false;
	}

	bool allocate_page(uint64_t& physical) {
		return allocate_page_below(
			PHYSICAL_LIMIT,
			physical
		);
	}

	bool allocate_low_page(uint64_t& physical) {
		kernel::sync::IrqSpinGuard guard(allocator_lock);
		if (!ready || !available_low_pages) {
			return false;
		}

		for (uint64_t address = LOW_START;
			address < LOW_END;
			address += PAGE_SIZE) {

			const uint64_t page =
				address / PAGE_SIZE;

			if (test_bit(eligible, page) &&
				!test_bit(allocated, page)) {

				set_bit(allocated, page);

				--available_low_pages;

				physical = address;

				return true;
			}
		}

		return false;
	}

    bool is_allocated(uint64_t physical) {
		kernel::sync::IrqSpinGuard guard(allocator_lock);
        if (!ready ||
            physical >= PHYSICAL_LIMIT ||
            (physical & (PAGE_SIZE - 1))) {
            return false;
        }

        const uint64_t page = physical / PAGE_SIZE;

        return test_bit(eligible, page)
            && test_bit(allocated, page);
    }

    bool free_page(uint64_t physical) {
		kernel::sync::IrqSpinGuard guard(allocator_lock);
        if (!ready ||
            physical >= PHYSICAL_LIMIT ||
            (physical & (PAGE_SIZE - 1))) {
            return false;
        }

        const uint64_t page = physical / PAGE_SIZE;

        if (!test_bit(eligible, page) ||
            !test_bit(allocated, page)) {
            return false;
        }

        clear_bit(allocated, page);

        if (physical < NORMAL_START) {
			++available_low_pages;
		} else {
			++available_pages;
		}

        return true;
    }

	uint64_t free_low_pages() {
		kernel::sync::IrqSpinGuard guard(allocator_lock);
		return available_low_pages;
	}

    uint64_t free_pages() {
		kernel::sync::IrqSpinGuard guard(allocator_lock);
        return available_pages;
    }

}