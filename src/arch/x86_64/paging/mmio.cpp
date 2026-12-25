#include "internal.hpp"
#include <arch/x86_64/cpu/registers.hpp>
#include <boot/sentinel/boot_snapshot.hpp>
#include <boot/sentinel/boot_protocol.hpp>
#include <boot/sentinel/memory_map.hpp>
#include <kernel/sync/spinlock.hpp>

namespace x86_64::paging {

    using namespace detail;
    using kernel::sync::IrqSpinGuard;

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
        IrqSpinGuard guard(table_lock());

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

}
