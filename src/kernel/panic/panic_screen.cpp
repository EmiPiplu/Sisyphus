#include <arch/x86_64/interrupts/vectors.hpp>
#include "panic_screen.hpp"
#include <drivers/video/framebuffer.hpp>
#include <graphics/font.hpp>

#include <arch/x86_64/exceptions/exception_frame.hpp>
#include <arch/x86_64/cpu/tss.hpp>
#include <lib/printf.hpp>
#include "mascot.hpp"

namespace graphics::panic_screen {

    namespace {

        constexpr Color BG    {12, 16, 24};
        constexpr Color PANEL {20, 26, 38};
        constexpr Color INK   {232, 235, 241};
        constexpr Color MUTED {156, 170, 189};
        constexpr Color RED   {255, 91, 108};
        constexpr Color AMBER {255, 198, 114};
        constexpr Color RULE  {54, 67, 88};
        struct Text {
            uint32_t x;
            uint32_t y;
            uint32_t width;
            uint32_t end;

            uint32_t column = 0;

            Color fg = INK;
            Color bg = BG;

            bool wrap = false;

            void next() {
                column = 0;

                if (y < end) {
                    ++y;
                }
            }

            void put(char c) {
                if (y >= end) {
                    return;
                }

                if (c == '\n') {
                    next();
                    return;
                }

                if (column == width) {
                    if (!wrap) {
                        return;
                    }

                    next();

                    if (y >= end) {
                        return;
                    }
                }

                if (static_cast<unsigned char>(c) < 32
                    || c == 127) {
                    c = ' ';
                }

                font::draw_char(
                    (x + column) * font::width(),
                    y * font::height(),
                    c,
                    fg,
                    bg
                );

                ++column;
            }
        };
        void sink(char c, void* context) {
            static_cast<Text*>(context)->put(c);
        }

        void line(
            Text& text,
            Color color,
            const char* fmt,
            ...
        ) __attribute__((format(printf, 3, 4)));

        void line(
            Text& text,
            Color color,
            const char* fmt,
            ...
        ) {
            if (text.y >= text.end) {
                return;
            }

            text.fg = color;
            text.wrap = false;

            va_list args;

            va_start(args, fmt);

            kernel::vformat(
                sink,
                &text,
                fmt,
                args
            );

            va_end(args);

            text.next();
        }
        void block(
            Text& text,
            Color color,
            const char* value,
            uint32_t max_rows
        ) {
            if (!value) {
                value = "(unknown)";
            }

            text.fg = color;
            text.wrap = true;

            const uint32_t saved_end = text.end;

            if (max_rows < text.end - text.y) {
                text.end = text.y + max_rows;
            }

            while (text.y < text.end && *value) {
                if (text.y + 1 == text.end
                    && text.column + 1 == text.width
                    && value[1]) {

                    text.put('~');
                    break;
                }

                text.put(*value++);
            }

            if (text.column || text.y < text.end) {
                text.next();
            }

            text.end = saved_end;
            text.wrap = false;
        }

        unsigned long long hex(uint64_t value) {
            return static_cast<unsigned long long>(
                value
            );
        }

        void pair(
            Text& text,
            const char* a,
            uint64_t av,
            const char* b,
            uint64_t bv
        ) {
            if (text.width >= 44) {
                line(
                    text,
                    INK,
                    "%s %016llX    %s %016llX",
                    a, hex(av),
                    b, hex(bv)
                );
            } else {
                line(
                    text, INK,
                    "%s %016llX",
                    a, hex(av)
                );

                line(
                    text, INK,
                    "%s %016llX",
                    b, hex(bv)
                );
            }
        }
        void section(Text& text, const char* name) {
            if (text.y < text.end && text.y != 0) {
                text.next();
            }

            line(text, AMBER, "%s", name);
        }
        void friend_panel(
            uint32_t x,
            uint32_t y,
            uint32_t w,
            uint32_t h
        ) {
            const uint32_t cw = font::width();
            const uint32_t ch = font::height();

            if (w <= 4 || h <= 7 || cw == 0 || ch == 0) {
                return;
            }

            fill_rect(
                x * cw, y * ch,
                w * cw, h * ch,
                PANEL
            );

            fill_rect(
                x * cw, y * ch,
                w * cw, 2,
                RULE
            );

            Text caption {
                x + 2,
                y + 1,
                w - 4,
                y + h - 1
            };

            caption.bg = PANEL;

            line(
                caption,
                MUTED,
                "We meet again, old friend."
            );
            const uint32_t left =
                (x + 2) * cw;

            const uint32_t top =
                (y + 4) * ch;

            const uint32_t right =
                (x + w - 2) * cw;

            const uint32_t bottom =
                (y + h - 3) * ch;

            constexpr uint32_t k = 18;
            if (right - left >= 2 * k
                && bottom - top >= 2 * k) {

                // Top-left.
                fill_rect(left, top, k, 2, RED);
                fill_rect(left, top, 2, k, RED);

                // Top-right.
                fill_rect(right - k, top, k, 2, RED);
                fill_rect(right - 2, top, 2, k, RED);

                // Bottom-left.
                fill_rect(left, bottom - 2, k, 2, RED);
                fill_rect(left, bottom - k, 2, k, RED);

                // Bottom-right.
                fill_rect(
                    right - k, bottom - 2,
                    k, 2, RED
                );

                fill_rect(
                    right - 2, bottom - k,
                    2, k, RED
                );

                kernel::panic_mascot::draw(
                    left + k,
                    top + k,
                    right - left - 2 * k,
                    bottom - top - 2 * k,
                    PANEL
                );

            }
            
            

            Text status {
                x + 2,
                y + h - 2,
                w - 4,
                y + h - 1
            };

            status.bg = PANEL;
        }

    } // Anonymous namespace

