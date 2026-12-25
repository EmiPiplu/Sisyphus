#pragma once

#include "gdt.hpp"
#include <arch/x86_64/interrupts/vectors.hpp>

namespace x86_64::descriptors {

    using Gdt = uint64_t[5];

    struct [[gnu::packed]] Tss {
        uint32_t reserved0;
        uint64_t rsp[3];
        uint64_t reserved1;
        uint64_t ist[7];
        uint64_t reserved2;
        uint16_t reserved3;
        uint16_t iomap_base;
    };

    static_assert(sizeof(Tss) == 104);
    static_assert(offsetof(Tss, rsp) == 4);
    static_assert(offsetof(Tss, ist) == 36);
    static_assert(offsetof(Tss, iomap_base) == 102);

    struct alignas(16) CpuTables {
        Gdt gdt;
        alignas(16) Tss tss;
    };

    struct Gate {
        uint16_t offset_low;
        uint16_t selector;

        uint8_t ist;
        uint8_t attributes;

        uint16_t offset_middle;
        uint32_t offset_high;
        uint32_t reserved;
    };

    static_assert(sizeof(Gate) == 16);
    static_assert(offsetof(Gate, offset_high) == 8);
    static_assert(offsetof(Gate, reserved) == 12);
    static_assert(vectors::COUNT == 256);

    using Idt = Gate[vectors::COUNT];

    struct StackRange {
        uint64_t bottom;
        uint64_t top;
    };

    struct IstStacks {
        StackRange ranges[3];
    };

    template<size_t N>
    StackRange stack_range(
        const uint8_t (&stack)[N]
    ) {
        return {
            reinterpret_cast<uint64_t>(stack),
            reinterpret_cast<uint64_t>(stack + N)
        };
    }

    template<typename Entry, size_t N>
    gdt::DescriptorTablePointer pointer(
        const Entry (&table)[N]
    ) {
        static_assert(sizeof(table) <= 65536);

        return {
            static_cast<uint16_t>(sizeof(table) - 1),
            reinterpret_cast<uint64_t>(table)
        };
    }

    CpuTables& bsp_tables();

    void prepare_gdt(Gdt& table);

    void install_tss_descriptor(
        Gdt& table,
        uint64_t base,
        uint32_t limit
    );

    // BSP only, before the target CPU may use these tables.
    bool prepare_tss(
        CpuTables& tables,
        uint32_t cpu_index,
        uint64_t rsp0,
        const IstStacks& stacks
    );

    // Lock-free, does not depend on GS or a loaded TSS.
    const char* stack_name(uint64_t address);

    constexpr uint8_t emergency_ist(uint8_t vector) {
        switch (vector) {
            case vectors::DOUBLE_FAULT:
                return 1;

            case vectors::NMI:
                return 2;

            case vectors::MACHINE_CHECK:
                return 3;

            default:
                return 0;
        }
    }

    inline Gate interrupt_gate(
        uint64_t handler,
        uint8_t ist = 0
    ) {
        return {
            static_cast<uint16_t>(handler),

            gdt::KERNEL_CODE,

            static_cast<uint8_t>(ist & 7),
            0x8E,

            static_cast<uint16_t>(handler >> 16),
            static_cast<uint32_t>(handler >> 32),

            0
        };
    }

    inline void load_gdt(
        const gdt::DescriptorTablePointer& gdtr
    ) {
        asm volatile(
            "lgdt %0"
            ::
            "m"(gdtr)
            : "memory"
        );
    }

    inline void load_idt(
        const gdt::DescriptorTablePointer& idtr
    ) {
        asm volatile(
            "lidt %0"
            ::
            "m"(idtr)
            : "memory"
        );
    }

    inline void load_task_register() {
        asm volatile(
            "ltr %w0"
            ::
            "r"(gdt::TSS_SELECTOR)
            : "memory"
        );
    }

    inline gdt::DescriptorTablePointer read_gdt() {
        gdt::DescriptorTablePointer result {};

        asm volatile(
            "sgdt %0"
            : "=m"(result)
            ::
            "memory"
        );

        return result;
    }

    inline gdt::DescriptorTablePointer read_idt() {
        gdt::DescriptorTablePointer result {};

        asm volatile(
            "sidt %0"
            : "=m"(result)
            ::
            "memory"
        );

        return result;
    }

    inline uint16_t read_task_register() {
        uint16_t result;

        asm volatile(
            "str %0"
            : "=r"(result)
        );

        return result;
    }

    inline uint8_t tss_access_byte(
        const Gdt& table
    ) {
        const volatile uint64_t* entry =
            &table[3];

        return static_cast<uint8_t>(*entry >> 40);
    }

    inline bool task_register_valid(
        uint16_t selector,
        uint8_t access
    ) {
        return selector == gdt::TSS_SELECTOR
            && access == 0x8B;
    }

    inline bool same_pointer(
        const gdt::DescriptorTablePointer& a,
        const gdt::DescriptorTablePointer& b
    ) {
        return a.base == b.base
            && a.limit == b.limit;
    }

    struct Segments {
        uint16_t cs;
        uint16_t ds;
        uint16_t es;
        uint16_t ss;
    };

    inline Segments read_segments() {
        Segments result {};

        asm volatile(
            "movw %%cs, %0"
            : "=r"(result.cs)
        );

        asm volatile(
            "movw %%ds, %0"
            : "=r"(result.ds)
        );

        asm volatile(
            "movw %%es, %0"
            : "=r"(result.es)
        );

        asm volatile(
            "movw %%ss, %0"
            : "=r"(result.ss)
        );

        return result;
    }

    inline bool kernel_segments(
        const Segments& segments
    ) {
        return segments.cs == gdt::KERNEL_CODE
            && segments.ds == gdt::KERNEL_DATA
            && segments.es == gdt::KERNEL_DATA
            && segments.ss == gdt::KERNEL_DATA;
    }

}