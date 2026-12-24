#include "init.hpp"
#include <config.hpp>
#include <tests/selftest.hpp>
#include <arch/x86_64/cpu/gdt.hpp>
#include <arch/x86_64/interrupts/idt.hpp>
#include <arch/x86_64/cpu/tss.hpp>
#include <arch/x86_64/paging/paging.hpp>
#include <boot/sentinel/boot_snapshot.hpp>
#include <boot/sentinel/framebuffer.hpp>
#include <boot/sentinel/modules.hpp>
#include <memory/physical.hpp>
#include <memory/heap.hpp>
#include <fs/initrd.hpp>
#include <drivers/video/framebuffer.hpp>
#include <graphics/font.hpp>
#include <graphics/console.hpp>
#include <kernel/panic/panic.hpp>
#include <kernel/log/log.hpp>
#include <arch/x86_64/interrupts/interrupts.hpp>
#include <boot/sentinel/interrupt_topology.hpp>
#include <arch/x86_64/cpu/registers.hpp>
#include <arch/x86_64/cpu/percpu.hpp>
#include <boot/sentinel/boot_protocol.hpp>
#include <arch/x86_64/interrupts/apic.hpp>
#include <arch/x86_64/interrupts/pic.hpp>
#include <arch/x86_64/interrupts/ioapic.hpp>
#include <arch/x86_64/interrupts/irq_routing.hpp>
#include <drivers/firmware/acpi/tables.hpp>
#include <drivers/timers/hpet.hpp>
#include <arch/x86_64/time/tsc.hpp>
#include <kernel/time/clocksource.hpp>
#include <drivers/rtc/rtc.hpp>
#include <kernel/time/wallclock.hpp>
#include <graphics/statusbar.hpp>
#include <arch/x86_64/smp/smp.hpp>

