#include "serial.hpp"
#include <arch/x86_64/io.hpp>
#include <kernel/sync/output_guard.hpp>

    

namespace serial {

    constexpr uint16_t COM1 = 0x3F8;

    void init() {
        // Clear DLAB.
        x86_64::out8(COM1 + 3, 0x03);

        // Disable UART interrupts.
        x86_64::out8(COM1 + 1, 0x00);

        // Enable divisor latch access.
        x86_64::out8(COM1 + 3, 0x80);

        // Divisor = 1: 115200 baud.
        x86_64::out8(COM1 + 0, 0x01);
        x86_64::out8(COM1 + 1, 0x00);

        // 8 data bits, no parity, 1 stop bit.
        x86_64::out8(COM1 + 3, 0x03);

        // Enable and clear FIFOs.
        x86_64::out8(COM1 + 2, 0xC7);

        // Enable DTR and RTS.
        x86_64::out8(COM1 + 4, 0x03);
    }

    namespace raw {

        void put(char c) {
            for (unsigned i = 0; i < 100000; ++i) {
                if (x86_64::in8(COM1 + 5) & 0x20) {
                    x86_64::out8(
                        COM1,
                        static_cast<uint8_t>(c)
                    );

                    return;
                }

                asm volatile("pause");
            }
        }

        void write(const char* text) {
            while (*text) {
                if (*text == '\n') {
                    put('\r');
                }

                put(*text++);
            }
        }

        void hex(uint64_t value) {
            constexpr char digits[] =
                "0123456789ABCDEF";

            write("0x");

            for (int shift = 60;
                 shift >= 0;
                 shift -= 4) {

                put(digits[(value >> shift) & 0xF]);
            }
        }
    }

    void put(char c) {
        kernel::output::Guard guard;

        raw::put(c);
    }

    void write(const char* text) {
        kernel::output::Guard guard;

        raw::write(text);
    }

    void hex(uint64_t value) {
        kernel::output::Guard guard;

        raw::hex(value);
    }

}