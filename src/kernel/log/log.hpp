#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>

namespace kernel {

    enum class LogLevel : uint8_t {
        Debug,
        Info,
        Ok,
        Warn,
        Error,
        Fatal
    };

    inline constexpr size_t LOG_HISTORY_CAPACITY =
        2048;

    inline constexpr size_t LOG_TEXT_CAPACITY =
        256;

    struct LogRecord {
        uint64_t sequence = 0;

        LogLevel level = LogLevel::Debug;

        bool truncated = false;
        bool format_error = false;

        char text[LOG_TEXT_CAPACITY]{};
    };

    struct LogHistory {
        uint64_t first;
        uint64_t next;
    };

    void set_log_level(LogLevel level);

    LogLevel get_log_level();

    // Controls automatic framebuffer mirroring
    // of KLog only.
    // Serial logging and history capture continue.
    void set_log_console_enabled(bool enabled);

    // Return the currently retained sequence range.
    LogHistory log_history();

    // Copy an individual log record.
    bool read_log_record(
        uint64_t sequence,
        LogRecord& out
    );

    const char* log_level_prefix(LogLevel level);

    void VKLog(
        LogLevel level,
        const char* format,
        va_list args
    ) __attribute__((format(printf, 2, 0)));

    void KLog(
        LogLevel level,
        const char* format,
        ...
    ) __attribute__((format(printf, 2, 3)));

}