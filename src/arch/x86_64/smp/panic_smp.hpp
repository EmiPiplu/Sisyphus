#pragma once

#include <stdint.h>

namespace x86_64::panic_smp {

    struct StopReport {
        uint32_t owner_apic_id;
        uint32_t expected;
        uint32_t acknowledged;
        uint32_t send_errors;
    };

    // Once per CPU, after its NMI stack and IDT are installed.
    bool register_cpu(uint32_t index, uint32_t apic_id);

    // First caller owns the panic report.
    bool claim();

    // Owner only; never takes a normal kernel lock.
    StopReport stop_others();

    // True: an NMI on the owner was consumed.
    // False: unexpected NMI, use the normal exception path.
    // Other CPUs stop without returning.
    bool handle_nmi();

    [[noreturn]] void stop_current();

}