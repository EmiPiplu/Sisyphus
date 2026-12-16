#include "panic.hpp"

#include "arch/x86_64/serial.hpp"
#include "arch/x86_64/exception_dump.hpp"
#include "arch/x86_64/registers.hpp"
#include "graphics/panic_screen.hpp"

namespace kernel {

    static uint8_t panicking = 0;

    [[noreturn]]
    static void halt_forever() {
        for (;;) {
            asm volatile(
                "cli; hlt"
                ::: "memory"
            );
        }
    }

    [[noreturn]]
    void panic(
        const char* message,
        PanicCode code,
        const x86_64::ExceptionFrame* frame,
        const char* file,
        unsigned line,
        const char* function
    ) {
        asm volatile("cli; cld" ::: "memory", "cc");

        if (__atomic_exchange_n(
            &panicking,
            1,
            __ATOMIC_RELAXED
        )) {
            halt_forever();
        }

        const graphics::panic_screen::ControlState control {
            x86_64::read_cr0(),
            x86_64::read_cr3(),
            x86_64::read_cr4()
        };

        serial::write("\n");
        serial::write("========================================\n");
        serial::write("              KERNEL PANIC              \n");
        serial::write("========================================\n\n");

        serial::write("Stop code: ");
        serial::hex(static_cast<uint32_t>(code));
        serial::write("\n");

        serial::write("Reason:    ");
        serial::write(message);
        serial::write("\n");

        serial::write("\nReported at:\n");

        serial::write("  File:     ");
        serial::write(file);
        serial::write("\n");

        serial::write("  Line:     ");
        serial::hex(line);
        serial::write("\n");

        serial::write("  Function: ");
        serial::write(function);
        serial::write("\n");

        if (frame != nullptr) {
            x86_64::dump_exception(*frame);
        }

        serial::write("\nLive control registers:\n");

        serial::write("  CR0: ");
        serial::hex(control.cr0);
        serial::write("\n");

        serial::write("  CR3: ");
        serial::hex(control.cr3);
        serial::write("\n");

        serial::write("  CR4: ");
        serial::hex(control.cr4);
        serial::write("\n");

        serial::write("\nSystem halted.\n");

        // Attempt graphical rendering only after emitting
        // the complete serial diagnostic report.

        graphics::panic_screen::render(
            message,
            code,
            frame,
            file,
            line,
            function,
            control
        );

        halt_forever();
    }

}