#include "gdt.hpp"
#include "descriptors.hpp"

#include <drivers/serial/serial.hpp>

namespace x86_64::gdt {

    void init() {
        auto& table =
            descriptors::bsp_tables().gdt;

        descriptors::prepare_gdt(table);

        const auto gdtr =
            descriptors::pointer(table);

        // The BSP must replace its inherited segment state.
        asm volatile(
            "lgdt %0\n\t"

            "pushq $0x08\n\t"
            "leaq 1f(%%rip), %%rax\n\t"
            "pushq %%rax\n\t"
            "lretq\n\t"

            "1:\n\t"

            "movw $0x10, %%ax\n\t"
            "movw %%ax, %%ds\n\t"
            "movw %%ax, %%es\n\t"
            "movw %%ax, %%ss\n\t"

            :
            : "m"(gdtr)
            : "rax", "memory"
        );
    }

    bool verify() {
        const auto expected = descriptors::pointer(
            descriptors::bsp_tables().gdt
        );

        const auto actual =
            descriptors::read_gdt();

        const auto segments =
            descriptors::read_segments();

        serial::write("  Expected base: ");
        serial::hex(expected.base);
        serial::write("\n");

        serial::write("  Actual base:   ");
        serial::hex(actual.base);
        serial::write("\n");

        serial::write("  Limit:         ");
        serial::hex(actual.limit);
        serial::write("\n");

        serial::write("  CS: ");
        serial::hex(segments.cs);
        serial::write("\n");

        serial::write("  DS: ");
        serial::hex(segments.ds);
        serial::write("\n");

        serial::write("  ES: ");
        serial::hex(segments.es);
        serial::write("\n");

        serial::write("  SS: ");
        serial::hex(segments.ss);
        serial::write("\n");

        return descriptors::same_pointer(
                actual,
                expected
            )
            && descriptors::kernel_segments(segments);
    }

    void install_tss_descriptor(
        uint64_t base,
        uint32_t limit
    ) {
        descriptors::install_tss_descriptor(
            descriptors::bsp_tables().gdt,
            base,
            limit
        );
    }

    uint8_t tss_access_byte() {
        return descriptors::tss_access_byte(
            descriptors::bsp_tables().gdt
        );
    }

}