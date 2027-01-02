#include "power.hpp"

#include <stdint.h>

#include <arch/x86_64/io.hpp>
#include <arch/x86_64/smp/panic_smp.hpp>

#include <boot/sentinel/boot_protocol.hpp>

#include <drivers/firmware/acpi/tables.hpp>
#include <drivers/firmware/acpi/sleep_types.hpp>
#include <drivers/serial/serial.hpp>
#include <arch/x86_64/cpu/percpu.hpp>
#include <kernel/time/clocksource.hpp>
#include <drivers/storage/nvme/lifecycle.hpp>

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

		const char* ensure_acpi_mode(
            const acpi::Table& fadt,
            uint16_t a,
            uint16_t b,
            uint16_t& current_a,
            uint16_t& current_b
        ) {
            auto read_controls = [&]() {
                current_a = x86_64::in16(a);
                current_b = b ? x86_64::in16(b) : 0;

                return current_a != UINT16_MAX &&
                    current_b != UINT16_MAX;
            };

            if (!read_controls()) {
                return "Invalid PM1 control read";
            }

            printf(
                "ACPI: PM1a_CNT=%04x PM1b_CNT=%04x SCI_EN=%u\n",
                unsigned(current_a),
                unsigned(current_b),
                unsigned(bool((current_a | current_b) & SCI_EN))
            );

            if ((current_a | current_b) & SCI_EN) {
                return nullptr;
            }

            const uint32_t smi_cmd =
                boot::read_u32(fadt.bytes + 48);

            const uint8_t acpi_enable =
                fadt.bytes[52];

            if (!smi_cmd || smi_cmd > UINT16_MAX ||
                !acpi_enable) {

                return "No usable ACPI enable command";
            }

            if (x86_64::percpu::current()->index != 0) {
                return "ACPI mode switch requires BSP";
            }

            if (!kernel::time::healthy()) {
                return "ACPI mode switch requires healthy clock";
            }

            printf(
                "ACPI: enabling via SMI_CMD=%04x value=%02x\n",
                unsigned(smi_cmd),
                unsigned(acpi_enable)
            );

            constexpr uint64_t TIMEOUT_NS = 3'000'000'000ull;
            constexpr uint64_t MAX_POLLS = 10'000'000ull;

            const uint64_t start =
                kernel::time::monotonic_ns();

            x86_64::out8(
                uint16_t(smi_cmd),
                acpi_enable
            );

            for (uint64_t i = 0; i < MAX_POLLS; ++i) {
                if (!read_controls()) {
                    return "Invalid PM1 control read after ACPI enable";
                }

                if ((current_a | current_b) & SCI_EN) {
                    printf(
                        "ACPI: mode enabled; PM1a_CNT=%04x PM1b_CNT=%04x\n",
                        unsigned(current_a),
                        unsigned(current_b)
                    );

                    return nullptr;
                }

                const uint64_t now =
                    kernel::time::monotonic_ns();

                if (!kernel::time::healthy()) {
                    return "Clock failed while enabling ACPI";
                }

                if (now - start >= TIMEOUT_NS) {
                    break;
                }

                asm volatile(
                    "pause" ::: "memory"
                );
            }

            printf(
                "ACPI: final PM1a_CNT=%04x PM1b_CNT=%04x\n",
                unsigned(current_a),
                unsigned(current_b)
            );

            return "Firmware did not acknowledge ACPI enable";
        }

		void dump_aml(
            const acpi::Table& dsdt,
            uint32_t offset,
            uint32_t count
        ) {
            if (offset >= dsdt.length) {
                return;
            }

            const uint32_t remaining =
                dsdt.length - offset;

            if (count > remaining) {
                count = remaining;
            }

            constexpr char hex[] =
                "0123456789abcdef";

            for (uint32_t i = 0; i < count;) {
                const uint32_t start =
                    offset + i;

                char line[16 * 3 + 1]{};

                unsigned pos = 0;

                for (
                    unsigned j = 0;
                    j < 16 && i < count;
                    ++j, ++i
                ) {
                    const uint8_t b =
                        dsdt.bytes[offset + i];

                    line[pos++] = hex[b >> 4];
                    line[pos++] = hex[b & 15];
                    line[pos++] = ' ';
                }

                printf(
                    "  +%08x: %s\n",
                    unsigned(start),
                    line
                );
            }
        }

        void print_s5_report(
            const acpi::Table& dsdt,
            const acpi::SleepScanReport& report
        ) {
            if (!report.reason) {
                return;
            }

            printf(
                "AML: %s\n",
                report.reason
            );

            printf(
                "  Term DSDT+%08x; operand DSDT+%08x\n",
                unsigned(report.term_offset),
                unsigned(report.operand_offset)
            );

            dump_aml(
                dsdt,
                report.term_offset,
                32
            );

            if (
                report.operand_offset >= report.term_offset
                && report.operand_offset - report.term_offset >= 32
            ) {
                dump_aml(
                    dsdt,
                    report.operand_offset,
                    16
                );
            }
        }

		bool prepare_devices_for_power_transition() {
			printf("Shutting down NVMe controllers...\n");

			if (!drivers::nvme::shutdown_all()) {
				printf(
					"NVMe shutdown failed. "
					"Power transition cancelled.\n"
				);

				return false;
			}

			printf("NVMe shutdown complete.\n");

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

	void s5info() {
        acpi::Table dsdt{};

        if (!acpi::find_dsdt(dsdt)) {
            printf("No validated DSDT\n");
            return;
        }

        printf(
            "DSDT: %u bytes\n",
            unsigned(dsdt.length)
        );

        acpi::SleepTypes types{};
        acpi::SleepScanReport report{};

        const char* error = acpi::read_s5(
            dsdt,
            types,
            &report
        );

        print_s5_report(
            dsdt,
            report
        );

        if (error) {
            printf(
                "S5 unavailable: %s\n",
                error
            );
        } else {
            printf(
                "Static S5 types: %u/%u\n",
                unsigned(types.a),
                unsigned(types.b)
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

		if (!prepare_devices_for_power_transition()) {
			return "NVMe controller shutdown failed";
		}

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

        acpi::SleepTypes types{};
        acpi::SleepScanReport report{};

        if (const char* err =
                acpi::read_s5(dsdt, types, &report)) {

            print_s5_report(dsdt, report);

            return err;
        }

        uint16_t current_a = 0;
        uint16_t current_b = 0;

        if (const char* err = ensure_acpi_mode(
                fadt,
                a,
                b,
                current_a,
                current_b
            )) {

            return err;
        }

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

		if (!prepare_devices_for_power_transition()) {
			return "NVMe controller shutdown failed";
		}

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