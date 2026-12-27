#include "irq_routing.hpp"
#include "ioapic.hpp"

#include <boot/sentinel/interrupt_topology.hpp>
#include <boot/sentinel/boot_protocol.hpp>

namespace x86_64::irq_routing {

    const char* resolve_isa(
        const boot::InterruptTopology& topology,
        uint8_t irq,
        LegacyRoute& out
    ) {
        out = {};

        if (irq >= 16) {
            return "Invalid ISA IRQ";
        }

        out.gsi = irq;

        uint16_t flags = 0;
        for (uint32_t i = 0;
             i < topology.override_count;
             ++i) {

            const auto* record =
                topology.overrides + size_t(i) * 8;

            if (record[6] == 0 &&
                record[7] == irq) {

                out.gsi = boot::read_u32(record);

                flags = boot::read_u16(record + 4);

                out.overridden = true;

                break;
            }
        }

        const unsigned polarity = flags & 3;

        const unsigned trigger =
            (flags >> 2) & 3;

        if ((flags & ~0xFu) ||
            polarity == 2 ||
            trigger == 2) {

            return "Invalid interrupt override flags";
        }

        out.active_low = polarity == 3;

        out.level_triggered = trigger == 3;
        for (uint32_t i = 0;
             i < topology.override_count;
             ++i) {

            const auto* record =
                topology.overrides + size_t(i) * 8;

            if (record[6] == 0 &&
                record[7] != irq &&
                boot::read_u32(record) == out.gsi) {

                return out.overridden
                    ? "Multiple overrides target the same GSI"
                    : "Default IRQ displaced by override";
            }
        }

        if (irq == 2 &&
            !out.overridden &&
            topology.legacy_pic_present()) {

            return "Reserved legacy PIC cascade IRQ";
        }
        for (uint32_t i = 0;
             i < topology.nmi_count;
             ++i) {

            const auto* record =
                topology.nmis + size_t(i) * 16;

            if (record[11] == 1 &&
                boot::read_u32(record + 4) == out.gsi) {

                return "GSI reserved for platform NMI";
            }
        }
        uint32_t pin = 0;

        const auto* controller =
            ioapic::find_gsi(
                out.gsi,
                pin
            );

        if (!controller) {
            return "GSI not covered by an I/O APIC";
        }

        uint64_t raw = 0;

        if (!ioapic::read_route(
            *controller,
            pin,
            raw
        )) {
            return "Failed to inspect inherited GSI route";
        }

        if (ioapic::classify_route(raw) !=
            ioapic::RouteKind::Ordinary) {

            return "GSI uses a protected or extended route";
        }

        out.controller = controller;

        out.pin = pin;

        return nullptr;
    }

	static LegacyRoute isa_routes[16] {};

	static const char* isa_errors[16] {};

	static bool isa_ready = false;

	void initialise_isa(
		const boot::InterruptTopology& topology
	) {
		if (isa_ready) {
			return;
		}

		for (uint8_t irq = 0; irq < 16; ++irq) {
			isa_errors[irq] = resolve_isa(
				topology,
				irq,
				isa_routes[irq]
			);
		}

		isa_ready = true;
	}

	const char* isa_route(
		uint8_t irq,
		LegacyRoute& out
	) {
		out = {};

		if (!isa_ready) {
			return "ISA routing not initialised";
		}

		if (irq >= 16) {
			return "Invalid ISA IRQ";
		}

		if (isa_errors[irq]) {
			return isa_errors[irq];
		}

		out = isa_routes[irq];

		return nullptr;
	}

}