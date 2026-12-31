#include "log.hpp"

#include <lib/printf.hpp>
#include <graphics/console_raw.hpp>
#include <kernel/sync/output_guard.hpp>

namespace kernel {

    namespace {

        struct LogStyle {
            const char* prefix;
            graphics::Color color;
        };

        // All protected by output::Guard.

        constinit LogLevel minimum_level =
            LogLevel::Debug;

        constinit bool console_enabled = true;

        constinit LogRecord
            history[LOG_HISTORY_CAPACITY]{};

        constinit uint64_t next_sequence = 0;

        // ------------------------------------
        // Severity formatting
        // ------------------------------------

        LogStyle style_for(LogLevel level) {
            switch (level) {

                case LogLevel::Debug:
                    return {
                        "[ DEBUG]",
                        {100, 175, 255}
                    };

                case LogLevel::Info:
                    return {
                        "[ INFO ]",
                        {235, 235, 235}
                    };

                case LogLevel::Ok:
                    return {
                        "[  OK  ]",
                        {100, 230, 145}
                    };

                case LogLevel::Warn:
                    return {
                        "[ WARN ]",
                        {255, 210, 100}
                    };

                case LogLevel::Error:
                    return {
                        "[ ERROR]",
                        {255, 100, 100}
                    };

                case LogLevel::Fatal:
                    return {
                        "[ FATAL]",
                        {255, 70, 70}
                    };
            }

            return {
                "[  ??  ]",
                {235, 235, 235}
            };
        }

        unsigned priority(LogLevel level) {
            if (level == LogLevel::Ok) {
                return unsigned(LogLevel::Info);
            }

            return unsigned(level);
        }

        // ------------------------------------
        // Log history
        // ------------------------------------

        uint64_t first_sequence_unlocked() {
            return next_sequence > LOG_HISTORY_CAPACITY
                ? next_sequence - LOG_HISTORY_CAPACITY
                : 0;
        }

        // ------------------------------------
        // Live output
        // ------------------------------------

        void write_prefix_unlocked(
            LogLevel level,
            bool mirror
        ) {
            namespace console =
                graphics::console::raw;

            const auto style = style_for(level);

            const bool graphical =
                mirror && console::available();

            graphics::Color old_fg{};
            graphics::Color old_bg{};

            if (graphical) {
                old_fg = console::foreground_color();
                old_bg = console::background_color();

                console::set_colors(
                    style.color,
                    old_bg
                );
            }

            output::write_unlocked(
                style.prefix,
                mirror
            );

            if (graphical) {
                console::set_colors(
                    old_fg,
                    old_bg
                );
            }

            output::put_unlocked(' ', mirror);
        }

        // ------------------------------------
        // Formatter capture sink
        // ------------------------------------

        struct Capture {
            LogRecord& record;
            size_t used;
            bool mirror;
        };

        void capture_sink(
            char c,
            void* context
        ) {
            auto& capture =
                *static_cast<Capture*>(context);

            // Capture only the message body.
            // Always reserve the final byte for NUL.

            if (capture.used < LOG_TEXT_CAPACITY - 1) {
                capture.record.text[capture.used++] =
                    c == '\0' ? '?' : c;

                capture.record.text[capture.used] =
                    '\0';

            } else {
                capture.record.truncated = true;
            }

            // Even after the history record becomes
            // full, continue emitting the complete
            // live message.

            output::put_unlocked(
                c,
                capture.mirror
            );
        }

    }

    // ----------------------------------------
    // Public configuration interface
    // ----------------------------------------

    void set_log_level(LogLevel level) {
        output::Guard guard;

        minimum_level = level;
    }

    LogLevel get_log_level() {
        output::Guard guard;

        return minimum_level;
    }

    void set_log_console_enabled(bool enabled) {
        output::Guard guard;

        console_enabled = enabled;
    }

    // ----------------------------------------
    // Public history interface
    // ----------------------------------------

    LogHistory log_history() {
        output::Guard guard;

        return {
            first_sequence_unlocked(),
            next_sequence
        };
    }

    bool read_log_record(
        uint64_t sequence,
        LogRecord& out
    ) {
        output::Guard guard;

        if (sequence < first_sequence_unlocked()
            || sequence >= next_sequence) {

            return false;
        }

        out = history[
            sequence % LOG_HISTORY_CAPACITY
        ];

        return out.sequence == sequence;
    }

    const char* log_level_prefix(LogLevel level) {
        return style_for(level).prefix;
    }

    // ----------------------------------------
    // Logging
    // ----------------------------------------

    void VKLog(
        LogLevel level,
        const char* format,
        va_list args
    ) {
        output::Guard guard;

        if (priority(level) < priority(minimum_level)) {
            return;
        }

        auto& record = history[
            next_sequence % LOG_HISTORY_CAPACITY
        ];

        // Discard the previous contents of this slot.

        record = {};

        record.sequence = next_sequence;
        record.level = level;

        const bool mirror = console_enabled;

        write_prefix_unlocked(
            level,
            mirror
        );

        Capture capture{
            record,
            0,
            mirror
        };

        if (vformat(
                capture_sink,
                &capture,
                format,
                args
            ) < 0) {

            record.format_error = true;

            output::write_unlocked(
                " [format error]",
                mirror
            );
        }

        output::put_unlocked(
            '\n',
            mirror
        );

        // Publish the completed record.
        ++next_sequence;
    }

    void KLog(
        LogLevel level,
        const char* format,
        ...
    ) {
        va_list args;

        va_start(args, format);

        VKLog(
            level,
            format,
            args
        );

        va_end(args);
    }

}