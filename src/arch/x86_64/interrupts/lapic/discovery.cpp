#include "access.hpp"
#include <arch/x86_64/cpu/registers.hpp>

namespace x86_64::apic {

    using namespace detail;

    namespace detail {

	CpuidResult cpuid(uint32_t leaf) {
		CpuidResult r {};

		r.eax = leaf;

		asm volatile(
			"cpuid"
			: "+a"(r.eax),
			"=b"(r.ebx),
			"+c"(r.ecx),
			"=d"(r.edx)
		);

		return r;
	}

    }

	uint32_t initial_id() {
		const uint32_t maximum = cpuid(0).eax;

		// Extended topology enumeration.
		if (maximum >= 0x1F) {
			const auto r = cpuid(0x1F);

			if ((r.ebx & 0xFFFF) &&
				((r.ecx >> 8) & 0xFF)) {
				return r.edx;
			}
		}

		// Older topology enumeration.
		if (maximum >= 0x0B) {
			const auto r = cpuid(0x0B);

			if ((r.ebx & 0xFFFF) &&
				((r.ecx >> 8) & 0xFF)) {
				return r.edx;
			}
		}

		// AMD topology extensions.
		if (cpuid(0x80000000).eax >= 0x8000001E &&
			(cpuid(0x80000001).ecx & (1u << 22))) {

			return cpuid(0x8000001E).eax;
		}

		// Legacy 8-bit initial APIC ID.
		return cpuid(1).ebx >> 24;
	}

	const char* probe(
		uint64_t firmware_base,
		uint64_t mapped_base,
		Info& out
	) {
		out = {};

		if (cpuid(0).eax < 1) {
			return "CPUID leaf 1 unavailable";
		}

		const auto caps = cpuid(1);

		if (!(caps.edx & (1u << 9)) ||
			!(caps.edx & (1u << 5))) {

			return "Local APIC or MSR support unavailable";
		}

		out.x2apic_supported =
			(caps.ecx & (1u << 21)) != 0;

		out.base_msr = read_msr(APIC_BASE_MSR);

		out.physical_base =
			out.base_msr & BASE_MASK;

		out.bsp =
			(out.base_msr & BSP) != 0;

		const bool enabled =
			(out.base_msr & APIC_ENABLE) != 0;

		const bool x2 =
			(out.base_msr & X2APIC_ENABLE) != 0;

		if (x2 && (!enabled || !out.x2apic_supported)) {
			return "Invalid APIC operating mode";
		}

		if (!enabled) {
			return "Local APIC globally disabled";
		}

		out.mode =
			x2 ? Mode::X2Apic : Mode::XApic;

		if (out.mode == Mode::XApic &&
			(!mapped_base ||
			(mapped_base & 0xFFF) ||
			firmware_base != out.physical_base)) {

			return "Local APIC MMIO base mismatch";
		}
		const uint32_t raw_id = read_register(
			out.mode,
			mapped_base,
			REG_ID
		);

		out.id = x2 ? raw_id : raw_id >> 24;

		const uint32_t raw_version = read_register(
			out.mode,
			mapped_base,
			REG_VERSION
		);

		out.version =
			raw_version & 0xFF;

		out.lvt_count =
			((raw_version >> 16) & 0xFF) + 1;

		if (out.version == 0 ||
			out.version == 0xFF) {

			return "Invalid local APIC version";
		}

		const uint32_t svr = read_register(
			out.mode,
			mapped_base,
			REG_SVR
		);

		out.software_enabled =
			(svr & (1u << 8)) != 0;

		record_access(
			out.mode,
			x2 ? 0 : mapped_base,
			out.physical_base
		);

		return nullptr;
	}

}
