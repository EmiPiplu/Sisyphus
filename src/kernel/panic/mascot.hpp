#pragma once

#include <stdint.h>

#include <drivers/video/framebuffer.hpp>

namespace kernel::panic_mascot {

    void draw(
        uint32_t x,
        uint32_t y,
        uint32_t width,
        uint32_t height,
        graphics::Color background
    );

}