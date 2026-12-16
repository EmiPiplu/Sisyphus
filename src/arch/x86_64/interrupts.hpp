#pragma once

#include <stdint.h>

#include "exception_frame.hpp"

namespace x86_64::interrupts {

    using Handler = void (*)(const ExceptionFrame&);

    bool install(
        uint8_t vector,
        Handler handler
    );

    bool remove(uint8_t vector);

    bool self_test();

}