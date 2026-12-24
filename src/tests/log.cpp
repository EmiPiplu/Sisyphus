#include "selftest.hpp"
#include <kernel/log/log.hpp>

namespace selftest {

void log_demo() {
    using kernel::KLog;
    using kernel::LogLevel;

    const auto previous = kernel::get_log_level();
    kernel::set_log_level(LogLevel::Debug);

    KLog(LogLevel::Info, "Logging demonstration");
    KLog(LogLevel::Debug, "Test debug message: %u", 42u);
    KLog(LogLevel::Warn, "This is a test warning message");

    KLog(
        LogLevel::Error,
        "This is a test error message"
    );

    KLog(
        LogLevel::Fatal,
        "This is a test fatal message"
    );

    KLog(
        LogLevel::Ok,
        "KLog severity test complete"
    );

    kernel::set_log_level(LogLevel::Warn);

    KLog(LogLevel::Debug, "You should not see this");
    KLog(LogLevel::Info,  "Or this");
    KLog(LogLevel::Ok,    "Or this");

    KLog(LogLevel::Warn,  "Warning remains visible");
    KLog(LogLevel::Error, "Error remains visible");
    KLog(LogLevel::Fatal, "Fatal remains visible");

    kernel::set_log_level(LogLevel::Debug);

    KLog(LogLevel::Ok, "Log filtering test complete");
    kernel::set_log_level(previous);
}

}
