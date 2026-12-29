#include "power.hpp"

#include <stdint.h>

#include <arch/x86_64/io.hpp>
#include <arch/x86_64/smp/panic_smp.hpp>

#include <boot/sentinel/boot_protocol.hpp>

#include <drivers/firmware/acpi/tables.hpp>
#include <drivers/firmware/acpi/sleep_types.hpp>
#include <drivers/serial/serial.hpp>

#include <lib/printf.hpp>

namespace kernel::power {

    namespace {

        constexpr uint32_t RESET_REG_SUP =
            1u << 10;

        constexpr uint32_t HW_REDUCED_ACPI =
            1u << 20;

        constexpr uint16_t SCI_EN =
            1u << 0;

        constexpr uint16_t SLP_TYP_MASK =
            7u << 10;

        constexpr uint16_t SLP_EN =
            1u << 13;

        // Validate a Generic Address Structure
        // describing a System I/O register.
        bool io_register(
            const uint8_t* gas,
            uint8_t width,
            uint8_t access,
            uint16_t& port
        ) {
            const uint64_t address =
                boot::read_u64(gas + 4);

            if (gas[0] != 1 ||
                gas[1] != width ||
                gas[2] != 0 ||
                (gas[3] != 0 && gas[3] != access) ||
                !address ||
                address > 0x10000u - width / 8) {

                return false;
            }

            port = uint16_t(address);

            return true;
        }

        bool pm1_port(
            const acpi::Table& fadt,
            uint32_t legacy,
            uint32_t extended,
            uint16_t& port
        ) {
            // Prefer the extended GAS descriptor.
            if (fadt.length >= extended + 12 &&
                boot::read_u64(
                    fadt.bytes + extended + 4
                )) {

                return io_register(
                    fadt.bytes + extended,
                    16,
                    2,
                    port
                );
            }

            const uint32_t address =
                boot::read_u32(
                    fadt.bytes + legacy
                );

            if (address > 0xFFFE) {
                return false;
            }

            port = uint16_t(address);

            return true;
        }

        // Irreversible terminal CPU stop.
        //
        // No ordinary kernel locks may be
        // acquired after this function.
        void stop_processors() {
            namespace stop = x86_64::panic_smp;

            asm volatile(
                "cli"
                ::: "memory", "cc"
            );

            if (!stop::claim()) {
                stop::stop_current();
            }

            const auto report =
                stop::stop_others();

            if (report.acknowledged !=
                report.expected) {

                serial::raw::write(
                    "Power transition: "
                    "peer stop failed; halted.\n"
                );

                stop::stop_current();
            }

            asm volatile(
                "sfence; mfence"
                ::: "memory"
            );
        }

    }

    const char* reboot() {
        acpi::Table fadt {};

        if (!acpi::find_table("FACP", fadt) ||
            fadt.length < 129) {

            return "No ACPI reset register";
        }

        if (!(boot::read_u32(
                fadt.bytes + 112
            ) & RESET_REG_SUP)) {

            return "ACPI reset not advertised";
        }

        uint16_t port;

        if (!io_register(
                fadt.bytes + 116,
                8,
                1,
                port
            )) {

            return "Unsupported ACPI reset register";
        }

        const uint8_t value =
            fadt.bytes[128];

        printf(
            "ACPI reset: port 0x%04x, value 0x%02x\n",
            unsigned(port),
            unsigned(value)
        );

        printf(
            "Stopping processors and rebooting...\n"
        );

        stop_processors();

        x86_64::out8(port, value);

        // Reset is supposed to be terminal.
        // Never resume a partially stopped kernel.
        x86_64::panic_smp::stop_current();
    }

    const char* shutdown() {
        acpi::Table fadt {};

        if (!acpi::find_table("FACP", fadt) ||
            fadt.length < 116) {

            return "No usable FADT";
        }

        if (boot::read_u32(fadt.bytes + 112) &
            HW_REDUCED_ACPI) {

            return "Hardware-reduced sleep not supported yet";
        }

        // This backend supports word-sized
        // conventional PM1 control registers.
        if (fadt.bytes[89] != 2) {
            return "Unsupported PM1 control block length";
        }

        uint16_t a;
        uint16_t b;

        if (!pm1_port(fadt, 64, 172, a) ||
            !a ||
            !pm1_port(fadt, 68, 184, b) ||
            (b && (
                a == b ||
                a + 1 == b ||
                b + 1 == a
            ))) {

            return "Unsupported PM1 control register";
        }

        acpi::Table dsdt {};

        if (!acpi::find_dsdt(dsdt)) {
            return "No validated DSDT";
        }

        acpi::SleepTypes types {};

        if (const char* err =
                acpi::read_s5(dsdt, types)) {

            return err;
        }

        const uint16_t current_a =
            x86_64::in16(a);

        if (!(current_a & SCI_EN)) {
            return "ACPI mode not enabled";
        }

        const uint16_t current_b =
            b ? x86_64::in16(b) : 0;

        const uint16_t value_a =
            (current_a & ~(SLP_TYP_MASK | SLP_EN)) |
            (uint16_t(types.a) << 10);

        const uint16_t value_b =
            (current_b & ~(SLP_TYP_MASK | SLP_EN)) |
            (uint16_t(types.b) << 10);

        printf(
            "ACPI S5: PM1a=0x%04x PM1b=0x%04x type=%u/%u\n",
            unsigned(a),
            unsigned(b),
            unsigned(types.a),
            unsigned(types.b)
        );

        printf(
            "Stopping processors and powering off...\n"
        );

        stop_processors();

        // Program both sleep types before
        // asserting the sleep-enable bits.

        x86_64::out16(a, value_a);

        if (b) {
            x86_64::out16(b, value_b);
        }

        x86_64::out16(
            a,
            value_a | SLP_EN
        );

        if (b) {
            x86_64::out16(
                b,
                value_b | SLP_EN
            );
        }

        // If firmware fails to power off,
        // remain halted.
        x86_64::panic_smp::stop_current();
    }

}