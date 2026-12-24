#pragma once

#include <stddef.h>
#include <stdint.h>

#include <drivers/video/framebuffer.hpp>

namespace graphics {
    struct Point {
        int32_t x;
        int32_t y;
    };

    void fill_polygon(
        const Point* points,
        size_t count,
        Color color
    );

    void fill_ellipse(
        Point center,
        int32_t rx,
        int32_t ry,
        Color color
    );

}