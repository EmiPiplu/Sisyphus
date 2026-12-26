#include <arch/x86_64/interrupts/vectors.hpp>
#include "selftest.hpp"
#include <config.hpp>
#include <arch/x86_64/paging/paging.hpp>
#include <arch/x86_64/paging/paging_test_access.hpp>
#include <arch/x86_64/paging/tlb.hpp>
#include <arch/x86_64/interrupts/apic.hpp>
#include <arch/x86_64/interrupts/interrupts.hpp>
#include <arch/x86_64/interrupts/interrupt_guard.hpp>
#include <arch/x86_64/cpu/percpu.hpp>
#include <arch/x86_64/smp/smp.hpp>
#include <memory/physical.hpp>
#include <kernel/panic/panic.hpp>
#include <kernel/log/log.hpp>

namespace selftest {

    namespace pg = x86_64::paging;
    namespace test_access = pg::test_access;
    namespace tlb = x86_64::tlb;
    namespace smp = x86_64::smp;
    namespace apic = x86_64::apic;
    namespace percpu = x86_64::percpu;
    namespace interrupts = x86_64::interrupts;

    using x86_64::ExceptionFrame;
    using x86_64::InterruptGuard;
    using pg::DIRECT_MAP_OFFSET;
    using pg::KERNEL_DYNAMIC_BASE;
    using pg::Translation;
    using pg::translate;
    using pg::map_page;
    using pg::unmap_page;

	static constexpr uint64_t TEST_VA =
		KERNEL_DYNAMIC_BASE;

	static constexpr uint64_t TEST_KEEP =
		TEST_VA + 4096;

	static constexpr uint64_t TEST_A =
		0x1122334455667788ull;

	static constexpr uint64_t TEST_B =
		0x8877665544332211ull;

	static uint32_t test_target = UINT32_MAX;

	static uint64_t test_page_a = 0;
	static uint64_t test_page_b = 0;

	static bool test_entered = false;
	static bool test_done = false;
	static bool test_ok = false;

	static bool test_begin(uint8_t vector) {
		return vector == x86_64::vectors::IPI_PAGING_TEST
			&& apic::in_service(vector);
	}

	static void test_handler(
		const ExceptionFrame&
	) {
		if (!apic::end_of_interrupt() ||
			apic::in_service(
				x86_64::vectors::IPI_PAGING_TEST
			)) {
			return;
		}

		const uint32_t self =
			percpu::current()->index;

		if (__atomic_load_n(
			&test_target,
			__ATOMIC_ACQUIRE
		) != self) {
			return;
		}

		__atomic_store_n(
			&test_target,
			UINT32_MAX,
			__ATOMIC_RELAXED
		);

		__atomic_store_n(
			&test_entered,
			true,
			__ATOMIC_RELEASE
		);

		uint64_t removed = 0;

		// This will deliberately contend with the BSP.
		test_ok =
			unmap_page(TEST_VA, removed) &&
			removed == test_page_a &&
			map_page(TEST_VA, test_page_b);

		if (test_ok) {
			Translation translation {};

			test_ok =
				translate(TEST_VA, translation) &&
				translation.physical == test_page_b &&
				*reinterpret_cast<
					const volatile uint64_t*
				>(TEST_VA) == TEST_B;
		}

		__atomic_store_n(
			&test_done,
			true,
			__ATOMIC_RELEASE
		);
	}

	bool initialise_smp_paging() {
		return interrupts::install(
			x86_64::vectors::IPI_PAGING_TEST,
			test_handler,
			{test_begin, nullptr}
		);
	}

	static void test_require(
		bool condition,
		const char* message
	) {
		if (!condition) {
			kernel::panic(
				message,
				kernel::PanicCode::PagingInitialisation
			);
		}
	}

	static bool wait_for_test(
		const bool& flag
	) {
		for (uint32_t i = 0;
			i < 50'000'000;
			++i) {

			if (__atomic_load_n(
				&flag,
				__ATOMIC_ACQUIRE
			)) {
				return true;
			}

			tlb::poll_pending();

			asm volatile("pause" ::: "memory");
		}

		return false;
	}

