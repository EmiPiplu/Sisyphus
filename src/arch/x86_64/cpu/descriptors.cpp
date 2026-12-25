#include "descriptors.hpp"

#include <arch/x86_64/smp/smp.hpp>

namespace x86_64::descriptors {

    static constinit CpuTables bsp {};

    struct IstRecord {
        IstStacks stacks;
        bool ready;
    };

    static constinit IstRecord records[
        smp::MAX_PROCESSORS
    ] {};

    CpuTables& bsp_tables() {
        return bsp;
    }

    void prepare_gdt(Gdt& table) {
        table[0] = 0;

        table[1] = 0x00AF9B000000FFFFull;
        table[2] = 0x00CF93000000FFFFull;

        table[3] = 0;
        table[4] = 0;
    }

    void install_tss_descriptor(
        Gdt& table,
        uint64_t base,
        uint32_t limit
    ) {
        table[3] =
            (limit & 0xFFFFull)
            | ((base & 0xFFFFFFull) << 16)
            | (0x89ull << 40)
            | ((uint64_t(limit >> 16) & 0xFull) << 48)
            | (((base >> 24) & 0xFFull) << 56);

        table[4] = base >> 32;
    }

    bool prepare_tss(
        CpuTables& tables,
        uint32_t cpu_index,
        uint64_t rsp0,
        const IstStacks& stacks
    ) {
        if (cpu_index >= smp::MAX_PROCESSORS) {
            return false;
        }

        auto& record = records[cpu_index];

        if (__atomic_load_n(
                &record.ready,
                __ATOMIC_ACQUIRE
            )) {

            return false;
        }

        for (const auto& stack : stacks.ranges) {
            if (!stack.bottom ||
                stack.top <= stack.bottom ||
                ((stack.bottom | stack.top) & 15ull)) {

                return false;
            }
        }

        tables.tss = {};

        tables.tss.rsp[0] = rsp0;

        for (unsigned i = 0; i < 3; ++i) {
            tables.tss.ist[i] =
                stacks.ranges[i].top;
        }

        tables.tss.iomap_base = sizeof(Tss);

        install_tss_descriptor(
            tables.gdt,
            reinterpret_cast<uint64_t>(&tables.tss),
            sizeof(Tss) - 1
        );

        record.stacks = stacks;

        // The bounds never change after publication.
        __atomic_store_n(
            &record.ready,
            true,
            __ATOMIC_RELEASE
        );

        return true;
    }

    const char* stack_name(uint64_t address) {
        static constexpr const char* names[] = {
            "Double fault (IST1)",
            "NMI (IST2)",
            "Machine check (IST3)"
        };

        for (const auto& record : records) {
            if (!__atomic_load_n(
                    &record.ready,
                    __ATOMIC_ACQUIRE
                )) {

                continue;
            }

            for (unsigned i = 0; i < 3; ++i) {
                const auto& stack =
                    record.stacks.ranges[i];

                if (address >= stack.bottom &&
                    address < stack.top) {

                    return names[i];
                }
            }
        }

        return "Non-IST stack";
    }

}