#pragma once

#include "controller.hpp"

namespace drivers::nvme {

    inline constexpr uint32_t
        MAX_NAMESPACES_PER_CONTROLLER = 64;

    struct NamespaceInfo {
        uint32_t nsid = 0;

        uint64_t block_count = 0;
        uint64_t capacity_blocks = 0;
        uint64_t used_blocks = 0;

        uint64_t size_bytes = 0;

        uint32_t block_size = 0;
        uint16_t metadata_bytes = 0;

        uint8_t format_index = 0;
        uint8_t format_count = 0;
        uint8_t lba_shift = 0;

        uint8_t protection_type = 0;

        bool thin_provisioned = false;
        bool extended_lba = false;

        bool identified = false;
        bool io_compatible = false;

        const char* detail = "Not identified";
    };

    struct NamespaceInventory {
        bool attempted = false;
        bool list_complete = false;

        uint32_t count = 0;
        uint32_t identified = 0;
        uint32_t compatible = 0;

        NamespaceInfo entries[
            MAX_NAMESPACES_PER_CONTROLLER
        ] {};
    };

    void discover_namespaces();

    const NamespaceInventory* namespace_inventory(
        uint32_t controller
    );

}