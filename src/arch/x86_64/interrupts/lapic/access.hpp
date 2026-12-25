#pragma once

#include <arch/x86_64/interrupts/apic.hpp>

namespace x86_64::apic::detail {

    inline constexpr uint32_t APIC_BASE_MSR = 0x1B;

    inline constexpr uint64_t BSP =
        1ull << 8;

    inline constexpr uint64_t X2APIC_ENABLE =
        1ull << 10;

    inline constexpr uint64_t APIC_ENABLE =
        1ull << 11;

    inline constexpr uint64_t BASE_MASK =
        0x000FFFFFFFFFF000ull;

	inline constexpr uint32_t LVT_MASK =
    	1u << 16;

	inline constexpr uint32_t DELIVERY_MASK =
		7u << 8;

	inline constexpr uint32_t DELIVERY_NMI =
		4u << 8;

	inline constexpr uint32_t DELIVERY_SMI =
		2u << 8;

    inline constexpr uint32_t REG_ID      = 0x020;
    inline constexpr uint32_t REG_VERSION = 0x030;
    inline constexpr uint32_t REG_EOI     = 0x0B0;
    inline constexpr uint32_t REG_SVR     = 0x0F0;
	inline constexpr uint32_t REG_TPR = 0x080;
	inline constexpr uint32_t REG_ISR = 0x100;
	inline constexpr uint32_t REG_IRR = 0x200;

	inline constexpr uint32_t REG_LVT_CMCI    = 0x2F0;
	inline constexpr uint32_t REG_LVT_TIMER   = 0x320;
	inline constexpr uint32_t REG_LVT_THERMAL = 0x330;
	inline constexpr uint32_t REG_LVT_PERF    = 0x340;
	inline constexpr uint32_t REG_LVT_LINT0   = 0x350;
	inline constexpr uint32_t REG_LVT_LINT1   = 0x360;
	inline constexpr uint32_t REG_LVT_ERROR   = 0x370;

	inline constexpr uint32_t REG_TIMER_INITIAL = 0x380;

    struct AccessState {
        Mode mode;
        uint64_t mmio_base;
        uint64_t physical_base;
    };

    // BSP-only, after successful hardware discovery.
    void record_access(
        Mode mode,
        uint64_t mmio_base,
        uint64_t physical_base
    );

    // Immutable after BSP setup, before AP startup.
    const AccessState& access_state();

    uint32_t read_register(
        Mode mode, uint64_t base, uint32_t offset
    );

    uint32_t read(uint32_t reg);
    void write(uint32_t reg, uint32_t value);
    bool interrupts_disabled();

	struct CpuidResult {
		uint32_t eax;
		uint32_t ebx;
		uint32_t ecx;
		uint32_t edx;
	};

    CpuidResult cpuid(uint32_t leaf);

}
