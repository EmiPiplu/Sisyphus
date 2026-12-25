#include <arch/x86_64/interrupts/vectors.hpp>
#include "exception_dump.hpp"

#include "exception_frame.hpp"
#include <drivers/serial/serial.hpp>
#include <arch/x86_64/cpu/tss.hpp>

namespace x86_64 {

    static void dump_register(
        const char* name,
        uint64_t value
    ) {
        serial::raw::write(name);
        serial::raw::hex(value);
    }

    static void dump_page_fault(
        const ExceptionFrame& frame
    ) {
        const uint64_t error = frame.error_code;

        serial::raw::write("\nPage fault diagnostics:\n");

        dump_register("  Fault address: ", frame.cr2);
        serial::raw::write("\n");

        serial::raw::write("  Cause:         ");
        serial::raw::write(
            (error & (1ull << 0))
                ? "Protection violation\n"
                : "Non-present page\n"
        );

        serial::raw::write("  Access:        ");

        if (error & (1ull << 4)) {
            serial::raw::write("Instruction fetch\n");
        } else if (error & (1ull << 1)) {
            serial::raw::write("Write\n");
        } else {
            serial::raw::write("Read\n");
        }

        serial::raw::write("  Privilege:     ");
        serial::raw::write(
            (error & (1ull << 2))
                ? "User\n"
                : "Supervisor\n"
        );

        if (error & (1ull << 3)) {
            serial::raw::write("  Reserved-bit violation\n");
        }

        if (error & (1ull << 5)) {
            serial::raw::write("  Protection-key violation\n");
        }

        if (error & (1ull << 6)) {
            serial::raw::write("  Shadow-stack access\n");
        }
    }

    void dump_exception(
        const ExceptionFrame& frame
    ) {
        serial::raw::write("\nProcessor exception context:\n");

        const uint64_t frame_address =
            reinterpret_cast<uint64_t>(&frame);

        dump_register("  Frame address: ", frame_address);
        serial::raw::write("\n");

        serial::raw::write("  Handler stack: ");
        serial::raw::write(tss::stack_name(frame_address));
        serial::raw::write("\n\n");

        dump_register("  Vector:     ", frame.vector);
        serial::raw::write("\n");

        dump_register("  Error code: ", frame.error_code);
        serial::raw::write("\n\n");

        dump_register("  RAX: ", frame.rax);
        dump_register("  RBX: ", frame.rbx);
        serial::raw::write("\n");

        dump_register("  RCX: ", frame.rcx);
        dump_register("  RDX: ", frame.rdx);
        serial::raw::write("\n");

        dump_register("  RSI: ", frame.rsi);
        dump_register("  RDI: ", frame.rdi);
        serial::raw::write("\n");

        dump_register("  RBP: ", frame.rbp);
        dump_register("  RSP: ", frame.rsp);
        serial::raw::write("\n");

        dump_register("  R8:  ", frame.r8);
        dump_register("  R9:  ", frame.r9);
        serial::raw::write("\n");

        dump_register("  R10: ", frame.r10);
        dump_register("  R11: ", frame.r11);
        serial::raw::write("\n");

        dump_register("  R12: ", frame.r12);
        dump_register("  R13: ", frame.r13);
        serial::raw::write("\n");

        dump_register("  R14: ", frame.r14);
        dump_register("  R15: ", frame.r15);
        serial::raw::write("\n\n");

        dump_register("  RIP:    ", frame.rip);
        serial::raw::write("\n");

        dump_register("  RFLAGS: ", frame.rflags);
        serial::raw::write("\n");

        dump_register("  CS:     ", frame.cs);
        serial::raw::write("\n");

        dump_register("  SS:     ", frame.ss);
        serial::raw::write("\n");

        if (frame.vector == vectors::PAGE_FAULT) {
            dump_page_fault(frame);
        }

    }

}