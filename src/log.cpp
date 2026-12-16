#include "log.hpp"
#include "lib/printf.hpp"
#include "graphics/console.hpp"

namespace kernel {

    struct LogStyle {
        const char* prefix;
        graphics::Color color;
    };

    static LogLevel minimum_level =
        LogLevel::Debug;

    static LogStyle style_for(LogLevel level) {
        switch (level) {
            case LogLevel::Debug:
                return {"[ DEBUG]", {100, 175, 255}};

            case LogLevel::Info:
                return {"[ INFO ]", {235, 235, 235}};

            case LogLevel::Ok:
                return {"[  OK  ]", {100, 230, 145}};

            case LogLevel::Warn:
                return {"[ WARN ]", {255, 210, 100}};

            case LogLevel::Error:
                return {"[ ERROR]", {255, 100, 100}};

            case LogLevel::Fatal:
                return {"[ FATAL]", {255, 70, 70}};
        }

        return {"[  ??  ]", {235, 235, 235}};
    }

    static unsigned priority(LogLevel level) {
        if (level == LogLevel::Ok) {
            return static_cast<unsigned>(
                LogLevel::Info
            );
        }

        return static_cast<unsigned>(level);
    }

    void set_log_level(LogLevel level) {
        minimum_level = level;
    }

    LogLevel get_log_level() {
        return minimum_level;
    }

    void VKLog(
        LogLevel level,
        const char* format,
        va_list args
    ) {
        if (priority(level) <
            priority(minimum_level)) {
            return;
        }

        const LogStyle style =
            style_for(level);

        const bool graphical =
            graphics::console::available();

        graphics::Color old_fg {};
        graphics::Color old_bg {};

        if (graphical) {
            old_fg =
                graphics::console::foreground_color();

            old_bg =
                graphics::console::background_color();

            graphics::console::set_colors(
                style.color,
                old_bg
            );
        }

        kernel::printf("%s", style.prefix);

        if (graphical) {
            graphics::console::set_colors(
                old_fg,
                old_bg
            );
        }

        kernel::printf(" ");

        if (kernel::vprintf(format, args) < 0) {
            kernel::printf(" [format error]");
        }

        kernel::printf("\n");
    }

    void KLog(
        LogLevel level,
        const char* format,
        ...
    ) {
        va_list args;

        va_start(args, format);

        VKLog(level, format, args);

        va_end(args);
    }

}