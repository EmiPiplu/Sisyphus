#include "access.hpp"
#include <arch/x86_64/cpu/registers.hpp>

namespace x86_64::apic::detail {

    static constinit AccessState current {
        Mode::Disabled, 0, 0
    };

    void record_access(
        Mode mode,
        uint64_t mmio_base,
        uint64_t physical_base
    ) {
        current = {mode, mmio_base, physical_base};
    }

    const AccessState& access_state() {
        return current;
    }

	uint32_t read_register(
		Mode mode,
		uint64_t base,
		uint32_t offset
	) {
		if (mode == Mode::X2Apic) {
			return static_cast<uint32_t>(
				read_msr(0x800 + (offset >> 4))
			);
		}

		return *reinterpret_cast<volatile uint32_t*>(
			base + offset
		);
	}

	static void write_register(
		Mode mode,
		uint64_t base,
		uint32_t offset,
		uint32_t value
	) {
		if (mode == Mode::X2Apic) {
			write_msr(
				0x800 + (offset >> 4),
				value
			);

			return;
		}

		*reinterpret_cast<volatile uint32_t*>(
			base + offset
		) = value;
	}

	uint32_t read(uint32_t reg) {
		return read_register(
			current.mode,
			current.mmio_base,
			reg
		);
	}

	void write(
		uint32_t reg,
		uint32_t value
	) {
		write_register(
			current.mode,
			current.mmio_base,
			reg,
			value
		);
	}

	bool interrupts_disabled() {
		uint64_t flags;

		asm volatile(
			"pushfq\n\t"
			"popq %0"
			: "=r"(flags)
			:
			: "memory"
		);

		return (flags & (1ull << 9)) == 0;
	}

}

namespace x86_64::apic {

    using namespace detail;

	bool end_of_interrupt() {
		if (current.mode == Mode::Disabled) {
			return false;
		}

		write_register(
			current.mode,
			current.mmio_base,
			REG_EOI,
			0
		);

		return true;
	}

	bool in_service(uint8_t vector) {
		const uint32_t offset =
			REG_ISR + (vector / 32) * 16;

		const uint32_t bit =
			1u << (vector % 32);

		return (read(offset) & bit) != 0;
	}

}
