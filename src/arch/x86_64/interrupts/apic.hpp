#pragma once

#include <stdint.h>

namespace boot {
    struct InterruptTopology;
}

namespace x86_64::apic {


    enum class Mode : uint8_t {
        Disabled,
        XApic,
        X2Apic
    };

    struct Info {
        Mode mode;

        bool x2apic_supported;
        bool bsp;
        bool software_enabled;

        uint64_t base_msr;
        uint64_t physical_base;

        uint32_t id;
        uint32_t version;
        uint32_t lvt_count;
    };

    // nullptr on success; an error message otherwise.
    const char* probe(
        uint64_t firmware_base,
        uint64_t mapped_base,
        Info& out
    );

    bool end_of_interrupt();

	struct Configuration {
		uint32_t acpi_uid;

		uint32_t masked_lvt_count;
		uint32_t preserved_lvt_count;

		uint32_t expected_nmi_lints;
		uint32_t active_nmi_lints;

		uint32_t lint[2];

		bool pending;
		bool in_service;
	};

	const char* configure(
		const Info& info,
		const boot::InterruptTopology& topology,
		Configuration& out
	);

	uint64_t spurious_interrupt_count();

	inline constexpr uint32_t CALIBRATION_SAMPLES = 5;

	struct TimerCalibration {
		uint64_t samples_hz[CALIBRATION_SAMPLES];

		uint64_t frequency_hz;
		uint64_t spread_ppm;
	};

	const char* calibrate_timer(
		TimerCalibration& out
	);

	uint64_t timer_frequency_hz();

	const char* test_timer_interrupt();

	const char* start_periodic_timer(uint32_t frequency);

	uint64_t timer_interrupt_count();

	bool timer_always_running();

	// Initial hardware APIC ID of the executing CPU.
	uint32_t initial_id();

	// BSP only, with interrupts disabled.
	const char* send_init(uint32_t destination);

	const char* send_startup(
		uint32_t destination,
		uint8_t vector
	);

	struct LvtFailure {
		uint32_t reg = 0;
		uint32_t before = 0;
		uint32_t requested = 0;
		uint32_t readback = 0;
		uint32_t verify_mask = 0;
		uint32_t svr = 0;
	};

	// Execute on the AP itself with interrupts disabled.
	const char* configure_ap(
		uint32_t expected_id,
		LvtFailure* failure = nullptr
	);

	// Check the executing processor's ISR.
	bool in_service(uint8_t vector);

	// Emergency NMI: no clocksource or lock dependency.
	const char* send_nmi(uint32_t destination);

	// Fixed IPIs may be sent by any configured CPU.
	const char* send_fixed(
		uint32_t destination,
		uint8_t vector
	);

}