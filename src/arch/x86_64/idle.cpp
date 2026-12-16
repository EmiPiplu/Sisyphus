#include "idle.hpp"

namespace x86_64 {

[[noreturn]] void idle() {
    // No interrupt-controller/timer setup yet. Keep maskable interrupts off.
    asm volatile("cli" ::: "memory");
    for (;;) {
        asm volatile("hlt" ::: "memory");
    }
}

}
