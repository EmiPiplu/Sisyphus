#include "memory_map.hpp"
#include "boot_protocol.hpp"
#include <drivers/serial/serial.hpp>

namespace boot {

    static MemoryDescriptor decode_descriptor(
        const uint8_t* bytes
    ) {
        return {
            static_cast<MemoryType>(read_u32(bytes)),
            read_u64(bytes + 8),
            read_u64(bytes + 16),
            read_u64(bytes + 24),
            read_u64(bytes + 32),
        };
    }

    static bool valid_range(
        const MemoryDescriptor& descriptor,
        uint64_t limit
    ) {
        if ((descriptor.physical_start & 0xFFF) ||
            descriptor.page_count == 0 ||
            descriptor.physical_start >= limit) {
            return false;
        }

        return descriptor.page_count <=
            (limit - descriptor.physical_start) / 4096;
    }

    static uint64_t range_end(
        const MemoryDescriptor& descriptor
    ) {
        return descriptor.physical_start
            + descriptor.page_count * 4096;
    }

    bool inspect_memory_map(
        const uint8_t* payload,
        size_t length,
        uint8_t physical_bits
    ) {
        if (length < 16 ||
            physical_bits < 32 ||
            physical_bits > 52) {
            return false;
        }

        const uint32_t version = read_u32(payload);
        const uint32_t stride = read_u32(payload + 4);
        const uint32_t count = read_u32(payload + 8);
        const uint32_t reserved = read_u32(payload + 12);

        if (version != 1 ||
            stride < 40 ||
            (stride & 7) ||
            count == 0 ||
            reserved != 0) {
            return false;
        }

        const size_t array_size = length - 16;

        if (array_size % stride != 0 ||
            array_size / stride != count) {
            return false;
        }

        const uint64_t physical_limit =
            1ull << physical_bits;

        uint64_t conventional_pages = 0;

        const uint8_t* entries = payload + 16;

        for (uint32_t i = 0; i < count; ++i) {
            const auto a = decode_descriptor(
                entries + size_t(i) * stride
            );

            if (a.type == MemoryType::IoPortSpace) {
                continue;
            }

            if (!valid_range(a, physical_limit)) {
                return false;
            }

            const uint64_t a_end = range_end(a);

            for (uint32_t j = 0; j < i; ++j) {
                const auto b = decode_descriptor(
                    entries + size_t(j) * stride
                );

                if (b.type == MemoryType::IoPortSpace) {
                    continue;
                }

                if (a.physical_start < range_end(b) &&
                    b.physical_start < a_end) {
                    return false;
                }
            }

            if (a.type == MemoryType::Conventional) {
                conventional_pages += a.page_count;
            }
        }

        serial::write("  Memory descriptors: ");
        serial::hex(count);
        serial::write("\n");

        serial::write("  Descriptor stride:  ");
        serial::hex(stride);
        serial::write("\n");

        serial::write("  Descriptor version: ");
        serial::hex(version);
        serial::write("\n");

        serial::write("  Conventional pages: ");
        serial::hex(conventional_pages);
        serial::write("\n");

        serial::write("  Conventional bytes: ");
        serial::hex(conventional_pages * 4096);
        serial::write("\n");

        serial::write("Memory map check PASSED\n");

        return true;
    }

}