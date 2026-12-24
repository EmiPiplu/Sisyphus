#include "panic.hpp"

#include <drivers/serial/serial.hpp>
#include <arch/x86_64/exceptions/exception_dump.hpp>
#include <arch/x86_64/cpu/registers.hpp>
#include <arch/x86_64/smp/panic_smp.hpp>
#include "panic_screen.hpp"

namespace kernel {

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

        if (!x86_64::panic_smp::claim()) {
            x86_64::panic_smp::stop_current();
        }

        const auto stop = x86_64::panic_smp::stop_others();

        const graphics::panic_screen::ControlState control {
            x86_64::read_cr0(),
            x86_64::read_cr3(),
            x86_64::read_cr4()
        };

        serial::raw::write("\n");
        serial::raw::write("========================================\n");
        serial::raw::write("              KERNEL PANIC              \n");
        serial::raw::write("========================================\n\n");

        serial::raw::write("Owner APIC ID:    ");
        serial::raw::hex(stop.owner_apic_id);
        serial::raw::write("\n");

        serial::raw::write("Registered peers: ");
        serial::raw::hex(stop.expected);
        serial::raw::write("\n");

        serial::raw::write("Stopped peers:    ");
        serial::raw::hex(stop.acknowledged);
        serial::raw::write("\n");

        serial::raw::write("NMI send errors:  ");
        serial::raw::hex(stop.send_errors);
        serial::raw::write("\n\n");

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

        if (stop.acknowledged != stop.expected) {
            serial::raw::write(
                "\nIncomplete CPU stop; skipping panic graphics.\n"
            );
            halt_forever();
        }

        serial::raw::write("\nRegistered peers stopped; halting.\n");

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