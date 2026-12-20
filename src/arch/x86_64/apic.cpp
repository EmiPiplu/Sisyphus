#include "apic.hpp"
#include "registers.hpp"
#include "interrupts.hpp"
#include "hpet.hpp"

#include "../../boot/interrupt_topology.hpp"
#include "../../boot/boot_protocol.hpp"

namespace x86_64::apic {


	static constexpr uint32_t REG_TIMER_CURRENT = 0x390;
	static constexpr uint32_t REG_TIMER_DIVIDE = 0x3E0;

	static constexpr uint32_t TIMER_DIVIDE_16 = 0x3;

	static constexpr uint64_t SAMPLE_FS =
		50'000'000'000'000ull;

	static constexpr uint64_t MAX_SAMPLE_FS =
		100'000'000'000'000ull;

	static constexpr uint64_t MAX_BRACKET_FS =
		100'000'000'000ull;

	static uint64_t calibrated_hz = 0;

    static constexpr uint32_t APIC_BASE_MSR = 0x1B;

    static constexpr uint64_t BSP =
        1ull << 8;

    static constexpr uint64_t X2APIC_ENABLE =
        1ull << 10;

    static constexpr uint64_t APIC_ENABLE =
        1ull << 11;

    static constexpr uint64_t BASE_MASK =
        0x000FFFFFFFFFF000ull;

	static constexpr uint32_t LVT_MASK =
    	1u << 16;

	static constexpr uint32_t DELIVERY_MASK =
		7u << 8;

	static constexpr uint32_t DELIVERY_NMI =
		4u << 8;

	static constexpr uint32_t DELIVERY_SMI =
		2u << 8;

    static constexpr uint32_t REG_ID      = 0x020;
    static constexpr uint32_t REG_VERSION = 0x030;
    static constexpr uint32_t REG_EOI     = 0x0B0;
    static constexpr uint32_t REG_SVR     = 0x0F0;
	static constexpr uint32_t REG_TPR = 0x080;
	static constexpr uint32_t REG_ISR = 0x100;
	static constexpr uint32_t REG_IRR = 0x200;

	static constexpr uint32_t REG_LVT_CMCI    = 0x2F0;
	static constexpr uint32_t REG_LVT_TIMER   = 0x320;
	static constexpr uint32_t REG_LVT_THERMAL = 0x330;
	static constexpr uint32_t REG_LVT_PERF    = 0x340;
	static constexpr uint32_t REG_LVT_LINT0   = 0x350;
	static constexpr uint32_t REG_LVT_LINT1   = 0x360;
	static constexpr uint32_t REG_LVT_ERROR   = 0x370;

	static constexpr uint8_t SPURIOUS_VECTOR = 0xFF;
	static constexpr uint8_t ERROR_VECTOR = 0xFE;
	static constexpr uint8_t TIMER_VECTOR = 0x40;
	static constexpr uint8_t DORMANT_VECTOR = 0xEF;

	static constexpr uint32_t REG_TIMER_INITIAL = 0x380;
    static Mode active_mode = Mode::Disabled;
    static uint64_t mmio_base = 0;

	struct CpuidResult {
		uint32_t eax;
		uint32_t ebx;
		uint32_t ecx;
		uint32_t edx;
	};

