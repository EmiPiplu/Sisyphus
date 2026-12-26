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

	inline constexpr unsigned LAPIC_TIMER_HZ = 100;

	enum class FramebufferHammerMode {
		Disabled,
		Parallel,
		Shared
	};

	inline constexpr FramebufferHammerMode FRAMEBUFFER_HAMMER =
		FramebufferHammerMode::Parallel;

	inline constexpr unsigned FRAMEBUFFER_HAMMER_BASE_MS =
		250;

}