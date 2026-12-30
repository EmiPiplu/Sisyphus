#include "dma.hpp"

#include <drivers/firmware/acpi/tables.hpp>
#include <drivers/iommu/iommu.hpp>
#include <lib/memory.hpp>

namespace memory::dma {

    namespace iommu = drivers::iommu;

    static bool initialised = false;
    static bool catalogue_valid = false;
    static bool other_remapper = false;

    static unsigned ivrs_count = 0;

    void initialise() {
        if (initialised) {
            return;
        }

        initialised = true;

        if (!acpi::root().bytes ||
            !acpi::table_count()) {

            return;
        }

        catalogue_valid = true;

        for (uint32_t i = 0;
             i < acpi::table_count();
             ++i) {

            acpi::Table table {};

            if (!acpi::table_at(i, table)) {
                catalogue_valid = false;
                continue;
            }

            if (memcmp(
                    table.bytes,
                    "IVRS",
                    4
                ) == 0) {

                ++ivrs_count;
            }

            if (memcmp(table.bytes, "DMAR", 4) == 0 ||
                memcmp(table.bytes, "VIOT", 4) == 0 ||
                memcmp(table.bytes, "IORT", 4) == 0) {

                other_remapper = true;
            }
        }
    }

    static const char* assess(
        Requester requester,
        uint64_t& limit
    ) {
        if (!catalogue_valid) {
            return "ACPI catalogue incomplete";
        }

        if (other_remapper) {
            return "Unsupported DMA remapping topology";
        }

        const auto& inv = iommu::inventory();

        if (!ivrs_count) {
            if (inv.ivrs_present ||
                inv.dmar_present) {

                return "Inconsistent IOMMU inventory";
            }

            // Conventional x86 PCI direct DMA assumption.
            return nullptr;
        }

        if (ivrs_count != 1 ||
            !inv.ivrs_present ||
            !inv.ivrs_valid ||
            inv.dmar_present ||
            !inv.topology_complete ||
            !inv.memory_complete) {

            return "Incomplete AMD IOMMU inventory";
        }

        if (inv.ivinfo & 2u) {
            return "Firmware advertises pre-boot DMA remapping";
        }

        if (inv.ivmd_count) {
            return "IVMD memory requirements not implemented";
        }

        unsigned matches = 0;

        for (unsigned i = 0;
             i < inv.amd_count;
             ++i) {

            const auto& u = inv.amd_units[i];

            // v1 deliberately requires all described AMD units
            // to have a verified disabled translation state.

            if (!u.pci_verified ||
                !u.register_access_verified ||
                u.translation == iommu::TranslationState::Unknown) {
                return "IOMMU live state unknown";
            }

            if (u.translation !=
                    iommu::TranslationState::Disabled) {

                return "Translated DMA backend not implemented";
            }

            if (u.segment != requester.segment) {
                continue;
            }

            bool matched = false;

            for (unsigned j = 0;
                 j < u.scope_count;
                 ++j) {

                const auto& s =
                    inv.scopes[u.scope_first + j];

                if (s.type == 0x01) {
                    matched = true;
                    continue;
                }

                if (s.type == 0x48) {
                    if (requester.id == s.source) {
                        return "Special requester identity unresolved";
                    }

                    continue;
                }

                if ((s.type == 0x42 ||
                     s.type == 0x43) &&
                    requester.id == s.source) {

                    return "Requester is an unresolved alias target";
                }

                if (requester.id < s.first ||
                    requester.id > s.last) {

                    continue;
                }

                switch (s.type) {
                    case 0x02:
                    case 0x03:
                    case 0x46:
                    case 0x47:

                        matched = true;
                        break;

                    case 0x42:
                    case 0x43:
                    case 0xf0:

                        return "Requester alias or ACPI identity unresolved";

                    default:

                        return "Unsupported requester scope";
                }
            }

            if (matched) {
                ++matches;
            }
        }

        if (matches != 1) {
            return "IOMMU requester coverage not conclusive";
        }

        const unsigned spa =
            (inv.ivinfo >> 8) & 0x7f;

        if (spa < 12 || spa > 64) {
            return "Invalid IOMMU physical address width";
        }

        if (spa < 64) {
            const uint64_t platform_limit =
                1ull << spa;

            if (platform_limit < limit) {
                limit = platform_limit;
            }
        }

        return nullptr;
    }

    Device attach(
        Requester requester,
        unsigned address_bits
    ) {
        Device device;

        device.requester_ = requester;

        if (address_bits < 12 ||
            address_bits > 64) {

            device.detail_ =
                "Unsupported DMA address width";

            return device;
        }

        device.limit_ =
            address_bits == 64
                ? LIMIT_64BIT
                : 1ull << address_bits;

        if (const char* error =
                assess(requester, device.limit_)) {

            device.detail_ = error;

            return device;
        }

        device.backend_ = Backend::Direct;

        device.detail_ =
            ivrs_count
                ? "Verified disabled IOMMU, direct DMA"
                : "No remapper advertised, conventional direct DMA";

        return device;
    }

}