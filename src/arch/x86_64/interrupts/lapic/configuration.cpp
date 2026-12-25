#include "access.hpp"
#include <arch/x86_64/cpu/registers.hpp>
#include <arch/x86_64/interrupts/interrupts.hpp>
#include <arch/x86_64/interrupts/vectors.hpp>
#include <boot/sentinel/interrupt_topology.hpp>
#include <boot/sentinel/boot_protocol.hpp>

namespace x86_64::apic {

    using namespace detail;

	static uint64_t spurious_count = 0;

	static void spurious_handler(
		const ExceptionFrame&
	) {
		__atomic_fetch_add(
			&spurious_count,
			1,
			__ATOMIC_RELAXED
		);
	}

	uint64_t spurious_interrupt_count() {
		return __atomic_load_n(
			&spurious_count,
			__ATOMIC_RELAXED
		);
	}

	static bool resolve_nmi_lints(
		const boot::InterruptTopology& topology,
		uint32_t id,
		Configuration& out
	) {
		bool found = false;

		for (uint32_t i = 0;
			i < topology.processor_count;
			++i) {

			const auto* p =
				topology.processors + size_t(i) * 16;

			if (boot::read_u32(p) == id &&
				(boot::read_u32(p + 8) & 1)) {

				out.acpi_uid =
					boot::read_u32(p + 4);

				found = true;
				break;
			}
		}

		if (!found) {
			return false;
		}

		for (uint32_t i = 0;
			i < topology.nmi_count;
			++i) {

			const auto* n =
				topology.nmis + size_t(i) * 16;

			const uint8_t kind = n[11];

			const bool applies =
				kind == 3 ||
				(kind == 2 &&
				boot::read_u32(n) == out.acpi_uid);

			if (applies) {
				out.expected_nmi_lints |= 1u << n[10];
			}
		}

		return true;
	}

	static bool mask_lvt(
		uint32_t reg,
		uint8_t vector,
		Configuration& out,
		bool preserve_nmi = false,
		bool preserve_smi = false,
		LvtFailure* failure = nullptr
	) {
		const uint32_t old = read(reg);

		const uint32_t delivery =
			old & DELIVERY_MASK;

		if ((preserve_nmi && delivery == DELIVERY_NMI) ||
			(preserve_smi && delivery == DELIVERY_SMI)) {

			++out.preserved_lvt_count;

			return true;
		}

		// Mask the original route before replacing it.
		if (reg != REG_LVT_ERROR &&
			!(old & LVT_MASK)) {

			uint32_t writable =
				0xFF | LVT_MASK;

			if (reg == REG_LVT_TIMER) {
				writable |= 3u << 17;
			} else {
				writable |= DELIVERY_MASK;
			}

			if (reg == REG_LVT_LINT0 ||
				reg == REG_LVT_LINT1) {

				writable |=
					(1u << 13) | (1u << 15);
			}

			write(
				reg,
				(old & writable) | LVT_MASK
			);
		}

		const uint32_t value =
			LVT_MASK | vector;

		write(reg, value);

		uint32_t verify =
			LVT_MASK | 0xFF;

		if (reg == REG_LVT_TIMER) {
			verify |= 3u << 17;
		} else if (reg != REG_LVT_ERROR) {
			verify |= DELIVERY_MASK;
		}

		const uint32_t actual = read(reg);

		if ((actual & verify) != value) {
			if (failure) {
				*failure = {
					reg,
					old,
					value,
					actual,
					verify,
					read(REG_SVR)
				};
			}

			return false;
		}

		++out.masked_lvt_count;

		return true;
	}

