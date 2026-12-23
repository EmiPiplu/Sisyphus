#pragma once

namespace config {
    inline constexpr bool RUN_SELF_TESTS = false;
    inline constexpr bool RUN_GRAPHICS_DEMO = false;
    inline constexpr bool RUN_LOG_DEMO = false;

    enum class PanicDemo {
        Disabled,
        Manual,
        InvalidOpcode
    };

    inline constexpr PanicDemo PANIC_DEMO =
        PanicDemo::Disabled;

}