namespace kernel::init {

void clocksource() {
    if (!time::initialise()) {
        KLog(
            LogLevel::Warn,
            "No suitable clocksource available"
        );

        return;
    }

    const auto& source =
        time::information();

    KLog(
        LogLevel::Ok,
        "Clocksource selected: %s",
        source.name
    );

    KLog(
        LogLevel::Info,
        "Clocksource: %u-bit, %llu Hz",
        static_cast<unsigned>(source.counter_bits),
        static_cast<unsigned long long>(
            source.frequency_hz
        )
    );

    if (source.max_update_interval_ns) {
        KLog(
            LogLevel::Info,
            "Clocksource update interval limit: %llu ms",
            static_cast<unsigned long long>(
                source.max_update_interval_ns
                / 1'000'000
            )
        );
    }

    if (!x86_64::hpet::available()) {
        return;
    }

    const uint64_t period =
        x86_64::hpet::information().period_fs;

    if (!period) {
        return;
    }

    // Approximately 10 milliseconds.
    const uint64_t target =
        (10'000'000'000'000ull + period - 1)
        / period;

    const uint64_t begin_ns =
        time::monotonic_ns();

    const uint64_t begin_reference =
        x86_64::hpet::counter();

    uint64_t reference_ticks = 0;

    for (uint32_t i = 0; i < 2'000'000; ++i) {
        reference_ticks = x86_64::hpet::elapsed(
            begin_reference,
            x86_64::hpet::counter()
        );

        if (reference_ticks >= target) {
            break;
        }

        asm volatile("pause" ::: "memory");
    }

    const uint64_t end_ns =
        time::monotonic_ns();

    if (!time::healthy()
        || end_ns <= begin_ns
        || reference_ticks < target
        || reference_ticks >
            100'000'000'000'000ull / period) {

        KLog(
            LogLevel::Warn,
            "Monotonic clock sanity check failed"
        );

        return;
    }

    const uint64_t expected_ns =
        reference_ticks * period / 1'000'000;

    const uint64_t elapsed_ns =
        end_ns - begin_ns;

    const uint64_t difference =
        elapsed_ns > expected_ns
            ? elapsed_ns - expected_ns
            : expected_ns - elapsed_ns;

    KLog(
        LogLevel::Info,
        "Clock elapsed: %llu ns; reference: %llu ns",
        static_cast<unsigned long long>(elapsed_ns),
        static_cast<unsigned long long>(expected_ns)
    );

    if (difference > 1'000'000ull) {
        KLog(
            LogLevel::Warn,
            "Monotonic clock sanity check mismatch"
        );

        return;
    }

    KLog(
        LogLevel::Ok,
        "Monotonic clock online"
    );
}

void tsc() {
    const char* error =
        x86_64::tsc::initialise();

    const auto& info =
        x86_64::tsc::information();

    KLog(
        LogLevel::Info,
        "TSC: %s; invariant: %s; RDTSCP: %s",
        info.present ? "present" : "absent",
        info.invariant ? "yes" : "no",
        info.rdtscp ? "yes" : "no"
    );

    KLog(
        LogLevel::Info,
        "TSC deadline: %s; ARAT: %s",
        info.deadline ? "yes" : "no",
        info.lapic_always_running ? "yes" : "no"
    );

    if (info.advertised_hz) {
        KLog(
            LogLevel::Info,
            "TSC advertised frequency: %llu Hz",
            static_cast<unsigned long long>(
                info.advertised_hz
            )
        );
    } else {
        KLog(
            LogLevel::Info,
            "TSC frequency not enumerated"
        );
    }

    if (info.measured_hz) {
        for (uint32_t i = 0;
             i < x86_64::tsc::SAMPLE_COUNT;
             ++i) {

            KLog(
                LogLevel::Debug,
                "TSC sample %u: %llu Hz",
                i + 1,
                static_cast<unsigned long long>(
                    info.samples_hz[i]
                )
            );
        }

        KLog(
            LogLevel::Info,
            "TSC calibration spread: %llu ppm",
            static_cast<unsigned long long>(
                info.spread_ppm
            )
        );
    }

    if (error) {
        KLog(
            LogLevel::Warn,
            "TSC initialisation: %s",
            error
        );

        return;
    }

    KLog(
        LogLevel::Ok,
        "TSC calibrated: %llu Hz",
        static_cast<unsigned long long>(
            info.measured_hz
        )
    );

    if (info.bsp_candidate) {
        KLog(
            LogLevel::Ok,
            "TSC accepted as BSP clocksource candidate"
        );
    } else {
        KLog(
            LogLevel::Warn,
            "TSC not invariant; retaining HPET as reference"
        );
    }
}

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