	const char* configure(
		const Info& info,
		const boot::InterruptTopology& topology,
		Configuration& out
	) {
		out = {};

		const auto& access = access_state();

		uint64_t flags;

		asm volatile(
			"pushfq; pop %0"
			: "=r"(flags)
			:
			: "memory"
		);

		if (flags & (1ull << 9)) {
			return "APIC configuration requires interrupts disabled";
		}

		if (access.mode == Mode::Disabled ||
			access.mode != info.mode) {

			return "Local APIC has not been probed";
		}

		if (info.lvt_count < 4 ||
			info.lvt_count > 7) {

			return "Unsupported standard LVT count";
		}

		if (!resolve_nmi_lints(
			topology,
			info.id,
			out
		)) {
			return "Local APIC ID missing from enabled MADT processors";
		}

		if (!interrupts::install(
			vectors::LAPIC_SPURIOUS,
			spurious_handler
		)) {
			return "Failed to install APIC spurious interrupt handler";
		}
		if (!mask_lvt(
				REG_LVT_ERROR,
				vectors::LAPIC_ERROR,
				out
			) ||
			!mask_lvt(
				REG_LVT_TIMER,
				vectors::LAPIC_TIMER,
				out
			)) {

			return "Failed to mask APIC error or timer source";
		}

		write(REG_TIMER_INITIAL, 0);

		if (read(REG_TIMER_INITIAL) != 0) {
			return "Failed to stop local APIC timer";
		}
		if (info.lvt_count >= 5 &&
			!mask_lvt(
				REG_LVT_PERF,
				vectors::LAPIC_DORMANT,
				out,
				false,
				true
			)) {

			return "Failed to mask performance LVT";
		}

		if (info.lvt_count >= 6 &&
			!mask_lvt(
				REG_LVT_THERMAL,
				vectors::LAPIC_DORMANT,
				out,
				false,
				true
			)) {

			return "Failed to mask thermal LVT";
		}

		if (info.lvt_count >= 7 &&
			!mask_lvt(
				REG_LVT_CMCI,
				vectors::LAPIC_DORMANT,
				out
			)) {

			return "Failed to mask CMCI LVT";
		}

		if (!mask_lvt(
				REG_LVT_LINT0,
				vectors::LAPIC_DORMANT,
				out,
				true,
				true
			) ||
			!mask_lvt(
				REG_LVT_LINT1,
				vectors::LAPIC_DORMANT,
				out,
				true,
				true
			)) {

			return "Failed to configure local interrupt inputs";
		}
		write(REG_TPR, 0);

		write(
			REG_SVR,
			vectors::LAPIC_SPURIOUS | (1u << 8)
		);

		if ((read(REG_TPR) & 0xFF) != 0 ||
			(read(REG_SVR) & 0x11FF) !=
				(vectors::LAPIC_SPURIOUS | (1u << 8))) {

			return "Local APIC configuration readback failed";
		}
		out.lint[0] = read(REG_LVT_LINT0);
		out.lint[1] = read(REG_LVT_LINT1);

		for (unsigned i = 0; i < 2; ++i) {
			if (!(out.lint[i] & LVT_MASK) &&
				(out.lint[i] & DELIVERY_MASK)
					== DELIVERY_NMI) {

				out.active_nmi_lints |= 1u << i;
			}
		}

		for (unsigned i = 0; i < 8; ++i) {
			out.in_service |=
				read(REG_ISR + i * 16) != 0;

			out.pending |=
				read(REG_IRR + i * 16) != 0;
		}

		return nullptr;
	}

