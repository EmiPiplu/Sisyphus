#include "init.hpp"
#include <arch/x86_64/interrupts/vectors.hpp>
#include <config.hpp>
#include <tests/selftest.hpp>
#include <arch/x86_64/cpu/gdt.hpp>
#include <arch/x86_64/interrupts/idt.hpp>
#include <arch/x86_64/cpu/tss.hpp>
#include <arch/x86_64/paging/paging.hpp>
#include <boot/sentinel/boot_snapshot.hpp>
#include <memory/physical.hpp>
#include <memory/heap.hpp>
#include <kernel/panic/panic.hpp>
#include <kernel/log/log.hpp>
#include <arch/x86_64/interrupts/interrupts.hpp>
#include <arch/x86_64/cpu/percpu.hpp>
#include <arch/x86_64/interrupts/apic.hpp>

namespace kernel::init {

void cpu() {
    x86_64::gdt::init();
    if (!x86_64::gdt::verify()) {
        panic("Failed to initialise the GDT", PanicCode::GdtInitialisation);
    }
    KLog(LogLevel::Ok, "GDT initialised");

    x86_64::idt::init();
    if (!x86_64::idt::verify()) {
        panic("Failed to initialise the IDT", PanicCode::IdtInitialisation);
    }
    KLog(LogLevel::Ok, "IDT initialised");

    x86_64::tss::init();
    if (!x86_64::tss::verify()) {
        panic("Failed to initialise the TSS", PanicCode::TssInitialisation);
    }
    x86_64::idt::enable_emergency_stacks();
    KLog(LogLevel::Ok, "TSS initialised; emergency stacks enabled");

    if (!selftest::interrupt_dispatch()) {
        kernel::panic(
            "Interrupt dispatch self-test failed", PanicCode::IdtInitialisation
        );
    }

    kernel::KLog(
        kernel::LogLevel::Ok,
        "Interrupt dispatch self-test PASSED"
    );

    namespace percpu = x86_64::percpu;

    if (!percpu::prepare(
            0,
            x86_64::apic::initial_id()
        ) ||
        !percpu::activate(0)) {

        panic("Failed to initialise BSP per-CPU state");
    }

    KLog(
        LogLevel::Ok,
        "CPU %u per-CPU GS verified (APIC ID=%u)",
        percpu::current()->index,
        percpu::current()->apic_id
    );


}

void boot_block(const void* info, boot::BootSnapshot& snapshot) {
    constexpr size_t BOOT_BLOCK_CAPACITY = 1024 * 1024;
    if (!boot::inspect_boot_block(static_cast<const uint8_t*>(info),
                                 BOOT_BLOCK_CAPACITY, snapshot)) {
        panic("Boot protocol validation failed", PanicCode::InvalidBootProtocol);
    }
    KLog(LogLevel::Ok, "Boot block validated (%zu bytes)", snapshot.total_size);
}

void memory(const boot::BootSnapshot& snapshot) {
    if (!x86_64::paging::retire_lower_half()) {
        panic("Failed to retire lower-half mappings", PanicCode::PagingInitialisation);
    }
    KLog(LogLevel::Ok, "Lower-half mappings retired");

    if (!::memory::physical::init(snapshot)) {
        panic("Physical allocator initialisation failed",
              PanicCode::PhysicalMemoryInitialisation);
    }
    KLog(LogLevel::Ok, "Physical allocator initialised (%llu KiB free)",
         static_cast<unsigned long long>(::memory::physical::free_pages() * 4));

    if constexpr (config::RUN_SELF_TESTS) {
        selftest::physical(snapshot);
        selftest::paging(snapshot);
    }

    if (!::memory::heap::init()) {
        panic("Heap initialisation failed", PanicCode::HeapInitialisation);
    }
    KLog(LogLevel::Ok, "Kernel heap initialised (%zu KiB)",
         ::memory::heap::mapped_bytes() / 1024);

    // This suite expects a fresh heap, before the console consumes it.
    if constexpr (config::RUN_SELF_TESTS) {
        selftest::heap();
    }
}

}
