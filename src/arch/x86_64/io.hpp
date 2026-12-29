#pragma once

#include <stdint.h>

namespace x86_64 {

    inline void out8(uint16_t port, uint8_t value) {
        asm volatile(
            "outb %0, %1"
            :
            : "a"(value), "Nd"(port)
            : "memory"
        );
    }

    inline uint8_t in8(uint16_t port) {
        uint8_t value;

        asm volatile(
            "inb %1, %0"
            : "=a"(value)
            : "Nd"(port)
            : "memory"
        );

        return value;
    }

	inline void out16(
		uint16_t port,
		uint16_t value
	) {
		asm volatile(
			"outw %0, %1"
			:
			: "a"(value), "Nd"(port)
			: "memory"
		);
	}

	inline uint16_t in16(uint16_t port) {
		uint16_t value;

		asm volatile(
			"inw %1, %0"
			: "=a"(value)
			: "Nd"(port)
			: "memory"
		);

		return value;
	}

	inline void out32(
		uint16_t port,
		uint32_t value
	) {
		asm volatile(
			"outl %0, %1"
			:
			: "a"(value), "Nd"(port)
			: "memory"
		);
	}

	inline uint32_t in32(uint16_t port) {
		uint32_t value;

		asm volatile(
			"inl %1, %0"
			: "=a"(value)
			: "Nd"(port)
			: "memory"
		);

		return value;
	}

}