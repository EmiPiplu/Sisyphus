#pragma once

namespace config {

    inline constexpr bool RUN_SELF_TESTS = true;
    inline constexpr bool RUN_GRAPHICS_DEMO = false;
    inline constexpr bool RUN_LOG_DEMO = false;
    inline constexpr bool RUN_SMP_OUTPUT_TEST = true;

    enum class PanicDemo {
        Disabled,
        Manual,
        InvalidOpcode,
        RemoteNmi
    };

    inline constexpr PanicDemo PANIC_DEMO =
        PanicDemo::Disabled;

}