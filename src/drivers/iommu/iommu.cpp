#include "iommu.hpp"
#include "amd.hpp"
#include "topology.hpp"

#include <drivers/firmware/acpi/tables.hpp>
#include <kernel/log/log.hpp>

namespace drivers::iommu {

    using kernel::KLog;
    using kernel::LogLevel;

    static Inventory state {};

    const Inventory& inventory() {
        return state;
    }

    static unsigned bit(
        uint64_t value,
        unsigned position
    ) {
        return unsigned((value >> position) & 1u);
    }

    static unsigned field(
        uint64_t value,
        unsigned position,
        unsigned width
    ) {
        return unsigned(
            (value >> position) &
            ((1ull << width) - 1)
        );
    }

    static void log_efr(
        uint64_t efr,
        const char* source
    ) {
        KLog(
            LogLevel::Info,
            "  EFR (%s): Pref=%u PPR=%u XT=%u NX=%u GT=%u",
            source,
            bit(efr, 0),
            bit(efr, 1),
            bit(efr, 2),
            bit(efr, 3),
            bit(efr, 4)
        );

        KLog(
            LogLevel::Info,
            "  EFR: IA=%u GA=%u HE=%u PC=%u US=%u",
            bit(efr, 6),
            bit(efr, 7),
            bit(efr, 8),
            bit(efr, 9),
            bit(efr, 37)
        );

        const unsigned hats =
            field(efr, 10, 2);

        const unsigned gats =
            field(efr, 12, 2);

        const unsigned glx =
            field(efr, 14, 2);

        const unsigned pas =
            field(efr, 32, 5);

        KLog(
            LogLevel::Info,
            "  Host translation levels=%u (0=reserved)",
            hats == 3
                ? 0u
                : hats + 4
        );

        if (bit(efr, 4)) {
            KLog(
                LogLevel::Info,
                "  Guest translation levels=%u GCR3 levels=%u PASID bits=%u",

                gats == 3
                    ? 0u
                    : gats + 4,

                glx == 3
                    ? 0u
                    : glx + 1,

                pas > 19
                    ? 0u
                    : pas + 1
            );
        }

        KLog(
            LogLevel::Info,
            "  Device table segments=%u",
            1u << field(efr, 38, 2)
        );
    }

    static void log_unit(
        const AmdUnit& u,
        const char* error
    ) {
        KLog(
            LogLevel::Info,
            "AMD IOMMU %04x:%02x:%02x.%u IVHD=%02x",
            unsigned(u.segment),
            unsigned(u.device_id >> 8),
            unsigned((u.device_id >> 3) & 31),
            unsigned(u.device_id & 7),
            unsigned(u.ivhd_type)
        );

        KLog(
            LogLevel::Info,
            "  Base=%016llx CAP=%02x",
            (unsigned long long)u.mmio_physical,
            unsigned(u.capability_offset)
        );

        if (u.pci_verified) {
            KLog(
                LogLevel::Info,
                "  CAP revision=%u ATS=%u EFR=%u MMIO=%u",
                unsigned((u.pci_capability >> 19) & 31),
                unsigned((u.pci_capability >> 24) & 1),
                unsigned((u.pci_capability >> 27) & 1),
                unsigned(u.mmio_decode_enabled)
            );
        }

		if (u.pci_verified) {
            KLog(
                LogLevel::Info,
                "  PCI base=%016llx register access=%s",
                static_cast<unsigned long long>(
                    u.pci_mmio_base
                ),
                u.register_access_verified
                    ? "verified"
                    : "unknown"
            );
        }

        if (u.qemu_fixed_mmio_quirk) {
            KLog(
                LogLevel::Warn,
                "  QEMU fixed-MMIO compatibility profile active"
            );
        }

        if (error) {
            KLog(
                LogLevel::Warn,
                "  Live state unknown: %s",
                error
            );
        } else {
            KLog(
                LogLevel::Info,
                "  Control=%016llx translation=%s",
                (unsigned long long)u.control,

                u.translation == TranslationState::Enabled
                    ? "enabled"
                    : "disabled"
            );
        }

        if (u.firmware_efr_present) {
            KLog(
                LogLevel::Info,
                "  Firmware EFR=%016llx",
                (unsigned long long)u.firmware_efr
            );
        }

        if (u.hardware_efr_valid) {
            KLog(
                LogLevel::Info,
                "  Hardware EFR=%016llx",
                (unsigned long long)u.hardware_efr
            );

            if (u.firmware_efr_present &&
                u.firmware_efr != u.hardware_efr) {

                KLog(
                    LogLevel::Warn,
                    "  Firmware and hardware EFR differ"
                );
            }
        }

        if (u.firmware_efr_present) {
            log_efr(u.firmware_efr, "IVRS");

        } else if (u.hardware_efr_valid) {
            log_efr(u.hardware_efr, "live");

        } else if (u.ivhd_type == 0x10) {
            KLog(
                LogLevel::Info,
                "  Legacy IVHD feature field=%08x",
                u.attributes
            );
        }
    }