    bool render(
        const char* message,
        kernel::PanicCode code,
        const x86_64::ExceptionFrame* frame,
        const char* file,
        unsigned source_line,
        const char* function,
        ControlState control
    ) {
        if (!graphics::available()
            || !font::available()) {
            return false;
        }

        const uint32_t cw = font::width();
        const uint32_t ch = font::height();

        if (!cw || !ch) {
            return false;
        }

        const uint32_t cols =
            graphics::width() / cw;

        const uint32_t rows =
            graphics::height() / ch;

        if (cols < 28 || rows < 10) {
            return false;
        }
        const bool wide =
            cols >= 100 && rows >= 28;

        const bool compact =
            rows < 28;

        const uint32_t margin =
            cols >= 40 ? 2 : 1;

        const uint32_t body_top =
            compact ? 3 : 5;

        const uint32_t body_end =
            rows - 2;

        const uint32_t usable =
            cols - 2 * margin;

        const uint32_t text_width =
            wide ? usable * 3 / 5 : usable;
        clear(BG);

        fill_rect(
            0, 0,
            graphics::width(),
            3,
            RED
        );

        Text title {
            margin,
            1,
            usable,
            body_top
        };

        line(
            title,
            RED,
            "KERNEL PANIC"
        );

        fill_rect(
            margin * cw,
            body_top * ch - 3,
            usable * cw,
            1,
            RULE
        );
        if (wide) {
            const uint32_t panel_x =
                margin + text_width + 2;

            friend_panel(
                panel_x,
                body_top,
                cols - margin - panel_x,
                body_end - body_top
            );
        }
        Text t {
            margin,
            body_top,
            text_width,
            body_end
        };

        if (!compact) {
            line(t, AMBER, "01 / FAILURE");
        }

        line(
            t,
            RED,
            "STOP  0x%08X",
            static_cast<unsigned>(code)
        );

        block(
            t,
            INK,
            message,
            compact ? 1 : 3
        );
        if (frame) {
            if (!compact) {
                section(
                    t,
                    "02 / EXCEPTION CONTEXT"
                );
            }

            if (t.width < 42) {
                line(
                    t, INK,
                    "Vector %llu",
                    hex(frame->vector)
                );
            } else {
                line(
                    t, INK,
                    "Vector %llu / error 0x%016llX",
                    hex(frame->vector),
                    hex(frame->error_code)
                );
            }

            pair(
                t,
                "RIP", frame->rip,
                "RSP", frame->rsp
            );

            if (t.width < 43) {
                line(
                    t, INK,
                    "Error %016llX",
                    hex(frame->error_code)
                );

                line(
                    t, INK,
                    "RFLAGS %016llX",
                    hex(frame->rflags)
                );

                line(
                    t, INK,
                    "CS %04llX  SS %04llX",
                    hex(frame->cs),
                    hex(frame->ss)
                );
            } else {
                line(
                    t, INK,
                    "RFLAGS %016llX  CS %04llX  SS %04llX",
                    hex(frame->rflags),
                    hex(frame->cs),
                    hex(frame->ss)
                );
            }
            if (frame->vector == x86_64::vectors::PAGE_FAULT) {
                line(
                    t,
                    RED,
                    "CR2 %016llX",
                    hex(frame->cr2)
                );

                line(
                    t,
                    INK,
                    "%s / %s / %s",

                    frame->error_code & 1
                        ? "Protection"
                        : "Not present",

                    frame->error_code & 16
                        ? "Execute"
                        : frame->error_code & 2
                            ? "Write"
                            : "Read",

                    frame->error_code & 4
                        ? "User"
                        : "Supervisor"
                );
            }
            if (!compact) {
                line(
                    t,
                    MUTED,
                    "Handler stack: %s",
                    x86_64::tss::stack_name(
                        reinterpret_cast<uint64_t>(
                            frame
                        )
                    )
                );
            }
        } else if (!compact) {
            section(
                t,
                "02 / EXCEPTION CONTEXT"
            );

            line(
                t,
                MUTED,
                "No processor exception frame (explicit panic)."
            );
        }
        if (!compact) {
            section(
                t,
                frame
                    ? "03 / REPORT ORIGIN (EXCEPTION HANDLER)"
                    : "03 / REPORT ORIGIN"
            );

            block(t, INK, file, 2);

            line(
                t, INK,
                "Line %u",
                source_line
            );

            block(t, INK, function, 1);
            section(
                t,
                "04 / CONTROL REGISTERS"
            );

            pair(
                t,
                "CR0", control.cr0,
                "CR3", control.cr3
            );

            line(
                t, INK,
                "CR4 %016llX",
                hex(control.cr4)
            );
            if (frame) {
                section(
                    t,
                    "05 / GENERAL REGISTERS"
                );

                pair(t, "RAX", frame->rax,
                        "RBX", frame->rbx);

                pair(t, "RCX", frame->rcx,
                        "RDX", frame->rdx);

                pair(t, "RSI", frame->rsi,
                        "RDI", frame->rdi);

                pair(t, "RBP", frame->rbp,
                        "R8 ", frame->r8);

                pair(t, "R9 ", frame->r9,
                        "R10", frame->r10);

                pair(t, "R11", frame->r11,
                        "R12", frame->r12);

                pair(t, "R13", frame->r13,
                        "R14", frame->r14);

                line(
                    t, INK,
                    "R15 %016llX",
                    hex(frame->r15)
                );
            }
        }
        fill_rect(
            margin * cw,
            body_end * ch,
            usable * cw,
            1,
            RULE
        );

        Text footer {
            margin,
            rows - 1,
            usable,
            rows
        };

        line(
            footer,
            MUTED,
            "SYSTEM HALTED"
        );

        return true;
    }

} // namespace graphics::panic_screen