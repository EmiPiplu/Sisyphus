#include "interrupts.hpp"

#include "../../panic.hpp"

extern "C" [[noreturn]]
void sisyphus_exception_handler(
    const x86_64::ExceptionFrame* frame
);

namespace x86_64::interrupts {

    static Handler handlers[256] {};

    bool install(
        uint8_t vector,
        Handler handler
    ) {
        if (vector < 32 ||
            !handler ||
            handlers[vector]) {
            return false;
        }

        handlers[vector] = handler;

        return true;
    }

    bool remove(uint8_t vector) {
        if (vector < 32 ||
            !handlers[vector]) {
            return false;
        }

        handlers[vector] = nullptr;

        return true;
    }

    void dispatch(const ExceptionFrame* frame) {

        // Processor exceptions retain their
        // existing fatal handling.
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

        Handler handler = handlers[frame->vector];

        if (!handler) {
            kernel::panic(
                "Unhandled interrupt",
                kernel::PanicCode::ProcessorException,
                frame
            );
        }

        handler(*frame);
    }

    static uint64_t test_hits = 0;

    static void test_handler(
        const ExceptionFrame&
    ) {
        __atomic_add_fetch(
            &test_hits,
            1,
            __ATOMIC_RELAXED
        );
    }

    bool self_test() {
        constexpr uint8_t test_vector = 0xF0;

        if (!install(test_vector, test_handler)) {
            return false;
        }

        __atomic_store_n(
            &test_hits,
            0,
            __ATOMIC_RELAXED
        );

        asm volatile(
            "int $0xF0"
            ::: "memory", "cc"
        );

        const bool passed =
            __atomic_load_n(
                &test_hits,
                __ATOMIC_RELAXED
            ) == 1;

        remove(test_vector);

        return passed;
    }

}

extern "C"
void sisyphus_interrupt_dispatch(
    const x86_64::ExceptionFrame* frame
) {
    x86_64::interrupts::dispatch(frame);
}