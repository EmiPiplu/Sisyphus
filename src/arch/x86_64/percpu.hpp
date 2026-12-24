#pragma once

#include <stdint.h>
#include <stddef.h>

namespace x86_64::percpu {

    struct alignas(64) CpuLocal {
        CpuLocal* self;

        uint32_t index;
        uint32_t apic_id;
    };

    static_assert(offsetof(CpuLocal, self) == 0);
    static_assert(sizeof(CpuLocal) == 64);

    // BSP only, before the target processor starts
    // using its record.
    bool prepare(
        uint32_t index,
        uint32_t apic_id
    );

    // Execute on the processor that owns this record,
    // with interrupts disabled.
    bool activate(uint32_t index);

    // Valid only after activate() on this processor.
    inline CpuLocal* current() {
        CpuLocal* cpu;

        asm volatile(
            "movq %%gs:0, %0"
            : "=r"(cpu)
            :
            : "memory"
        );

        return cpu;
    }

}