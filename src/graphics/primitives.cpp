#include "primitives.hpp"

namespace graphics {

    // Draw a horizontal span: [left, right).
    static void span(
        int64_t y,
        int64_t left,
        int64_t right,
        Color color
    ) {
        if (y < 0 || y >= height()) {
            return;
        }

        if (left < 0) {
            left = 0;
        }

        if (right > width()) {
            right = width();
        }

        if (right <= left) {
            return;
        }

        fill_rect(
            static_cast<uint32_t>(left),
            static_cast<uint32_t>(y),
            static_cast<uint32_t>(right - left),
            1,
            color
        );
    }

    void fill_polygon(
        const Point* points,
        size_t count,
        Color color
    ) {
        constexpr size_t max_points = 64;
        constexpr int32_t limit = 1 << 20;

        if (!available() || !points ||
            count < 3 || count > max_points) {
            return;
        }

        int32_t min_y = points[0].y;
        int32_t max_y = points[0].y;

        for (size_t i = 0; i < count; ++i) {
            const Point p = points[i];

            // Bound the rasterizer's arithmetic.
            if (p.x < -limit || p.x > limit ||
                p.y < -limit || p.y > limit) {
                return;
            }

            if (p.y < min_y) min_y = p.y;
            if (p.y > max_y) max_y = p.y;
        }

        if (min_y < 0) {
            min_y = 0;
        }

        if (max_y > int64_t(height())) {
            max_y = static_cast<int32_t>(height());
        }

        for (int32_t y = min_y; y < max_y; ++y) {
            int64_t crossings[max_points];
            size_t n = 0;

            for (size_t i = 0; i < count; ++i) {
                Point a = points[i];
                Point b = points[(i + 1) % count];

                if (a.y > b.y) {
                    const Point temp = a;
                    a = b;
                    b = temp;
                }

                // Half-open edge rule.
                // Horizontal edges are ignored.
                if (y < a.y || y >= b.y) {
                    continue;
                }

                const int64_t x = a.x +
                    (int64_t(y - a.y) * (b.x - a.x)) /
                    (b.y - a.y);

                // Insert the intersection in sorted order.
                size_t j = n;

                while (j > 0 && crossings[j - 1] > x) {
                    crossings[j] = crossings[j - 1];
                    --j;
                }

                crossings[j] = x;
                ++n;
            }

            // Even-odd polygon fill.
            for (size_t i = 0; i + 1 < n; i += 2) {
                span(
                    y,
                    crossings[i],
                    crossings[i + 1],
                    color
                );
            }
        }
    }

    void fill_ellipse(
        Point center,
        int32_t rx,
        int32_t ry,
        Color color
    ) {
        if (!available() ||
            rx <= 0 || ry <= 0 ||
            rx > 32767 || ry > 32767) {
            return;
        }

        const int64_t rx2 = int64_t(rx) * rx;
        const int64_t ry2 = int64_t(ry) * ry;

        const int64_t target = rx2 * ry2;

        int64_t x = rx;

        for (int64_t y = 0; y <= ry; ++y) {
            while (
                x > 0 &&
                x * x * ry2 + y * y * rx2 > target
            ) {
                --x;
            }

            const int64_t left =
                int64_t(center.x) - x;

            const int64_t right =
                int64_t(center.x) + x + 1;

            span(
                int64_t(center.y) + y,
                left,
                right,
                color
            );

            if (y != 0) {
                span(
                    int64_t(center.y) - y,
                    left,
                    right,
                    color
                );
            }
        }
    }

}