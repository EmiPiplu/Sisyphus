#pragma once

#include <stdint.h>

namespace x86_64::idt {

    void init();
    bool verify();

    bool set_ist(
        uint8_t vector,
        uint8_t ist
    );

    void enable_emergency_stacks();

}