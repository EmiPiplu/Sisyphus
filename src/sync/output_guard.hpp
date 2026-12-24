#pragma once

#include "spinlock.hpp"

namespace kernel::output {

    class Guard {
        inline static constinit sync::SpinLock lock_ {};

        sync::IrqSpinGuard guard_;

    public:
        Guard()
            : guard_(lock_) {}

        ~Guard() {
            asm volatile(
                "sfence"
                ::: "memory"
            );
        }

        Guard(const Guard&) = delete;
        Guard& operator=(const Guard&) = delete;
    };

}