#include "font.hpp"

namespace graphics::font {

    static constexpr uint32_t GLYPH_WIDTH = 8;

    static constexpr uint16_t MISSING = 0xFFFF;

    static const uint8_t* glyphs = nullptr;

    static uint32_t glyph_height = 0;

    static uint16_t ascii[128] {};

    static bool parse_table(
        const uint8_t* data,
        size_t size,
        uint32_t count,
        uint16_t (&mapping)[128]
    ) {
        size_t offset = 0;

        for (uint32_t glyph = 0; glyph < count; ++glyph) {
            for (;;) {
                if (size - offset < 2) {
                    return false;
                }

                const uint16_t code =
                    uint16_t(data[offset])
                    | (uint16_t(data[offset + 1]) << 8);

                offset += 2;

                if (code == 0xFFFF) {
                    break;
                }

                if (code == 0xFFFE) {
                    return false;
                }

                if (code < 128 &&
                    mapping[code] == MISSING) {

                    mapping[code] =
                        static_cast<uint16_t>(glyph);
                }
            }
        }

        return offset == size;
    }

    bool load(
        const uint8_t* data,
        size_t size
    ) {
        if (glyphs ||
            !data ||
            size < 4 ||
            data[0] != 0x36 ||
            data[1] != 0x04) {
            return false;
        }

        const uint8_t mode = data[2];

        const uint32_t rows = data[3];

        if ((mode & ~0x03u) || !rows) {
            return false;
        }

        const uint32_t count =
            (mode & 1) ? 512 : 256;

        const size_t bitmap_size =
            size_t(count) * rows;

        if (bitmap_size > size - 4) {
            return false;
        }
        uint16_t mapping[128];

        for (auto& entry : mapping) {
            entry = MISSING;
        }

        if (mode & 2) {
            if (!parse_table(
                    data + 4 + bitmap_size,
                    size - 4 - bitmap_size,
                    count,
                    mapping
                )) {
                return false;
            }
        } else {
            if (size != 4 + bitmap_size) {
                return false;
            }

            for (uint16_t i = 0; i < 128; ++i) {
                mapping[i] = i;
            }
        }

        if (mapping['?'] == MISSING) {
            return false;
        }
        for (size_t i = 0; i < 128; ++i) {
            ascii[i] = mapping[i];
        }

        glyph_height = rows;

        glyphs = data + 4;

        return true;
    }

    bool available() {
        return glyphs != nullptr;
    }

    uint32_t width() {
        return available() ? GLYPH_WIDTH : 0;
    }

    uint32_t height() {
        return glyph_height;
    }

    void draw_char(
        uint32_t x,
        uint32_t y,
        char character,
        Color foreground,
        Color background
    ) {
        if (!available() ||
            !graphics::available() ||
            x >= graphics::width() ||
            y >= graphics::height()) {
            return;
        }

        const uint8_t code =
            static_cast<uint8_t>(character);

        uint16_t index =
            code < 128 ? ascii[code] : MISSING;

        if (index == MISSING) {
            index = ascii['?'];
        }

        const uint8_t* bitmap =
            glyphs + size_t(index) * glyph_height;
        
            uint32_t columns =
            graphics::width() - x;

        if (columns > GLYPH_WIDTH) {
            columns = GLYPH_WIDTH;
        }

        uint32_t rows =
            graphics::height() - y;

        if (rows > glyph_height) {
            rows = glyph_height;
        }

        for (uint32_t row = 0; row < rows; ++row) {
            const uint8_t bits = bitmap[row];

            for (uint32_t col = 0;
                col < columns;
                ++col) {

                graphics::put_pixel(
                    x + col,
                    y + row,
                    (bits & (0x80u >> col))
                        ? foreground
                        : background
                );
            }
        }
    }

    void draw_text(
        uint32_t x,
        uint32_t y,
        const char* text,
        Color foreground,
        Color background
    ) {
        if (!text ||
            !available() ||
            !graphics::available() ||
            y >= graphics::height()) {
            return;
        }

        while (*text && x < graphics::width()) {
            if (*text == '\n' || *text == '\r') {
                break;
            }

            draw_char(
                x,
                y,
                *text++,
                foreground,
                background
            );

            if (graphics::width() - x <= GLYPH_WIDTH) {
                break;
            }

            x += GLYPH_WIDTH;
        }
    }

}