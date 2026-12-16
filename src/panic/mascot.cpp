#include "mascot.hpp"

#include "../graphics/primitives.hpp"

namespace kernel::panic_mascot {

    using graphics::Color;
    using graphics::Point;

    constexpr uint32_t design_width = 350;
    constexpr uint32_t design_height = 490;

    constexpr Color outline  {218, 222, 219};
    constexpr Color hat_fill {28, 29, 31};
    constexpr Color grey     {151, 153, 152};

    struct Canvas {

        uint32_t x;
        uint32_t y;

        uint32_t w;
        uint32_t h;

        Point map(Point p) const {
            return {
                static_cast<int32_t>(
                    x + int64_t(p.x) * w / design_width
                ),
                static_cast<int32_t>(
                    y + int64_t(p.y) * h / design_height
                )
            };
        }

        template<size_t N>
        void polygon(
            const Point (&shape)[N],
            Color color
        ) const {
            static_assert(N <= 64);

            Point transformed[N];

            for (size_t i = 0; i < N; ++i) {
                transformed[i] = map(shape[i]);
            }

            graphics::fill_polygon(
                transformed,
                N,
                color
            );
        }

        void ellipse(
            Point center,
            int32_t rx,
            int32_t ry,
            Color color
        ) const {
            graphics::fill_ellipse(
                map(center),

                static_cast<int32_t>(
                    int64_t(rx) * w / design_width
                ),

                static_cast<int32_t>(
                    int64_t(ry) * h / design_height
                ),

                color
            );
        }

        void rect(
            Point top_left,
            Point bottom_right,
            Color color
        ) const {
            const Point a = map(top_left);
            const Point b = map(bottom_right);

            if (b.x > a.x && b.y > a.y) {
                graphics::fill_rect(
                    a.x,
                    a.y,
                    b.x - a.x,
                    b.y - a.y,
                    color
                );
            }
        }

    };

    static void draw_head(
        const Canvas& c,
        Color background
    ) {
        // Outer face silhouette.
        c.polygon({
            {45, 210}, {295, 210},
            {297, 244}, {294, 277},
            {285, 312}, {272, 341},
            {253, 365}, {230, 385},
            {201, 404}, {170, 418},
            {140, 404}, {112, 386},
            {88, 365}, {69, 341},
            {56, 311}, {47, 278},
            {43, 244}
        }, outline);

        // Inner silhouette.
        // The top is intentionally left open.
        c.polygon({
            {51, 210}, {289, 210},
            {291, 244}, {288, 276},
            {279, 310}, {266, 337},
            {249, 360}, {226, 380},
            {198, 399}, {170, 412},
            {143, 399}, {116, 381},
            {92, 361}, {75, 337},
            {62, 309}, {53, 276},
            {49, 244}
        }, background);
    }

    static void draw_hat(const Canvas& c) {

        // Outer brim.
        c.polygon({
            {1, 175}, {24, 159}, {52, 143},
            {82, 130}, {268, 130},
            {298, 143}, {326, 159},
            {344, 175}, {344, 201},
            {1, 201}
        }, outline);

        // Inner brim.
        c.polygon({
            {7, 178}, {28, 164}, {55, 148},
            {84, 136}, {266, 136},
            {295, 148}, {322, 164},
            {338, 178}, {338, 195},
            {7, 195}
        }, hat_fill);

        // Outer crown.
        c.polygon({
            {92, 23},
            {249, 23},
            {268, 163},
            {73, 163}
        }, outline);

        // Inner crown.
        c.polygon({
            {97, 29},
            {244, 29},
            {256, 119},
            {85, 119}
        }, hat_fill);

        // Grey hatband.
        c.polygon({
            {84, 125},
            {257, 125},
            {261, 157},
            {79, 157}
        }, grey);
    }

    static void draw_face(
        const Canvas& c,
        Color background
    ) {
        // Eyes.
        c.ellipse(
            {109, 253},
            18, 33,
            outline
        );

        c.ellipse(
            {231, 253},
            18, 33,
            outline
        );

        // The wonderfully reassuring grin.
        c.polygon({
            {72, 306}, {94, 314},
            {117, 321}, {144, 326},
            {170, 328}, {196, 326},
            {223, 321}, {246, 314},
            {268, 306}, {252, 327},
            {236, 346}, {220, 362},
            {204, 374}, {187, 380},
            {170, 383}, {153, 380},
            {136, 374}, {120, 362},
            {104, 346}, {88, 327}
        }, outline);

        // Gaps between the teeth.
        c.rect(
            {106, 332}, {112, 353},
            background
        );

        c.rect(
            {137, 332}, {143, 366},
            background
        );

        c.rect(
            {167, 332}, {173, 366},
            background
        );

        c.rect(
            {198, 332}, {204, 366},
            background
        );

        c.rect(
            {229, 332}, {235, 353},
            background
        );
    }

    static void draw_bow_tie(const Canvas& c) {

        // Outer bow tie.
        c.polygon({
            {98, 414},
            {170, 445},
            {242, 414},
            {242, 488},
            {170, 464},
            {98, 488}
        }, outline);

        // Inner bow tie.
        c.polygon({
            {104, 423},
            {170, 451},
            {236, 423},
            {236, 480},
            {170, 458},
            {104, 480}
        }, grey);
    }

    void draw(
        uint32_t x,
        uint32_t y,
        uint32_t width,
        uint32_t height,
        Color background
    ) {
        if (!graphics::available() ||
            x >= graphics::width() ||
            y >= graphics::height()) {
            return;
        }

        // Clamp the requested viewport.
        if (width > graphics::width() - x) {
            width = graphics::width() - x;
        }

        if (height > graphics::height() - y) {
            height = graphics::height() - y;
        }

        uint32_t w = width;
        uint32_t h = height;

        // Fit into the viewport without stretching.
        if (uint64_t(w) * design_height >
            uint64_t(h) * design_width) {

            w = uint64_t(h) *
                design_width / design_height;

        } else {

            h = uint64_t(w) *
                design_height / design_width;
        }

        // Skip rendering if there isn't enough room.
        if (w < 70 || h < 98 ||
            uint64_t(x) + width > (1u << 20) ||
            uint64_t(y) + height > (1u << 20)) {
            return;
        }

        // Centre the design inside its viewport.
        const Canvas c {
            x + (width - w) / 2,
            y + (height - h) / 2,
            w,
            h
        };

        draw_head(c, background);
        draw_hat(c);
        draw_face(c, background);
        draw_bow_tie(c);
    }

}