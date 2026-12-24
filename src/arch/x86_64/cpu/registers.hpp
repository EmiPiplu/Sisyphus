#pragma once

#include <stdint.h>

namespace x86_64 {

    inline uint64_t read_rsp() {
        uint64_t value;

        asm volatile(
            "mov %%rsp, %0"
            : "=r"(value)
        );

        return value;
    }

    inline uint64_t read_cr0() {
        uint64_t value;

        asm volatile(
            "mov %%cr0, %0"
            : "=r"(value)
        );

        return value;
    }

    inline uint64_t read_cr3() {
        uint64_t value;

        asm volatile(
            "mov %%cr3, %0"
            : "=r"(value)
        );

        return value;
    }

    inline uint64_t read_cr4() {
        uint64_t value;

        asm volatile(
            "mov %%cr4, %0"
            : "=r"(value)
        );

        return value;
    }

    inline uint64_t read_msr(uint32_t msr) {
        uint32_t low;
        uint32_t high;

        asm volatile(
            "rdmsr"
            : "=a"(low), "=d"(high)
            : "c"(msr)
        );

        return (uint64_t(high) << 32) | low;
    }

	inline void write_msr(uint32_t msr, uint64_t value) {
		asm volatile(
			"wrmsr"
			:
			: "c"(msr),
			"a"(static_cast<uint32_t>(value)),
			"d"(static_cast<uint32_t>(value >> 32))
			: "memory"
		);
	}

    inline void write_cr3(uint64_t value) {
        asm volatile(
            "mov %0, %%cr3"
            :
            : "r"(value)
            : "memory"
        );
    }

    inline void write_cr4(uint64_t value) {
        asm volatile(
            "mov %0, %%cr4"
            :
            : "r"(value)
            : "memory"
        );
    }

}