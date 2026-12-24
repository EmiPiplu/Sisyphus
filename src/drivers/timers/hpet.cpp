#include "hpet.hpp"

#include <drivers/firmware/acpi/tables.hpp>
#include <boot/sentinel/boot_protocol.hpp>

namespace x86_64::hpet {

    const char* discover(
        uint8_t physical_bits,
        Descriptor& out
    ) {
        acpi::Table table {};

        if (!acpi::find_table("HPET", table)) {
            return "HPET table unavailable";
        }

        if (table.length < 56) {
            return "HPET table too small";
        }

        const auto* bytes = table.bytes;
        const auto* gas = bytes + 40;

        // Require a memory-mapped register block.
        if (gas[0] != 0
            || gas[2] != 0
            || (gas[1] != 0
                && gas[1] != 32
                && gas[1] != 64)
            || (gas[3] != 0
                && gas[3] != 3
                && gas[3] != 4)) {
            return "Unsupported HPET register address";
        }

        const uint64_t physical =
            boot::read_u64(gas + 4);

        if (physical_bits < 32
            || physical_bits > 52
            || !physical
            || (physical & 0xFFF)
            || physical > (1ull << physical_bits) - 4096) {
            return "Invalid HPET physical base";
        }

        out = {
            physical,
            boot::read_u32(bytes + 36),
            boot::read_u16(bytes + 53),
            bytes[52]
        };

        return nullptr;
    }
    static constexpr uint32_t REG_CAPABILITIES     = 0x000;
    static constexpr uint32_t REG_CONFIGURATION    = 0x010;
    static constexpr uint32_t REG_INTERRUPT_STATUS = 0x020;
    static constexpr uint32_t REG_COUNTER          = 0x0F0;

    static constexpr uint32_t REG_TIMER_BASE = 0x100;
    static constexpr uint32_t TIMER_STRIDE   = 0x20;

    static constexpr uint32_t CONFIG_ENABLE = 1u << 0;
    static constexpr uint32_t CONFIG_LEGACY = 1u << 1;

    static constexpr uint32_t TIMER_LEVEL      = 1u << 1;
    static constexpr uint32_t TIMER_IRQ_ENABLE = 1u << 2;
    static constexpr uint32_t TIMER_FSB_ENABLE = 1u << 14;

    static constexpr uint32_t TIMER_PRESERVE =
        TIMER_LEVEL
        | (1u << 3)
        | (1u << 8)
        | (0x1Fu << 9);

    static uint64_t base = 0;
    static Info info {};
    static bool ready = false;

    static uint32_t read32(uint32_t offset) {
        return *reinterpret_cast<volatile uint32_t*>(
            base + offset
        );
    }

    static uint64_t read64(uint32_t offset) {
        return *reinterpret_cast<volatile uint64_t*>(
            base + offset
        );
    }

    static void write32(
        uint32_t offset,
        uint32_t value
    ) {
        *reinterpret_cast<volatile uint32_t*>(
            base + offset
        ) = value;
    }
    static uint64_t read_counter() {
        return info.counter_64bit
            ? read64(REG_COUNTER)
            : read32(REG_COUNTER);
    }

    bool available() {
        return ready;
    }

    const Info& information() {
        return info;
    }

    uint64_t counter() {
        return ready ? read_counter() : 0;
    }

    uint64_t elapsed(
        uint64_t start,
        uint64_t end
    ) {
        return info.counter_64bit
            ? end - start
            : static_cast<uint32_t>(end - start);
    }
    const char* start(
        uint64_t mapped_base,
        Info& out
    ) {
        if (ready) {
            return "HPET already initialised";
        }

        if (!mapped_base
            || (mapped_base & 0xFFF)) {
            return "Invalid HPET MMIO base";
        }

        base = mapped_base;

        const uint64_t capabilities =
            read64(REG_CAPABILITIES);

        info = {};

        info.hardware_id =
            static_cast<uint32_t>(capabilities);

        info.period_fs =
            static_cast<uint32_t>(capabilities >> 32);

        if (!info.period_fs
            || info.period_fs > 100'000'000
            || (info.hardware_id & 0xFF) == 0) {
            return "Invalid HPET capabilities";
        }

        info.frequency_hz =
            1'000'000'000'000'000ull / info.period_fs;

        info.timer_count =
            ((capabilities >> 8) & 0x1F) + 1;

        info.counter_64bit =
            (capabilities & (1ull << 13)) != 0;

        info.legacy_capable =
            (capabilities & (1ull << 15)) != 0;

        // Stop the counter and disable legacy replacement.
        write32(REG_CONFIGURATION, 0);

        if (read32(REG_CONFIGURATION)
            & (CONFIG_ENABLE | CONFIG_LEGACY)) {
            return "Failed to halt HPET";
        }

        uint32_t level_mask = 0;

        // Disable all comparator interrupt sources.
        for (uint32_t i = 0;
             i < info.timer_count;
             ++i) {

            const uint32_t offset =
                REG_TIMER_BASE + i * TIMER_STRIDE;

            const uint32_t configuration =
                read32(offset);

            if (configuration & TIMER_LEVEL) {
                level_mask |= 1u << i;
            }

            write32(
                offset,
                configuration & TIMER_PRESERVE
            );

            if (read32(offset) & (
                TIMER_IRQ_ENABLE | TIMER_FSB_ENABLE
            )) {
                return "Failed to disable HPET comparator";
            }
        }

        // Clear inherited pending level interrupts.
        write32(
            REG_INTERRUPT_STATUS,
            level_mask
        );

        // Start the main counter only.
        write32(REG_CONFIGURATION, CONFIG_ENABLE);

        if ((read32(REG_CONFIGURATION) & 3)
            != CONFIG_ENABLE) {
            write32(REG_CONFIGURATION, 0);

            return "Failed to start HPET";
        }

        // Verify the counter is actually advancing.
        const uint64_t initial = read_counter();

        for (uint32_t i = 0; i < 100'000; ++i) {
            if (read_counter() != initial) {
                out = info;
                ready = true;

                return nullptr;
            }

            asm volatile("pause" ::: "memory");
        }

        write32(REG_CONFIGURATION, 0);

        return "HPET counter is not advancing";
    }

}