#include "kernel_image.hpp"

#include "boot_protocol.hpp"
#include "../arch/x86_64/serial.hpp"

namespace boot {

    bool inspect_kernel_image(
        const uint8_t* payload,
        size_t length
    ) {
        if (length < sizeof(KernelImageHeader)) {
            return false;
        }

        const uint64_t entry = read_u64(payload);
        const uint64_t bias = read_u64(payload + 8);

        const uint32_t count = read_u32(payload + 16);
        const uint32_t stride = read_u32(payload + 20);

        if (count == 0 ||
            stride < sizeof(KernelSegment) ||
            (stride & 7) != 0) {
            return false;
        }

        const size_t array_size =
            length - sizeof(KernelImageHeader);

        if (array_size % stride != 0 ||
            array_size / stride != count) {
            return false;
        }

        serial::write("  Kernel entry: ");
        serial::hex(entry);
        serial::write("\n");

        serial::write("  Load bias: ");
        serial::hex(bias);
        serial::write("\n");

        serial::write("  Segment count: ");
        serial::hex(count);
        serial::write("\n");

        bool entry_found = false;

        for (uint32_t i = 0; i < count; ++i) {
            const uint8_t* segment = payload
                + sizeof(KernelImageHeader)
                + static_cast<size_t>(i) * stride;

            const uint64_t physical = read_u64(segment);
            const uint64_t virtual_addr = read_u64(segment + 8);

            const uint64_t memory_size = read_u64(segment + 16);
            const uint64_t file_size = read_u64(segment + 24);

            const uint32_t flags = read_u32(segment + 32);

            if (memory_size == 0 ||
                file_size > memory_size ||
                physical > UINT64_MAX - memory_size ||
                virtual_addr > UINT64_MAX - memory_size ||
                (physical & 0xFFF) != (virtual_addr & 0xFFF)) {
                return false;
            }

            if ((flags & ELF_EXECUTE) &&
                (flags & ELF_WRITE)) {
                return false;
            }

            if ((flags & ELF_EXECUTE) &&
                entry >= virtual_addr &&
                entry < virtual_addr + memory_size) {
                entry_found = true;
            }

            serial::write("\n  Segment ");
            serial::hex(i);
            serial::write("\n");

            serial::write("    Physical: ");
            serial::hex(physical);
            serial::write("\n");

            serial::write("    Virtual:  ");
            serial::hex(virtual_addr);
            serial::write("\n");

            serial::write("    Memory:   ");
            serial::hex(memory_size);
            serial::write("\n");

            serial::write("    File:     ");
            serial::hex(file_size);
            serial::write("\n");

            serial::write("    Zeroed:   ");
            serial::hex(memory_size - file_size);
            serial::write("\n");

            serial::write("    Flags:    ");

            serial::put((flags & ELF_READ)    ? 'R' : '-');
            serial::put((flags & ELF_WRITE)   ? 'W' : '-');
            serial::put((flags & ELF_EXECUTE) ? 'X' : '-');

            serial::write("\n");
        }

        return entry_found;
    }

}