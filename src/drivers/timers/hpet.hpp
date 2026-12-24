#pragma once

#include <stdint.h>

namespace x86_64::hpet {

    struct Descriptor {
        uint64_t physical_base;
        uint32_t block_id;
        uint16_t minimum_tick;
        uint8_t number;
    };

    struct Info {
        uint32_t hardware_id;
        uint32_t period_fs;
        uint64_t frequency_hz;

        uint32_t timer_count;

        bool counter_64bit;
        bool legacy_capable;
    };

    const char* discover(
        uint8_t physical_bits,
        Descriptor& out
    );

    const char* start(
        uint64_t mapped_base,
        Info& out
    );

    bool available();

    const Info& information();

    uint64_t counter();

    uint64_t elapsed(
        uint64_t start,
        uint64_t end
    );

}