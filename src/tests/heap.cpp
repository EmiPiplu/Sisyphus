#include "selftest.hpp"
#include <drivers/serial/serial.hpp>
#include <memory/heap.hpp>
#include <kernel/panic/panic.hpp>
#include <kernel/log/log.hpp>

namespace selftest {

void heap() {
    const size_t initial_heap =
        memory::heap::mapped_bytes();

    serial::write("Initial heap size: ");
    serial::hex(initial_heap);
    serial::write("\n");

    void* a = memory::heap::allocate(64);
    void* b = memory::heap::allocate(128);
    void* c = memory::heap::allocate(256);

    if (!a || !b || !c ||
        a == b || b == c || a == c ||
        (reinterpret_cast<uintptr_t>(a) & 15) ||
        (reinterpret_cast<uintptr_t>(b) & 15) ||
        (reinterpret_cast<uintptr_t>(c) & 15)) {

        kernel::panic(
            "Heap allocation test failed",
            kernel::PanicCode::HeapInitialisation
        );
    }

    serial::write("Heap allocation PASSED\n");

    if (!memory::heap::release(a) ||
        memory::heap::release(a) ||
        !memory::heap::release(b)) {

        kernel::panic(
            "Heap release test failed",
            kernel::PanicCode::HeapInitialisation
        );
    }

    serial::write("Heap release PASSED\n");

    void* d = memory::heap::allocate(160);

    if (d != a) {
        kernel::panic(
            "Heap coalescing failed",
            kernel::PanicCode::HeapInitialisation
        );
    }

    serial::write("Heap coalescing PASSED\n");

    constexpr size_t large_size = 24 * 1024;

    auto* large = static_cast<volatile uint8_t*>(
        memory::heap::allocate(large_size)
    );

    if (!large ||
        memory::heap::mapped_bytes() <= initial_heap) {

        kernel::panic(
            "Heap expansion failed",
            kernel::PanicCode::HeapInitialisation
        );
    }

    serial::write("Expanded heap size: ");
    serial::hex(memory::heap::mapped_bytes());
    serial::write("\n");

    for (size_t i = 0; i < large_size; ++i) {
        large[i] = static_cast<uint8_t>(i ^ 0xAB);
    }

    for (size_t i = 0; i < large_size; ++i) {
        if (large[i] !=
            static_cast<uint8_t>(i ^ 0xAB)) {

            kernel::panic(
                "Heap read/write test failed",
                kernel::PanicCode::HeapInitialisation
            );
        }
    }

    serial::write("Multi-page heap access PASSED\n");
    serial::write("Heap expansion PASSED\n");

    if (!memory::heap::release(d) ||
        !memory::heap::release(c) ||
        !memory::heap::release(
            const_cast<uint8_t*>(large)
        )) {

        kernel::panic(
            "Heap cleanup failed",
            kernel::PanicCode::HeapInitialisation
        );
    }

    if (memory::heap::allocate(0) != nullptr ||
        memory::heap::allocate(SIZE_MAX) != nullptr) {

        kernel::panic(
            "Heap invalid allocation test failed",
            kernel::PanicCode::HeapInitialisation
        );
    }

    serial::write("Heap rejection tests PASSED\n");

    kernel::KLog(kernel::LogLevel::Ok, "Heap self-test passed");
}

}
