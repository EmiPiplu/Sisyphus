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

        serial::raw::write("\n");
        serial::raw::write("========================================\n");
        serial::raw::write("              KERNEL PANIC              \n");
        serial::raw::write("========================================\n\n");

        serial::raw::write("Stop code: ");
        serial::raw::hex(static_cast<uint32_t>(code));
        serial::raw::write("\n");

        serial::raw::write("Reason:    ");
        serial::raw::write(message);
        serial::raw::write("\n");

        serial::raw::write("\nReported at:\n");

        serial::raw::write("  File:     ");
        serial::raw::write(file);
        serial::raw::write("\n");

        serial::raw::write("  Line:     ");
        serial::raw::hex(line);
        serial::raw::write("\n");

        serial::raw::write("  Function: ");
        serial::raw::write(function);
        serial::raw::write("\n");

        if (frame != nullptr) {
            x86_64::dump_exception(*frame);
        }

        serial::raw::write("\nLive control registers:\n");

        serial::raw::write("  CR0: ");
        serial::raw::hex(control.cr0);
        serial::raw::write("\n");

        serial::raw::write("  CR3: ");
        serial::raw::hex(control.cr3);
        serial::raw::write("\n");

        serial::raw::write("  CR4: ");
        serial::raw::hex(control.cr4);
        serial::raw::write("\n");

        serial::raw::write("\nSystem halted.\n");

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