#include <kernel/sync/spinlock.hpp>
#include <kernel/log/log.hpp>
#include <kernel/panic/panic.hpp>

namespace selftest {

    using kernel::sync::SpinLock;
    using kernel::sync::IrqSpinGuard;

    static bool interrupts_enabled() {
        uint64_t flags;

        asm volatile(
            "pushfq; popq %0"
            : "=r"(flags)
            :
            : "memory"
        );

        return (flags & (1ull << 9)) != 0;
    }

    static bool check_guard(bool initial_if) {
        SpinLock first;
        SpinLock second;

        bool ok =
            interrupts_enabled() == initial_if;

        {
            IrqSpinGuard outer(first);

            ok &= !interrupts_enabled();

            // We must not be able to acquire an
            // already-held, nonrecursive lock.
            if (first.try_lock()) {
                first.unlock();
                ok = false;
            }

            {
                IrqSpinGuard inner(second);

                ok &= !interrupts_enabled();
            }

            // Destroying the inner guard must not
            // re-enable interrupts.
            ok &= !interrupts_enabled();
        }

        // Destroying the outer guard restores
        // the original interrupt state.
        ok &= interrupts_enabled() == initial_if;

        if (!first.try_lock()) {
            return false;
        }

        first.unlock();

        return ok;
    }

    void spinlocks() {
        if (interrupts_enabled()) {
            kernel::panic(
                "Spinlock test requires IF clear"
            );
        }

        const bool disabled_ok =
            check_guard(false);

        // Run after LAPIC hardware interrupt delivery
        // has been verified, before the periodic timer.
        asm volatile(
            "sti; nop"
            ::: "memory", "cc"
        );

        const bool enabled_ok =
            check_guard(true);

        asm volatile(
            "cli"
            ::: "memory", "cc"
        );

        if (!disabled_ok || !enabled_ok) {
            kernel::panic(
                "IRQ spinlock self-test failed"
            );
        }

        kernel::KLog(
            kernel::LogLevel::Ok,
            "IRQ spinlock self-test PASSED "
            "(IF=0, IF=1, nested)"
        );
    }

}