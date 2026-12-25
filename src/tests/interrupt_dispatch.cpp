#include <arch/x86_64/interrupts/vectors.hpp>
#include "selftest.hpp"
#include <arch/x86_64/interrupts/interrupts.hpp>

namespace selftest {

    using x86_64::ExceptionFrame;
    using x86_64::interrupts::install;
    using x86_64::interrupts::remove;

    // ======================================
    // Interrupt delivery self-test
    // ======================================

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

        return vector == x86_64::vectors::DISPATCH_TEST &&
               accept_test;
    }

    static void test_handler(
        const ExceptionFrame& frame
    ) {
        record(
            frame.vector == x86_64::vectors::DISPATCH_TEST
                ? 2
                : 0xF
        );
    }

    static void test_end(uint8_t vector) {

        record(
            vector == x86_64::vectors::DISPATCH_TEST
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
            "int %0"
            :
            : "i"(unsigned(x86_64::vectors::DISPATCH_TEST))
            : "memory", "cc"
        );

        return __atomic_load_n(
            &trace,
            __ATOMIC_RELAXED
        );
    }

    bool interrupt_dispatch() {

        // Test 1:
        // Ordinary software interrupt.
        if (!install(
            x86_64::vectors::DISPATCH_TEST,
            test_handler
        )) {
            return false;
        }

        const bool software_ok =
            run_test() == 0x2;

        remove(x86_64::vectors::DISPATCH_TEST);

        if (!software_ok) {
            return false;
        }

        // Install a simulated controller.
        if (!install(
            x86_64::vectors::DISPATCH_TEST,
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

        remove(x86_64::vectors::DISPATCH_TEST);

        return accepted_ok && rejected_ok;
    }

}
