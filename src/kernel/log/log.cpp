#include "log.hpp"
#include <lib/printf.hpp>
#include <graphics/console_raw.hpp>
#include <kernel/sync/output_guard.hpp>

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
		output::Guard guard;

		minimum_level = level;
	}

	LogLevel get_log_level() {
		output::Guard guard;

		return minimum_level;
	}

    void VKLog(
		LogLevel level,
		const char* format,
		va_list args
	) {
		output::Guard guard;

		if (priority(level) < priority(minimum_level)) {
			return;
		}

		namespace console = graphics::console::raw;

		const LogStyle style = style_for(level);

		const bool graphical = console::available();

		graphics::Color old_fg {};
		graphics::Color old_bg {};

		if (graphical) {
			old_fg = console::foreground_color();
			old_bg = console::background_color();

			console::set_colors(
				style.color,
				old_bg
			);
		}

		// Print the coloured prefix.
		output::write_unlocked(style.prefix);

		// Restore the normal text colours.
		if (graphical) {
			console::set_colors(
				old_fg,
				old_bg
			);
		}

		output::write_unlocked(" ");

		if (output::vprintf_unlocked(format, args) < 0) {
			output::write_unlocked(" [format error]");
		}

		output::write_unlocked("\n");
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