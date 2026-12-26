#pragma once

#include <stdint.h>
#include <arch/x86_64/interrupts/interrupt_guard.hpp>
#include <arch/x86_64/paging/tlb.hpp>

namespace kernel::sync {

    class SpinLock {
        alignas(4) uint32_t next_ = 0;
        alignas(4) uint32_t serving_ = 0;

    public:
        constexpr SpinLock() noexcept = default;

        SpinLock(const SpinLock&) = delete;
        SpinLock& operator=(const SpinLock&) = delete;

        // Acquire only if nobody owns the lock or
        // has a ticket ahead of us.
        //
        // A failed attempt must not consume a ticket.
        bool try_lock() {
            const uint32_t serving = __atomic_load_n(
                &serving_,
                __ATOMIC_ACQUIRE
            );

            uint32_t expected = serving;

            return __atomic_compare_exchange_n(
                &next_,
                &expected,
                serving + 1u,
                false,
                __ATOMIC_ACQUIRE,
                __ATOMIC_RELAXED
            );
        }

        void lock() {
            // Reserve our unique position in the queue.
            const uint32_t ticket = __atomic_fetch_add(
                &next_,
                1u,
                __ATOMIC_RELAXED
            );

            // Wait until our ticket becomes the owner.
            while (__atomic_load_n(
                &serving_,
                __ATOMIC_ACQUIRE
            ) != ticket) {

                // A CPU waiting with IF clear must
                // still service pending TLB invalidations.
                x86_64::tlb::poll_pending();

                asm volatile(
                    "pause"
                    ::: "memory"
                );
            }
        }

        void unlock() {
            // Only the current owner may advance
            // the serving counter.
            const uint32_t serving = __atomic_load_n(
                &serving_,
                __ATOMIC_RELAXED
            );

            __atomic_store_n(
                &serving_,
                serving + 1u,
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

            // irq_ restores IF only after the lock
            // has been released.
        }

        IrqSpinGuard(const IrqSpinGuard&) = delete;

        IrqSpinGuard& operator=(
            const IrqSpinGuard&
        ) = delete;
    };

}