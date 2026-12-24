#pragma once

#include <stdint.h>
#include <stddef.h>

namespace boot {

    inline constexpr uint8_t MAGIC[8] = {
        'S', 'E', 'N', 'T', 'B', 'O', 'O', 'T'
    };

    inline constexpr uint16_t MAJOR = 2;
    inline constexpr uint16_t MINOR = 0;

    inline constexpr uint32_t PROFILE_X86_64_4LEVEL = 1;

    inline constexpr size_t MAX_BLOCK_SIZE = 16 * 1024 * 1024;

    inline constexpr uint16_t TAG_REQUIRED = 1;

    

    struct BootHeader {
        uint8_t magic[8];

        uint16_t major;
        uint16_t minor;

        uint32_t header_size;
        uint32_t total_size;
        uint32_t tag_count;

        uint32_t profile;
        uint32_t flags;

        uint64_t physical_base;
        uint64_t virtual_base;

        uint64_t enabled_features;
    };

    struct TagHeader {
        uint32_t kind;

        uint16_t version;
        uint16_t flags;

        uint32_t size;
        uint32_t reserved;
    };

    struct KernelImageHeader {
        uint64_t entry_virtual;
        uint64_t load_bias;

        uint32_t segment_count;
        uint32_t segment_stride;
    };

    struct KernelSegment {
        uint64_t physical_start;
        uint64_t virtual_start;

        uint64_t memory_size;
        uint64_t file_size;

        uint32_t elf_flags;
        uint32_t reserved;
    };

    static_assert(sizeof(KernelImageHeader) == 24);
    static_assert(sizeof(KernelSegment) == 40);

    static_assert(offsetof(KernelImageHeader, segment_count) == 16);
    static_assert(offsetof(KernelImageHeader, segment_stride) == 20);

    static_assert(offsetof(KernelSegment, file_size) == 24);
    static_assert(offsetof(KernelSegment, elf_flags) == 32);

    inline constexpr uint32_t ELF_EXECUTE = 1;
    inline constexpr uint32_t ELF_WRITE   = 2;
    inline constexpr uint32_t ELF_READ    = 4;

    struct BootStack {
        uint64_t physical_start;
        uint64_t virtual_start;
        uint64_t length;
        uint64_t initial_rsp;
    };

    static_assert(sizeof(BootStack) == 32);
    static_assert(alignof(BootStack) == 8);

    static_assert(offsetof(BootStack, physical_start) == 0);
    static_assert(offsetof(BootStack, virtual_start) == 8);
    static_assert(offsetof(BootStack, length) == 16);
    static_assert(offsetof(BootStack, initial_rsp) == 24);

    struct PagingInfo {
        uint64_t root_physical;
        uint64_t direct_map_offset;
        uint64_t page_size;

        uint32_t levels;

        uint8_t physical_address_bits;
        uint8_t virtual_address_bits;
        uint16_t reserved;

        uint64_t flags;
    };

    static_assert(sizeof(PagingInfo) == 40);
    static_assert(alignof(PagingInfo) == 8);

    static_assert(offsetof(PagingInfo, levels) == 24);
    static_assert(offsetof(PagingInfo, physical_address_bits) == 28);
    static_assert(offsetof(PagingInfo, virtual_address_bits) == 29);
    static_assert(offsetof(PagingInfo, flags) == 32);

    inline constexpr uint64_t PAGING_NX_ENFORCED = 1ull << 0;
    inline constexpr uint64_t PAGING_WRITE_PROTECT = 1ull << 1;

    static_assert(sizeof(BootHeader) == 56);
    static_assert(alignof(BootHeader) == 8);

    static_assert(offsetof(BootHeader, major) == 8);
    static_assert(offsetof(BootHeader, header_size) == 12);
    static_assert(offsetof(BootHeader, total_size) == 16);
    static_assert(offsetof(BootHeader, tag_count) == 20);
    static_assert(offsetof(BootHeader, profile) == 24);
    static_assert(offsetof(BootHeader, flags) == 28);
    static_assert(offsetof(BootHeader, physical_base) == 32);
    static_assert(offsetof(BootHeader, virtual_base) == 40);
    static_assert(offsetof(BootHeader, enabled_features) == 48);

    static_assert(sizeof(TagHeader) == 16);
    static_assert(alignof(TagHeader) == 4);

    static_assert(offsetof(TagHeader, version) == 4);
    static_assert(offsetof(TagHeader, flags) == 6);
    static_assert(offsetof(TagHeader, size) == 8);
    static_assert(offsetof(TagHeader, reserved) == 12);

    enum class TagKind : uint32_t {
        MemoryMap         = 1,
        Reservations      = 2,
        KernelImage       = 3,
        Paging            = 4,
        Mappings          = 5,
        BootStack         = 6,
        Framebuffer       = 7,
        Modules           = 8,
        AcpiRoot          = 9,
        InterruptTopology = 10,
        PcieSegments      = 11,
        Smbios            = 12,
        CpuSnapshot       = 13,
    };

    enum class Format {
        Unknown,
        LegacyV1,
        SentinelV2,
    };

    constexpr Format identify(
        const uint8_t* bytes,
        size_t available
    ) {
        if (!bytes || available < 8) {
            return Format::Unknown;
        }

        bool magic_matches = true;

        for (size_t i = 0; i < 8; ++i) {
            if (bytes[i] != MAGIC[i]) {
                magic_matches = false;
            }
        }

        if (magic_matches) {
            return Format::SentinelV2;
        }

        // Legacy BootInfo begins with a little-endian
        // uint32_t containing version 1.

        if (bytes[0] == 1 &&
            bytes[1] == 0 &&
            bytes[2] == 0 &&
            bytes[3] == 0) {
            return Format::LegacyV1;
        }

        return Format::Unknown;
    }

    static_assert(
        identify(MAGIC, sizeof(MAGIC))
            == Format::SentinelV2
    );

    inline constexpr uint8_t LEGACY_TEST[8] = {
        1, 0, 0, 0, 0, 0, 0, 0
    };

    static_assert(
        identify(LEGACY_TEST, sizeof(LEGACY_TEST))
            == Format::LegacyV1
    );

    static_assert(
        identify(MAGIC, 7)
            == Format::Unknown
    );

    inline uint16_t read_u16(const uint8_t* p) {
        return uint16_t(p[0])
            | (uint16_t(p[1]) << 8);
    }

    inline uint32_t read_u32(const uint8_t* p) {
        return uint32_t(p[0])
            | (uint32_t(p[1]) << 8)
            | (uint32_t(p[2]) << 16)
            | (uint32_t(p[3]) << 24);
    }

    inline uint64_t read_u64(const uint8_t* p) {
        return uint64_t(read_u32(p))
            | (uint64_t(read_u32(p + 4)) << 32);
    }

}