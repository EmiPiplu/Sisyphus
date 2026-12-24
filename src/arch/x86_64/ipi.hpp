#pragma once

#include <stdint.h>

namespace x86_64::ipi {

    inline constexpr uint8_t PROBE_VECTOR = 0xE1;

    inline constexpr uint8_t TLB_VECTOR = 0xE2;

    inline constexpr uint8_t RESCHEDULE_VECTOR = 0xE3;

	inline constexpr uint8_t PAGING_TEST_VECTOR = 0xE4;

    // Register handlers before starting APs.
    bool initialise();

    // BSP-only boot-time connectivity test.
    bool test_all();

    bool ready();

}