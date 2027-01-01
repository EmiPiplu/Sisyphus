#pragma once

namespace config {

    inline constexpr bool RUN_SELF_TESTS = true;
    inline constexpr bool RUN_GRAPHICS_DEMO = false;
    inline constexpr bool RUN_LOG_DEMO = false;
    inline constexpr bool RUN_SMP_OUTPUT_TEST = false;
	inline constexpr bool VERBOSE_SMP_STARTUP = false;
	inline constexpr bool ENABLE_PS2_KEYBOARD = true;
	inline constexpr bool PS2_PROBE_UNKNOWN_CONTROLLER = false;
	inline constexpr bool RUN_INPUT_DEMO = false;
	inline constexpr bool RUN_KERNEL_SHELL = true;
	inline constexpr bool PS2_USE_INTERRUPTS = true;

	// Only enable in a trusted QEMU development build.
    inline constexpr bool QEMU_AMDVI_FIXED_MMIO = false;
	
	
	
	inline constexpr unsigned AP_STARTUP_BATCH_SIZE = 8;
	inline constexpr unsigned AP_TIMER_BATCH_SIZE = 8;
    inline constexpr unsigned LAPIC_TIMER_HZ = 100;
	inline constexpr unsigned FRAMEBUFFER_HAMMER_BASE_MS = 250;	
	inline constexpr unsigned XHCI_DIAGNOSTIC_PAUSE_MS = 0;
	enum class PanicDemo {
        Disabled,
        Manual,
        InvalidOpcode,
        RemoteNmi
    };

    inline constexpr PanicDemo PANIC_DEMO =
        PanicDemo::Disabled;

	enum class FramebufferHammerMode {
		Disabled,
		Parallel,
		Shared
	};

	inline constexpr FramebufferHammerMode FRAMEBUFFER_HAMMER =
		FramebufferHammerMode::Disabled;



}