    void discover(
        const boot::BootSnapshot& snapshot
    ) {
        // One-shot BSP discovery.
        // Inventory starts zeroed in BSS.
        static bool discovered = false;

        if (discovered) {
            return;
        }

        discovered = true;

        acpi::Table ivrs {};
        acpi::Table dmar {};
        acpi::Table mcfg {};

        state.ivrs_present =
            acpi::find_table("IVRS", ivrs);

        state.dmar_present =
            acpi::find_table("DMAR", dmar);

        if (state.dmar_present) {
            KLog(
                LogLevel::Info,
                "IOMMU: Intel DMAR present (not decoded)"
            );
        }

        if (!state.ivrs_present) {
            if (!state.dmar_present) {
                KLog(
                    LogLevel::Info,
                    "IOMMU: no validated IVRS or DMAR"
                );
            }

            return;
        }

        if (const char* error =
                amd::parse_ivrs(ivrs, state)) {

            state.amd_count = 0;

            KLog(
                LogLevel::Warn,
                "IVRS rejected: %s",
                error
            );

            return;
        }

        state.ivrs_valid = true;

        amd::parse_topology(ivrs, state);

        KLog(
            LogLevel::Info,
            "IVRS: SPA=%u bits VA=%u bits IVinfo=%08x",
            unsigned((state.ivinfo >> 8) & 0x7f),
            unsigned((state.ivinfo >> 15) & 0x7f),
            state.ivinfo
        );

        KLog(
            LogLevel::Info,
            "IVRS: %u IVHD, %u IVMD, %u unknown; %u AMD units",
            state.ivhd_count,
            state.ivmd_count,
            state.unknown_count,
            state.amd_count
        );

        const auto* pci =
            acpi::find_table("MCFG", mcfg)
                ? &mcfg
                : nullptr;

        unsigned pci_verified = 0;
        unsigned inspected = 0;

        for (unsigned i = 0;
             i < state.amd_count;
             ++i) {

            auto& unit = state.amd_units[i];

            const char* error =
                amd::inspect(snapshot, pci, unit);

            log_unit(unit, error);

            if (unit.pci_verified) {
                ++pci_verified;
            }

            if (!error) {
                ++inspected;
            }
        }

        amd::log_topology(state);

        KLog(
            inspected == state.amd_count &&
            inspected
                ? LogLevel::Ok
                : LogLevel::Info,

            "IOMMU: %u described, %u PCI verified, %u live (read-only)",
            state.amd_count,
            pci_verified,
            inspected
        );
    }

    void report_requester(
        uint16_t segment,
        uint16_t requester_id
    ) {
        KLog(
            LogLevel::Info,
            "DMA scope %04x:%02x:%02x.%u",
            unsigned(segment),
            unsigned(requester_id >> 8),
            unsigned((requester_id >> 3) & 31),
            unsigned(requester_id & 7)
        );

        if (!state.ivrs_valid) {
            KLog(
                LogLevel::Info,
                "  AMD firmware routing unavailable"
            );

            return;
        }

        amd::report_requester(
            state,
            segment,
            requester_id
        );
    }

}