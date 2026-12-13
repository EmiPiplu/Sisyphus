#include "exception_dump.hpp"

#include "exception_frame.hpp"
#include "serial.hpp"
#include "tss.hpp"

namespace x86_64 {

    static void dump_register(
        const char* name,
        uint64_t value
    ) {
        serial::write(name);
        serial::hex(value);
    }

    static void dump_page_fault(
        const ExceptionFrame& frame
    ) {
        const uint64_t error = frame.error_code;

        serial::write("\nPage fault diagnostics:\n");

        dump_register("  Fault address: ", frame.cr2);
        serial::write("\n");

        serial::write("  Cause:         ");
        serial::write(
            (error & (1ull << 0))
                ? "Protection violation\n"
                : "Non-present page\n"
        );

        serial::write("  Access:        ");

        if (error & (1ull << 4)) {
            serial::write("Instruction fetch\n");
        } else if (error & (1ull << 1)) {
            serial::write("Write\n");
        } else {
            serial::write("Read\n");
        }

        serial::write("  Privilege:     ");
        serial::write(
            (error & (1ull << 2))
                ? "User\n"
                : "Supervisor\n"
        );

        if (error & (1ull << 3)) {
            serial::write("  Reserved-bit violation\n");
        }

        if (error & (1ull << 5)) {
            serial::write("  Protection-key violation\n");
        }

        if (error & (1ull << 6)) {
            serial::write("  Shadow-stack access\n");
        }
    }

    void dump_exception(
        const ExceptionFrame& frame
    ) {
        serial::write("\nProcessor exception context:\n");

        const uint64_t frame_address =
            reinterpret_cast<uint64_t>(&frame);

        dump_register("  Frame address: ", frame_address);
        serial::write("\n");

        serial::write("  Handler stack: ");
        serial::write(tss::stack_name(frame_address));
        serial::write("\n\n");

        dump_register("  Vector:     ", frame.vector);
        serial::write("\n");

        dump_register("  Error code: ", frame.error_code);
        serial::write("\n\n");

        dump_register("  RAX: ", frame.rax);
        dump_register("  RBX: ", frame.rbx);
        serial::write("\n");

        dump_register("  RCX: ", frame.rcx);
        dump_register("  RDX: ", frame.rdx);
        serial::write("\n");

        dump_register("  RSI: ", frame.rsi);
        dump_register("  RDI: ", frame.rdi);
        serial::write("\n");

        dump_register("  RBP: ", frame.rbp);
        dump_register("  RSP: ", frame.rsp);
        serial::write("\n");

        dump_register("  R8:  ", frame.r8);
        dump_register("  R9:  ", frame.r9);
        serial::write("\n");

        dump_register("  R10: ", frame.r10);
        dump_register("  R11: ", frame.r11);
        serial::write("\n");

        dump_register("  R12: ", frame.r12);
        dump_register("  R13: ", frame.r13);
        serial::write("\n");

        dump_register("  R14: ", frame.r14);
        dump_register("  R15: ", frame.r15);
        serial::write("\n\n");

        dump_register("  RIP:    ", frame.rip);
        serial::write("\n");

        dump_register("  RFLAGS: ", frame.rflags);
        serial::write("\n");

        dump_register("  CS:     ", frame.cs);
        serial::write("\n");

        dump_register("  SS:     ", frame.ss);
        serial::write("\n");

        if (frame.vector == 14) {
            dump_page_fault(frame);
        }

    }

}