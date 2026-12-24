#include "tss.hpp"

#include <stdint.h>
#include <stddef.h>

#include "gdt.hpp"
#include <drivers/serial/serial.hpp>

namespace x86_64::tss {

    static constexpr size_t STACK_SIZE = 16 * 1024;

    alignas(4096)
    static uint8_t double_fault_stack[STACK_SIZE] {};

    alignas(4096)
    static uint8_t nmi_stack[STACK_SIZE] {};

    alignas(4096)
    static uint8_t machine_check_stack[STACK_SIZE] {};

    struct [[gnu::packed]] TaskStateSegment {
        uint32_t reserved0;

        uint64_t rsp[3];

        uint64_t reserved1;

        uint64_t ist[7];

        uint64_t reserved2;
        uint16_t reserved3;

        uint16_t iomap_base;
    };

    alignas(16) static TaskStateSegment state {};

    static uint64_t stack_top(const uint8_t* stack) {
        return reinterpret_cast<uint64_t>(
            stack + STACK_SIZE
        );
    }

    void init() {
        state.ist[0] = stack_top(double_fault_stack);
        state.ist[1] = stack_top(nmi_stack);
        state.ist[2] = stack_top(machine_check_stack);

        state.iomap_base = sizeof(state);

        gdt::install_tss_descriptor(
            reinterpret_cast<uint64_t>(&state),
            sizeof(state) - 1
        );

        asm volatile(
            "ltr %w0"
            :
            : "r"(gdt::TSS_SELECTOR)
            : "memory"
        );
    }

    

    static_assert(sizeof(TaskStateSegment) == 104);

    static_assert(offsetof(TaskStateSegment, rsp) == 4);
    static_assert(offsetof(TaskStateSegment, ist) == 36);
    static_assert(
        offsetof(TaskStateSegment, iomap_base) == 102
    );

    bool verify() {
        uint16_t tr;

        asm volatile(
            "str %0"
            : "=r"(tr)
        );

        const uint8_t access = gdt::tss_access_byte();

        serial::write("  TSS base:       ");
        serial::hex(reinterpret_cast<uint64_t>(&state));
        serial::write("\n");

        serial::write("  TSS size:       ");
        serial::hex(sizeof(state));
        serial::write("\n");

        serial::write("  TR:             ");
        serial::hex(tr);
        serial::write("\n");

        serial::write("  Access byte:    ");
        serial::hex(access);
        serial::write("\n");

        serial::write("  Double fault:   ");
        serial::hex(state.ist[0]);
        serial::write("\n");

        serial::write("  NMI:            ");
        serial::hex(state.ist[1]);
        serial::write("\n");

        serial::write("  Machine check:  ");
        serial::hex(state.ist[2]);
        serial::write("\n");

        return tr == gdt::TSS_SELECTOR
            && access == 0x8B;
    }

    static bool contains(
        const uint8_t* stack,
        uint64_t address
    ) {
        return address >= reinterpret_cast<uint64_t>(stack)
            && address < stack_top(stack);
    }

    const char* stack_name(uint64_t address) {
        if (contains(double_fault_stack, address)) {
            return "Double fault (IST1)";
        }

        if (contains(nmi_stack, address)) {
            return "NMI (IST2)";
        }

        if (contains(machine_check_stack, address)) {
            return "Machine check (IST3)";
        }

        return "Non-IST stack";
    }



}