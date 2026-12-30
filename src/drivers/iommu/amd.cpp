#include "amd.hpp"

#include <drivers/firmware/acpi/tables.hpp>
#include <boot/sentinel/boot_protocol.hpp>
#include <arch/x86_64/paging/paging.hpp>
#include <config.hpp>

namespace drivers::iommu::amd {

    using boot::read_u16;
    using boot::read_u32;
    using boot::read_u64;

    const char* parse_ivrs(
        const acpi::Table& table,
        Inventory& result
    ) {
        if (!table.bytes || table.length < 48) {
            return "Truncated IVRS header";
        }

        result.ivinfo = read_u32(table.bytes + 36);

        uint32_t offset = 48;

        while (offset < table.length) {
            const uint32_t remaining =
                table.length - offset;

            if (remaining < 4) {
                return "Truncated IVRS block header";
            }

            const auto* p = table.bytes + offset;
            const uint8_t type = p[0];
            const uint16_t length = read_u16(p + 2);

            if (length < 4 || length > remaining) {
                return "Invalid IVRS block length";
            }

            if (type == 0x10 ||
                type == 0x11 ||
                type == 0x40) {

                const uint16_t header_length =
                    type == 0x10 ? 24 : 40;

                if (length < header_length) {
                    return "Truncated IVHD";
                }

                if (type != 0x10 &&
                    !(result.ivinfo & 1u)) {

                    return "Extended IVHD without EFR support";
                }

                AmdUnit unit {};

                unit.ivhd_type = type;
                unit.flags = p[1];
                unit.block_offset = offset;
                unit.block_length = length;
                unit.header_length = header_length;

                unit.device_id = read_u16(p + 4);
                unit.capability_offset = read_u16(p + 6);
                unit.mmio_physical = read_u64(p + 8);
                unit.segment = read_u16(p + 16);
                unit.iommu_info = read_u16(p + 18);
                unit.attributes = read_u32(p + 20);

                if (!unit.mmio_physical ||
                    (unit.mmio_physical & 0x3fff) ||
                    unit.capability_offset < 0x40 ||
                    unit.capability_offset > 0xf4 ||
                    (unit.capability_offset & 3)) {

                    return "Invalid IVHD register location";
                }

                if (type != 0x10) {
                    unit.firmware_efr_present = true;
                    unit.firmware_efr = read_u64(p + 24);
                }

                ++result.ivhd_count;

                AmdUnit* existing = nullptr;

                for (unsigned i = 0;
                     i < result.amd_count;
                     ++i) {

                    auto& old = result.amd_units[i];

                    if (old.segment == unit.segment &&
						old.device_id == unit.device_id &&
						old.capability_offset == unit.capability_offset) {

						existing = &old;
						break;
					}
                }

                if (existing) {
                    if (existing->mmio_physical !=
							unit.mmio_physical) {

						return "Conflicting IVHD definitions";
					}

                    if (unit.ivhd_type >
                        existing->ivhd_type) {

                        *existing = unit;
                    }
                } else {
                    if (result.amd_count == MAX_AMD_UNITS) {
                        return "AMD IOMMU inventory full";
                    }

                    result.amd_units[result.amd_count++] =
                        unit;
                }

            } else if (type >= 0x20 && type <= 0x22) {

                if (length < 32) {
                    return "Truncated IVMD";
                }

                ++result.ivmd_count;

            } else {
                ++result.unknown_count;
            }

            offset += length;
        }

        return nullptr;
    }

    static uint32_t read32(
        uint64_t base,
        unsigned offset
    ) {
        return *reinterpret_cast<
            volatile const uint32_t*
        >(base + offset);
    }

    static uint64_t read64(
        uint64_t base,
        unsigned offset
    ) {
        return *reinterpret_cast<
            volatile const uint64_t*
        >(base + offset);
    }

    // Temporary read-only adapter until this can share
    // the PCI subsystem's ECAM access interface.
    static bool map_pci_function(
        const boot::BootSnapshot& snapshot,
        const acpi::Table* mcfg,
        const AmdUnit& unit,
        uint64_t& mapped
    ) {
        if (!mcfg ||
            !mcfg->bytes ||
            mcfg->length < 44 ||
            (mcfg->length - 44) % 16) {

            return false;
        }

        const unsigned bus = unit.device_id >> 8;

        uint64_t physical = 0;
        bool found = false;

        for (uint32_t offset = 44;
             offset < mcfg->length;
             offset += 16) {

            const auto* p = mcfg->bytes + offset;

            if (read_u16(p + 8) != unit.segment) {
                continue;
            }

            if (p[10] > p[11]) {
                return false;
            }

            if (bus < p[10] || bus > p[11]) {
                continue;
            }

            const uint64_t base = read_u64(p);

            const uint64_t delta =
                uint64_t(unit.device_id) << 12;

            if (found ||
                !base ||
                (base & 0xfffffull) ||
                base > UINT64_MAX - delta) {

                return false;
            }

            physical = base + delta;
            found = true;
        }

        return found && x86_64::paging::map_mmio_page(
            snapshot,
            physical,
            mapped
        );
    }

