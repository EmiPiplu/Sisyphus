#include "apic.hpp"
#include <arch/x86_64/cpu/registers.hpp>
#include "interrupts.hpp"
#include <drivers/timers/hpet.hpp>
#include <kernel/time/clocksource.hpp>
#include <kernel/panic/panic.hpp>

#include <boot/sentinel/interrupt_topology.hpp>
#include <boot/sentinel/boot_protocol.hpp>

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
	static constexpr uint8_t DORMANT_VECTOR = 0xEF;

	static constexpr uint32_t REG_TIMER_INITIAL = 0x380;
    static Mode active_mode = Mode::Disabled;
    static uint64_t mmio_base = 0;
	static uint64_t bsp_physical_base = 0;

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
		bsp_physical_base = out.physical_base;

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

	static constexpr uint32_t LVT_TIMER_PERIODIC =
		1u << 17;

	static uint64_t timer_interrupts = 0;

	static bool timer_delivery_verified = false;

	static bool timer_vector_in_service() {
		const uint32_t offset =
			REG_ISR + (TIMER_VECTOR / 32) * 0x10;

		const uint32_t bit =
			1u << (TIMER_VECTOR % 32);

		return (read(offset) & bit) != 0;
	}

	static bool timer_vector_pending() {
		const uint32_t offset =
			REG_IRR + (TIMER_VECTOR / 32) * 0x10;

		const uint32_t bit =
			1u << (TIMER_VECTOR % 32);

		return (read(offset) & bit) != 0;
	}

	static bool timer_begin(uint8_t vector) {
		return vector == TIMER_VECTOR
			&& timer_vector_in_service();
	}

	static void timer_handler(const ExceptionFrame&) {
		// Keep the monotonic clocksource updated.
		(void)kernel::time::monotonic_ns();
	}

	static void timer_end(uint8_t) {
		if (!end_of_interrupt()) {
			kernel::panic("LAPIC timer EOI failed");
		}

		__atomic_add_fetch(
			&timer_interrupts,
			1,
			__ATOMIC_RELAXED
		);
	}

	uint64_t timer_interrupt_count() {
		return __atomic_load_n(
			&timer_interrupts,
			__ATOMIC_RELAXED
		);
	}

	static bool interrupts_disabled() {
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

	const char* configure_ap(uint32_t expected_id) {
		if (!interrupts_disabled() ||
			active_mode == Mode::Disabled) {
			return "Invalid AP LAPIC initialisation state";
		}

		uint64_t base = read_msr(APIC_BASE_MSR);

		if (base & BSP) {
			return "AP configuration called on BSP";
		}

		if (active_mode == Mode::XApic &&
			((base & X2APIC_ENABLE) ||
			(base & BASE_MASK) != bsp_physical_base ||
			!mmio_base)) {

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
		if (active_mode == Mode::X2Apic &&
			!(base & X2APIC_ENABLE)) {

			if (!(cpuid(1).ecx & (1u << 21))) {
				return "AP lacks x2APIC support";
			}

			base |= X2APIC_ENABLE;

			write_msr(APIC_BASE_MSR, base);
		}

		const uint64_t expected_mode =
			APIC_ENABLE |
			(active_mode == Mode::X2Apic
				? X2APIC_ENABLE
				: 0);

		if ((read_msr(APIC_BASE_MSR) &
			(APIC_ENABLE | X2APIC_ENABLE))
				!= expected_mode) {

			return "AP LAPIC mode readback failed";
		}

		const uint32_t raw_id = read(REG_ID);

		const uint32_t id =
			active_mode == Mode::X2Apic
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

		if (!mask_lvt(
				REG_LVT_ERROR,
				ERROR_VECTOR,
				scratch
			) ||
			!mask_lvt(
				REG_LVT_TIMER,
				TIMER_VECTOR,
				scratch
			) ||
			!mask_lvt(
				REG_LVT_LINT0,
				DORMANT_VECTOR,
				scratch,
				false,
				true
			) ||
			!mask_lvt(
				REG_LVT_LINT1,
				DORMANT_VECTOR,
				scratch,
				false,
				true
			)) {

			return "AP LVT masking failed";
		}

		if (count >= 5 &&
			!mask_lvt(
				REG_LVT_PERF,
				DORMANT_VECTOR,
				scratch,
				false,
				true
			)) {

			return "AP performance LVT masking failed";
		}

		if (count >= 6 &&
			!mask_lvt(
				REG_LVT_THERMAL,
				DORMANT_VECTOR,
				scratch,
				false,
				true
			)) {

			return "AP thermal LVT masking failed";
		}

		if (count >= 7 &&
			!mask_lvt(
				REG_LVT_CMCI,
				DORMANT_VECTOR,
				scratch
			)) {

			return "AP CMCI masking failed";
		}

		// Stop the local timer.
		write(REG_TIMER_INITIAL, 0);

		// Accept all interrupt priority classes.
		write(REG_TPR, 0);

		// Verify that no unexpected interrupts
		// are pending or already being serviced.
		for (unsigned i = 0; i < 8; ++i) {
			if (read(REG_ISR + i * 16) ||
				read(REG_IRR + i * 16)) {

				return "Unexpected pending AP interrupts";
			}
		}

		// Software-enable the local APIC.
		write(
			REG_SVR,
			SPURIOUS_VECTOR | (1u << 8)
		);

		if ((read(REG_SVR) & 0x11FF) != 0x1FF ||
			(read(REG_TPR) & 0xFF) != 0 ||
			read(REG_TIMER_INITIAL)) {

			return "AP LAPIC readback failed";
		}

		return nullptr;
	}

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
	const uint64_t base = read_msr(APIC_BASE_MSR);

	if (!interrupts_disabled() ||
		!(base & APIC_ENABLE) ||
		active_mode == Mode::Disabled ||
		((base & X2APIC_ENABLE) != 0) !=
			(active_mode == Mode::X2Apic)) {
			return "IPI requires LAPIC with IF clear";
		}

        if (active_mode == Mode::XApic &&
            (!mmio_base ||
             (base & BASE_MASK) != bsp_physical_base)) {

            return "IPI requires valid xAPIC mapping";
        }

		if (!(read(REG_SVR) & (1u << 8))) {
			return "Local APIC is not software enabled";
		}

		const uint32_t raw_id = read(REG_ID);

		const uint32_t self_id =
			active_mode == Mode::X2Apic
				? raw_id
				: raw_id >> 24;

		// Reject self-delivery and broadcast destinations.
		if (destination == self_id ||
			destination == UINT32_MAX ||
			(active_mode == Mode::XApic &&
				destination >= 0xFF)) {

			return "Invalid physical APIC destination";
		}

		if (active_mode == Mode::X2Apic) {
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
		if (vector < 0x20 || vector >= 0xFE) {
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

	bool in_service(uint8_t vector) {
		const uint32_t offset =
			REG_ISR + (vector / 32) * 16;

		const uint32_t bit =
			1u << (vector % 32);

		return (read(offset) & bit) != 0;
	}

	static void disarm_timer() {
		write(
			REG_LVT_TIMER,
			TIMER_VECTOR | LVT_MASK
		);

		write(REG_TIMER_INITIAL, 0);
	}

	static uint32_t timer_reload(uint32_t frequency) {
		const uint64_t source = timer_frequency_hz();

		if (!source || !frequency) {
			return 0;
		}

		uint64_t count = source / frequency;

		// Round to the nearest timer count.
		if ((source % frequency) * 2 >= frequency) {
			++count;
		}

		if (!count || count > UINT32_MAX) {
			return 0;
		}

		return static_cast<uint32_t>(count);
	}
	
	static bool arm_timer(
		uint32_t count,
		bool periodic
	) {
		if (!interrupts_disabled() || !count) {
			return false;
		}

		disarm_timer();

		if (timer_vector_pending()
			|| timer_vector_in_service()) {
			return false;
		}

		write(
			REG_TIMER_DIVIDE,
			TIMER_DIVIDE_16
		);

		const uint32_t lvt =
			TIMER_VECTOR |
			(periodic ? LVT_TIMER_PERIODIC : 0);

		write(REG_LVT_TIMER, lvt);

		constexpr uint32_t VERIFY_MASK =
			0xFFu |
			LVT_MASK |
			(3u << 17);

		if ((read(REG_LVT_TIMER) & VERIFY_MASK)
			!= lvt) {
			disarm_timer();
			return false;
		}

		if ((read(REG_TIMER_DIVIDE) & 0xBu)
			!= TIMER_DIVIDE_16) {
			disarm_timer();
			return false;
		}

		// Writing the initial count starts the timer.
		write(REG_TIMER_INITIAL, count);

		return true;
	}

	const char* test_timer_interrupt() {
		if (!interrupts_disabled()) {
			return "Timer test requires interrupts disabled";
		}

		if (!kernel::time::available()
			|| !kernel::time::healthy()) {
			return "Timer test requires a healthy clocksource";
		}

		const uint32_t count = timer_reload(100);

		if (!count) {
			return "Invalid LAPIC timer reload value";
		}

		if (!interrupts::install(
				TIMER_VECTOR,
				timer_handler,
				{
					timer_begin,
					timer_end
				}
			)) {
			return "Failed to install timer interrupt handler";
		}

		__atomic_store_n(
			&timer_interrupts,
			0,
			__ATOMIC_RELAXED
		);

		const uint64_t start =
			kernel::time::monotonic_ns();

		if (!arm_timer(count, false)) {
			return "Failed to arm one-shot timer";
		}

		// Well, here goes nothing.
		asm volatile(
			"sti\n\t"
			"nop"
			::: "memory", "cc"
		);

		constexpr uint64_t TIMEOUT_NS =
			500'000'000ull;

		constexpr uint64_t MAX_POLLS =
			1'000'000ull;

		for (uint64_t i = 0; i < MAX_POLLS; ++i) {
			if (timer_interrupt_count() != 0) {
				break;
			}

			const uint64_t now =
				kernel::time::monotonic_ns();

			if (now - start >= TIMEOUT_NS) {
				break;
			}

			asm volatile("pause");
		}

		asm volatile("cli" ::: "memory");

		disarm_timer();

		if (!kernel::time::healthy()) {
			return "Clocksource failed during timer test";
		}

		if (timer_interrupt_count() == 0) {
			return "LAPIC timer interrupt timed out";
		}

		if (timer_interrupt_count() != 1) {
			return "Unexpected number of timer interrupts";
		}

		if (timer_vector_in_service()) {
			return "LAPIC timer interrupt remains in service";
		}

		if (timer_vector_pending()) {
			return "Unexpected pending LAPIC timer interrupt";
		}

		timer_delivery_verified = true;

		return nullptr;
	}

	const char* start_periodic_timer(
		uint32_t frequency
	) {
		if (!interrupts_disabled()) {
			return "Periodic timer requires interrupts disabled";
		}

		if (!timer_delivery_verified) {
			return "LAPIC timer delivery not verified";
		}

		const uint32_t count =
			timer_reload(frequency);

		if (!count) {
			return "Invalid periodic timer frequency";
		}

		__atomic_store_n(
			&timer_interrupts,
			0,
			__ATOMIC_RELAXED
		);

		if (!arm_timer(count, true)) {
			return "Failed to arm periodic LAPIC timer";
		}

		return nullptr;
	}

}
