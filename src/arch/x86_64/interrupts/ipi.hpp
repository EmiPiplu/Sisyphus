#pragma once

#include <stdint.h>

namespace x86_64::ipi {

    // Register handlers before starting APs.
    bool initialise();

    // BSP-only boot-time connectivity test.
    bool test_all();

    bool ready();

}