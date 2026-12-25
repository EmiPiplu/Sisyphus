#include "internal.hpp"
#include <arch/x86_64/interrupts/vectors.hpp>
#include <config.hpp>
#include <tests/selftest.hpp>
#include <arch/x86_64/paging/paging.hpp>
#include <boot/sentinel/boot_snapshot.hpp>
#include <memory/physical.hpp>
#include <kernel/panic/panic.hpp>
#include <kernel/log/log.hpp>
#include <boot/sentinel/interrupt_topology.hpp>
#include <arch/x86_64/cpu/registers.hpp>
#include <boot/sentinel/boot_protocol.hpp>
#include <arch/x86_64/interrupts/apic.hpp>
#include <arch/x86_64/interrupts/pic.hpp>
#include <arch/x86_64/interrupts/ioapic.hpp>
#include <arch/x86_64/interrupts/irq_routing.hpp>
#include <arch/x86_64/smp/smp.hpp>

namespace kernel::init {

using detail::map_controller;

uint64_t detail::map_controller(
    const boot::BootSnapshot& snapshot,
    const char* name,
    uint64_t physical
) {
    using namespace x86_64::paging;

    uint64_t address = 0;
    Translation t {};

    if (!map_mmio_page(snapshot, physical, address)
        || !translate(address, t)
        || t.physical != physical
        || t.page_size != 4096
        || !t.writable
        || t.executable
        || t.user_accessible
        || ((x86_64::read_msr(0x277)
            >> (t.pat_index * 8)) & 0xFF) != 0) {

        KLog(
            LogLevel::Warn,
            "%s MMIO mapping failed: %016llx",
            name,
            static_cast<unsigned long long>(physical)
        );

        panic(
            "Interrupt controller mapping failed",
            PanicCode::PagingInitialisation
        );
    }

    KLog(
        LogLevel::Ok,
        "%s MMIO: %016llx -> %016llx (PAT %u, UC)",
        name,
        static_cast<unsigned long long>(physical),
        static_cast<unsigned long long>(address),
        unsigned(t.pat_index)
    );

    return address;
}

void platform(const boot::BootSnapshot& snapshot) {

    if (!snapshot.interrupt_topology.payload) {
        KLog(
            LogLevel::Warn,
            "Interrupt topology unavailable"
        );

        return;
    }

    boot::InterruptTopology topology {};

    if (!boot::decode_interrupt_topology(
        snapshot.interrupt_topology.payload,
        snapshot.interrupt_topology.length,
        snapshot.paging.payload[28],
        topology
    )) {
        panic(
            "Invalid interrupt topology",
            PanicCode::InvalidBootProtocol
        );
    }

    KLog(
        LogLevel::Ok,
        "Interrupt topology accepted"
    );

    KLog(
        LogLevel::Info,
        "Local APIC: %016llx; legacy PIC: %s",

        static_cast<unsigned long long>(
            topology.local_apic_address
        ),

        topology.legacy_pic_present()
            ? "present"
            : "absent"
    );

    KLog(
        LogLevel::Info,
        "Processors: %u enabled / %u described",
        topology.enabled_processor_count,
        topology.processor_count
    );

    KLog(
        LogLevel::Info,
        "I/O APICs: %u; IRQ overrides: %u; NMI records: %u",
        topology.io_apic_count,
        topology.override_count,
        topology.nmi_count
    );

    const uint64_t lapic = map_controller(
        snapshot,
        "LAPIC",
        topology.local_apic_address
    );

    for (uint32_t i = 0;
        i < topology.io_apic_count;
        ++i) {

        const auto* record =
            topology.io_apics + size_t(i) * 16;

        const uint64_t physical =
            boot::read_u64(record);

        const uint32_t id =
            boot::read_u32(record + 8);

        const uint32_t gsi =
            boot::read_u32(record + 12);

        const uint64_t mapped = map_controller(
            snapshot,
            "IOAPIC",
            physical
        );

        const x86_64::ioapic::Controller* controller =
            nullptr;

        const char* error = x86_64::ioapic::probe(
            physical,
            mapped,
            id,
            gsi,
            controller
        );

        if (error) {
            panic(
                error,
                PanicCode::IoApicInitialisation
            );
        }

        KLog(
            LogLevel::Info,
            "IOAPIC %u: MADT ID=%u, ID register=%08x, version=%02x",
            i,
            controller->firmware_id,
            controller->id_register,
            controller->version()
        );

        KLog(
            LogLevel::Info,
            "IOAPIC %u: %u inputs; GSI %u-%u",
            i,
            controller->input_count,
            controller->gsi_base,
            controller->gsi_last()
        );

        if (controller->hardware_id() !=
            controller->firmware_id) {

            KLog(
                LogLevel::Warn,
                "IOAPIC %u: ID field differs from MADT",
                i
            );
        }
        uint32_t pin = 0;

        if (x86_64::ioapic::find_gsi(
                controller->gsi_base,
                pin
            ) != controller ||
            pin != 0 ||
            x86_64::ioapic::find_gsi(
                controller->gsi_last(),
                pin
            ) != controller ||
            pin != controller->input_count - 1) {

            panic(
                "I/O APIC GSI range lookup failed",
                PanicCode::IoApicInitialisation
            );
        }
        uint32_t masked = 0;

        for (uint32_t pin = 0;
            pin < controller->input_count;
            ++pin) {

            uint64_t raw = 0;

            if (!x86_64::ioapic::read_route(
                *controller,
                pin,
                raw
            )) {
                panic(
                    "Failed to inspect I/O APIC routing",
                    PanicCode::IoApicInitialisation
                );
            }

            if (raw & (1ull << 16)) {
                ++masked;
            } else {
                KLog(
                    LogLevel::Debug,
                    "IOAPIC %u: unmasked GSI %u; RTE=%016llx",
                    i,
                    controller->gsi_base + pin,
                    static_cast<unsigned long long>(raw)
                );
            }
        }

        KLog(
            LogLevel::Info,
            "IOAPIC %u: %u masked, %u unmasked",
            i,
            masked,
            controller->input_count - masked
        );
    }

    KLog(
        LogLevel::Ok,
        "I/O APIC inventory verified (%u controllers)",
        x86_64::ioapic::count()
    );

    uint64_t repeated = 0;
    uint64_t rejected = 0;

    if (!x86_64::paging::map_mmio_page(
            snapshot,
            topology.local_apic_address,
            repeated
        )
        || repeated != lapic
        || x86_64::paging::map_mmio_page(
            snapshot,
            boot::read_u64(snapshot.paging.payload),
            rejected
        )) {

        panic(
            "MMIO mapping self-test failed",
            PanicCode::PagingInitialisation
        );
    }

    KLog(
        LogLevel::Ok,
        "Interrupt controller MMIO mappings verified"
    );

    x86_64::apic::Info info {};

    const char* error = x86_64::apic::probe(
        topology.local_apic_address,
        lapic,
        info
    );

    KLog(
        LogLevel::Debug,
        "IA32_APIC_BASE: %016llx",
        static_cast<unsigned long long>(info.base_msr)
    );

    if (error) {
        panic(
            error,
            PanicCode::ApicInitialisation
        );
    }

    KLog(
        LogLevel::Info,
        "APIC mode: %s; x2APIC supported: %s",
        info.mode == x86_64::apic::Mode::X2Apic
            ? "x2APIC" : "xAPIC",
        info.x2apic_supported ? "yes" : "no"
    );

    KLog(
        LogLevel::Info,
        "Local APIC ID: %u; version: %02x; LVT entries: %u",
        info.id,
        info.version,
        info.lvt_count
    );

    KLog(
        LogLevel::Info,
        "Bootstrap processor: %s; APIC software enabled: %s",
        info.bsp ? "yes" : "no",
        info.software_enabled ? "yes" : "no"
    );

    KLog(
        LogLevel::Ok,
        "Local APIC probe PASSED"
    );

    x86_64::apic::Configuration apic_config {};

    const char* config_error =
        x86_64::apic::configure(
            info,
            topology,
            apic_config
        );

    if (config_error) {
        panic(
            config_error,
            PanicCode::ApicInitialisation
        );
    }

    KLog(
        LogLevel::Info,
        "BSP ACPI UID: %u",
        apic_config.acpi_uid
    );

    KLog(
        LogLevel::Info,
        "LVT entries: %u masked, %u preserved",
        apic_config.masked_lvt_count,
        apic_config.preserved_lvt_count
    );

    KLog(
        LogLevel::Info,
        "LINT0: %08x; LINT1: %08x",
        apic_config.lint[0],
        apic_config.lint[1]
    );

    KLog(
        LogLevel::Info,
        "NMI LINT mask: expected=%x active=%x",
        apic_config.expected_nmi_lints,
        apic_config.active_nmi_lints
    );

    if (apic_config.expected_nmi_lints !=
        apic_config.active_nmi_lints) {

        KLog(
            LogLevel::Warn,
            "Firmware NMI configuration differs from MADT"
        );
    }

    KLog(
        LogLevel::Info,
        "APIC pending: %s; in-service: %s",
        apic_config.pending ? "yes" : "no",
        apic_config.in_service ? "yes" : "no"
    );

    KLog(
        LogLevel::Ok,
        "Local APIC configuration verified"
    );

    if (const char* smp_error =
            x86_64::smp::discover(topology, info)) {

        KLog(
            LogLevel::Warn,
            "SMP unavailable: %s",
            smp_error
        );

    } else {
        const uint32_t total =
            x86_64::smp::count();

        for (uint32_t i = 0; i < total; ++i) {
            const auto* cpu =
                x86_64::smp::processor_at(i);

            KLog(
                LogLevel::Info,
                "CPU %u: APIC ID=%u, ACPI UID=%u [%s, %s]",
                i,
                cpu->apic_id,
                cpu->acpi_uid,
                i == 0 ? "BSP" : "AP",
                cpu->state == x86_64::smp::State::Online
                    ? "online" : "offline"
            );
        }

        KLog(
            LogLevel::Ok,
            "SMP discovery complete: 1/%u CPUs online",
            total
        );

        if (total > 1) {
            KLog(
                LogLevel::Info,
                "Free low-memory pages: %llu",
                static_cast<unsigned long long>(
                    ::memory::physical::free_low_pages()
                )
            );

            if (const char* error =
                    x86_64::smp::prepare_trampoline(snapshot)) {

                KLog(
                    LogLevel::Warn,
                    "SMP trampoline: %s",
                    error
                );

            } else {
                const auto* page =
                    x86_64::smp::trampoline_page();

                KLog(
                    LogLevel::Ok,
                    "SMP trampoline page reserved: "
                    "phys=%016llx virt=%016llx",
                    static_cast<unsigned long long>(
                        page->physical
                    ),
                    static_cast<unsigned long long>(
                        page->virtual_address
                    )
                );

                KLog(
                    LogLevel::Info,
                    "Trampoline SIPI vector: 0x%02x",
                    static_cast<unsigned>(
                        page->physical >> 12
                    )
                );

                KLog(
                    LogLevel::Ok,
                    "Trampoline image: %u bytes, marker offset=0x%x",
                    page->image_size,
                    page->marker_offset
                );

                KLog(
                    LogLevel::Info,
                    "Trampoline marker initialised to zero"
                );


            }
        }

    }

    if constexpr (config::RUN_SELF_TESTS) {
        const uint64_t before =
            x86_64::apic::spurious_interrupt_count();

        asm volatile(
            "int %0"
            :
            : "i"(unsigned(x86_64::vectors::LAPIC_SPURIOUS))
            : "memory", "cc"
        );

        if (x86_64::apic::spurious_interrupt_count()
            != before + 1) {

            panic(
                "Spurious vector dispatch test failed",
                PanicCode::ApicInitialisation
            );
        }

        KLog(
            LogLevel::Ok,
            "Spurious vector dispatch test PASSED"
        );
    }

    if (topology.legacy_pic_present()) {
        x86_64::pic::MaskState state {};

        if (!x86_64::pic::mask_all(state)) {
            panic(
                "Failed to mask legacy PIC",
                PanicCode::PicInitialisation
            );
        }

        KLog(
            LogLevel::Info,
            "8259 PIC masks: %02x:%02x -> %02x:%02x",
            unsigned(state.master_before),
            unsigned(state.slave_before),
            unsigned(state.master_after),
            unsigned(state.slave_after)
        );

        KLog(
            LogLevel::Ok,
            "Legacy PIC masked"
        );
    } else {
        KLog(
            LogLevel::Info,
            "No legacy PIC described; skipping"
        );
    }

    x86_64::ioapic::MaskReport mask_report {};

    const char* mask_error =
        x86_64::ioapic::mask_ordinary(mask_report);

    if (mask_error) {
        panic(
            mask_error,
            PanicCode::IoApicInitialisation
        );
    }

    KLog(
        LogLevel::Ok,
        "I/O APIC routes: %u already masked, %u newly masked, %u preserved",
        mask_report.already_masked,
        mask_report.newly_masked,
        mask_report.preserved
    );

    uint32_t candidates = 0;

    for (unsigned irq = 0; irq < 16; ++irq) {
        x86_64::irq_routing::LegacyRoute route {};

        const char* route_error =
            x86_64::irq_routing::resolve_isa(
                topology,
                irq,
                route
            );

        if (route_error) {
            KLog(
                LogLevel::Info,
                "ISA IRQ %u unavailable: %s",
                irq,
                route_error
            );

            continue;
        }

        ++candidates;

        if (route.overridden) {
            KLog(
                LogLevel::Info,
                "ISA IRQ %u -> GSI %u (IOAPIC ID %u, pin %u), %s/%s",
                irq,
                route.gsi,
                route.controller->firmware_id,
                route.pin,
                route.active_low ? "low" : "high",
                route.level_triggered ? "level" : "edge"
            );
        }
    }

    KLog(
        LogLevel::Ok,
        "ISA route candidates: %u/16",
        candidates
    );
}

}
