#include "statusbar.hpp"

#include "console.hpp"
#include "font.hpp"
#include "framebuffer.hpp"

#include "../sched/scheduler.hpp"
#include "../time/wallclock.hpp"

namespace graphics::statusbar {

    namespace sched = kernel::scheduler;
    namespace wall = kernel::time::wallclock;

    static constexpr Color BG {
        23, 29, 39
    };

    static constexpr Color TITLE_FG {
        145, 230, 175
    };

    static constexpr Color CLOCK_FG {
        232, 239, 248
    };

    static constexpr Color BORDER {
        55, 72, 92
    };

    static constexpr uint32_t PAD_X = 8;
    static constexpr uint32_t PAD_Y = 4;

    static constexpr char TITLE[] = "SISYPHUS";

    static constexpr uint32_t CLOCK_CHARS = 19;

    static bool ready = false;
    static bool started = false;

    static uint32_t clock_x = 0;

    static char last_clock[CLOCK_CHARS] {};
    uint32_t preferred_height() {
        if (!graphics::available() ||
            !font::available()) {

            return 0;
        }

        const uint32_t cw = font::width();
        const uint32_t ch = font::height();

        if (!cw || !ch) {
            return 0;
        }

        const uint32_t bar_height =
            ch + 2 * PAD_Y + 1;

        const uint64_t required_width =
            2 * PAD_X +

            uint64_t(
                sizeof(TITLE) - 1
                + 1
                + CLOCK_CHARS
            ) * cw;

        if (graphics::width() < required_width ||
            uint64_t(graphics::height())
                < uint64_t(bar_height) + ch) {

            return 0;
        }

        return bar_height;
    }
    static void put_two(
        char* text,
        unsigned value
    ) {
        text[0] = char('0' + value / 10);

        text[1] = char('0' + value % 10);
    }
    static void draw_clock(
        const kernel::time::DateTime* date
    ) {
        char text[] = "---------- --:--:--";

        static_assert(
            sizeof(text) == CLOCK_CHARS + 1
        );

        if (date) {
            put_two(text + 0, date->year / 100);
            put_two(text + 2, date->year % 100);

            put_two(text + 5, date->month);
            put_two(text + 8, date->day);

            put_two(text + 11, date->hour);
            put_two(text + 14, date->minute);
            put_two(text + 17, date->second);
        }

        for (uint32_t i = 0;
             i < CLOCK_CHARS;
             ++i) {

            if (text[i] == last_clock[i]) {
                continue;
            }

            font::draw_char(
                clock_x + i * font::width(),
                PAD_Y,

                text[i],

                CLOCK_FG,
                BG
            );

            last_clock[i] = text[i];
        }
    }
    bool initialise() {
        if (ready || !console::available()) {
            return false;
        }

        const uint32_t h = preferred_height();

        if (!h || console::top_inset() != h) {
            return false;
        }

        clock_x =
            graphics::width()
            - PAD_X
            - CLOCK_CHARS * font::width();

        graphics::fill_rect(
            0,
            0,
            graphics::width(),
            h,
            BG
        );

        graphics::fill_rect(
            0,
            h - 1,
            graphics::width(),
            1,
            BORDER
        );

        font::draw_text(
            PAD_X,
            PAD_Y,
            TITLE,
            TITLE_FG,
            BG
        );

        draw_clock(nullptr);

        ready = true;

        return true;
    }

    bool available() {
        return ready;
    }
    static void clock_thread() {
        for (;;) {
            kernel::time::DateTime date {};

            uint64_t deadline = 0;

            if (!wall::next_second_deadline(deadline) ||
                !wall::now(date)) {

                draw_clock(nullptr);

                return;
            }

            draw_clock(&date);

            if (!sched::sleep_until(deadline)) {
                draw_clock(nullptr);

                return;
            }
        }
    }

    bool start() {
        if (!ready ||
            started ||
            !wall::available()) {

            return false;
        }

        if (sched::create(clock_thread)
                == sched::INVALID_THREAD) {

            return false;
        }

        started = true;

        return true;
    }

}