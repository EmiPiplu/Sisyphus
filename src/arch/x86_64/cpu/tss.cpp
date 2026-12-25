#include "tss.hpp"
#include "descriptors.hpp"

#include <drivers/serial/serial.hpp>
#include <kernel/panic/panic.hpp>

namespace x86_64::tss {

    static constexpr size_t STACK_SIZE =
        16 * 1024;

    alignas(4096)
    static uint8_t double_fault_stack[
        STACK_SIZE
    ] {};

    alignas(4096)
    static uint8_t nmi_stack[
        STACK_SIZE
    ] {};

    alignas(4096)
    static uint8_t machine_check_stack[
        STACK_SIZE
    ] {};

    void init() {
        const descriptors::IstStacks stacks {{
            descriptors::stack_range(
                double_fault_stack
            ),

            descriptors::stack_range(
                nmi_stack
            ),

            descriptors::stack_range(
                machine_check_stack
            )
        }};

        // BSP still has no user-to-kernel transition stack.
        if (!descriptors::prepare_tss(
                descriptors::bsp_tables(),
                0,
                0,
                stacks
            )) {

            kernel::panic(
                "Failed to prepare BSP TSS",
                kernel::PanicCode::TssInitialisation
            );
        }

        descriptors::load_task_register();
    }

    bool verify() {
        const auto& tables =
            descriptors::bsp_tables();

        const auto& state =
            tables.tss;

        const uint16_t tr =
            descriptors::read_task_register();

        const uint8_t access =
            descriptors::tss_access_byte(tables.gdt);

        serial::write("  TSS base:       ");
        serial::hex(
            reinterpret_cast<uint64_t>(&state)
        );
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

        return descriptors::task_register_valid(
            tr,
            access
        );
    }

    const char* stack_name(uint64_t address) {
        return descriptors::stack_name(address);
    }

}