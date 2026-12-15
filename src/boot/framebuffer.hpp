#pragma once

#include <stdint.h>
#include <stddef.h>

namespace boot {

    struct FramebufferInfo {
        uint64_t physical_base;
        uint64_t virtual_base;
        uint64_t size;

        uint32_t width;
        uint32_t height;
        uint32_t pitch;

        uint32_t red_mask;
        uint32_t green_mask;
        uint32_t blue_mask;
        uint32_t reserved_mask;

        uint32_t bytes_per_pixel;
    };

    bool decode_framebuffer(
        const uint8_t* payload,
        size_t length,
        FramebufferInfo& out
    );

}