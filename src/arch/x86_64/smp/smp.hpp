#pragma once

#include <stdint.h>
#include <arch/x86_64/interrupts/apic.hpp>

namespace boot {
    struct InterruptTopology;
    struct BootSnapshot;
}

namespace x86_64::apic {
    struct Info;
}

namespace x86_64::smp {

	


	const char* marker_name(uint32_t marker);

    inline constexpr uint32_t MAX_PROCESSORS = 1024;

    enum class State : uint8_t {
        Offline,
        Online
    };

    struct Processor {
        uint32_t apic_id;
        uint32_t acpi_uid;
        State state;
    };

    // Call once, on the BSP, with a validated topology.
    const char* discover(
        const boot::InterruptTopology& topology,
        const apic::Info& local
    );

    uint32_t count();

    // Index zero is always the BSP.
    const Processor* processor_at(uint32_t index);

	struct TrampolinePage {
		uint64_t physical;
		uint64_t virtual_address;

		uint32_t image_size;
		uint32_t marker_offset;
		uint32_t parameter_offset;

		uint64_t bootstrap_cr3 = 0;
		uint64_t kernel_cr3 = 0;

		bool parameters_ready = false;
	};

	const char* prepare_paging();

	enum class ApStage : uint32_t {
		NotPrepared,
		Prepared,
		Entered, // Permanent environment active.
		Parked,
		Failed
	};

	// BSP only. The trampoline must not be reused
	// until the previous AP has parked.
	const char* prepare_ap(uint32_t index);

	ApStage ap_stage(uint32_t index);

	const char* prepare_trampoline(
		const boot::BootSnapshot& snapshot
	);

	const TrampolinePage* trampoline_page();

	enum VerificationFailure : uint32_t {
		VERIFY_APIC_ID   = 1u << 0,
		VERIFY_CR3       = 1u << 1,
		VERIFY_GDTR      = 1u << 2,
		VERIFY_IDTR      = 1u << 3,
		VERIFY_SEGMENTS  = 1u << 4,
		VERIFY_TR        = 1u << 5,
		VERIFY_TSS_BUSY  = 1u << 6,
		VERIFY_GS        = 1u << 7,
		VERIFY_LOCK      = 1u << 8,
		VERIFY_STACK     = 1u << 9
	};

	struct VerificationReport {
		uint32_t failures = 0;

		uint16_t cs = 0;
		uint16_t ds = 0;
		uint16_t es = 0;
		uint16_t ss = 0;
		uint16_t tr = 0;

		uint8_t tss_access = 0;

		uint64_t cr3 = 0;
		uint64_t rsp = 0;

		apic::LvtFailure lvt {};

	};

	struct StartupReport {
		ApStage stage = ApStage::NotPrepared;

		uint32_t marker = 0;
		uint32_t observed_id = UINT32_MAX;
		uint32_t sipis = 0;
		bool gs_verified = false;
		bool lock_probe_ok = false;
		bool memory_probe_ok = false;
		VerificationReport verification {};
		const char* error = nullptr;
	};

	const char* start_all(
		StartupReport* reports,
		uint32_t capacity
	);

	const char* stage_name(ApStage stage);


}