    static bool find_capability(
        uint64_t cfg,
        uint16_t target
    ) {
        // PCI status bit 4 advertises conventional
        // capabilities.

        if (!(read32(cfg, 4) & (1u << 20))) {
            return false;
        }

        unsigned offset = read32(cfg, 0x34) & 0xffu;
        uint64_t visited = 0;

        while (offset) {
            if (offset < 0x40 ||
                offset > 0xfc ||
                (offset & 3)) {

                return false;
            }

            const uint64_t bit =
                1ull << (offset / 4);

            if (visited & bit) {
                return false;
            }

            visited |= bit;

            const uint32_t header =
                read32(cfg, offset);

            if (header == UINT32_MAX) {
                return false;
            }

            if (offset == target) {
                return (header & 0xff) == 0x0f &&
                    ((header >> 16) & 7) == 3;
            }

            offset = (header >> 8) & 0xff;
        }

        return false;
    }

	    static bool hypervisor_present() {
        uint32_t eax = 1;
        uint32_t ebx;
        uint32_t ecx = 0;
        uint32_t edx;

        asm volatile(
            "cpuid"
            : "+a"(eax), "=b"(ebx),
              "+c"(ecx), "=d"(edx)
        );

        return (ecx & (1u << 31)) != 0;
    }

    static bool qemu_fixed_mmio_candidate(
        const AmdUnit& unit,
        uint32_t pci_id,
        uint32_t low,
        uint32_t high
    ) {
        if (!config::QEMU_AMDVI_FIXED_MMIO ||
            !hypervisor_present()) {
            return false;
        }

        if (pci_id != 0x00001022u ||
            unit.ivhd_type != 0x10 ||
            unit.mmio_physical != 0xfed80000ull ||
            unit.mmio_decode_enabled ||
            ((unit.pci_capability >> 19) & 31u) != 0 ||
            !(unit.pci_capability & (1u << 27))) {
            return false;
        }

        // Old QEMU encoded the address in 16-bit halves.
        // Accept only that exact encoding or the corrected one.
        return (low == 0 && high == 0xfed8u) ||
               (low == 0xfed80000u && high == 0);
    }

    const char* inspect(
        const boot::BootSnapshot& snapshot,
        const acpi::Table* mcfg,
        AmdUnit& unit
    ) {
        unit.register_access_verified = false;
        unit.qemu_fixed_mmio_quirk = false;
        unit.translation = TranslationState::Unknown;
        unit.hardware_efr_valid = false;

        uint64_t cfg = 0;

        if (!map_pci_function(
                snapshot,
                mcfg,
                unit,
                cfg
            )) {
            return "PCI configuration space unavailable";
        }

        const uint32_t pci_id = read32(cfg, 0);

        if ((pci_id & 0xffff) != 0x1022 ||
            (read32(cfg, 8) >> 8) != 0x080600 ||
            ((read32(cfg, 0x0c) >> 16) & 0x7f) != 0) {
            return "IVHD does not identify an AMD IOMMU function";
        }

        const auto cap = unit.capability_offset;

        if (!find_capability(cfg, cap)) {
            return "AMD IOMMU capability not verified";
        }

        const uint32_t low = read32(cfg, cap + 4);
        const uint32_t high = read32(cfg, cap + 8);

        unit.pci_verified = true;
        unit.pci_capability = read32(cfg, cap);
        unit.mmio_decode_enabled = (low & 1u) != 0;

        unit.pci_mmio_base =
            (uint64_t(high) << 32) |
            (low & 0xffffc000u);

        const bool quirk = qemu_fixed_mmio_candidate(
            unit, pci_id, low, high
        );

        if (!quirk) {
            if (!unit.mmio_decode_enabled) {
                return "MMIO decoding not enabled";
            }

            if (unit.pci_mmio_base != unit.mmio_physical) {
                return "PCI and IVRS MMIO addresses disagree";
            }
        }

        uint64_t mapped = 0;

        if (!x86_64::paging::map_mmio_page(
                snapshot,
                unit.mmio_physical,
                mapped
            )) {
            return "IOMMU MMIO mapping rejected";
        }

        if (unit.pci_capability & (1u << 27)) {
            unit.hardware_efr = read64(mapped, 0x30);

            if (unit.hardware_efr == UINT64_MAX) {
                return "IOMMU feature register unavailable";
            }

            if (quirk && unit.hardware_efr != 0x29d3ull) {
                return "QEMU IOMMU feature signature mismatch";
            }

            unit.hardware_efr_valid = true;
        }

        unit.control = read64(mapped, 0x18);

        if (unit.control == UINT64_MAX) {
            return "IOMMU control register unavailable";
        }

        unit.translation = (unit.control & 1)
            ? TranslationState::Enabled
            : TranslationState::Disabled;

        unit.qemu_fixed_mmio_quirk = quirk;
        unit.register_access_verified = true;

        return nullptr;
    }

}