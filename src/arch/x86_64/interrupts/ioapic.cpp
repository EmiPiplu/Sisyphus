#include "ioapic.hpp"

namespace x86_64::ioapic {

    static constexpr uint32_t IOREGSEL = 0x00;
    static constexpr uint32_t IOWIN    = 0x10;

    static constexpr uint8_t REG_ID          = 0x00;
    static constexpr uint8_t REG_VERSION     = 0x01;
    static constexpr uint8_t REG_REDIRECTION = 0x10;

    static constexpr uint32_t MAX_CONTROLLERS = 32;

    static Controller controllers[MAX_CONTROLLERS] {};

    static uint32_t used = 0;

	static bool interrupts_disabled() {
		uint64_t flags;

		asm volatile(
			"pushfq; pop %0"
			: "=r"(flags)
			:
			: "memory"
		);

		return !(flags & (1ull << 9));
	}

	static uint32_t read_register(
		uint64_t base,
		uint8_t reg
	) {
		auto* select =
			reinterpret_cast<volatile uint32_t*>(
				base + IOREGSEL
			);

		auto* window =
			reinterpret_cast<volatile uint32_t*>(
				base + IOWIN
			);

		*select = reg;

		return *window;
	}

	static void write_register(
		uint64_t base,
		uint8_t reg,
		uint32_t value
	) {
		auto* select =
			reinterpret_cast<volatile uint32_t*>(
				base + IOREGSEL
			);

		auto* window =
			reinterpret_cast<volatile uint32_t*>(
				base + IOWIN
			);

		*select = reg;

		*window = value;
	}

	RouteKind classify_route(uint64_t raw) {
		// Unfamiliar extended destination or
		// interrupt-remapping fields.
		if (raw & 0x00FFFFFF00000000ull) {
			return RouteKind::Extended;
		}

		const uint32_t delivery =
			(raw >> 8) & 7;

		if (delivery == 4) {
			return RouteKind::Nmi;
		}

		if (delivery == 2) {
			return RouteKind::Smi;
		}

		return RouteKind::Ordinary;
	}

	const char* mask_ordinary(MaskReport& out) {
		out = {};

		if (!interrupts_disabled()) {
			return "I/O APIC masking requires interrupts disabled";
		}

		constexpr uint32_t MASK = 1u << 16;

		for (uint32_t i = 0; i < count(); ++i) {
			const auto& controller = *get(i);

			for (uint32_t pin = 0;
				pin < controller.input_count;
				++pin) {

				uint64_t raw = 0;

				if (!read_route(controller, pin, raw)) {
					return "Failed to read I/O APIC route";
				}

				if (raw & MASK) {
					++out.already_masked;
					continue;
				}

				const auto kind = classify_route(raw);

				if (kind == RouteKind::Extended) {
					return "Active extended I/O APIC route unsupported";
				}

				if (kind == RouteKind::Nmi ||
					kind == RouteKind::Smi) {

					++out.preserved;
					continue;
				}

				const uint8_t index =
					REG_REDIRECTION + 2 * pin;

				const uint32_t low = read_register(
					controller.virtual_base,
					index
				);

				write_register(
					controller.virtual_base,
					index,
					low | MASK
				);

				if (!(read_register(
					controller.virtual_base,
					index
				) & MASK)) {

					return "I/O APIC mask readback failed";
				}

				++out.newly_masked;
			}
		}

		return nullptr;
	}

	const char* probe(
		uint64_t physical,
		uint64_t mapped,
		uint32_t firmware_id,
		uint32_t gsi_base,
		const Controller*& out
	) {
		out = nullptr;

		if (!interrupts_disabled()) {
			return "I/O APIC probe requires interrupts disabled";
		}

		if (!physical || !mapped ||
			((physical | mapped) & 0xFFF) ||
			firmware_id > 0xFF) {

			return "Invalid I/O APIC descriptor";
		}

		if (used >= MAX_CONTROLLERS) {
			return "I/O APIC registry full";
		}

		Controller c {};

		c.physical_base = physical;
		c.virtual_base = mapped;
		c.firmware_id = firmware_id;
		c.gsi_base = gsi_base;

		c.version_register =
			read_register(mapped, REG_VERSION);

		c.id_register =
			read_register(mapped, REG_ID);

		if (c.version() == 0 ||
			c.version() == 0xFF ||
			c.id_register == UINT32_MAX) {

			return "Invalid I/O APIC identification registers";
		}

		c.input_count =
			((c.version_register >> 16) & 0xFF) + 1;

		if (c.input_count > 120) {
			return "I/O APIC redirection table exceeds register window";
		}

		const uint64_t end =
			uint64_t(gsi_base) + c.input_count;

		if (end > (1ull << 32)) {
			return "I/O APIC GSI range overflow";
		}

		for (uint32_t i = 0; i < used; ++i) {
			const Controller& other =
				controllers[i];

			if (other.physical_base == physical ||
				other.virtual_base == mapped ||
				other.firmware_id == firmware_id) {

				return "Duplicate I/O APIC descriptor";
			}

			const uint64_t other_end =
				uint64_t(other.gsi_base)
				+ other.input_count;

			if (uint64_t(gsi_base) < other_end &&
				uint64_t(other.gsi_base) < end) {

				return "Overlapping I/O APIC GSI ranges";
			}
		}

		controllers[used] = c;

		out = &controllers[used];

		++used;

		return nullptr;
	}

	uint32_t count() {
		return used;
	}

	const Controller* get(uint32_t index) {
		return index < used
			? &controllers[index]
			: nullptr;
	}

	const Controller* find_gsi(
		uint32_t gsi,
		uint32_t& pin
	) {
		for (uint32_t i = 0; i < used; ++i) {
			const Controller& c =
				controllers[i];

			if (gsi >= c.gsi_base &&
				gsi - c.gsi_base < c.input_count) {

				pin = gsi - c.gsi_base;

				return &c;
			}
		}

		return nullptr;
	}

	bool read_route(
		const Controller& controller,
		uint32_t pin,
		uint64_t& raw
	) {
		if (!interrupts_disabled() ||
			pin >= controller.input_count ||
			pin >= 120) {

			return false;
		}

		const uint8_t index =
			REG_REDIRECTION + 2 * pin;

		const uint32_t low = read_register(
			controller.virtual_base,
			index
		);

		const uint32_t high = read_register(
			controller.virtual_base,
			index + 1
		);

		raw = (uint64_t(high) << 32) | low;

		return true;
	}

}