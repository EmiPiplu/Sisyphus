#include "arch/x86_64/serial.hpp"
#include "boot/boot_protocol.hpp"
#include "boot/boot_snapshot.hpp"
#include "arch/x86_64/gdt.hpp"
#include "arch/x86_64/idt.hpp"
#include "arch/x86_64/tss.hpp"
#include "panic.hpp"
#include "arch/x86_64/paging.hpp"
#include "memory/physical.hpp"
#include "memory/heap.hpp"
#include "boot/framebuffer.hpp"
#include "graphics/framebuffer.hpp"
#include "boot/modules.hpp"
#include "fs/initrd.hpp"
#include "graphics/font.hpp"
#include "graphics/console.hpp"
#include "lib/printf.hpp"
#include "log.hpp"

extern "C" [[noreturn]]
void kernel_main(const void* boot_info) {
    serial::init();

    using kernel::KLog;
    using kernel::LogLevel;

    KLog(LogLevel::Info, "Starting Sisyphus");

    KLog(
        LogLevel::Debug,
        "Boot block at %p",
        const_cast<void*>(
            static_cast<const void*>(boot_info)
        )
    );

    serial::write("\n=== SISYPHUS ===\n");
    serial::write("Kernel entry reached!\n");

    serial::write("\n=== GLOBAL DESCRIPTOR TABLE ===\n");

    x86_64::gdt::init();

    if (!x86_64::gdt::verify()) {
        kernel::panic(
            "Failed to initialise the GDT",
            kernel::PanicCode::GdtInitialisation
        );
    }

    serial::write("GDT initialisation PASSED\n\n");

    serial::write("\n=== INTERRUPT DESCRIPTOR TABLE ===\n");

    x86_64::idt::init();

    if (!x86_64::idt::verify()) {
        kernel::panic(
            "Failed to initialise the IDT",
            kernel::PanicCode::IdtInitialisation
        );
    }

    serial::write("IDT initialisation PASSED\n\n");

    serial::write("\n=== TASK STATE SEGMENT ===\n");

    x86_64::tss::init();

    if (!x86_64::tss::verify()) {
        kernel::panic(
            "Failed to initialise the TSS",
            kernel::PanicCode::TssInitialisation
        );
    }

    x86_64::idt::enable_emergency_stacks();

    serial::write("TSS initialisation PASSED\n");
    serial::write("Emergency stacks enabled\n\n");

    serial::write("\n=== BOOT PROTOCOL ===\n");

    const auto* bytes =
        static_cast<const uint8_t*>(boot_info);

    boot::BootSnapshot snapshot {};

    if (!boot::inspect_boot_block(
        bytes,
        1024 * 1024,
        snapshot
    )) {
        kernel::panic(
            "Boot protocol validation failed",
            kernel::PanicCode::InvalidBootProtocol
        );
    }

    serial::write("V2 handoff test PASSED\n");

    serial::write("Validated block size: ");
    serial::hex(snapshot.total_size);
    serial::write("\n");

    serial::write("\n=== PAGING TAKEOVER ===\n");

    if (!x86_64::paging::retire_lower_half()) {
        kernel::panic(
            "Failed to retire lower-half mappings",
            kernel::PanicCode::PagingInitialisation
        );
    }

    serial::write("Lower-half mappings retired\n");
    serial::write("Paging takeover PASSED\n");

    serial::write("\n=== PHYSICAL MEMORY ===\n");

    if (!memory::physical::init(snapshot)) {
        kernel::panic(
            "Physical allocator initialisation failed",
            kernel::PanicCode::PhysicalMemoryInitialisation
        );
    }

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

    serial::write("\n=== VIRTUAL ADDRESS TRANSLATION ===\n");

    x86_64::paging::Translation translation {};

    if (!x86_64::paging::translate(
            direct_offset + first + 0x123,
            translation
        )
        || translation.physical != first + 0x123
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

    serial::write("Physical allocator PASSED\n");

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
    serial::write("Virtual unmapping PASSED\n");

    serial::write("\n=== KERNEL HEAP ===\n");

    if (!memory::heap::init()) {
        kernel::panic(
            "Heap initialisation failed",
            kernel::PanicCode::HeapInitialisation
        );
    }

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

    serial::write("Kernel heap PASSED\n");

    serial::write("\n=== FRAMEBUFFER ===\n");

    boot::FramebufferInfo fb {};

    if (boot::decode_framebuffer(
            snapshot.framebuffer.payload,
            snapshot.framebuffer.length,
            fb
        )) {

        serial::write("Virtual base: ");
        serial::hex(fb.virtual_base);
        serial::write("\n");

        serial::write("Width:  ");
        serial::hex(fb.width);
        serial::write("\n");

        serial::write("Height: ");
        serial::hex(fb.height);
        serial::write("\n");

        serial::write("Pitch:  ");
        serial::hex(fb.pitch);
        serial::write("\n");

        serial::write("Framebuffer handoff PASSED\n");

        if (!graphics::init(fb)) {
            kernel::panic(
                "Framebuffer initialisation failed",
                kernel::PanicCode::Unspecified
            );
        }

        graphics::clear({16, 18, 28});

        const uint32_t w = graphics::width();
        const uint32_t h = graphics::height();

        graphics::fill_rect(
            w / 8, h / 8,
            w / 4, h / 4,
            {255, 0, 0}
        );

        graphics::fill_rect(
            w * 3 / 8, h / 8,
            w / 4, h / 4,
            {0, 255, 0}
        );

        graphics::fill_rect(
            w * 5 / 8, h / 8,
            w / 4, h / 4,
            {0, 0, 255}
        );

        graphics::fill_rect(
            w / 4, h / 2,
            w / 2, h / 4,
            {255, 255, 255}
        );

        // Deliberately extends beyond the display.
        graphics::fill_rect(
            w - 32,
            h - 32,
            64,
            64,
            {255, 128, 0}
        );

        // A diagonal line through individual pixel writes.
        for (uint32_t i = 0; i < h && i < w; ++i) {
            graphics::put_pixel(
                i, i,
                {255, 255, 0}
            );
        }

        serial::write("Framebuffer drawing complete.\n");

    } else {
        serial::write(
            "No framebuffer; continuing headless.\n"
        );
    }

    serial::write("\n=== INITRD ===\n");

    boot::Module initrd {};

    if (!boot::find_module(snapshot, 1, initrd)) {
        kernel::panic(
            "Required initrd missing",
            kernel::PanicCode::Unspecified
        );
    }

    serial::write("Physical address: ");
    serial::hex(initrd.physical_start);
    serial::write("\n");

    serial::write("Virtual address:  ");
    serial::hex(initrd.virtual_start);
    serial::write("\n");

    serial::write("Archive size:     ");
    serial::hex(initrd.size);
    serial::write("\n");

    const auto* archive =
        reinterpret_cast<const uint8_t*>(
            initrd.virtual_start
        );

    if (!::initrd::mount(archive, initrd.size)) {
        kernel::panic(
            "Failed to mount initrd",
            kernel::PanicCode::InitrdInitialisation
        );
    }

    serial::write("Initrd mounted successfully.\n");

    ::initrd::File font {};

    if (!::initrd::find("fonts/font.psf", font)) {
        kernel::panic(
            "Font missing from initrd",
            kernel::PanicCode::InitrdInitialisation
        );
    }

    serial::write("Found fonts/font.psf\n");

    serial::write("Font address: ");
    serial::hex(
        reinterpret_cast<uintptr_t>(font.data)
    );
    serial::write("\n");

    serial::write("Font size: ");
    serial::hex(font.size);
    serial::write("\n");

    if (!graphics::font::load(
            font.data,
            font.size
        )) {

        kernel::panic(
            "Failed to load PSF font",
            kernel::PanicCode::InitrdInitialisation
        );
    }

    serial::write("PSF font loaded.\n");

    serial::write("Glyph width:  ");
    serial::hex(graphics::font::width());
    serial::write("\n");

    serial::write("Glyph height: ");
    serial::hex(graphics::font::height());
    serial::write("\n");

    serial::write("Font initialisation PASSED\n");

    if (graphics::available()) {
        if (!graphics::console::init()) {
            serial::write(
                "Framebuffer console initialisation failed.\n"
            );
        } else {
            serial::write(
                "Framebuffer console initialised.\n"
            );

            serial::write("Columns: ");
            serial::hex(graphics::console::columns());
            serial::write("\n");

            serial::write("Rows: ");
            serial::hex(graphics::console::rows());
            serial::write("\n");
        }
    }

    KLog(LogLevel::Ok, "Framebuffer console online");

    KLog(
        LogLevel::Info,
        "Resolution: %ux%u",
        graphics::width(),
        graphics::height()
    );

    KLog(
        LogLevel::Debug,
        "Console dimensions: %ux%u",
        graphics::console::columns(),
        graphics::console::rows()
    );

    KLog(
        LogLevel::Debug,
        "Mapped heap: %zu KiB",
        memory::heap::mapped_bytes() / 1024
    );

    KLog(
        LogLevel::Warn,
        "SMP support is not yet implemented"
    );

    KLog(
        LogLevel::Error,
        "This is a test error message"
    );

    KLog(
        LogLevel::Fatal,
        "This is a test fatal message"
    );

    KLog(
        LogLevel::Ok,
        "KLog severity test complete"
    );

    kernel::set_log_level(LogLevel::Warn);

    KLog(LogLevel::Debug, "You should not see this");
    KLog(LogLevel::Info,  "Or this");
    KLog(LogLevel::Ok,    "Or this");

    KLog(LogLevel::Warn,  "Warning remains visible");
    KLog(LogLevel::Error, "Error remains visible");
    KLog(LogLevel::Fatal, "Fatal remains visible");

    kernel::set_log_level(LogLevel::Debug);

    KLog(LogLevel::Ok, "Log filtering test complete");

    kernel::panic(
        "Reached the end of kernel_main",
        kernel::PanicCode::UnexpectedKernelReturn
    );
}