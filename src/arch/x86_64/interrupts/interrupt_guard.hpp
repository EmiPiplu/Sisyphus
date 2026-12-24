#pragma once

#include <stdint.h>

namespace x86_64 {

    class InterruptGuard {
        uint64_t flags_;

    public:
        InterruptGuard() {
            asm volatile(
                "pushfq\n\t"
                "popq %0\n\t"
                "cli"
                : "=r"(flags_)
                :
                : "memory", "cc"
            );
        }
		bool was_enabled() const {
			return (flags_ & (1ull << 9)) != 0;
		}

        ~InterruptGuard() {
            if (flags_ & (1ull << 9)) {
                asm volatile(
                    "sti" ::: "memory", "cc"
                );
            } else {
                asm volatile("" ::: "memory");
            }
        }

        InterruptGuard(
            const InterruptGuard&
        ) = delete;

        InterruptGuard& operator=(
            const InterruptGuard&
        ) = delete;
    };

}