#include "idt.hpp"

#include <arch/x86_64/cpu/descriptors.hpp>
#include <arch/x86_64/exceptions/exceptions.hpp>
#include <drivers/serial/serial.hpp>

namespace x86_64::idt {

    alignas(16)
    static descriptors::Idt table {};

    void init() {
        // The BSP does not have a usable TSS yet.
        for (unsigned i = 0;
             i < vectors::COUNT;
             ++i) {

            table[i] =
                descriptors::interrupt_gate(
                    sisyphus_isr_table[i]
                );
        }

        descriptors::load_idt(
            descriptors::pointer(table)
        );
    }

    bool verify() {
        const auto expected =
            descriptors::pointer(table);

        const auto actual =
            descriptors::read_idt();

        serial::write("  Expected base: ");
        serial::hex(expected.base);
        serial::write("\n");

        serial::write("  Actual base:   ");
        serial::hex(actual.base);
        serial::write("\n");

        serial::write("  Limit:         ");
        serial::hex(actual.limit);
        serial::write("\n");

        serial::write("  Vector count:  ");
        serial::hex(vectors::COUNT);
        serial::write("\n");

        return descriptors::same_pointer(
            actual,
            expected
        );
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
        for (unsigned i = 0;
             i < vectors::COUNT;
             ++i) {

            const auto vector =
                static_cast<uint8_t>(i);

            const auto ist =
                descriptors::emergency_ist(vector);

            if (ist) {
                set_ist(vector, ist);
            }
        }
    }

}