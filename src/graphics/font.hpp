#pragma once

#include <stdint.h>
#include <stddef.h>

#include <drivers/video/framebuffer.hpp>

namespace graphics::font {

    bool load(
        const uint8_t* data,
        size_t size
    );

    bool available();

    uint32_t width();
    uint32_t height();

    void draw_char(
        uint32_t x,
        uint32_t y,
        char character,
        Color foreground,
        Color background
    );

    void draw_text(
        uint32_t x,
        uint32_t y,
        const char* text,
        Color foreground,
        Color background
    );

}