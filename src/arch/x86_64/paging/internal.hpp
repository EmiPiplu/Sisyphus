#pragma once

#include "paging.hpp"
#include <stddef.h>

namespace kernel::sync { class SpinLock; }

namespace x86_64::paging::detail {

    inline constexpr uint64_t DIRECT_MAP_SIZE =
        0x0000400000000000ull;

    inline constexpr uint64_t ADDRESS_MASK =
        0x000FFFFFFFFFF000ull;

    

    inline constexpr uint64_t PRESENT = 1ull << 0;
    inline constexpr uint64_t WRITABLE = 1ull << 1;
    inline constexpr uint64_t USER = 1ull << 2;
    inline constexpr uint64_t NO_EXECUTE = 1ull << 63;
    inline constexpr uint64_t LARGE_PAGE = 1ull << 7;
    inline constexpr uint64_t OWNED_TABLE = 1ull << 9;

    inline constexpr size_t ENTRY_COUNT = 512;

    struct alignas(4096) PageTable {
        uint64_t entries[ENTRY_COUNT];
    };

    static_assert(sizeof(PageTable) == 4096);

    // The same lock protects every runtime page-table walk
    // and mutation. The lock is owned by paging.cpp.
    kernel::sync::SpinLock& table_lock();

    bool boot_mutations_allowed();

    volatile PageTable* physical_table(uint64_t physical);
    volatile PageTable* current_root();

    bool translate_from(
        volatile PageTable* table,
        uint64_t virtual_address,
        Translation& result
    );

    // Caller already holds table_lock().
    bool translate_unlocked(
        uint64_t virtual_address,
        Translation& result
    );

    // Caller already holds table_lock().
    bool map_at_level(
        volatile PageTable* table,
        unsigned level,
        uint64_t virtual_address,
        uint64_t physical,
        uint64_t leaf_flags = 0
    );

}
