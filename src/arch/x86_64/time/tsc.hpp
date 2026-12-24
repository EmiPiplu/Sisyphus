#pragma once

#include <stdint.h>

namespace x86_64::tsc {

    inline constexpr uint32_t SAMPLE_COUNT = 5;

    struct Info {
        bool present;
        bool invariant;
        bool rdtscp;
        bool deadline;
        bool lapic_always_running;

        bool bsp_candidate;

        uint64_t advertised_hz;
        uint64_t measured_hz;

        uint64_t spread_ppm;
        uint64_t samples_hz[SAMPLE_COUNT];
    };

    const char* initialise();

    const Info& information();

    uint64_t counter();

}