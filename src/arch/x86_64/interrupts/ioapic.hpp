#pragma once

#include <stdint.h>

namespace x86_64::ioapic {

    struct Controller {
        uint64_t physical_base;
        uint64_t virtual_base;

        uint32_t firmware_id;
        uint32_t id_register;
        uint32_t version_register;

        uint32_t gsi_base;
        uint32_t input_count;

        uint32_t hardware_id() const {
            return id_register >> 24;
        }

        uint32_t version() const {
            return version_register & 0xFF;
        }

        uint32_t gsi_last() const {
            return gsi_base + (input_count - 1);
        }
    };

    const char* probe(
        uint64_t physical,
        uint64_t mapped,
        uint32_t firmware_id,
        uint32_t gsi_base,
        const Controller*& out
    );

    uint32_t count();

    const Controller* get(uint32_t index);

    const Controller* find_gsi(
        uint32_t gsi,
        uint32_t& pin
    );

    bool read_route(
        const Controller& controller,
        uint32_t pin,
        uint64_t& raw
    );

	enum class RouteKind : uint8_t {
		Ordinary,
		Nmi,
		Smi,
		Extended
	};

	struct MaskReport {
		uint32_t already_masked;
		uint32_t newly_masked;
		uint32_t preserved;
	};

	RouteKind classify_route(uint64_t raw);

	const char* mask_ordinary(MaskReport& out);

	// BSP only, IF clear.
	//
	// Claim a conventional physical-destination fixed
	// interrupt route, leaving it masked.
	const char* configure_fixed_masked(
		uint32_t gsi,
		uint8_t vector,
		uint32_t destination,
		bool active_low,
		bool level_triggered
	);

	// BSP only, IF clear.
	//
	// Only operates on claimed fixed routes.
	const char* set_fixed_mask(
		uint32_t gsi,
		bool masked
	);

}