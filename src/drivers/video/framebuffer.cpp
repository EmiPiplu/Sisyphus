#include "framebuffer.hpp"
#include <boot/sentinel/framebuffer.hpp>

#include <stddef.h>

namespace graphics {

    static boot::FramebufferInfo framebuffer {};

    static bool ready = false;

    bool init(const boot::FramebufferInfo& info) {
        if (ready) {
            return false;
        }

        // The caller supplies decoded and validated
        // framebuffer information from the boot block.
        framebuffer = info;

        ready = true;

        return true;
    }

    bool available() {
        return ready;
    }

    uint32_t width() {
        return framebuffer.width;
    }

    uint32_t height() {
        return framebuffer.height;
    }

    static uint32_t encode_channel(
        uint8_t value,
        uint32_t mask
    ) {
        const unsigned shift =
            __builtin_ctz(mask);

        const uint32_t maximum =
            mask >> shift;

        const uint64_t scaled =
            (uint64_t(value) * maximum + 127) / 255;

        return (static_cast<uint32_t>(scaled)
            << shift) & mask;
    }

    static uint32_t encode(Color color) {
        return encode_channel(
            color.red,
            framebuffer.red_mask
        ) | encode_channel(
            color.green,
            framebuffer.green_mask
        ) | encode_channel(
            color.blue,
            framebuffer.blue_mask
        );
    }

    static volatile uint32_t* pixel_address(
        uint32_t x,
        uint32_t y
    ) {
        const uint64_t offset =
            uint64_t(y) * framebuffer.pitch
            + uint64_t(x) * 4;

        return reinterpret_cast<volatile uint32_t*>(
            framebuffer.virtual_base + offset
        );
    }

    void put_pixel(
        uint32_t x,
        uint32_t y,
        Color color
    ) {
        if (!ready ||
            x >= framebuffer.width ||
            y >= framebuffer.height) {
            return;
        }

        *pixel_address(x, y) = encode(color);
    }

    void fill_rect(
        uint32_t x,
        uint32_t y,
        uint32_t w,
        uint32_t h,
        Color color
    ) {
        if (!ready ||
            x >= framebuffer.width ||
            y >= framebuffer.height ||
            w == 0 ||
            h == 0) {
            return;
        }

        if (w > framebuffer.width - x) {
            w = framebuffer.width - x;
        }

        if (h > framebuffer.height - y) {
            h = framebuffer.height - y;
        }

        const uint32_t pixel = encode(color);

        for (uint32_t row = 0; row < h; ++row) {
            volatile uint32_t* destination =
                pixel_address(x, y + row);

            for (uint32_t column = 0;
                column < w;
                ++column) {
                destination[column] = pixel;
            }
        }
    }

    void clear(Color color) {
        fill_rect(
            0,
            0,
            width(),
            height(),
            color
        );
    }

}