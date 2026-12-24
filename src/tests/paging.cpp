#include "selftest.hpp"
#include <drivers/serial/serial.hpp>
#include <arch/x86_64/paging/paging.hpp>
#include <boot/sentinel/boot_protocol.hpp>
#include <boot/sentinel/boot_snapshot.hpp>
#include <memory/physical.hpp>
#include <kernel/panic/panic.hpp>
#include <kernel/log/log.hpp>

namespace selftest {

void paging(const boot::BootSnapshot& snapshot) {
    const uint64_t initial_free = memory::physical::free_pages();

    serial::write("\n=== VIRTUAL MEMORY ===\n");

    using namespace x86_64::paging;

    uint64_t page = 0;

    if (!memory::physical::allocate_page(page)) {
        kernel::panic(
            "Failed to allocate virtual memory test page",
            kernel::PanicCode::PagingInitialisation
        );
    }

    constexpr uint64_t address = KERNEL_DYNAMIC_BASE;

    const uint64_t direct_offset =
    boot::read_u64(snapshot.paging.payload + 8);

    serial::write("\n=== VIRTUAL ADDRESS TRANSLATION ===\n");

    x86_64::paging::Translation translation {};

    if (!x86_64::paging::translate(
            direct_offset + page + 0x123,
            translation
        )
        || translation.physical != page + 0x123
        || !translation.writable
        || translation.executable
        || translation.user_accessible) {

        kernel::panic(
            "Direct-map translation failed",
            kernel::PanicCode::PagingInitialisation
        );
    }

    serial::write("Direct-map leaf size: ");
    serial::hex(translation.page_size);
    serial::write("\n");

    const uint64_t entry =
        boot::read_u64(snapshot.kernel_image.payload);

    if (!x86_64::paging::translate(
            entry,
            translation
        )
        || translation.writable
        || !translation.executable
        || translation.user_accessible) {

        kernel::panic(
            "Kernel entry translation failed",
            kernel::PanicCode::PagingInitialisation
        );
    }

    serial::write("Kernel entry physical: ");
    serial::hex(translation.physical);
    serial::write("\n");

    if (x86_64::paging::translate(0, translation)
        || x86_64::paging::translate(
            0x0000800000000000ull,
            translation
        )) {

        kernel::panic(
            "Invalid virtual address translated",
            kernel::PanicCode::PagingInitialisation
        );
    }

    serial::write(
        "Virtual address translation PASSED\n"
    );
    serial::write("Physical page: ");
    serial::hex(page);
    serial::write("\n");

    serial::write("Virtual address: ");
    serial::hex(address);
    serial::write("\n");

    Translation mapping {};

    if (translate(address, mapping)) {
        kernel::panic(
            "Dynamic virtual address already mapped",
            kernel::PanicCode::PagingInitialisation
        );
    }

    const uint64_t before_mapping =
        memory::physical::free_pages();

    if (!map_page(address, page)) {
        kernel::panic(
            "Failed to create virtual mapping",
            kernel::PanicCode::PagingInitialisation
        );
    }

    serial::write("Page-table pages allocated: ");

    serial::hex(
        before_mapping
        - memory::physical::free_pages()
    );

    serial::write("\n");

    if (!translate(address + 0x123, mapping)
        || mapping.physical != page + 0x123
        || mapping.page_size != 4096
        || !mapping.writable
        || mapping.executable
        || mapping.user_accessible) {

        kernel::panic(
            "New mapping translation incorrect",
            kernel::PanicCode::PagingInitialisation
        );
    }

    serial::write("New mapping translation PASSED\n");

    auto* dynamic_page =
        reinterpret_cast<volatile uint64_t*>(address);

    auto* direct_page =
        reinterpret_cast<volatile uint64_t*>(
            direct_offset + page
        );

    *dynamic_page = 0x1122334455667788ull;

    if (*direct_page != 0x1122334455667788ull) {
        kernel::panic(
            "Virtual alias write test failed",
            kernel::PanicCode::PagingInitialisation
        );
    }

    *direct_page = 0x8877665544332211ull;

    if (*dynamic_page != 0x8877665544332211ull) {
        kernel::panic(
            "Virtual alias read test failed",
            kernel::PanicCode::PagingInitialisation
        );
    }

    serial::write("Virtual alias read/write PASSED\n");

    const uint64_t remaining =
        memory::physical::free_pages();

    if (map_page(address, page)
        || map_page(address + 1, page)
        || map_page(address + 4096, 0)
        || memory::physical::free_pages() != remaining) {

        kernel::panic(
            "Mapping rejection test failed",
            kernel::PanicCode::PagingInitialisation
        );
    }

    serial::write("Mapping rejection tests PASSED\n");

    serial::write("Virtual mapping PASSED\n");

    serial::write("\n=== VIRTUAL UNMAPPING ===\n");

    constexpr uint64_t alias = address + 4096;

    const uint64_t before_alias =
        memory::physical::free_pages();

    if (!map_page(alias, page) ||
        memory::physical::free_pages() != before_alias) {

        kernel::panic(
            "Adjacent mapping test failed",
            kernel::PanicCode::PagingInitialisation
        );
    }

    serial::write("Page-table reuse PASSED\n");

    auto* alias_page =
        reinterpret_cast<volatile uint64_t*>(alias);

    if (*alias_page != 0x8877665544332211ull) {
        kernel::panic(
            "Alias content test failed",
            kernel::PanicCode::PagingInitialisation
        );
    }

    uint64_t removed = 0;

    Translation check {};

    if (!unmap_page(address, removed)
        || removed != page
        || translate(address, check)
        || memory::physical::free_pages() != before_alias
        || *alias_page != 0x8877665544332211ull) {

        kernel::panic(
            "First unmap test failed",
            kernel::PanicCode::PagingInitialisation
        );
    }

    serial::write("First mapping removed PASSED\n");
    serial::write("Remaining alias preserved PASSED\n");

    removed = 0xDEADBEEF;

    if (unmap_page(address, removed)
        || unmap_page(alias + 1, removed)
        || unmap_page(direct_offset + page, removed)
        || removed != 0xDEADBEEF
        || memory::physical::free_pages() != before_alias) {

        kernel::panic(
            "Unmap rejection test failed",
            kernel::PanicCode::PagingInitialisation
        );
    }

    serial::write("Unmap rejection tests PASSED\n");

    if (!unmap_page(alias, removed)
        || removed != page
        || translate(alias, check)
        || memory::physical::free_pages() != before_mapping
        || !memory::physical::is_allocated(page)) {

        kernel::panic(
            "Page table reclamation failed",
            kernel::PanicCode::PagingInitialisation
        );
    }

    serial::write("Page-table reclamation PASSED\n");

    serial::write("Reclaimed table pages: ");

    serial::hex(
        memory::physical::free_pages() - before_alias
    );

    serial::write("\n");

    if (!memory::physical::free_page(page)
        || memory::physical::free_pages() != initial_free) {

        kernel::panic(
            "Virtual memory cleanup failed",
            kernel::PanicCode::PagingInitialisation
        );
    }

    serial::write("Allocation count restored PASSED\n");
    kernel::KLog(kernel::LogLevel::Ok, "Paging self-test passed");
}

}
