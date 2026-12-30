#pragma once

#include <stdint.h>

namespace boot {
    struct BootSnapshot;
}

namespace drivers::iommu {

    inline constexpr unsigned MAX_AMD_UNITS = 32;
    inline constexpr unsigned MAX_SCOPES = 512;
    inline constexpr unsigned MAX_IVMD = 64;

    enum class TranslationState : uint8_t {
        Unknown,
        Disabled,
        Enabled
    };

    struct DeviceScope {
        uint8_t type;
        uint8_t dte;
        uint8_t handle;
        uint8_t variety;

        uint16_t first;
        uint16_t last;
        uint16_t source;

        uint32_t extended;
        uint32_t offset;

        uint64_t hid;
        uint64_t cid;

        uint8_t uid_format;
        uint8_t uid_length;
    };

    struct MemoryDefinition {
        uint8_t type;
        uint8_t flags;

        uint16_t first;
        uint16_t last;

        uint32_t preceding_ivhd_offset;

        uint64_t physical;
        uint64_t length;
    };

    struct AmdUnit {
        uint16_t segment;
        uint16_t device_id;
        uint16_t capability_offset;

        uint8_t ivhd_type;
        uint8_t flags;

        uint64_t mmio_physical;

        uint32_t block_offset;
        uint16_t block_length;
        uint16_t header_length;
        uint16_t iommu_info;
        uint32_t attributes;

        unsigned scope_first;
        unsigned scope_count;

        const char* scope_error;

        bool firmware_efr_present;
        uint64_t firmware_efr;

        bool pci_verified;
        uint32_t pci_capability;
        bool mmio_decode_enabled;
        uint64_t pci_mmio_base;

        bool register_access_verified;
        bool qemu_fixed_mmio_quirk;

        uint64_t control;

        bool hardware_efr_valid;
        uint64_t hardware_efr;

        TranslationState translation;
    };

    struct Inventory {
        bool ivrs_present;
        bool ivrs_valid;
        bool dmar_present;

        bool topology_complete;
        bool memory_complete;

        uint32_t ivinfo;

        unsigned ivhd_count;
        unsigned ivmd_count;
        unsigned unknown_count;

        unsigned amd_count;
        AmdUnit amd_units[MAX_AMD_UNITS];

        unsigned scopes_used;
        DeviceScope scopes[MAX_SCOPES];

        unsigned memory_count;
        MemoryDefinition memory[MAX_IVMD];
    };

    void discover(const boot::BootSnapshot& snapshot);

    const Inventory& inventory();

    // Diagnostic only: not a DMA authorisation API.
    void report_requester(
        uint16_t segment,
        uint16_t requester_id
    );

}