#include "selftest.hpp"
#include <drivers/video/framebuffer.hpp>
#include <drivers/serial/serial.hpp>

namespace selftest {

void graphics_demo() {
    if (!graphics::available()) {
        return;
    }

    graphics::clear({16, 18, 28});

    const uint32_t w = graphics::width();
    const uint32_t h = graphics::height();

    graphics::fill_rect(
        w / 8, h / 8,
        w / 4, h / 4,
        {255, 0, 0}
    );

    graphics::fill_rect(
        w * 3 / 8, h / 8,
        w / 4, h / 4,
        {0, 255, 0}
    );

    graphics::fill_rect(
        w * 5 / 8, h / 8,
        w / 4, h / 4,
        {0, 0, 255}
    );

    graphics::fill_rect(
        w / 4, h / 2,
        w / 2, h / 4,
        {255, 255, 255}
    );

    // Deliberately extends beyond the display.
    graphics::fill_rect(
        w > 32 ? w - 32 : 0,
        h > 32 ? h - 32 : 0,
        64,
        64,
        {255, 128, 0}
    );

    // A diagonal line through individual pixel writes.
    for (uint32_t i = 0; i < h && i < w; ++i) {
        graphics::put_pixel(
            i, i,
            {255, 255, 0}
        );
    }

    serial::write("Framebuffer drawing complete.\n");
}

}
