#include "access.hpp"
#include <arch/x86_64/cpu/registers.hpp>
#include <arch/x86_64/interrupts/vectors.hpp>

namespace x86_64::apic {

    using namespace detail;

	static constexpr uint32_t REG_ICR_LOW  = 0x300;
	static constexpr uint32_t REG_ICR_HIGH = 0x310;

	static constexpr uint32_t ICR_PENDING = 1u << 12;
	static constexpr uint32_t ICR_ASSERT  = 1u << 14;

	static constexpr uint32_t ICR_INIT    = 5u << 8;
	static constexpr uint32_t ICR_STARTUP = 6u << 8;

    // No timekeeping or locking here: panic can interrupt either.
    static bool wait_icr_idle() {
        for (uint32_t i = 0; i < 1'000'000; ++i) {
            if (!(read(REG_ICR_LOW) & ICR_PENDING)) {
                return true;
            }

            asm volatile("pause" ::: "memory");
        }

        return false;
    }

	static const char* send_physical_ipi(
		uint32_t destination,
		uint32_t command
	) {
		const auto& access = access_state();
		const uint64_t base = read_msr(APIC_BASE_MSR);

	if (!interrupts_disabled() ||
		!(base & APIC_ENABLE) ||
		access.mode == Mode::Disabled ||
		((base & X2APIC_ENABLE) != 0) !=
			(access.mode == Mode::X2Apic)) {
			return "IPI requires LAPIC with IF clear";
		}

        if (access.mode == Mode::XApic &&
            (!access.mmio_base ||
             (base & BASE_MASK) != access.physical_base)) {

            return "IPI requires valid xAPIC mapping";
        }

		if (!(read(REG_SVR) & (1u << 8))) {
			return "Local APIC is not software enabled";
		}

		const uint32_t raw_id = read(REG_ID);

		const uint32_t self_id =
			access.mode == Mode::X2Apic
				? raw_id
				: raw_id >> 24;

		// Reject self-delivery and broadcast destinations.
		if (destination == self_id ||
			destination == UINT32_MAX ||
			(access.mode == Mode::XApic &&
				destination >= 0xFF)) {

			return "Invalid physical APIC destination";
		}

		if (access.mode == Mode::X2Apic) {
			asm volatile(
				"mfence; lfence"
				::: "memory"
			);

			write_msr(
				0x830,
				(uint64_t(destination) << 32) | command
			);

			return nullptr;
		}

		if (!wait_icr_idle()) {
			return "LAPIC ICR busy before send";
		}

		asm volatile("mfence" ::: "memory");

		write(REG_ICR_HIGH, destination << 24);
		write(REG_ICR_LOW, command);

		if (!wait_icr_idle()) {
			return "LAPIC ICR delivery timed out";
		}

		return nullptr;
	}

	static const char* send_boot_ipi(
		uint32_t destination,
		uint32_t command
	) {
		if (!(read_msr(APIC_BASE_MSR) & BSP)) {
			return "AP startup IPI requires BSP";
		}

		return send_physical_ipi(
			destination,
			command
		);
	}

	const char* send_init(uint32_t destination) {
		return send_boot_ipi(
			destination,
			ICR_ASSERT | ICR_INIT
		);
	}

	const char* send_startup(
		uint32_t destination,
		uint8_t vector
	) {
		if (!vector || vector >= 0xA0) {
			return "Invalid SIPI vector";
		}

		return send_boot_ipi(
			destination,
			ICR_ASSERT | ICR_STARTUP | vector
		);
	}

	const char* send_fixed(
		uint32_t destination,
		uint8_t vector
	) {
		if (vector < vectors::EXCEPTION_LIMIT ||
			vector >= vectors::LAPIC_ERROR) {
			return "Invalid fixed IPI vector";
		}

		return send_physical_ipi(
			destination,
			ICR_ASSERT | uint32_t(vector)
		);
	}

    const char* send_nmi(uint32_t destination) {
        return send_physical_ipi(
            destination,
            ICR_ASSERT | DELIVERY_NMI
        );
    }

}
