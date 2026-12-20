#pragma once

#include <stdint.h>
#include <stddef.h>

namespace boot {

    struct TagView {
        const uint8_t* payload;
        size_t length;
    };

    struct BootSnapshot {
        const uint8_t* block;
        size_t total_size;

        TagView kernel_image;
        TagView boot_stack;
        TagView paging;
        TagView mappings;
        TagView memory_map;
        TagView reservations;
        TagView framebuffer;
        TagView modules;
        TagView interrupt_topology;
		TagView acpi_root;
    };

    bool inspect_boot_block(
        const uint8_t* bytes,
        size_t available,
        BootSnapshot& out
    );

}