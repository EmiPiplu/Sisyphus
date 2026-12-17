#include "interrupts.hpp"

#include "../../panic.hpp"

extern "C" [[noreturn]]
void sisyphus_exception_handler(
    const x86_64::ExceptionFrame* frame
);

namespace x86_64::interrupts {

    struct Binding {

        Handler handler;

        ControllerOps controller;

    };

    static Binding bindings[256] {};

    bool install(
        uint8_t vector,
        Handler handler,
        ControllerOps controller
    ) {
        if (vector < 32 ||
            !handler ||
            bindings[vector].handler) {
            return false;
        }

        bindings[vector] = {
            handler,
            controller
        };

        return true;
    }

    bool remove(uint8_t vector) {
        if (vector < 32 ||
            !bindings[vector].handler) {
            return false;
        }

        bindings[vector] = {};

        return true;
    }

    void dispatch(const ExceptionFrame* frame) {

        // Architectural processor exceptions.
        if (frame->vector < 32) {
            sisyphus_exception_handler(frame);
        }

        if (frame->vector >= 256) {
            kernel::panic(
                "Invalid interrupt vector",
                kernel::PanicCode::ProcessorException,
                frame
            );
        }

        const uint8_t vector =
            static_cast<uint8_t>(frame->vector);

        const Binding binding =
            bindings[vector];

        if (!binding.handler) {
            kernel::panic(
                "Unhandled interrupt",
                kernel::PanicCode::ProcessorException,
                frame
            );
        }

        // Allow the interrupt controller to
        // validate or reject this delivery.
        if (binding.controller.begin &&
            !binding.controller.begin(vector)) {
            return;
        }

        // Service the device.
        binding.handler(*frame);

        // Acknowledge the interrupt.
        if (binding.controller.end) {
            binding.controller.end(vector);
        }
    }

    // ======================================
    // Interrupt delivery self-test
    // ======================================

    static constexpr uint8_t TEST_VECTOR = 0xF0;

    static uint32_t trace = 0;

    static bool accept_test = true;

    static void record(uint32_t event) {
        const uint32_t old =
            __atomic_load_n(
                &trace,
                __ATOMIC_RELAXED
            );

        __atomic_store_n(
            &trace,
            (old << 4) | event,
            __ATOMIC_RELAXED
        );
    }

    static bool test_begin(uint8_t vector) {

        record(1);

        return vector == TEST_VECTOR &&
               accept_test;
    }

    static void test_handler(
        const ExceptionFrame& frame
    ) {
        record(
            frame.vector == TEST_VECTOR
                ? 2
                : 0xF
        );
    }

    static void test_end(uint8_t vector) {

        record(
            vector == TEST_VECTOR
                ? 3
                : 0xF
        );
    }

    static uint32_t run_test() {

        __atomic_store_n(
            &trace,
            0,
            __ATOMIC_RELAXED
        );

        asm volatile(
            "int $0xF0"
            ::: "memory", "cc"
        );

        return __atomic_load_n(
            &trace,
            __ATOMIC_RELAXED
        );
    }

    bool self_test() {

        // Test 1:
        // Ordinary software interrupt.
        if (!install(
            TEST_VECTOR,
            test_handler
        )) {
            return false;
        }

        const bool software_ok =
            run_test() == 0x2;

        remove(TEST_VECTOR);

        if (!software_ok) {
            return false;
        }

        // Install a simulated controller.
        if (!install(
            TEST_VECTOR,
            test_handler,
            {
                test_begin,
                test_end
            }
        )) {
            return false;
        }

        // Test 2:
        // Accepted hardware-style delivery.
        accept_test = true;

        const bool accepted_ok =
            run_test() == 0x123;

        // Test 3:
        // Rejected interrupt delivery.
        accept_test = false;

        const bool rejected_ok =
            run_test() == 0x1;

        remove(TEST_VECTOR);

        return accepted_ok && rejected_ok;
    }

}

extern "C"
void sisyphus_interrupt_dispatch(
    const x86_64::ExceptionFrame* frame
) {
    x86_64::interrupts::dispatch(frame);
}