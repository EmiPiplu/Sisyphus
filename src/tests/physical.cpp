#include "selftest.hpp"
#include <drivers/serial/serial.hpp>
#include <boot/sentinel/boot_protocol.hpp>
#include <boot/sentinel/boot_snapshot.hpp>
#include <memory/physical.hpp>
#include <kernel/panic/panic.hpp>
#include <kernel/log/log.hpp>

namespace selftest {

void physical(const boot::BootSnapshot& snapshot) {
    const uint64_t initial_free =
        memory::physical::free_pages();

    serial::write("Free pages: ");
    serial::hex(initial_free);
    serial::write("\n");

    serial::write("Free bytes: ");
    serial::hex(initial_free * 4096);
    serial::write("\n");

    uint64_t first = 0;
    uint64_t second = 0;

    if (!memory::physical::allocate_page(first) ||
        !memory::physical::allocate_page(second) ||
        first == second ||
        memory::physical::free_pages()
            != initial_free - 2) {
        kernel::panic(
            "Physical allocation test failed",
            kernel::PanicCode::PhysicalMemoryInitialisation
        );
    }

    serial::write("First allocated page:  ");
    serial::hex(first);
    serial::write("\n");

    serial::write("Second allocated page: ");
    serial::hex(second);
    serial::write("\n");

    const uint64_t direct_offset =
    boot::read_u64(snapshot.paging.payload + 8);

    auto* first_page =
        reinterpret_cast<volatile uint64_t*>(
            direct_offset + first
        );

    auto* second_page =
        reinterpret_cast<volatile uint64_t*>(
            direct_offset + second
        );

    *first_page = 0xCAFEBABEDEADBEEFull;
    *second_page = 0x123456789ABCDEF0ull;

    if (*first_page != 0xCAFEBABEDEADBEEFull ||
        *second_page != 0x123456789ABCDEF0ull) {
        kernel::panic(
            "Physical memory read/write test failed",
            kernel::PanicCode::PhysicalMemoryInitialisation
        );
    }

    serial::write("Physical read/write test PASSED\n");

    if (!memory::physical::free_page(first) ||
        !memory::physical::free_page(second) ||
        memory::physical::free_page(first) ||
        memory::physical::free_pages() != initial_free) {
        kernel::panic(
            "Physical page release test failed",
            kernel::PanicCode::PhysicalMemoryInitialisation
        );
    }

    serial::write("Physical page release test PASSED\n");

    kernel::KLog(kernel::LogLevel::Ok, "Physical allocator self-test passed");
}

}
