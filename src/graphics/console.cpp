#include "console_raw.hpp"
#include <kernel/sync/output_guard.hpp>
#include "font.hpp"

#include <memory/heap.hpp>

#include <stddef.h>

// Non-allocating placement array new.
inline void* operator new[](
    size_t,
    void* address
) noexcept {
    return address;
}

namespace graphics::console::raw {

    

    struct Cell {
        char character;
        Color foreground;
        Color background;
    };

    static_assert(sizeof(Cell) == 7);

    static constexpr Color DEFAULT_FG {
        235, 235, 235
    };

    static constexpr Color DEFAULT_BG {
        0, 0, 0
    };

    static Color foreground = DEFAULT_FG;
    static Color background = DEFAULT_BG;

    static Cell* cells = nullptr;

    static uint32_t column_count = 0;
    static uint32_t row_count = 0;

    static uint32_t cell_width = 0;
    static uint32_t cell_height = 0;

    static uint32_t column = 0;
    static uint32_t row = 0;

	static uint32_t top_pixels = 0;

    static bool wrap_pending = false;

    bool available() {
        return cells != nullptr;
    }

    uint32_t columns() {
        return column_count;
    }

    uint32_t rows() {
        return row_count;
    }

    uint32_t cursor_x() {
        return column;
    }

    uint32_t cursor_y() {
        return row;
    }

    Color foreground_color() {
        return foreground;
    }

    Color background_color() {
        return background;
    }

    static Cell& cell_at(uint32_t x, uint32_t y) {
        return cells[size_t(y) * column_count + x];
    }

    static Cell blank() {
        return {
            ' ',
            foreground,
            background
        };
    }

	uint32_t top_inset() {
		return top_pixels;
	}

    static void render_cell(
		uint32_t x,
		uint32_t y
	) {
		const Cell& cell = cell_at(x, y);

		const uint32_t pixel_x =
			x * cell_width;

		const uint32_t pixel_y =
			top_pixels + y * cell_height;

		if (cell.character == ' ') {
			graphics::fill_rect(
				pixel_x,
				pixel_y,
				cell_width,
				cell_height,
				cell.background
			);
		} else {
			font::draw_char(
				pixel_x,
				pixel_y,
				cell.character,
				cell.foreground,
				cell.background
			);
		}
	}

    bool init(uint32_t top_inset) {
        if (available() ||
            !graphics::available() ||
            !font::available()) {
            return false;
        }

        const uint32_t cw = font::width();
        const uint32_t ch = font::height();

        if (!cw || !ch ||
			top_inset >= graphics::height()) {

			return false;
		}

        const uint32_t cols =
            graphics::width() / cw;

        const uint32_t lines =
			(graphics::height() - top_inset) / ch;

        if (!cols || !lines ||
            size_t(lines) > SIZE_MAX / sizeof(Cell) / cols) {
            return false;
        }

        const size_t count =
            size_t(cols) * lines;

        void* storage =
            memory::heap::allocate(
                count * sizeof(Cell)
            );

        if (!storage) {
            return false;
        }

        cells = new (storage) Cell[count];

        cell_width = cw;
        cell_height = ch;

        column_count = cols;
        row_count = lines;
		top_pixels = top_inset;

        clear();

        return true;
    }

    void set_colors(
        Color fg,
        Color bg
    ) {
        foreground = fg;
        background = bg;
    }

    void reset_colors() {
        set_colors(DEFAULT_FG, DEFAULT_BG);
    }

    bool set_cursor(uint32_t x, uint32_t y) {
        if (!available() ||
            x >= column_count ||
            y >= row_count) {
            return false;
        }

        column = x;
        row = y;

        wrap_pending = false;

        return true;
    }

    void clear() {
        if (!available()) {
            return;
        }

        const size_t count =
            size_t(column_count) * row_count;

        for (size_t i = 0; i < count; ++i) {
            cells[i] = blank();
        }

        graphics::fill_rect(
			0,
			top_pixels,

			graphics::width(),
			graphics::height() - top_pixels,

			background
		);

        column = 0;
        row = 0;

        wrap_pending = false;
    }

    static bool same_color(Color a, Color b) {
        return a.red == b.red &&
               a.green == b.green &&
               a.blue == b.blue;
    }

