#include "access.hpp"
#include <arch/x86_64/interrupts/interrupts.hpp>
#include <arch/x86_64/interrupts/vectors.hpp>
#include <drivers/timers/hpet.hpp>
#include <kernel/time/clocksource.hpp>
#include <kernel/panic/panic.hpp>

namespace x86_64::apic {

    using namespace detail;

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
		if (access_state().mode == Mode::Disabled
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
			LVT_MASK | vectors::LAPIC_TIMER
		);

		write(REG_TIMER_INITIAL, 0);

		write(
			REG_TIMER_DIVIDE,
			TIMER_DIVIDE_16
		);

		if ((read(REG_LVT_TIMER)
				& (LVT_MASK | (3u << 17) | 0xFFu))
				!= (LVT_MASK | vectors::LAPIC_TIMER)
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

	static constexpr uint32_t LVT_TIMER_PERIODIC =
		1u << 17;

	static uint64_t timer_interrupts = 0;

	static bool timer_delivery_verified = false;

	static bool timer_vector_in_service() {
		const uint32_t offset =
			REG_ISR + (vectors::LAPIC_TIMER / 32) * 0x10;

		const uint32_t bit =
			1u << (vectors::LAPIC_TIMER % 32);

		return (read(offset) & bit) != 0;
	}

	static bool timer_vector_pending() {
		const uint32_t offset =
			REG_IRR + (vectors::LAPIC_TIMER / 32) * 0x10;

		const uint32_t bit =
			1u << (vectors::LAPIC_TIMER % 32);

		return (read(offset) & bit) != 0;
	}

	static bool timer_begin(uint8_t vector) {
		return vector == vectors::LAPIC_TIMER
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

	static void disarm_timer() {
		write(
			REG_LVT_TIMER,
			vectors::LAPIC_TIMER | LVT_MASK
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
			vectors::LAPIC_TIMER |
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
				vectors::LAPIC_TIMER,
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
