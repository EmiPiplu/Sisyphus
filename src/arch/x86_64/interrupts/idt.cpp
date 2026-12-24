#include "idt.hpp"

#include <stddef.h>

#include <arch/x86_64/cpu/gdt.hpp>
#include <drivers/serial/serial.hpp>
#include <arch/x86_64/exceptions/exceptions.hpp>


namespace x86_64::idt {

    struct Gate {
        uint16_t offset_low;
        uint16_t selector;

        uint8_t ist;
        uint8_t attributes;

        uint16_t offset_middle;
        uint32_t offset_high;

        uint32_t reserved;
    };

    static_assert(sizeof(Gate) == 16);
    static_assert(offsetof(Gate, offset_high) == 8);
    static_assert(offsetof(Gate, reserved) == 12);

    static constexpr size_t VECTOR_COUNT = 256;

    alignas(16) static Gate table[VECTOR_COUNT] {};

    static constexpr uint8_t INTERRUPT_GATE = 0x8E;

    static void set_gate(
        uint8_t vector,
        uint64_t handler,
        uint8_t ist = 0
    ) {
        table[vector] = {
            static_cast<uint16_t>(handler),

            gdt::KERNEL_CODE,

            static_cast<uint8_t>(ist & 7),
            INTERRUPT_GATE,

            static_cast<uint16_t>(handler >> 16),
            static_cast<uint32_t>(handler >> 32),

            0
        };
    }

    void init() {
        for (size_t i = 0; i < VECTOR_COUNT; ++i) {
            set_gate(
                static_cast<uint8_t>(i),
                sisyphus_isr_table[i]
            );
        }

        const gdt::DescriptorTablePointer idtr {
            static_cast<uint16_t>(sizeof(table) - 1),
            reinterpret_cast<uint64_t>(table)
        };

        asm volatile(
            "lidt %0"
            :
            : "m"(idtr)
            : "memory"
        );
    }

    bool verify() {
        gdt::DescriptorTablePointer actual {};

        asm volatile(
            "sidt %0"
            : "=m"(actual)
        );

        serial::write("  Expected base: ");
        serial::hex(reinterpret_cast<uint64_t>(table));
        serial::write("\n");

        serial::write("  Actual base:   ");
        serial::hex(actual.base);
        serial::write("\n");

        serial::write("  Limit:         ");
        serial::hex(actual.limit);
        serial::write("\n");

        serial::write("  Vector count:  ");
        serial::hex(VECTOR_COUNT);
        serial::write("\n");

        return actual.base ==
                reinterpret_cast<uint64_t>(table)
            && actual.limit == sizeof(table) - 1;
    }

    bool set_ist(
        uint8_t vector,
        uint8_t ist
    ) {
        if (ist > 7) {
            return false;
        }

        table[vector].ist = ist;

        asm volatile("" ::: "memory");

        return true;
    }

    void enable_emergency_stacks() {
        set_ist(8, 1);
        set_ist(2, 2);
        set_ist(18, 3);
    }

}

