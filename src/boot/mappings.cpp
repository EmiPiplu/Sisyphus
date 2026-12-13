#include "mappings.hpp"
#include "boot_protocol.hpp"
#include "../arch/x86_64/serial.hpp"

namespace boot {

    static const char* cache_type_name(uint32_t type) {
        switch (static_cast<CacheType>(type)) {
            case CacheType::Uncacheable:
                return "UC";

            case CacheType::WriteCombining:
                return "WC";

            case CacheType::WriteThrough:
                return "WT";

            case CacheType::WriteBack:
                return "WB";

            case CacheType::WriteProtected:
                return "WP";

            default:
                return "Unknown";
        }
    }

    static const char* mapping_kind_name(uint32_t kind) {
        switch (static_cast<MappingKind>(kind)) {
            case MappingKind::DirectRam:
                return "Direct RAM";

            case MappingKind::Kernel:
                return "Kernel segment";

            case MappingKind::Stack:
                return "Bootstrap stack";

            case MappingKind::BootBlock:
                return "Boot block";

            case MappingKind::Module:
                return "Module";

            case MappingKind::Framebuffer:
                return "Framebuffer";

            case MappingKind::Transition:
                return "Transition";

            case MappingKind::Firmware:
                return "Firmware data";

            case MappingKind::Other:
                return "Other";

            default:
                return "Unknown";
        }
    }

    bool inspect_mappings(
        const uint8_t* payload,
        size_t length
    ) {
        if (length < 8) {
            return false;
        }

        const uint32_t count = read_u32(payload);
        const uint32_t stride = read_u32(payload + 4);

        if (count == 0 ||
            stride < 40 ||
            (stride & 7) != 0) {
            return false;
        }

        const size_t array_size = length - 8;

        if (array_size % stride != 0 ||
            array_size / stride != count) {
            return false;
        }

        serial::write("  Mapping count: ");
        serial::hex(count);
        serial::write("\n");

        uint64_t previous_end = 0;
        uint64_t total_mapped = 0;

        for (uint32_t i = 0; i < count; ++i) {
            const uint8_t* mapping =
                payload + 8 + static_cast<size_t>(i) * stride;

            const uint64_t physical = read_u64(mapping);
            const uint64_t virtual_addr = read_u64(mapping + 8);
            const uint64_t size = read_u64(mapping + 16);

            const uint32_t flags = read_u32(mapping + 24);
            const uint32_t cache_type = read_u32(mapping + 28);
            const uint32_t kind = read_u32(mapping + 32);
            const uint32_t reserved = read_u32(mapping + 36);

            if (size == 0 ||
                (physical & 0xFFF) != 0 ||
                (virtual_addr & 0xFFF) != 0 ||
                (size & 0xFFF) != 0 ||
                physical > UINT64_MAX - size ||
                virtual_addr > UINT64_MAX - size ||
                total_mapped > UINT64_MAX - size ||
                !(flags & 1) ||
                (flags & ~0x7u) != 0 ||
                (flags & 0x6u) == 0x6u ||
                cache_type > 4 ||
                reserved != 0 ) {
                    return false;
                }

            if (i != 0 && virtual_addr < previous_end) {
                serial::write("  Overlapping virtual mappings!\n");
                return false;
            }

            previous_end = virtual_addr + size;
            total_mapped += size;

            serial::write("\n  Mapping ");
            serial::hex(i);
            serial::write("\n");

            serial::write("    Physical: ");
            serial::hex(physical);
            serial::write("\n");

            serial::write("    Virtual:  ");
            serial::hex(virtual_addr);
            serial::write("\n");

            serial::write("    Length:   ");
            serial::hex(size);
            serial::write("\n");

            serial::write("    Flags:    ");

            serial::put((flags & 1) ? 'R' : '-');
            serial::put((flags & 2) ? 'W' : '-');
            serial::put((flags & 4) ? 'X' : '-');
            serial::put((flags & 8) ? 'U' : 'S');

            serial::write("    Cache:    ");
            serial::write(cache_type_name(cache_type));
            serial::write("\n");

            serial::write("    Kind:     ");
            serial::write(mapping_kind_name(kind));
            serial::write("\n");

            serial::write("\n");

  
        }

        serial::write("\n  Total virtual bytes mapped: ");
        serial::hex(total_mapped);
        serial::write("\n");

        serial::write("  Mapping inventory check PASSED\n");

        return true;
    }

}