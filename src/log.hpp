#pragma once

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

    void set_log_level(LogLevel level);

    LogLevel get_log_level();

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