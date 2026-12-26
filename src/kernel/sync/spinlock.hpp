#pragma once

#include <stdint.h>
#include <arch/x86_64/interrupts/interrupt_guard.hpp>
#include <arch/x86_64/paging/tlb.hpp>

namespace kernel::sync {

    class SpinLock {
        alignas(4) uint32_t state_ = 0;

    public:
        constexpr SpinLock() noexcept = default;

        SpinLock(const SpinLock&) = delete;
        SpinLock& operator=(const SpinLock&) = delete;

        bool try_lock() {
            uint32_t expected = 0;

            return __atomic_compare_exchange_n(
                &state_,
                &expected,
                1u,
                false,
                __ATOMIC_ACQUIRE,
                __ATOMIC_RELAXED
            );
        }

        void lock() {
			for (;;) {
				if (try_lock()) {
					return;
				}

				//Why does the lock know about paging?
				//Because without it the 8th core will always fail its bringup tests
				x86_64::tlb::poll_pending();

				while (__atomic_load_n(
					&state_,
					__ATOMIC_RELAXED
				)) {
					x86_64::tlb::poll_pending();

					asm volatile(
						"pause"
						:
						:
						: "memory"
					);
				}
			}
		}

        void unlock() {
            __atomic_store_n(
                &state_,
                0u,
                __ATOMIC_RELEASE
            );
        }
    };

    static_assert(
        __atomic_always_lock_free(
            sizeof(uint32_t),
            nullptr
        )
    );

	class IrqSpinGuard {
		x86_64::InterruptGuard irq_;
		SpinLock& lock_;

	public:
		explicit IrqSpinGuard(SpinLock& lock)
			: irq_{},
			lock_(lock) {

			lock_.lock();
		}

		~IrqSpinGuard() {
			lock_.unlock();

			// irq_ restores the previous interrupt
			// state after the lock has been released.
		}

		IrqSpinGuard(const IrqSpinGuard&) = delete;
		IrqSpinGuard& operator=(const IrqSpinGuard&) = delete;
	};

}