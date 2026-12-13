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

}