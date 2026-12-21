#pragma once

#include <stdint.h>

namespace boot {
    struct InterruptTopology;
}

namespace x86_64::ioapic {
    struct Controller;
}

namespace x86_64::irq_routing {

    struct LegacyRoute {
        uint32_t gsi;
        uint32_t pin;

        bool overridden;
        bool active_low;
        bool level_triggered;

        const ioapic::Controller* controller;
    };

    const char* resolve_isa(
        const boot::InterruptTopology& topology,
        uint8_t irq,
        LegacyRoute& out
    );

}