#pragma once

#include "../panic.hpp"

namespace graphics::panic_screen {

    struct ControlState {
        uint64_t cr0;
        uint64_t cr3;
        uint64_t cr4;
    };

    bool render(
        const char* message,
        kernel::PanicCode code,
        const x86_64::ExceptionFrame* frame,
        const char* file,
        unsigned line,
        const char* function,
        ControlState control
    );

}