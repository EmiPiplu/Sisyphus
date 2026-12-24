#include "gdt.hpp"
#include <drivers/serial/serial.hpp>

namespace x86_64::gdt {

    alignas(16) static uint64_t table[] = {
        0x0000000000000000ull,
        0x00AF9B000000FFFFull,
        0x00CF93000000FFFFull,

        0, // TSS descriptor, lower 64 bits
        0, // TSS descriptor, upper 64 bits
    };

    void init() {
        const DescriptorTablePointer gdtr {
            static_cast<uint16_t>(sizeof(table) - 1),
            reinterpret_cast<uint64_t>(table)
        };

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
        DescriptorTablePointer actual {};

        uint16_t cs;
        uint16_t ds;
        uint16_t es;
        uint16_t ss;

        asm volatile("sgdt %0" : "=m"(actual));

        asm volatile("movw %%cs, %0" : "=r"(cs));
        asm volatile("movw %%ds, %0" : "=r"(ds));
        asm volatile("movw %%es, %0" : "=r"(es));
        asm volatile("movw %%ss, %0" : "=r"(ss));

        serial::write("  Expected base: ");
        serial::hex(reinterpret_cast<uint64_t>(table));
        serial::write("\n");

        serial::write("  Actual base:   ");
        serial::hex(actual.base);
        serial::write("\n");

        serial::write("  Limit:         ");
        serial::hex(actual.limit);
        serial::write("\n");

        serial::write("  CS: ");
        serial::hex(cs);
        serial::write("\n");

        serial::write("  DS: ");
        serial::hex(ds);
        serial::write("\n");

        serial::write("  ES: ");
        serial::hex(es);
        serial::write("\n");

        serial::write("  SS: ");
        serial::hex(ss);
        serial::write("\n");

        return actual.base ==
                reinterpret_cast<uint64_t>(table)
            && actual.limit == sizeof(table) - 1
            && cs == KERNEL_CODE
            && ds == KERNEL_DATA
            && es == KERNEL_DATA
            && ss == KERNEL_DATA;
    }

    void install_tss_descriptor(
        uint64_t base,
        uint32_t limit
    ) {
        table[3] =
            (limit & 0xFFFFull)
            | ((base & 0xFFFFFFull) << 16)
            | (0x89ull << 40)
            | ((static_cast<uint64_t>(limit >> 16) & 0xFull) << 48)
            | (((base >> 24) & 0xFFull) << 56);

        table[4] = base >> 32;
    }

    uint8_t tss_access_byte() {
        const volatile uint64_t* descriptor = &table[3];

        return static_cast<uint8_t>(*descriptor >> 40);
    }

}