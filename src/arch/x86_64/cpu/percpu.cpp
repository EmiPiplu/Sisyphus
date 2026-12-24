#include "percpu.hpp"
#include "registers.hpp"
#include <arch/x86_64/smp/smp.hpp>

namespace x86_64::percpu {

    static constexpr uint32_t IA32_GS_BASE =
        0xC0000101;

    static CpuLocal records[smp::MAX_PROCESSORS] {};

    bool prepare(
        uint32_t index,
        uint32_t apic_id
    ) {
        if (index >= smp::MAX_PROCESSORS) {
            return false;
        }

        auto& cpu = records[index];

        if (cpu.self) {
            return false;
        }

        cpu.self = &cpu;
        cpu.index = index;
        cpu.apic_id = apic_id;

        return true;
    }

    bool activate(uint32_t index) {
        if (index >= smp::MAX_PROCESSORS) {
            return false;
        }

        auto& cpu = records[index];

        if (cpu.self != &cpu ||
            cpu.index != index) {
            return false;
        }

        const auto base =
            reinterpret_cast<uint64_t>(&cpu);

        write_msr(IA32_GS_BASE, base);

        if (read_msr(IA32_GS_BASE) != base) {
            return false;
        }

        return current() == &cpu;
    }

}