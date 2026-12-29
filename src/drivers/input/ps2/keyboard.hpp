#pragma once

#include <kernel/input/input.hpp>

namespace drivers::ps2 {

    enum class Status : uint8_t {
        Ready,
        NotPresent,
        Unsupported,
        Failed
    };

    struct Result {
        Status status;
        const char* detail;

        kernel::input::DeviceId device =
            kernel::input::INVALID_DEVICE;
    };

    // BSP only, during kernel initialisation.
    Result start(
        bool allow_unknown_controller = false,
        bool prefer_irq = true
    );

    uint64_t interrupt_count();

}