	static CpuidResult cpuid(uint32_t leaf) {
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

	static uint32_t read_register(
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

	static uint32_t read(uint32_t reg) {
		return read_register(
			active_mode,
			mmio_base,
			reg
		);
	}

	static void write(
		uint32_t reg,
		uint32_t value
	) {
		write_register(
			active_mode,
			mmio_base,
			reg,
			value
		);
	}

	static bool measure_timer(uint64_t& frequency) {
		const auto& reference = hpet::information();

		const uint64_t period =
			reference.period_fs;

		if (!period || period > 100'000'000) {
			return false;
		}

		const uint64_t target =
			(SAMPLE_FS + period - 1) / period;

		const uint64_t maximum =
			MAX_SAMPLE_FS / period;

		const uint64_t max_bracket =
			MAX_BRACKET_FS / period;

		if (!reference.counter_64bit
			&& maximum > UINT32_MAX) {
			return false;
		}

		// Start a long one-shot countdown.
		write(REG_TIMER_INITIAL, UINT32_MAX);

		const uint64_t begin_before =
			hpet::counter();

		const uint32_t begin_count =
			read(REG_TIMER_CURRENT);

		const uint64_t begin_after =
			hpet::counter();

		const uint64_t begin_span = hpet::elapsed(
			begin_before,
			begin_after
		);

		if (!begin_count || begin_span > max_bracket) {
			write(REG_TIMER_INITIAL, 0);

			return false;
		}

		bool reached = false;

		// Wait for the reference clock.
		for (uint32_t i = 0; i < 2'000'000; ++i) {
			const uint64_t delta = hpet::elapsed(
				begin_before,
				hpet::counter()
			);

			if (delta >= target + begin_span / 2) {
				reached = true;

				break;
			}

			asm volatile("pause" ::: "memory");
		}

		const uint64_t end_before =
			hpet::counter();

		const uint32_t end_count =
			read(REG_TIMER_CURRENT);

		const uint64_t end_after =
			hpet::counter();

		// Always stop the countdown.
		write(REG_TIMER_INITIAL, 0);

		if (!reached
			|| !end_count
			|| end_count >= begin_count) {
			return false;
		}

		const uint64_t span = hpet::elapsed(
			begin_before,
			end_before
		);

		const uint64_t end_span = hpet::elapsed(
			end_before,
			end_after
		);

		if (span > maximum
			|| end_span > max_bracket
			|| span < begin_span / 2) {
			return false;
		}

		// Estimate the HPET time at the midpoint
		// of each LAPIC register read.
		const uint64_t ticks =
			span
			+ end_span / 2
			- begin_span / 2;

		if (ticks < target || ticks > maximum) {
			return false;
		}

		const uint64_t ns =
			ticks * period / 1'000'000;

		const uint64_t decrements =
			begin_count - end_count;

		frequency = (
			decrements * 1'000'000'000ull
			+ ns / 2
		) / ns;

		return frequency != 0;
	}

	uint64_t timer_frequency_hz() {
		return calibrated_hz;
	}

	const char* calibrate_timer(
		TimerCalibration& out
	) {
		if (active_mode == Mode::Disabled
			|| !hpet::available()) {
			return "Timer reference unavailable";
		}

		if (calibrated_hz) {
			return "LAPIC timer already calibrated";
		}

		uint64_t flags;

		asm volatile(
			"pushfq\n\t"
			"popq %0"
			: "=r"(flags)
			:
			: "memory"
		);

		// Bootstrap calibration must run with IF clear.
		if (flags & (1ull << 9)) {
			return "Calibration requires interrupts disabled";
		}

		// Masked, one-shot mode.
		write(
			REG_LVT_TIMER,
			LVT_MASK | TIMER_VECTOR
		);

		write(REG_TIMER_INITIAL, 0);

		write(
			REG_TIMER_DIVIDE,
			TIMER_DIVIDE_16
		);

		if ((read(REG_LVT_TIMER)
				& (LVT_MASK | (3u << 17) | 0xFFu))
				!= (LVT_MASK | TIMER_VECTOR)
			|| (read(REG_TIMER_DIVIDE) & 0xBu)
				!= TIMER_DIVIDE_16) {
			return "LAPIC timer setup rejected";
		}

		TimerCalibration result {};

		uint32_t valid = 0;

		// Allow several measurement retries.
		for (uint32_t attempt = 0;
			attempt < 10 && valid < CALIBRATION_SAMPLES;
			++attempt) {

			uint64_t frequency = 0;

			if (measure_timer(frequency)) {
				result.samples_hz[valid++] = frequency;
			}
		}

		if (valid != CALIBRATION_SAMPLES) {
			return "Insufficient LAPIC timer samples";
		}

		uint64_t sorted[CALIBRATION_SAMPLES];

		// Insertion sort over five elements.
		for (uint32_t i = 0;
			i < CALIBRATION_SAMPLES;
			++i) {

			sorted[i] = result.samples_hz[i];

			for (uint32_t j = i;
				j > 0 && sorted[j] < sorted[j - 1];
				--j) {

				const uint64_t temp = sorted[j];

				sorted[j] = sorted[j - 1];
				sorted[j - 1] = temp;
			}
		}

		result.frequency_hz = sorted[2];

		result.spread_ppm =
			(sorted[4] - sorted[0])
			* 1'000'000ull
			/ result.frequency_hz;

		out = result;

		// Require the central three measurements
		// to agree within approximately 1%.
		if ((sorted[3] - sorted[1])
				* 1'000'000ull
				/ result.frequency_hz > 10'000) {
			return "Unstable LAPIC timer frequency";
		}

		calibrated_hz = result.frequency_hz;

		return nullptr;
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

		active_mode = out.mode;
		mmio_base = x2 ? 0 : mapped_base;

		return nullptr;
	}

	bool end_of_interrupt() {
		if (active_mode == Mode::Disabled) {
			return false;
		}

		write_register(
			active_mode,
			mmio_base,
			REG_EOI,
			0
		);

		return true;
	}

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
		bool preserve_smi = false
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
		if (reg != REG_LVT_ERROR && !(old & LVT_MASK)) {
			uint32_t writable = 0xFF | LVT_MASK;

			if (reg == REG_LVT_TIMER) {
				writable |= 3u << 17;
			} else {
				writable |= DELIVERY_MASK;
			}

			if (reg == REG_LVT_LINT0 ||
				reg == REG_LVT_LINT1) {

				writable |= (1u << 13) | (1u << 15);
			}

			write(
				reg,
				(old & writable) | LVT_MASK
			);
		}

		const uint32_t value =
			LVT_MASK | vector;

		write(reg, value);

		uint32_t verify = LVT_MASK | 0xFF;

		if (reg == REG_LVT_TIMER) {
			verify |= 3u << 17;
		} else if (reg != REG_LVT_ERROR) {
			verify |= DELIVERY_MASK;
		}

		if ((read(reg) & verify) != value) {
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

		if (active_mode == Mode::Disabled ||
			active_mode != info.mode) {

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
			SPURIOUS_VECTOR,
			spurious_handler
		)) {
			return "Failed to install APIC spurious interrupt handler";
		}
		if (!mask_lvt(
				REG_LVT_ERROR,
				ERROR_VECTOR,
				out
			) ||
			!mask_lvt(
				REG_LVT_TIMER,
				TIMER_VECTOR,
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
				DORMANT_VECTOR,
				out,
				false,
				true
			)) {

			return "Failed to mask performance LVT";
		}

		if (info.lvt_count >= 6 &&
			!mask_lvt(
				REG_LVT_THERMAL,
				DORMANT_VECTOR,
				out,
				false,
				true
			)) {

			return "Failed to mask thermal LVT";
		}

		if (info.lvt_count >= 7 &&
			!mask_lvt(
				REG_LVT_CMCI,
				DORMANT_VECTOR,
				out
			)) {

			return "Failed to mask CMCI LVT";
		}

		if (!mask_lvt(
				REG_LVT_LINT0,
				DORMANT_VECTOR,
				out,
				true,
				true
			) ||
			!mask_lvt(
				REG_LVT_LINT1,
				DORMANT_VECTOR,
				out,
				true,
				true
			)) {

			return "Failed to configure local interrupt inputs";
		}
		write(REG_TPR, 0);

		write(
			REG_SVR,
			SPURIOUS_VECTOR | (1u << 8)
		);

		if ((read(REG_TPR) & 0xFF) != 0 ||
			(read(REG_SVR) & 0x11FF) != 0x1FF) {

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
}