    if (!x86_64::interrupts::self_test()) {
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

void resources(const boot::BootSnapshot& snapshot) {
    boot::Module module {};
    if (!boot::find_module(snapshot, 1, module)) {
        panic("Required initrd missing", PanicCode::InitrdInitialisation);
    }
    KLog(LogLevel::Debug, "Initrd: physical=%016llx virtual=%016llx size=%llu",
         static_cast<unsigned long long>(module.physical_start),
         static_cast<unsigned long long>(module.virtual_start),
         static_cast<unsigned long long>(module.size));

    if (!::initrd::mount(reinterpret_cast<const void*>(module.virtual_start),
                         module.size)) {
        panic("Failed to mount initrd", PanicCode::InitrdInitialisation);
    }
    KLog(LogLevel::Ok, "Initrd mounted");

    ::initrd::File font {};
    if (!::initrd::find("fonts/font.psf", font)) {
        panic("Font missing from initrd", PanicCode::InitrdInitialisation);
    }
    KLog(LogLevel::Debug, "Font at %p (%zu bytes)",
         const_cast<void*>(static_cast<const void*>(font.data)), font.size);
    if (!graphics::font::load(font.data, font.size)) {
        panic("Failed to load PSF font", PanicCode::InitrdInitialisation);
    }
    KLog(LogLevel::Ok, "PSF font loaded (%ux%u)",
         graphics::font::width(), graphics::font::height());

    if constexpr (config::RUN_SELF_TESTS) {
        selftest::initrd();
    }
}

void display(const boot::BootSnapshot& snapshot) {
    if (!snapshot.framebuffer.payload) {
        KLog(LogLevel::Warn, "No framebuffer; continuing headless");
        return;
    }

    boot::FramebufferInfo fb {};
    if (!boot::decode_framebuffer(snapshot.framebuffer.payload,
                                  snapshot.framebuffer.length, fb) ||
        !graphics::init(fb)) {
        panic("Framebuffer initialisation failed", PanicCode::Unspecified);
    }
    KLog(LogLevel::Ok, "Framebuffer initialised (%ux%u, pitch %u)",
         fb.width, fb.height, fb.pitch);
    KLog(LogLevel::Debug, "Framebuffer virtual base: %016llx",
         static_cast<unsigned long long>(fb.virtual_base));

    if constexpr (config::RUN_GRAPHICS_DEMO) {
        selftest::graphics_demo();
    }

    const uint32_t bar_height =
		graphics::statusbar::preferred_height();

	if (!graphics::console::init(bar_height)) {
        KLog(LogLevel::Warn, "Console unavailable; continuing serial-only");
        return;
    }
	if (bar_height &&
		!graphics::statusbar::initialise()) {

		KLog(
			LogLevel::Warn,
			"Status bar unavailable"
		);
	}
    KLog(LogLevel::Ok, "Framebuffer console online (%ux%u cells)",
         graphics::console::columns(), graphics::console::rows());
}

static uint64_t map_controller(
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

void timers(const boot::BootSnapshot& snapshot) {
    x86_64::hpet::Descriptor descriptor {};

    const char* error = x86_64::hpet::discover(
        snapshot.paging.payload[28],
        descriptor
    );

    if (error) {
        KLog(
            LogLevel::Warn,
            "HPET discovery: %s",
            error
        );

        return;
    }

    const uint64_t mapped = map_controller(
        snapshot,
        "HPET",
        descriptor.physical_base
    );

    x86_64::hpet::Info info {};

    error = x86_64::hpet::start(mapped, info);

    if (error) {
        KLog(
            LogLevel::Warn,
            "HPET initialisation: %s",
            error
        );

        return;
    }

    if ((descriptor.block_id & ~(1u << 14))
        != (info.hardware_id & ~(1u << 14))) {
        KLog(
            LogLevel::Warn,
            "HPET firmware/hardware ID mismatch"
        );
    }

    KLog(
        LogLevel::Info,
        "HPET %u: ID=%08x, %u comparators",
        static_cast<unsigned>(descriptor.number),
        info.hardware_id,
        info.timer_count
    );

    KLog(
        LogLevel::Info,
        "HPET counter: %u-bit; period=%u fs",
        info.counter_64bit ? 64u : 32u,
        info.period_fs
    );

    KLog(
        LogLevel::Info,
        "HPET frequency: %llu Hz",
        static_cast<unsigned long long>(
            info.frequency_hz
        )
    );

    KLog(
        LogLevel::Ok,
        "HPET main counter running"
    );

    KLog(
        LogLevel::Ok,
        "HPET comparator interrupts disabled"
    );

	x86_64::apic::TimerCalibration calibration {};

	const char* lapic_error =
		x86_64::apic::calibrate_timer(calibration);

	if (calibration.frequency_hz) {
		for (uint32_t i = 0;
			i < x86_64::apic::CALIBRATION_SAMPLES;
			++i) {

			KLog(
				LogLevel::Debug,
				"LAPIC timer sample %u: %llu Hz",
				i + 1,
				static_cast<unsigned long long>(
					calibration.samples_hz[i]
				)
			);
		}

		KLog(
			LogLevel::Info,
			"LAPIC calibration spread: %llu ppm",
			static_cast<unsigned long long>(
				calibration.spread_ppm
			)
		);
	}

	if (lapic_error) {
		KLog(
			LogLevel::Warn,
			"LAPIC timer calibration: %s",
			lapic_error
		);

		return;
	}

	KLog(
		LogLevel::Ok,
		"LAPIC timer calibrated: %llu Hz (divide 16)",
		static_cast<unsigned long long>(
			calibration.frequency_hz
		)
	);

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
			"int $0xFF"
			:
			:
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

void smp_paging() {
    if (!x86_64::smp::trampoline_page()) {
        return;
    }

    if (const char* error =
            x86_64::smp::prepare_paging()) {

        KLog(
            LogLevel::Warn,
            "AP bootstrap paging: %s",
            error
        );

        return;
    }

    const auto* page =
        x86_64::smp::trampoline_page();

    KLog(
        LogLevel::Info,
        "Kernel CR3: %016llx",
        static_cast<unsigned long long>(
            page->kernel_cr3
        )
    );

    KLog(
        LogLevel::Info,
        "AP bootstrap CR3: %016llx",
        static_cast<unsigned long long>(
            page->bootstrap_cr3
        )
    );

    KLog(
        LogLevel::Ok,
        "AP bootstrap identity mapping verified"
    );

    KLog(
		LogLevel::Ok,
		"AP startup parameters verified at offset 0x%x",
		page->parameter_offset
	);

	KLog(
		LogLevel::Ok,
		"Permanent AP contexts prepared: %u",
		x86_64::smp::count() - 1
	);

	KLog(
		LogLevel::Info,
		"CPU 1 handoff prepared"
	);
}

void smp_startup() {
    namespace smp = x86_64::smp;

    const uint32_t total = smp::count();

    if (total < 2) {
        return;
    }

    const auto* page = smp::trampoline_page();

    if (!page || !page->parameters_ready) {
        KLog(
            LogLevel::Warn,
            "SMP startup skipped: trampoline not ready"
        );

        return;
    }

    uint32_t online = 1;

    for (uint32_t i = 1; i < total; ++i) {
        const auto* cpu = smp::processor_at(i);

        KLog(
            LogLevel::Info,
            "Starting CPU %u (APIC ID=%u)",
            i,
            cpu->apic_id
        );

        smp::StartupReport report {};

        const char* error = smp::start_ap(
            i,
            report
        );

        KLog(
            LogLevel::Debug,
            "  SIPIs=%u, marker=0x%08x (%s), stage=%s",
            report.sipis,
            report.marker,
            smp::marker_name(report.marker),
            smp::stage_name(report.stage)
        );

        if (report.observed_id != UINT32_MAX) {
            KLog(
                LogLevel::Debug,
                "  Observed APIC ID=%u",
                report.observed_id
            );
        }

		if (report.stage == smp::ApStage::Parked ||
			report.stage == smp::ApStage::Failed) {

			KLog(
				LogLevel::Debug,
				"  Per-CPU GS: %s",
				report.gs_verified
					? "verified"
					: "FAILED"
			);

			if constexpr (config::RUN_SELF_TESTS) {
				KLog(
					LogLevel::Debug,
					"  Cross-CPU try-lock: %s",
					report.lock_probe_ok
						? "PASSED"
						: "FAILED"
				);
			}
		}

        if (error) {
            KLog(
                LogLevel::Warn,
                "CPU %u startup failed: %s",
                i,
                error
            );

            KLog(
                LogLevel::Warn,
                "Stopping AP startup; trampoline retained"
            );

            break;
        }

		if constexpr (config::RUN_SELF_TESTS) {
			KLog(
				LogLevel::Ok,
				"  Cross-CPU allocator probe PASSED"
			);
		}

        ++online;

        KLog(
            LogLevel::Ok,
            "CPU %u online (parked)",
            i
        );
    }

    KLog(
        online == total
            ? LogLevel::Ok
            : LogLevel::Warn,
        "SMP bringup complete: %u/%u CPUs online",
        online,
        total
    );
}

void acpi_tables(const boot::BootSnapshot& snapshot) {
    const char* error =
        ::acpi::initialise(snapshot);

    if (error) {
        KLog(LogLevel::Warn, "ACPI: %s", error);

        return;
    }

    const auto& root = ::acpi::root();

    char root_signature[5] {};

    for (unsigned i = 0; i < 4; ++i) {
        root_signature[i] = root.bytes[i];
    }

    KLog(
        LogLevel::Ok,
        "ACPI %s accepted at %016llx",
        root_signature,
        static_cast<unsigned long long>(root.physical)
    );

    uint32_t valid = 0;

    for (uint32_t i = 0;
         i < ::acpi::table_count();
         ++i) {

        ::acpi::Table table {};

        if (!::acpi::table_at(i, table)) {
            KLog(
                LogLevel::Warn,
                "ACPI table entry %u rejected",
                i
            );

            continue;
        }

        char signature[5] {};

        for (unsigned j = 0; j < 4; ++j) {
            const uint8_t c = table.bytes[j];

            signature[j] =
                c >= 32 && c <= 126 ? char(c) : '?';
        }

        KLog(
            LogLevel::Info,
            "ACPI %s: %016llx, %u bytes, rev %u",
            signature,
            static_cast<unsigned long long>(
                table.physical
            ),
            table.length,
            static_cast<unsigned>(table.bytes[8])
        );

        ++valid;
    }

    KLog(
        valid == ::acpi::table_count()
            ? LogLevel::Ok
            : LogLevel::Warn,
        "ACPI tables: %u/%u validated",
        valid,
        ::acpi::table_count()
    );
}

void timer_interrupts() {
    namespace apic = x86_64::apic;

    KLog(
        LogLevel::Debug,
        "Testing LAPIC hardware interrupt delivery"
    );

    if (const char* error =
            apic::test_timer_interrupt()) {
        kernel::panic(error);
    }

    KLog(
        LogLevel::Ok,
        "LAPIC hardware interrupt delivery PASSED"
    );

    KLog(
        LogLevel::Ok,
        "LAPIC interrupt acknowledgement verified"
    );

	if constexpr (config::RUN_SELF_TESTS) {
		selftest::spinlocks();
	}

    constexpr uint32_t frequency = 100;

    if (const char* error =
            apic::start_periodic_timer(frequency)) {
        kernel::panic(error);
    }

    KLog(
        LogLevel::Ok,
        "Periodic LAPIC timer armed (%u Hz)",
        frequency
    );
}

void rtc() {
    if constexpr (config::RUN_SELF_TESTS) {
        if (!x86_64::rtc::self_test()) {
            panic("RTC decoder self-test failed");
        }

        KLog(
            LogLevel::Ok,
            "RTC decoder self-test PASSED"
        );
		if (!time::wallclock::self_test()) {
			panic("Wall-clock self-test failed");
		}

		KLog(
			LogLevel::Ok,
			"Wall-clock conversion self-test PASSED"
		);
    }

	

    x86_64::rtc::Reading reading {};

    if (const char* error =
            x86_64::rtc::read(reading)) {

        KLog(
            LogLevel::Warn,
            "RTC unavailable: %s",
            error
        );

        return;
    }

    const auto& dt = reading.date;

    KLog(
        LogLevel::Ok,
        "CMOS RTC initialised"
    );

    KLog(
        LogLevel::Info,
        "RTC date/time: %04u-%02u-%02u "
        "%02u:%02u:%02u",

        unsigned(dt.year),
        unsigned(dt.month),
        unsigned(dt.day),

        unsigned(dt.hour),
        unsigned(dt.minute),
        unsigned(dt.second)
    );

    KLog(
        LogLevel::Info,
        "RTC format: %s, %s",

        reading.binary_mode
            ? "Binary"
            : "BCD",

        reading.hour_24
            ? "24-hour"
            : "12-hour"
    );

    if (reading.century_register) {
        KLog(
            LogLevel::Info,
            "RTC century register: 0x%02x",
            unsigned(reading.century_register)
        );
    } else {
        KLog(
            LogLevel::Warn,
            "RTC century not advertised; "
            "assuming 2000-2099"
        );
    }

	if (!time::wallclock::initialise(
			reading.date,
			reading.sampled_ns
		)) {

		KLog(
			LogLevel::Warn,
			"Wall clock unavailable"
		);

		return;
	}

	KLog(
		LogLevel::Ok,
		"Wall clock initialised from RTC"
	);

	

}

}