	const char* configure_ap(
		uint32_t expected_id,
		LvtFailure* failure
	) {
		if (failure) {
			*failure = {};
		}
		const auto& access = access_state();

		if (!interrupts_disabled() ||
			access.mode == Mode::Disabled) {
			return "Invalid AP LAPIC initialisation state";
		}

		uint64_t base = read_msr(APIC_BASE_MSR);

		if (base & BSP) {
			return "AP configuration called on BSP";
		}

		if (access.mode == Mode::XApic &&
			((base & X2APIC_ENABLE) ||
			(base & BASE_MASK) != access.physical_base ||
			!access.mmio_base)) {

			return "AP xAPIC mode/base mismatch";
		}

		// Enable the local APIC in xAPIC mode first,
		// if it is currently disabled.
		if (!(base & APIC_ENABLE)) {
			if (base & X2APIC_ENABLE) {
				return "Invalid APIC base state";
			}

			base |= APIC_ENABLE;

			write_msr(APIC_BASE_MSR, base);
		}

		// Match the BSP's x2APIC mode if necessary.
		if (access.mode == Mode::X2Apic &&
			!(base & X2APIC_ENABLE)) {

			if (!(cpuid(1).ecx & (1u << 21))) {
				return "AP lacks x2APIC support";
			}

			base |= X2APIC_ENABLE;

			write_msr(APIC_BASE_MSR, base);
		}

		const uint64_t expected_mode =
			APIC_ENABLE |
			(access.mode == Mode::X2Apic
				? X2APIC_ENABLE
				: 0);

		if ((read_msr(APIC_BASE_MSR) &
			(APIC_ENABLE | X2APIC_ENABLE))
				!= expected_mode) {

			return "AP LAPIC mode readback failed";
		}

		const uint32_t raw_id = read(REG_ID);

		const uint32_t id =
			access.mode == Mode::X2Apic
				? raw_id
				: raw_id >> 24;

		if (id != expected_id) {
			return "AP LAPIC ID mismatch";
		}

		const uint32_t count =
			((read(REG_VERSION) >> 16) & 0xFF) + 1;

		if (count < 4 || count > 7) {
			return "Unsupported AP LVT count";
		}

		Configuration scratch {};

		auto mask_ap_lvt = [&](
			uint32_t reg,
			uint8_t vector,
			bool preserve_smi = false
		) {
			return mask_lvt(
				reg,
				vector,
				scratch,
				false,
				preserve_smi,
				failure
			);
		};

		// Block ordinary fixed interrupt delivery
		// during LAPIC configuration.
		write(REG_TPR, 0xF0);

		if ((read(REG_TPR) & 0xF0) != 0xF0) {
			return "AP TPR initialisation failed";
		}

		// Mask the error and timer entries.
		if (!mask_ap_lvt(
				REG_LVT_ERROR,
				vectors::LAPIC_ERROR
			)) {
			return "AP error LVT masking failed";
		}

		if (!mask_ap_lvt(
				REG_LVT_TIMER,
				vectors::LAPIC_TIMER
			)) {
			return "AP timer LVT masking failed";
		}

		// Stop the local timer.
		write(REG_TIMER_INITIAL, 0);

		if (read(REG_TIMER_INITIAL) != 0) {
			return "AP timer stop failed";
		}

		// Software-enable the LAPIC before configuring
		// its local interrupt inputs.
		//
		// Some processors do not permit the LINT mask
		// bits to be set while software-disabled.
		//
		// IF remains clear and TPR remains elevated.
		write(
			REG_SVR,
			vectors::LAPIC_SPURIOUS | (1u << 8)
		);

		if ((read(REG_SVR) & 0x11FF) !=
			(vectors::LAPIC_SPURIOUS | (1u << 8))) {
			return "AP LAPIC software enable failed";
		}

		// Configure local interrupt inputs.
		if (!mask_ap_lvt(
				REG_LVT_LINT0,
				vectors::LAPIC_DORMANT,
				true
			)) {
			return "AP LINT0 masking failed";
		}

		if (!mask_ap_lvt(
				REG_LVT_LINT1,
				vectors::LAPIC_DORMANT,
				true
			)) {
			return "AP LINT1 masking failed";
		}

		// Configure optional LVT entries.
		if (count >= 5 &&
			!mask_ap_lvt(
				REG_LVT_PERF,
				vectors::LAPIC_DORMANT,
				true
			)) {
			return "AP performance LVT masking failed";
		}

		if (count >= 6 &&
			!mask_ap_lvt(
				REG_LVT_THERMAL,
				vectors::LAPIC_DORMANT,
				true
			)) {
			return "AP thermal LVT masking failed";
		}

		if (count >= 7 &&
			!mask_ap_lvt(
				REG_LVT_CMCI,
				vectors::LAPIC_DORMANT
			)) {
			return "AP CMCI masking failed";
		}

		// Verify that no unexpected interrupts have
		// accumulated during configuration.
		for (unsigned i = 0; i < 8; ++i) {
			if (read(REG_ISR + i * 16) ||
				read(REG_IRR + i * 16)) {
				return "Unexpected pending AP interrupts";
			}
		}

		// Restore normal interrupt priority handling.
		// CPU interrupts remain disabled through IF.
		write(REG_TPR, 0);

		// Verify final LAPIC state.
		if ((read(REG_SVR) & 0x11FF) !=
				(vectors::LAPIC_SPURIOUS | (1u << 8)) ||
			(read(REG_TPR) & 0xFF) != 0 ||
			read(REG_TIMER_INITIAL) != 0) {

			return "AP LAPIC readback failed";
		}

		return nullptr;
	}

}
