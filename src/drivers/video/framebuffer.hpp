#pragma once

#include <stdint.h>

namespace boot {
    struct FramebufferInfo;
}

namespace graphics {

    struct Color {
        uint8_t red;
        uint8_t green;
        uint8_t blue;
    };

    bool init(const boot::FramebufferInfo& info);

    bool available();

    uint32_t width();
    uint32_t height();

    void put_pixel(
        uint32_t x,
        uint32_t y,
        Color color
    );

    void fill_rect(
        uint32_t x,
        uint32_t y,
        uint32_t w,
        uint32_t h,
        Color color
    );

    void clear(Color color);

}