    static bool same_cell(
        const Cell& a,
        const Cell& b
    ) {
        return a.character == b.character &&
               same_color(a.foreground, b.foreground) &&
               same_color(a.background, b.background);
    }

    static void scroll() {
        // Copy from top to bottom so each source row
        // remains intact until it has been consumed.
        for (uint32_t y = 0; y + 1 < row_count; ++y) {
            for (uint32_t x = 0; x < column_count; ++x) {
                Cell& destination = cell_at(x, y);
                const Cell& source = cell_at(x, y + 1);

                // Leave identical framebuffer contents
                // completely untouched.
                if (same_cell(destination, source)) {
                    continue;
                }

                destination = source;

                render_cell(x, y);
            }
        }

        // Reset the final row of the text buffer.
        const Cell empty = blank();

        for (uint32_t x = 0; x < column_count; ++x) {
            cell_at(x, row_count - 1) = empty;
        }

        // Clear the final text row and any unused pixels
        // beneath it. Do not touch the status bar.
        const uint32_t bottom_y =
            top_pixels + (row_count - 1) * cell_height;

        graphics::fill_rect(
            0,
            bottom_y,
            graphics::width(),
            graphics::height() - bottom_y,
            background
        );
    }

    static void newline() {
        column = 0;

        wrap_pending = false;

        if (row + 1 < row_count) {
            ++row;
        } else {
            scroll();
        }
    }

    static void printable(char character) {
        if (wrap_pending) {
            newline();
        }

        cell_at(column, row) = {
            character,
            foreground,
            background
        };

        render_cell(column, row);

        if (column + 1 == column_count) {
            wrap_pending = true;
        } else {
            ++column;
        }
    }

    void put_char(char character) {
        if (!available()) {
            return;
        }

        switch (character) {
            case '\n':
                newline();
                return;

            case '\r':
                column = 0;
                wrap_pending = false;
                return;

            case '\b':
                if (wrap_pending) {
                    wrap_pending = false;
                } else if (column != 0) {
                    --column;
                } else {
                    return;
                }

                cell_at(column, row) = blank();

                render_cell(column, row);

                return;

            case '\t': {
                if (wrap_pending) {
                    newline();
                }

                const uint32_t spaces =
                    4 - (column % 4);

                for (uint32_t i = 0;
                    i < spaces;
                    ++i) {
                    printable(' ');
                }

                return;
            }

            default:
                if (static_cast<uint8_t>(character) >= 32
                    && character != 127) {
                    printable(character);
                }

                return;
        }
    }

    void write(const char* text) {
        if (!text) {
            return;
        }

        while (*text) {
            put_char(*text++);
        }
    }


}

namespace graphics::console {

    // Bootstrap operation, before AP startup.
    bool init(uint32_t top_inset) {
        return raw::init(top_inset);
    }

    bool available() {
        kernel::output::Guard guard;
        return raw::available();
    }

    uint32_t columns() {
        kernel::output::Guard guard;
        return raw::columns();
    }

    uint32_t rows() {
        kernel::output::Guard guard;
        return raw::rows();
    }

    uint32_t top_inset() {
        kernel::output::Guard guard;
        return raw::top_inset();
    }

    uint32_t cursor_x() {
        kernel::output::Guard guard;
        return raw::cursor_x();
    }

    uint32_t cursor_y() {
        kernel::output::Guard guard;
        return raw::cursor_y();
    }

    Color foreground_color() {
        kernel::output::Guard guard;
        return raw::foreground_color();
    }

    Color background_color() {
        kernel::output::Guard guard;
        return raw::background_color();
    }

    bool set_cursor(uint32_t x, uint32_t y) {
        kernel::output::Guard guard;
        return raw::set_cursor(x, y);
    }

    void set_colors(Color fg, Color bg) {
        kernel::output::Guard guard;

        raw::set_colors(fg, bg);
    }

    void reset_colors() {
        kernel::output::Guard guard;

        raw::reset_colors();
    }

    void clear() {
        kernel::output::Guard guard;

        raw::clear();
    }

    void put_char(char character) {
        kernel::output::Guard guard;

        raw::put_char(character);
    }

    void write(const char* text) {
        kernel::output::Guard guard;

        raw::write(text);
    }

}