	static void locked_probe(
		uint32_t index,
		uint32_t apic_id
	) {
		__atomic_store_n(
			&test_target,
			index,
			__ATOMIC_RELEASE
		);

		if (const char* error =
			apic::send_fixed(
				apic_id,
				x86_64::vectors::IPI_PAGING_TEST
			)) {

			kernel::panic(
				error,
				kernel::PanicCode::PagingInitialisation
			);
		}

		test_require(
			wait_for_test(test_entered),
			"AP did not enter paging test"
		);

		// The AP is trying to acquire our lock
		// with interrupts disabled.
		//
		// Shoot down a different address so the
		// BSP's original TEST_VA translation
		// remains available for the reverse test.
		tlb::invalidate_local(
			TEST_KEEP,
			false
		);

		if (const char* error =
			tlb::shootdown(
				TEST_KEEP,
				false
			)) {

			kernel::panic(
				error,
				kernel::PanicCode::PagingInitialisation
			);
		}

		// Crucially, the AP must acknowledge
		// BEFORE we release the paging lock.
	}

	static void test_cpu(
		uint32_t index,
		bool keep_mapping
	) {
		namespace phys = memory::physical;

		const auto before = phys::free_pages();

		Translation translation {};

		test_require(
			!translate(TEST_VA, translation) &&
			!translate(TEST_KEEP, translation),
			"SMP paging test area occupied"
		);

		test_require(
			phys::allocate_page(test_page_a) &&
			phys::allocate_page(test_page_b),
			"SMP paging test allocation failed"
		);

		*reinterpret_cast<volatile uint64_t*>(
			DIRECT_MAP_OFFSET + test_page_a
		) = TEST_A;

		*reinterpret_cast<volatile uint64_t*>(
			DIRECT_MAP_OFFSET + test_page_b
		) = TEST_B;

		test_require(
			map_page(TEST_VA, test_page_a),
			"SMP paging test mapping failed"
		);

		if (keep_mapping) {
			test_require(
				map_page(TEST_KEEP, test_page_b),
				"SMP paging keeper mapping failed"
			);
		}

		// Prime the BSP's TLB with the original mapping.
		test_require(
			*reinterpret_cast<
				const volatile uint64_t*
			>(TEST_VA) == TEST_A,
			"SMP paging test initial read failed"
		);

		__atomic_store_n(
			&test_entered,
			false,
			__ATOMIC_RELAXED
		);

		__atomic_store_n(
			&test_done,
			false,
			__ATOMIC_RELAXED
		);

		test_ok = false;

		const auto* cpu =
			smp::processor_at(index);

		test_require(
			cpu != nullptr,
			"Invalid paging test CPU"
		);


		// Contend with the actual private paging lock.
		test_access::while_locked(
			locked_probe, index, cpu->apic_id
		);

		// The AP can now acquire the paging lock.
		// While waiting, the BSP services requests
		// through its own mailbox.
		test_require(
			wait_for_test(test_done),
			"AP paging transaction timed out"
		);

		test_require(
			test_ok,
			"AP paging transaction failed"
		);

		test_require(
			*reinterpret_cast<
				const volatile uint64_t*
			>(TEST_VA) == TEST_B,
			"BSP retained stale translation"
		);

		uint64_t removed = 0;

		test_require(
			unmap_page(TEST_VA, removed) &&
			removed == test_page_b,
			"SMP paging test unmap failed"
		);

		if (keep_mapping) {
			test_require(
				unmap_page(TEST_KEEP, removed) &&
				removed == test_page_b,
				"SMP paging keeper removal failed"
			);
		}

		test_require(
			phys::free_page(test_page_a) &&
			phys::free_page(test_page_b) &&
			phys::free_pages() == before,
			"SMP paging test memory leak"
		);

		if constexpr (config::VERBOSE_SMP_STARTUP) {
			kernel::KLog(
				kernel::LogLevel::Ok,
				"CPU %u: %s AP shootdown PASSED",
				index,

				keep_mapping
					? "Single-page"
					: "Page-table reclamation"
			);
		}
	}

	void smp_paging() {
		if (smp::count() < 2) {
			return;
		}

		InterruptGuard guard;

		test_require(
			!guard.was_enabled() &&
			test_access::environment_ready(),
			"Invalid SMP paging test environment"
		);

		for (uint32_t i = 1;
			i < smp::count();
			++i) {

			test_cpu(i, true);
			test_cpu(i, false);
		}

		kernel::KLog(
			kernel::LogLevel::Ok,
			"Multicore paging self-test PASSED"
		);
	}

}
