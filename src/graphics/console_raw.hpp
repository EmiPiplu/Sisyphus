#pragma once

#include "console.hpp"

// Internal operations.
//
// Only call while holding kernel::output::Guard,
// or during single-processor initialisation.

namespace graphics::console::raw {

    bool available();

    uint32_t columns();
    uint32_t rows();
    uint32_t top_inset();

    uint32_t cursor_x();
    uint32_t cursor_y();

    Color foreground_color();
    Color background_color();

    bool set_cursor(
        uint32_t x,
        uint32_t y
    );

    void set_colors(
        Color foreground,
        Color background
    );

    void reset_colors();

    void clear();

    void put_char(char character);

    void write(const char* text);

}